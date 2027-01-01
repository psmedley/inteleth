/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * mac32.c - the driver as a MAC32 MAC: mac32_card and its calls, PROTOCOL.INI, the defer, frames to and from the stack,
 * and the device's own requests. It takes the place of the NDIS build's ndis.c, strat.c and all 16-bit code.
 *
 * Who runs where (src/mac32/mac32.h, Notes, draft 0.9):
 *   mac32_init                 INITCOMPLETE, task time: the whole bring-up; delays may block
 *   mac_isr, mac_timer         interrupt time: card_lock, svc->defer and svc->log only
 *   mac_defer                  task time, one pass at a time (g_indefer): receive, link, filters, resets, tx_ready. The only
 *                              place that calls the stack's rx_*, tx_ready, link and get_*, always with the lock released
 *   transmit                   any CPU, also from inside rx_deliver and tx_ready: under card_lock
 *   the other calls            leave a note and arm the defer, so nothing but the defer touches the PHY or the receiver
 */
#include "mac32.h"
#include "drv.h"

static int  MAC32_CALL mac_open(struct mac32 *m);
static void MAC32_CALL mac_close(struct mac32 *m);
static void MAC32_CALL mac_reset(struct mac32 *m);
static int  MAC32_CALL mac_transmit(struct mac32 *m, const void *frame, unsigned len);
static void MAC32_CALL mac_set_rx_mode(struct mac32 *m);
static int  MAC32_CALL mac_set_station_addr(struct mac32 *m, const uint8_t addr[6]);
static void MAC32_CALL mac_poll(struct mac32 *m);

static const struct mac32_ops mac_ops = {
   mac_open, mac_close, mac_reset, mac_transmit, mac_set_rx_mode, mac_set_station_addr, mac_poll
};

struct mac32 MAC32_CALL mac32_card = { sizeof(struct mac32), MAC32_VERSION, "E1KEM$", &mac_ops };

#define M     (&mac32_card)
#define SVC   (mac32_card.svc)
#define MAX_FRAME 1514

static volatile UCHAR g_open;                   /* between ops->open and ops->close */
static volatile UCHAR g_retell;                 /* tell the stack the link even without a change */
static UCHAR  g_mode_set;                       /* ops->set_rx_mode was called */
static UCHAR  g_told_up;
static ULONG  g_told_speed;

/* ---- interrupt, timer, defer --------------------------------------------------------------------------------- */
USHORT g_irq_hooked, g_tmr_hooked;
UCHAR  g_msi;
static volatile UCHAR g_msi_dead;               /* it never came: go back to the interrupt line */
ULONG  g_irq_count, g_irq_spurious, g_hook_runs, g_tmr_ticks, g_tmr_found;
static unsigned g_defid;
static UCHAR  g_hook_ok, g_indefer, g_again;    /* the last two under card_lock */
static ULONG  g_rearm;

void hook_arm(void)
{
   if (g_hook_ok)
      SVC->defer(M, g_defid);
}

/* Reads and so acknowledges the interrupt and masks the adapter (hw_irq); PROTMAN sends the EOI. */
static int MAC32_CALL mac_isr(struct mac32 *m)
{
   (void)m;
   if (!hw_irq()) {
      g_irq_spurious++;
      return 0;
   }
   g_irq_count++;
   hook_arm();
   return 1;
}

#define MSI_TRIES 8                             /* causes found by the timer before an MSI counts as dead */

/* Every 32 ms, interrupt time: housekeeping once a second; a second chance for a send that waits for room (the 82547's FIFO
 * drains without an interrupt); polling as long as no interrupt has ever arrived. */
static void MAC32_CALL mac_timer(struct mac32 *m)
{
   static USHORT n;

   (void)m;
   g_tmr_ticks++;
   if (!g_hw_ready)
      return;
   if (++n >= 32) {
      n = 0;
      hw_tick();
      hook_arm();
   }
   if (hw_tx_waiting())
      hook_arm();
   if (!g_irq_count && hw_irq()) {
      g_tmr_found++;
      if (g_msi && g_tmr_found >= MSI_TRIES && !g_irq_spurious)
         g_msi_dead = 1;
      hook_arm();
   }
}

/* The interrupt line the PCI configuration names, or PROTOCOL.INI's IRQ = n */
static int line_hook(void)
{
   if (g_pci_irq == 0 || g_pci_irq == 0xFF || SVC->irq_attach(M, g_pci_irq, mac_isr) != 0)
      return -1;
   g_irq_hooked = 1;
   return 0;
}

/* From the defer. The adapter is masked around irq_detach and irq_attach; the end of the defer unmasks it. */
static void msi_give_up(void)
{
   g_msi_dead = 0;
   if (!g_msi || g_irq_count)
      return;
   hw_mask();
   SVC->irq_detach(M);
   g_msi        = 0;
   g_irq_hooked = 0;
   dd_err(line_hook() ? "MSI never came, and no interrupt line: polling" : "MSI never came, interrupt line instead", g_pci_irq);
}

/* Frames that came before a link loss must reach the stack before it hears of the loss, and those after a link comes up only
 * after: it drops what it gets while the link is down. */
static void tell_link(struct mac32 *m)
{
   if (g_open && (g_retell || g_told_up != (UCHAR)(g_link_speed != 0) || g_told_speed != g_link_speed)) {
      g_retell     = 0;                         /* before the values: an open meanwhile sets it again */
      g_told_speed = g_link_speed;
      g_told_up    = (UCHAR)(g_link_speed != 0);
      m->svc->link(m, g_told_up, (uint64_t)g_told_speed * 1000000UL);
   }
}

/* One pass per run. The adapter stays masked, and the defer is armed again, while there is more to do. rx_deliver runs the
 * stack's whole input path on this thread's 4 KB kernel stack, so it is called from here, once per pass, not from deep inside. */
static void MAC32_CALL mac_defer(struct mac32 *m)
{
   ULONG fl;
   int   more, room;

   fl = card_lock();
   if (g_indefer) {                             /* it runs on the other CPU: leave it a note */
      g_again = 1;
      card_unlock(fl);
      return;
   }
   g_indefer = 1;
   g_again   = 0;
   card_unlock(fl);
   g_hook_runs++;

   if (g_msi_dead)
      msi_give_up();
   more = hw_service();
   if (g_link_speed)
      tell_link(m);
   stk_deliver();
   tell_link(m);
   fl   = card_lock();
   room = hw_tx_room();
   card_unlock(fl);
   if (room && g_open)
      m->svc->tx_ready(m);

   fl = card_lock();
   more |= g_again;
   if (!more)
      hw_unmask();
   g_indefer = 0;
   card_unlock(fl);
   if (more) {
      g_rearm++;
      hook_arm();
   }
}

int hook_init(void)
{
   if (!g_hook_ok && SVC->defer_add(M, mac_defer, &g_defid) == 0)
      g_hook_ok = 1;
   return g_hook_ok ? 0 : -1;
}

/* The adapter is masked: MSI if the adapter, MAC32 and ACPI.PSD have it, else the line. */
int irq_hook(void)
{
   if (g_cfg_irq)
      g_pci_irq = (UCHAR)g_cfg_irq;
   else if (g_cfg_msi && hw_msi_ok() && MAC32_HAS(M, irq_attach_msi) &&
            SVC->irq_attach_msi(M, g_pci_bdf, mac_isr) == 0) {
      g_msi        = 1;
      g_irq_hooked = 1;
      return 0;
   }
   return line_hook();
}

int timer_hook(void)
{
   if (SVC->timer(M, 32, mac_timer) != 0)
      return -1;
   g_tmr_hooked = 1;
   return 0;
}

void irq_unhook(void)
{
   if (g_tmr_hooked)
      (void)SVC->timer(M, 0, NULL);
   g_tmr_hooked = 0;
   if (g_irq_hooked)
      SVC->irq_detach(M);
   g_irq_hooked = 0;
}

/* ---- receive: from the defer --------------------------------------------------------------------------------------- */
UCHAR  g_want_promisc, g_want_allmulti;
static UCHAR  g_want_direct, g_want_bcast, g_want_multi;
static UCHAR  g_mc[MC_MAX][6];
static USHORT g_nmc;
static ULONG  g_rx_filt, g_rx_put, g_rx_deliver;
static USHORT g_undelivered;

void stk_filter_read(void)
{
   unsigned f, n = 0;

   if (!g_open)
      return;                                   /* hw_filter_dirty is called again by open */
   f = SVC->get_filter(M);
   if (!f && !g_mode_set)
      f = MAC32_F_DIRECTED | MAC32_F_BROADCAST; /* until the stack has said something */
   if (f & MAC32_F_MULTICAST) {
      n = SVC->get_mclist(M, g_mc, MC_MAX);
      if (n > MC_MAX) {
         f |= MAC32_F_ALLMULTI;
         n = 0;
      }
   }
   g_nmc           = (USHORT)n;
   g_want_direct   = (UCHAR)((f & MAC32_F_DIRECTED) != 0);
   g_want_bcast    = (UCHAR)((f & MAC32_F_BROADCAST) != 0);
   g_want_multi    = (UCHAR)((f & MAC32_F_MULTICAST) != 0);
   g_want_allmulti = (UCHAR)((f & MAC32_F_ALLMULTI) != 0);
   g_want_promisc  = (UCHAR)((f & MAC32_F_PROMISC) != 0);
}

USHORT stk_mc_list(UCHAR *out)
{
   rt_movmem(out, g_mc, (ULONG)g_nmc * 6);
   return g_nmc;
}

static int same(const UCHAR *a, const UCHAR *b)
{
   return *(const ULONG *)a == *(const ULONG *)b && *(const USHORT *)(a + 4) == *(const USHORT *)(b + 4);
}

static int is_bcast(const UCHAR *d)
{
   return *(const ULONG *)d == 0xFFFFFFFFUL && *(const USHORT *)(d + 4) == 0xFFFF;
}

/* The adapter's multicast filter is a hash and lets strangers through: compare exactly. */
static int wanted(const UCHAR *d)
{
   USHORT i;

   if (g_want_promisc)
      return 1;
   if (!(d[0] & 1))
      return g_want_direct && same(d, g_mymac);
   if (is_bcast(d))
      return g_want_bcast;
   if (g_want_allmulti)
      return 1;
   if (g_want_multi)
      for (i = 0; i < g_nmc; i++)
         if (same(d, g_mc[i]))
            return 1;
   return 0;
}

/* The receive counters are added to by the defer alone, one pass at a time, so they need no lock. */
void stk_rx(const UCHAR *d, USHORT len)
{
   void *h, *p;

   if (!g_open || !wanted(d)) {
      g_rx_filt++;
      return;
   }
   p = SVC->rx_get(M, &h);
   if (!p) {
      M->stats.rx_nobuf++;
      return;
   }
   rt_movmem(p, d, len);
   SVC->rx_put(M, h, len);
   g_undelivered++;
   g_rx_put++;
   M->stats.rx_frames++;
   M->stats.rx_bytes += len;
   if (d[0] & 1) {
      if (is_bcast(d))
         M->stats.rx_bcast++;
      else
         M->stats.rx_mcast++;
   }
}

void stk_deliver(void)
{
   if (g_undelivered) {
      g_undelivered = 0;
      g_rx_deliver++;
      SVC->rx_deliver(M);
   }
}

void stk_rx_err(ULONG crc, ULONG hw, ULONG nobuf)
{
   M->stats.rx_crc_err += crc;
   M->stats.rx_err     += hw;
   M->stats.rx_nobuf   += nobuf;
}

/* ---- the MAC's calls --------------------------------------------------------------------------------------------------- */
/* The adapter runs since INITCOMPLETE, so that the link is up by now; until open its frames are dropped. */
static int MAC32_CALL mac_open(struct mac32 *m)
{
   (void)m;
   if (!g_hw_ready)
      return -1;
   g_retell = 1;
   g_open   = 1;
   hw_filter_dirty();                           /* arms the defer, which reads the filter and tells the link */
   return 0;
}

static void MAC32_CALL mac_close(struct mac32 *m)
{
   (void)m;
   g_open = 0;
}

static void MAC32_CALL mac_reset(struct mac32 *m)
{
   (void)m;
   hw_request_reset("reset from the stack");
}

static ULONG g_tx_nolink, g_tx_busy, g_tx_bad;

/* The frame is copied into the adapter's buffer, so the stack may reuse its own at once. Counters under the lock: two CPUs. */
static int MAC32_CALL mac_transmit(struct mac32 *m, const void *frame, unsigned len)
{
   const UCHAR *s = (const UCHAR *)frame;
   UCHAR *buf;
   ULONG  fl;
   int    r;

   fl = card_lock();
   if (len < 14 || len > MAX_FRAME) {
      g_tx_bad++;
      m->stats.tx_err++;
      card_unlock(fl);
      return MAC32_OK;                          /* dropped */
   }
   r = g_open ? hw_tx_slot((USHORT)len, &buf) : -1;
   if (r == 0) {
      rt_movmem(buf, s, len);
      hw_tx_commit((USHORT)len);
      m->stats.tx_frames++;
      m->stats.tx_bytes += len;
      if (s[0] & 1) {
         if (is_bcast(s))
            m->stats.tx_bcast++;
         else
            m->stats.tx_mcast++;
      }
      r = MAC32_OK;
   } else if (r == -2) {
      g_tx_busy++;
      hw_tx_want_room();                        /* the defer calls tx_ready */
      r = MAC32_BUSY;
   } else {
      g_tx_nolink++;
      m->stats.tx_err++;
      r = MAC32_NOLINK;
   }
   card_unlock(fl);
   return r;
}

static void MAC32_CALL mac_set_rx_mode(struct mac32 *m)
{
   (void)m;
   g_mode_set = 1;
   hw_filter_dirty();
}

static int MAC32_CALL mac_set_station_addr(struct mac32 *m, const uint8_t addr[6])
{
   ULONG fl;

   if (addr[0] & 1)
      return -1;
   fl = card_lock();
   rt_movmem(m->cur_addr, addr, 6);
   rt_movmem(g_mymac, addr, 6);
   card_unlock(fl);
   hw_addr_dirty();
   return 0;
}

/* The timer does the housekeeping; this only makes up for a defer that was lost. */
static void MAC32_CALL mac_poll(struct mac32 *m)
{
   (void)m;
   if (g_hw_ready)
      hook_arm();
}

/* ---- PROTOCOL.INI ----------------------------------------------------------------------------------------------------------- */
UCHAR  g_cfgmac;
UCHAR  g_mymac[6];
USHORT g_cfg_adapter = 1, g_cfg_speed, g_cfg_duplex = 2, g_cfg_fc = 3, g_cfg_irq, g_cfg_msi = 1;

/* A keyword's value without quotes, blanks and a trailing comment. Since 1.1 mac32.h promises there are none.
   Returns its length, or -1 without the keyword. */
static int ini_str(const char *key, char *out, int size)
{
   char s[80];
   int  i, n = 0;

   os_memset(s, 0, sizeof(s));
   if (SVC->ini_get(M, key, s, sizeof(s)) < 0)
      return -1;
   s[sizeof(s) - 1] = 0;
   for (i = 0; s[i] == ' ' || s[i] == '\t' || s[i] == '"' || s[i] == '\''; i++)
      ;
   for (; s[i] && s[i] != ';' && s[i] != '"' && s[i] != '\'' && s[i] != '\r' && s[i] != '\n' && n < size - 1; i++)
      out[n++] = s[i];
   while (n && (out[n - 1] == ' ' || out[n - 1] == '\t'))
      n--;
   out[n] = 0;
   return n;
}

/* A decimal keyword; the default when it is absent, and logged when it is not a number in range. */
static USHORT ini_num(const char *key, USHORT dflt, USHORT lo, USHORT hi)
{
   char  s[16];
   ULONG n = 0;
   int   i, len = ini_str(key, s, sizeof(s));

   if (len < 0)
      return dflt;
   for (i = 0; i < len && s[i] >= '0' && s[i] <= '9' && n < 100000UL; i++)
      n = n * 10 + (ULONG)(s[i] - '0');
   if (i == 0 || i < len || n < lo || n > hi) {
      SVC->log(M, "%s: %s is not a number from %u to %u: %u taken", M->name, key, (unsigned)lo, (unsigned)hi, (unsigned)dflt);
      return dflt;
   }
   return (USHORT)n;
}

/* A second DEVICE= line is a second copy of this driver for a second card. PROTMAN has put E1KEM2$ (E1KEM3$, ...) into m->name then,
 * and without ADAPTER that copy takes the adapter of its number, not the first one again. */
static USHORT g_instance = 1;

static void instance_read(void)
{
   const char *n = M->name;
   USHORT i;

   for (i = 0; i < sizeof(M->name) - 1 && n[i] && n[i] != '$'; i++) ;
   if (n[i] == '$' && i > 0 && n[i - 1] >= '2' && n[i - 1] <= '9')
      g_instance = (USHORT)(n[i - 1] - '0');
}

static void ini_read(void)
{
   char s[20];
   int  len, i, d;

   g_cfg_adapter = ini_num("ADAPTER", g_instance, 1, MAX_ADAPTERS);
   g_cfg_fc      = ini_num("FLOWCONTROL", 3, 0, 3);
   g_cfg_irq     = ini_num("IRQ", 0, 1, 254);
   g_cfg_msi     = ini_num("MSI", 1, 0, 1);
   g_cfg_speed   = ini_num("SPEED", 0, 0, 1000);
   if (g_cfg_speed && g_cfg_speed != 10 && g_cfg_speed != 100 && g_cfg_speed != 1000) {
      SVC->log(M, "%s: SPEED is not 10, 100 or 1000: all offered", M->name);
      g_cfg_speed = 0;
   }
   len = ini_str("DUPLEX", s, sizeof(s));
   if (len > 0 && (s[0] == 'H' || s[0] == 'h'))
      g_cfg_duplex = 1;

   len = ini_str("NETADDRESS", s, sizeof(s));
   if (len >= 0) {
      for (i = 0; i < 12 && i < len; i++) {
         d = s[i] >= '0' && s[i] <= '9' ? s[i] - '0' : s[i] >= 'a' && s[i] <= 'f' ? s[i] - 'a' + 10 :
             s[i] >= 'A' && s[i] <= 'F' ? s[i] - 'A' + 10 : -1;
         if (d < 0)
            break;
         g_mymac[i / 2] = (UCHAR)((i & 1) ? (g_mymac[i / 2] | d) : (d << 4));
      }
      if (i == 12 && len == 12 && !(g_mymac[0] & 1) &&
          (g_mymac[0] | g_mymac[1] | g_mymac[2] | g_mymac[3] | g_mymac[4] | g_mymac[5]))
         g_cfgmac = 1;
      else
         SVC->log(M, "%s: NETADDRESS is not 12 hex digits of an individual address: not taken", M->name);
   }
}

/* ---- start ------------------------------------------------------------------------------------------------------------------------ */
void stk_log(const char *what, ULONG v)
{
   if (SVC)
      SVC->log(M, "%s: %s (%08x)", M->name, what, (unsigned)v);
}

void stk_set_mac(const UCHAR *perm, const UCHAR *curr)
{
   rt_movmem(M->perm_addr, perm, 6);
   rt_movmem(M->cur_addr, curr, 6);
}

int MAC32_CALL mac32_init(struct mac32 *m, const char *args)
{
   (void)args;
   dd_step(1);
   card_lock_init();
   if (lock_segments())
      dd_err("KernVMLock failed on the driver's own memory, going on", 0);
   instance_read();
   ini_read();
   if (pci_find()) {
      dd_err("no supported Intel PRO/1000 (em, lem) adapter found", 0);
      return 1;
   }
   if (g_cfg_adapter > g_nadapt && g_instance > 1) {   /* the first adapter belongs to another copy */
      dd_err("no adapter for this DEVICE= line, found only", g_nadapt);
      return 1;
   }
   if (g_cfg_adapter > g_nadapt) {
      m->svc->log(m, "%s: ADAPTER = %u, but there are only %u: the first one taken", M->name, (unsigned)g_cfg_adapter,
                  (unsigned)g_nadapt);
      g_cfg_adapter = 1;
   }
   pci_select((USHORT)(g_cfg_adapter - 1));
   if (g_instance > 1 && hw_taken()) {          /* ADAPTER names the same one in both sections, or in one only */
      dd_err("another copy of this driver runs this adapter, see ADAPTER", g_cfg_adapter);
      return 1;
   }
   dd_step(2);
   if (mem_init()) {
      dd_err("no memory for the rings and buffers", 0);
      mem_free();
      return 1;
   }
   dd_step(3);
   m->max_frame = MAX_FRAME;
   m->media     = MAC32_MEDIA_ETHER;
   m->caps      = 0;
   if (hw_up()) {                               /* it has stopped the adapter's DMA */
      mem_free();
      return 1;
   }
   dd_step(4);
   m->svc->log(m, "%s: " DRV_NAME " " DRV_VERSION " %s, %s %u, %02x-%02x-%02x-%02x-%02x-%02x",
               M->name, hw_match(g_pci_ven, g_pci_dev), g_msi ? "MSI, line was" : "IRQ", (unsigned)g_pci_irq, m->cur_addr[0], m->cur_addr[1], m->cur_addr[2],
               m->cur_addr[3], m->cur_addr[4], m->cur_addr[5]);
   return 0;
}

/* ---- the device: \DEV\E1KEM$ ----------------------------------------------------------------------------------------------------------
 * READ and WRITE carry a physical address, so they need none of the 16:16 pointers the template leaves unconverted.
 * Requests come after a failed mac32_init too (MAC32_FAILCALLS): only svc->log and ini_get may be used then. */
unsigned MAC32_CALL mac32_strategy(struct mac32 *m, void *rp)
{
   RP_RW *rw = (RP_RW *)rp;

   (void)m;
   switch (rw->rph.Cmd) {
   case CMD_OPEN:
   case CMD_FLUSH:
      break;
   case CMD_CLOSE:
      dd_dev_close(((RP_OPENCLOSE *)rp)->sfn);
      break;
   case CMD_READ:
      rw->Count = dd_dev_read(rw->sfn, rw->Xfer, rw->Count);
      break;
   case CMD_WRITE:
      dd_dev_write(rw->sfn, rw->Xfer, rw->Count);
      break;
   case CMD_SHUTDOWN:
      g_open = 0;
      hw_shutdown();
      break;
   default:
      return STBADCMD;
   }
   return STDON;
}

/* ---- status text ------------------------------------------------------------------------------------------------------------------------ */
void stk_status(void)
{
   struct mac32_stats *s = &M->stats;

   ps("MAC32 "); ps(M->name); ps(g_open ? " OPEN" : " not-open"); ps(" filter=");
   if (g_want_direct) ps("D");
   if (g_want_bcast) ps("B");
   if (g_want_multi) ps("M");
   if (g_want_allmulti) ps("A");
   if (g_want_promisc) ps("P");
   ps(" multicast="); pd(g_nmc); ps(" linktold="); if (g_told_up) pd(g_told_speed); else ps("down"); nl();
   ps("RX frames="); pd((ULONG)s->rx_frames); ps(" bytes="); pd((ULONG)s->rx_bytes); ps(" bcast="); pd((ULONG)s->rx_bcast);
   ps(" mcast="); pd((ULONG)s->rx_mcast); ps(" delivers="); pd(g_rx_deliver); ps(" filtered="); pd(g_rx_filt);
   ps(" crc="); pd((ULONG)s->rx_crc_err); ps(" nobuf="); pd((ULONG)s->rx_nobuf); ps(" hwerr="); pd((ULONG)s->rx_err); nl();
   ps("TX frames="); pd((ULONG)s->tx_frames); ps(" bytes="); pd((ULONG)s->tx_bytes); ps(" bcast="); pd((ULONG)s->tx_bcast);
   ps(" mcast="); pd((ULONG)s->tx_mcast); ps(" nolink="); pd(g_tx_nolink); ps(" busy="); pd(g_tx_busy);
   ps(" bad="); pd(g_tx_bad); nl();
   ps("DEFER runs="); pd(g_hook_runs); ps(" again="); pd(g_rearm); nl();
}
