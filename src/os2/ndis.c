/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * ndis.c - 32-bit NDIS 2.0.1 MAC front-end interfacing with the 16-bit ndis16.asm.
 *
 * The NDIS 2.0.1 tables (gCCT, gSCT, gSST, gUDT, gMCAL, g_rcb[], g_indicate) live in DATA16 (ndis16.asm) so the 16-bit
 * PROTMAN$ and protocols can read and write them. 32-bit code uses the same memory through g_ndis16.
 *
 * Receive is zero-copy: the adapter writes into a buffer of the pool, that buffer is lent to the protocol with
 * ReceiveChain, and it returns to the pool when the protocol is done with it (at once, or with ReceiveRelease).
 */
#include "ndis.h"

#define NDIS_SIZE_IS(t, n)  typedef char ndis_chk_##t[(sizeof(t) == (n)) ? 1 : -1]
NDIS_SIZE_IS(RPH, 13);
NDIS_SIZE_IS(RP_INIT, 23);
NDIS_SIZE_IS(RP_RW, 26);
NDIS_SIZE_IS(RP_OPENCLOSE, 15);
typedef struct CommonChars   _t_cct;
typedef struct MACSpecChars  _t_sct;
typedef struct MACSpecStatus _t_sst;
typedef struct MACUpperDisp  _t_udt;
typedef struct MCAddrList    _t_mcal;
typedef struct ProtLowerDisp _t_ldt;
typedef struct RCBufferD     _t_rcb;
NDIS_SIZE_IS(_t_cct,  64);
NDIS_SIZE_IS(_t_sct,  96);
NDIS_SIZE_IS(_t_sst,  103);
NDIS_SIZE_IS(_t_udt,  28);
NDIS_SIZE_IS(_t_mcal, 516);
NDIS_SIZE_IS(_t_ldt,  32);
NDIS_SIZE_IS(_t_rcb,  8);

static struct ndis16_shared *g_ndis16;
static FARPTR16              g_ndis16_fp16;
static struct CommonChars    gProtCCT;
static struct ProtLowerDisp  gProtLDT;
static USHORT                g_ndis_reg;

UCHAR g_want_promisc, g_want_bcast, g_want_direct;
UCHAR g_mymac[6];

void ndis_setup_16(USHORT data16_sel, USHORT off_ndis16)
{
   g_ndis16_fp16 = MAKE_FP16(data16_sel, off_ndis16);
   g_ndis16      = (struct ndis16_shared *)rt_virt16_to_lin(g_ndis16_fp16);
   if (g_ndis16)
      g_ndis16->cct.moduleDS = data16_sel;
}

void ndis_set_irq(UCHAR irq)         { if (g_ndis16) g_ndis16->sct.irq = irq; }
void ndis_set_registered(USHORT ok)  { g_ndis_reg = (USHORT)(ok ? 1 : 0); }
void ndis_set_speed(ULONG bps)       { if (g_ndis16) g_ndis16->sct.linkSpeed = bps; }

/* Before NETBIND: perm = the adapter's own address, curr = the one in use (NETADDRESS). */
void ndis_set_mac(const UCHAR *perm, const UCHAR *curr)
{
   USHORT i;

   if (!g_ndis16)
      return;
   for (i = 0; i < 6; i++) {
      g_ndis16->sct.permStnAddr[i] = perm[i];
      g_ndis16->sct.currStnAddr[i] = curr[i];
      g_mymac[i] = curr[i];
   }
}

/* ---- receive buffer pool ------------------------------------------------------------ */
static volatile UCHAR g_rxp_busy[RXP_N];        /* 0 free, 1 in the ring, queued, or lent to the protocol */
static USHORT g_rxp_hint;

#define RXP_COUNT ((USHORT)(g_nrxblk * RXP_PERBLK))

int ndis_rx_get(USHORT *h)
{
   USHORT i, n = RXP_COUNT, k = g_rxp_hint;

   for (i = 0; i < n; i++) {
      if (++k >= n)
         k = 0;
      if (g_rxp_busy[k] == 0) {
         g_rxp_busy[k] = 1;
         g_rxp_hint = k;
         *h = k;
         return 0;
      }
   }
   return -1;
}

void   ndis_rx_free(USHORT h)  { if (h < RXP_N) g_rxp_busy[h] = 0; }
UCHAR *ndis_rx_va(USHORT h)    { return g_rxblk[h / RXP_PERBLK].va + (ULONG)(h % RXP_PERBLK) * RXP_SIZE; }
ULONG  ndis_rx_phys(USHORT h)  { return g_rxblk[h / RXP_PERBLK].phys + (ULONG)(h % RXP_PERBLK) * RXP_SIZE; }
void   ndis_rx_nobuf(void)     { if (g_ndis16) g_ndis16->sst.recFrNoBuff++; }

void ndis_rx_err(ULONG crc, ULONG hw, ULONG nobuf)
{
   if (!g_ndis16)
      return;
   g_ndis16->sst.recFrCRC    += crc;
   g_ndis16->sst.recFrHW     += hw;
   g_ndis16->sst.recFrNoBuff += nobuf;
}

/* ---- indications -------------------------------------------------------------------- */
static USHORT g_ind_off, g_ind_owner;
static USHORT g_ind_tmo;
static ULONG  g_rx_filt, g_rx_up;
static UCHAR  g_ind_pending;
#define IND_WAIT_ROUNDS 16

static USHORT g_q_h[RXP_N], g_q_len[RXP_N];
static USHORT g_q_head, g_q_tail, g_q_n;        /* only touched under the service lock */

static int is_bcast(const UCHAR *d)
{
   return (d[0] & d[1] & d[2] & d[3] & d[4] & d[5]) == 0xFF;
}

/* The adapter's multicast filter is a hash and lets strangers through: compare exactly. */
static int wanted(const UCHAR *d)
{
   USHORT i, j;

   if (g_want_promisc)
      return 1;
   if (!(d[0] & STATION_ADDR_MC))
      return g_want_direct;
   if (is_bcast(d))
      return g_want_bcast;
   if (!g_want_direct)
      return 0;
   for (i = 0; i < g_ndis16->mcal.currMCAddrs; i++) {
      for (j = 0; j < 6 && g_ndis16->mcal.mcAddr[i][j] == d[j]; j++) ;
      if (j == 6)
         return 1;
   }
   return 0;
}

/* 0 = delivered (or refused by the protocol), -1 = not now: indications are off */
static int deliver(USHORT h, USHORT len)
{
   WORD     rc;
   UCHAR   *d = ndis_rx_va(h);
   FARPTR16 rcb16, ind16;

   if (!(g_ndis16->sst.status & SSTATUS_BOUND) || !wanted(d)) {
      g_rx_filt++;
      ndis_rx_free(h);
      return 0;
   }
   if (rt_lock_try(&g_ind_owner, (USHORT)(rt_cpu_id() + 1)))
      return -1;
   if (g_ind_off != 0) {
      rt_lock_release(&g_ind_owner);
      return -1;
   }
   g_ndis16->sst.recFrames++;
   g_ndis16->sst.recBytes += len;
   if (d[0] & STATION_ADDR_MC) {
      if (is_bcast(d))
         g_ndis16->sst.recBCFrames++;
      else
         g_ndis16->sst.recMCFrames++;
   }
   g_ndis16->rcb[h].dbCount       = 1;
   g_ndis16->rcb[h].db[0].dataLen = len;
   g_ndis16->rcb[h].db[0].pData   = MAKE_FP16(g_rxblk_sel[h / RXP_PERBLK], (USHORT)((h % RXP_PERBLK) * RXP_SIZE));
   g_ndis16->indicate             = 0xFF;

   rcb16 = g_ndis16_fp16 + (ULONG)((UCHAR *)&g_ndis16->rcb[h] - (UCHAR *)g_ndis16);
   ind16 = g_ndis16_fp16 + (ULONG)((UCHAR *)&g_ndis16->indicate - (UCHAR *)g_ndis16);

   g_rx_up++;
   g_ind_pending = 1;
   rt_atomic_inc(&g_ind_off);                   /* NDIS: indications are off while the protocol runs */
   rc = ndis16_call_rxchain(gProtLDT.pReceiveChain, g_ndis16->cct.moduleID, len,
                            (WORD)(h + 1), rcb16, ind16, gProtCCT.moduleDS);
   if (g_ndis16->indicate)                      /* unless it cleared the flag: then IndicationOn turns them on */
      rt_atomic_dec_nz(&g_ind_off);
   if (rc != NDIS_WAIT_FOR_RELEASE)
      ndis_rx_free(h);
   rt_lock_release(&g_ind_owner);
   return 0;
}

void ndis_rx_put(USHORT h, USHORT len)
{
   g_q_h[g_q_head]   = h;
   g_q_len[g_q_head] = len;
   if (++g_q_head >= RXP_N)
      g_q_head = 0;
   g_q_n++;                                     /* never more than RXP_N: every entry owns a buffer */
}

void ndis_deliver(void)
{
   if (!g_ndis16)
      return;
   while (g_q_n) {
      if (deliver(g_q_h[g_q_tail], g_q_len[g_q_tail]))
         break;                                 /* IndicationOn arms the hook again */
      if (++g_q_tail >= RXP_N)
         g_q_tail = 0;
      g_q_n--;
   }
   if (g_ind_pending && g_ind_off == 0) {
      if (rt_lock_try(&g_ind_owner, (USHORT)(rt_cpu_id() + 1)))
         return;
      g_ind_pending = 0;
      ndis16_call_indcomplete(gProtLDT.pIndicationComplete, g_ndis16->cct.moduleID, gProtCCT.moduleDS);
      rt_lock_release(&g_ind_owner);
   }
}

/* ---- NDIS 2.0.1 entry points (called from rt32.asm 16->32 thunks) ------------------- */
WORD __cdecl ndis_c_sysreq(DWORD param1, DWORD param2, WORD param3, WORD opcode)
{
   if (!g_ndis_reg || !g_ndis16)
      return NDIS_DRIVER_NOT_INIT;
   if (opcode != SYSTEM_REQUEST_BIND)
      return NDIS_INVALID_FUNCTION;
   if (!FP16_VALID(param1) || !FP16_VALID(param2) || param3 != 0)
      return NDIS_INVALID_PARAMETER;
   if (g_ndis16->sst.status & SSTATUS_BOUND)
      return NDIS_ALREADY_STARTED;

   copy_from_sel16(&gProtCCT, FP16_SEL(param1), FP16_OFF(param1), (USHORT)sizeof(gProtCCT));
   if (!FP16_VALID(gProtCCT.pLowDisp))
      return NDIS_INVALID_PARAMETER;
   copy_from_sel16(&gProtLDT, FP16_SEL(gProtCCT.pLowDisp), FP16_OFF(gProtCCT.pLowDisp), (USHORT)sizeof(gProtLDT));
   copy_to_sel16(FP16_SEL(param2), FP16_OFF(param2), &g_ndis16_fp16, (USHORT)sizeof(g_ndis16_fp16));
   g_ndis16->sst.status |= SSTATUS_BOUND | SSTATUS_OPEN | (g_hw_failed ? 0 : SSTATUS_HW_OK);
   return NDIS_SUCCESS;
}

USHORT ndis_mc_list(UCHAR *out)
{
   USHORT i, j, n = g_ndis16 ? g_ndis16->mcal.currMCAddrs : 0;

   for (i = 0; i < n; i++)
      for (j = 0; j < 6; j++)
         out[i * 6 + j] = g_ndis16->mcal.mcAddr[i][j];
   return n;
}

static WORD mc_change(FARPTR16 p, int add)
{
   struct MCAddrList *l = &g_ndis16->mcal;
   UCHAR  a[6];
   USHORT i, j, fl, n;
   WORD   rc = NDIS_SUCCESS;

   if (!FP16_VALID(p))
      return NDIS_INVALID_PARAMETER;
   copy_from_sel16(a, FP16_SEL(p), FP16_OFF(p), 6);
   if (!(a[0] & STATION_ADDR_MC))
      return NDIS_INVALID_PARAMETER;
   fl = rt_irq_save();
   n  = l->currMCAddrs;
   for (i = 0; i < n; i++) {
      for (j = 0; j < 6 && l->mcAddr[i][j] == a[j]; j++) ;
      if (j == 6)
         break;
   }
   if (add) {
      if (i < n)
         rc = NDIS_INVALID_PARAMETER;           /* in the list already */
      else if (n >= MAX_MC_ADDRS)
         rc = NDIS_OUT_OF_RESOURCE;
      else {
         rt_setmem(l->mcAddr[n], 0, 16);
         rt_movmem(l->mcAddr[n], a, 6);
         l->currMCAddrs = (WORD)(n + 1);
      }
   } else {
      if (i >= n)
         rc = NDIS_INVALID_PARAMETER;
      else {
         if (i != n - 1)
            rt_movmem(l->mcAddr[i], l->mcAddr[n - 1], 16);
         l->currMCAddrs = (WORD)(n - 1);
      }
   }
   rt_irq_restore(fl);
   if (rc == NDIS_SUCCESS)
      hw_filter_dirty();
   return rc;
}

WORD __cdecl ndis_c_genreq(WORD protID, WORD reqHandle, WORD param1, DWORD param2, WORD opcode)
{
   WORD   rc = NDIS_SUCCESS;
   USHORT i;

   (void)protID; (void)reqHandle;
   if (!g_ndis16)
      return NDIS_DRIVER_NOT_INIT;

   switch (opcode) {
   case OPEN_ADAPTER:
      g_ndis16->sst.status |= SSTATUS_OPEN;
      break;
   case CLOSE_ADAPTER:
      g_ndis16->sst.status &= ~SSTATUS_OPEN;
      break;
   case SET_PACKET_FILTER:
      if (param2 != 0 || (param1 & PACK_FILTER_RESERVED)) {
         rc = NDIS_INVALID_PARAMETER;
         break;
      }
      g_ndis16->sst.filter = param1;
      g_want_direct  = (UCHAR)((param1 & PACK_FILTER_DIRECT_MC) != 0);
      g_want_bcast   = (UCHAR)((param1 & PACK_FILTER_BROADCAST) != 0);
      g_want_promisc = (UCHAR)((param1 & PACK_FILTER_PROMISCS) != 0);
      hw_filter_dirty();
      break;
   case SET_STATION_ADDRESS: {
      UCHAR mac[STATION_ADDR_LEN];

      if (param1 != 0 || !FP16_VALID(param2)) {
         rc = NDIS_INVALID_PARAMETER;
         break;
      }
      copy_from_sel16(mac, FP16_SEL(param2), FP16_OFF(param2), STATION_ADDR_LEN);
      if (mac[0] & STATION_ADDR_MC) {
         rc = NDIS_INVALID_PARAMETER;
         break;
      }
      for (i = 0; i < STATION_ADDR_LEN; i++)
         g_ndis16->sct.currStnAddr[i] = g_mymac[i] = mac[i];
      hw_addr_dirty();
      break;
   }
   case ADD_MULTICAST_ADDRESS:
      rc = mc_change(param2, 1);
      break;
   case DELETE_MULTICAST_ADDRESS:
      rc = mc_change(param2, 0);
      break;
   case RESET_MAC:
      hw_request_reset("ResetMAC from the protocol");
      break;
   case UPDATE_STATISTICS:                      /* always current */
   case SET_LOOK_AHEAD:                         /* frames are indicated whole */
      break;
   case CLEAR_STATISTICS:
      g_ndis16->sst.recFrames = g_ndis16->sst.recBCFrames = g_ndis16->sst.recMCFrames = 0;
      g_ndis16->sst.recFrCRC = g_ndis16->sst.recFrNoBuff = g_ndis16->sst.recFrHW = 0;
      g_ndis16->sst.recBytes = g_ndis16->sst.trBytes = 0;
      g_ndis16->sst.trFrames = g_ndis16->sst.trBCFrames = g_ndis16->sst.trMCFrames = 0;
      g_ndis16->sst.trFrHW = g_ndis16->sst.trFrTO = 0;
      break;
   default:
      rc = NDIS_NOT_SUPPORTED;
   }
   return rc;
}

/* ---- transmit ----------------------------------------------------------------------- */
static ULONG g_tx_nolink, g_tx_full, g_tx_bad;

/* The frame is copied into the adapter's transmit buffer here, so it is finished with when this returns and no
 * TransmitConfirm is needed. May be entered at interrupt time and on any CPU. */
WORD __cdecl ndis_c_transmit(WORD protID, WORD reqHandle, FARPTR16 pTCBufferD_fp16)
{
   struct TCBufferD tcb;
   UCHAR *buf;
   ULONG  n;
   USHORT i, k, fl, hdr;
   UCHAR  d0;
   int    r;

   (void)protID; (void)reqHandle;
   if (!g_ndis16 || !(g_ndis16->sst.status & SSTATUS_OPEN))
      return NDIS_INVALID_FUNCTION;
   if (!FP16_VALID(pTCBufferD_fp16)) {
      g_tx_bad++;
      return NDIS_INVALID_PARAMETER;
   }
   /* the descriptor may be shorter than the structure, and end at its segment's limit: read only what is there */
   hdr = 8;
   copy_from_sel16(&tcb, FP16_SEL(pTCBufferD_fp16), FP16_OFF(pTCBufferD_fp16), hdr);
   if (tcb.dbCount > MAX_DATA_BLOCK_COUNT || (tcb.immedLen && !FP16_VALID(tcb.pImmed))) {
      g_tx_bad++;
      return NDIS_INVALID_PARAMETER;
   }
   if (tcb.dbCount)
      copy_from_sel16(tcb.db, FP16_SEL(pTCBufferD_fp16), (USHORT)(FP16_OFF(pTCBufferD_fp16) + hdr),
                      (USHORT)(tcb.dbCount * sizeof(struct TDataBlock)));
   n = tcb.immedLen;
   for (i = 0; i < tcb.dbCount; i++)
      n += tcb.db[i].dataLen;
   if (n < 14 || n > MAX_FRAME_SIZE) {
      g_tx_bad++;
      return NDIS_INVALID_PARAMETER;
   }

   fl = hw_tx_lock();
   r  = (fl & HW_TX_REENTRY) ? -2 : hw_tx_slot((USHORT)n, &buf);
   if (r) {
      hw_tx_unlock(fl);
      if (r == -2) {
         g_tx_full++;
         return NDIS_OUT_OF_RESOURCE;
      }
      g_tx_nolink++;
      g_ndis16->sst.trFrHW++;
      return NDIS_SUCCESS;                      /* no link: gone, like on a wire without a peer */
   }
   k = tcb.immedLen;
   if (k)
      copy_from_sel16(buf, FP16_SEL(tcb.pImmed), FP16_OFF(tcb.pImmed), k);
   n = k;
   for (i = 0; i < tcb.dbCount; i++) {
      k = tcb.db[i].dataLen;
      if (!k)
         continue;
      if (tcb.db[i].ptrType == 0) {             /* physical address: map it with the scratch selector (safe at any time) */
         if (rt_dh_phys_to_gdt(tcb.db[i].pData, k, g_scr_tx_sel) != 0) {
            hw_tx_unlock(fl);                   /* the slot is not committed: nothing goes out */
            g_tx_bad++;
            g_ndis16->sst.trFrHW++;
            return NDIS_GENERAL_FAILURE;
         }
         copy_from_sel16(buf + n, g_scr_tx_sel, 0, k);
      } else                                    /* 16:16 GDT pointer */
         copy_from_sel16(buf + n, FP16_SEL(tcb.db[i].pData), FP16_OFF(tcb.db[i].pData), k);
      n += k;
   }
   d0 = buf[0];
   i  = (USHORT)is_bcast(buf);
   g_ndis16->sst.trFrames++;
   g_ndis16->sst.trBytes += n;
   if (d0 & STATION_ADDR_MC) {
      if (i)
         g_ndis16->sst.trBCFrames++;
      else
         g_ndis16->sst.trMCFrames++;
   }
   hw_tx_commit((USHORT)n);
   hw_tx_unlock(fl);
   return NDIS_SUCCESS;
}

WORD __cdecl ndis_c_transfer(FARPTR16 pBytesCopied, WORD frameOffset, FARPTR16 pTDBufferD)
{
   USHORT zero = 0;

   (void)frameOffset; (void)pTDBufferD;         /* only valid during ReceiveLookahead, which is never used */
   if (FP16_VALID(pBytesCopied))
      copy_to_sel16(FP16_SEL(pBytesCopied), FP16_OFF(pBytesCopied), &zero, 2);
   return NDIS_INVALID_FUNCTION;
}

WORD __cdecl ndis_c_release(WORD reqHandle)
{
   if (reqHandle >= 1 && reqHandle <= RXP_N) {
      ndis_rx_free((USHORT)(reqHandle - 1));
      return NDIS_SUCCESS;
   }
   return NDIS_INVALID_PARAMETER;
}

/* NDIS 2.0.1: both return with interrupts disabled (also enforced in ndis16.asm before retf). */
WORD __cdecl ndis_c_indoff(void)
{
   USHORT own;

   rt_cli();
   rt_atomic_inc(&g_ind_off);
   own = g_ind_owner;
   if (own != 0 && own != (USHORT)(rt_cpu_id() + 1) && rt_wait_zero(&g_ind_owner, IND_WAIT_ROUNDS))
      g_ind_tmo++;
   return NDIS_SUCCESS;
}

WORD __cdecl ndis_c_indon(void)
{
   rt_atomic_dec_nz(&g_ind_off);
   if (g_ind_off == 0 && (g_q_n || g_ind_pending))
      hook_arm();
   rt_cli();
   return NDIS_SUCCESS;
}

/* ===== PROTOCOL.INI parser (fed in 256-byte chunks from startup16.asm during INIT) ===== */
USHORT g_lannum = 1;
UCHAR  g_cfgmac;
USHORT g_cfg_adapter = 1, g_cfg_speed, g_cfg_duplex = 2, g_cfg_fc = 3;

#define PL_MAX 600
static char   g_pl[PL_MAX + 1];
static USHORT g_pln;
static UCHAR  g_in_tcpip, g_in_nif;

static char lc(char c) { return (char)((c >= 'A' && c <= 'Z') ? c + 32 : c); }

static int eqn(const char *s, USHORT n, const char *t)
{
   USHORT i;

   for (i = 0; i < n; i++)
      if (t[i] == 0 || lc(s[i]) != t[i])
         return 0;
   return t[n] == 0;
}

static USHORT num(const char *v)
{
   ULONG n = 0;

   while (*v && *v != ';' && (*v < '0' || *v > '9')) v++;
   while (*v >= '0' && *v <= '9' && n < 10000UL)
      n = n * 10 + (ULONG)(*v++ - '0');
   return (USHORT)n;
}

static void nif_key(const char *k, USHORT kn, const char *v)
{
   if (eqn(k, kn, "adapter"))          g_cfg_adapter = num(v);
   else if (eqn(k, kn, "speed"))       g_cfg_speed   = num(v);
   else if (eqn(k, kn, "duplex")) {
      while (*v == ' ' || *v == '\t' || *v == '"') v++;
      g_cfg_duplex = (USHORT)((lc(*v) == 'h' || *v == '1') ? 1 : 2);
   }
   else if (eqn(k, kn, "flowcontrol")) g_cfg_fc      = (USHORT)(num(v) & 3);
   else if (eqn(k, kn, "msi"))         g_nomsi       = (UCHAR)(num(v) == 0);
   else if (eqn(k, kn, "rm"))          g_norm        = (UCHAR)(num(v) == 0);
   else if (eqn(k, kn, "irq")) {
      USHORT w = num(v);

      g_irq_force = (UCHAR)(w > 0 && w < 24 ? w : 0);
   } else if (eqn(k, kn, "netaddress")) {
      UCHAR  m[6];
      USHORT n = 0;

      for (; *v && *v != ';' && n < 12; v++) {
         char c = lc(*v);

         if (c >= '0' && c <= '9')      c = (char)(c - '0');
         else if (c >= 'a' && c <= 'f') c = (char)(c - 'a' + 10);
         else continue;
         if (n & 1) m[n >> 1] = (UCHAR)((m[n >> 1] << 4) | c);
         else       m[n >> 1] = (UCHAR)c;
         n++;
      }
      if (n == 12 && !(m[0] & 1) && (m[0] | m[1] | m[2] | m[3] | m[4] | m[5])) {
         rt_movmem(g_mymac, m, 6);
         g_cfgmac = 1;
      }
   }
}

static void pi_line(char *l)
{
   char  *e, *p, *v;
   USHORT idx;

   while (*l == ' ' || *l == '\t') l++;
   if (*l == 0 || *l == ';')
      return;
   if (*l == '[') {
      l++;
      e = l;
      while (*e && *e != ']') e++;
      while (*l == ' ' || *l == '\t') l++;
      while (e > l && (e[-1] == ' ' || e[-1] == '\t')) e--;
      g_in_tcpip = (UCHAR)eqn(l, (USHORT)(e - l), "tcpip_nif");
      g_in_nif   = (UCHAR)eqn(l, (USHORT)(e - l), DRV_NIF_LC);
      return;
   }
   if (!g_in_tcpip && !g_in_nif)
      return;
   for (p = l; *p && *p != '='; p++) ;
   if (*p != '=')
      return;
   e = p;
   while (e > l && (e[-1] == ' ' || e[-1] == '\t')) e--;
   if (g_in_nif) {
      nif_key(l, (USHORT)(e - l), p + 1);
      return;
   }
   if (!eqn(l, (USHORT)(e - l), "bindings"))
      return;
   v = p + 1;
   for (idx = 0; ; idx++) {
      char *a, *b;

      while (*v == ' ' || *v == '\t') v++;
      a = v;
      while (*v && *v != ',') v++;
      b = v;
      while (b > a && (b[-1] == ' ' || b[-1] == '\t')) b--;
      if (eqn(a, (USHORT)(b - a), DRV_NIF_LC)) {
         g_lannum = idx;
         return;
      }
      if (*v == 0)
         return;
      v++;
   }
}

void ndis_pi_flush(void)
{
   if (g_pln) {
      g_pl[g_pln] = 0;
      g_pln = 0;
      pi_line(g_pl);
   }
}

/* Called from startup16.asm -> rt32.asm:PI_FEED32_ for each 256-byte chunk of PROTOCOL.INI */
void __cdecl ndis_pi_feed(void)
{
   USHORT i, n;
   char   c;

   if (!g_init16 || g_init_done)
      return;
   n = g_init16->proto_len;
   if (n > INIT16_PBUF_SZ)
      n = INIT16_PBUF_SZ;
   for (i = 0; i < n; i++) {
      c = g_init16->proto_buf[i];
      if (c == '\n')
         ndis_pi_flush();
      else if (c != '\r' && c != 0x1A && g_pln < PL_MAX)
         g_pl[g_pln++] = c;
   }
}

/* ---- status text -------------------------------------------------------------------- */
void ndis_status(void)
{
   USHORT i, f = 0;

   if (!g_ndis16)
      return;
   for (i = 0; i < RXP_COUNT; i++)
      if (!g_rxp_busy[i])
         f++;
   ps("NDIS registered="); pd(g_ndis_reg);
   ps((g_ndis16->sst.status & SSTATUS_BOUND) ? " BOUND" : " not-bound"); ps(" lan"); pd(g_lannum);
   ps(" filter="); ph(g_ndis16->sst.filter, 2); ps(" multicast="); pd(g_ndis16->mcal.currMCAddrs); nl();
   ps("RX frames="); pd(g_ndis16->sst.recFrames); ps(" bytes="); pd(g_ndis16->sst.recBytes);
   ps(" bcast="); pd(g_ndis16->sst.recBCFrames); ps(" mcast="); pd(g_ndis16->sst.recMCFrames);
   ps(" indicated="); pd(g_rx_up); ps(" filtered="); pd(g_rx_filt); ps(" crc="); pd(g_ndis16->sst.recFrCRC);
   ps(" nobuf="); pd(g_ndis16->sst.recFrNoBuff); ps(" hwerr="); pd(g_ndis16->sst.recFrHW); nl();
   ps("RXPOOL total="); pd(RXP_COUNT); ps(" free="); pd(f); ps(" queued="); pd(g_q_n);
   ps(" indoff="); pd(g_ind_off); ps(" indoff-timeouts="); pd(g_ind_tmo); nl();
   ps("TX frames="); pd(g_ndis16->sst.trFrames); ps(" bytes="); pd(g_ndis16->sst.trBytes);
   ps(" bcast="); pd(g_ndis16->sst.trBCFrames); ps(" mcast="); pd(g_ndis16->sst.trMCFrames);
   ps(" nolink="); pd(g_tx_nolink); ps(" ringfull="); pd(g_tx_full); ps(" bad="); pd(g_tx_bad); nl();
}
