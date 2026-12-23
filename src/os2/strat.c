/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * strat.c - strategy routine, Ring-0 INIT, and permanent locking of the 32-bit segments.
 *
 * Boot flow (mixed 16/32-bit LX PHYSDEVICE, as in the iwlwifi driver this comes from):
 *   1. E1KHLP$ CMD_INIT (Ring 3, startup16.asm) saves DevHelpInit.
 *   2. E1KEM$ CMD_INIT (Ring 3) opens E1KHLP$ -> Ring 0 -> rt_init32(): lock segments, switches, memory, PCI search.
 *      Without an adapter the driver stops here, before the Protocol Manager knows about it.
 *   3. Back in Ring 3, startup16.asm registers with \\DEV\\PROTMAN$ and feeds \\IBMCOM\\PROTOCOL.INI to ndis_pi_feed(),
 *      then closes E1KHLP$ -> rt_init32_done(): adapter choice, Resource Manager, /V banner.
 *   4. CMD_INITCOMPLETE (all drivers loaded, before NETBIND.EXE): hw_up() starts the adapter and publishes its address.
 */
#include "drv.h"

/* INIT16_SHARED in os2dd.h MUST stay byte-for-byte identical to startup16.asm */
typedef char chk_init16_shared[(sizeof(INIT16_SHARED) == 1322) ? 1 : -1];

INIT16_SHARED *g_init16;
USHORT         g_data16_sel;
USHORT         g_init_done;
ULONG          g_cs32_start, g_cs32_len;
ULONG          g_ds32_start, g_ds32_len;

static USHORT g_opt_v, g_opt_q, g_opt_w, g_opt_bad, g_opt_b, g_opt_stop;
static KEEVMLock g_lock_code32, g_lock_data32;

void dd_step(USHORT n)
{
   USHORT i;

   tcom_always('['); tcom_always('S'); tcom_always((char)('0' + n / 10)); tcom_always((char)('0' + n % 10));
   tcom_always(']');
   if (!g_opt_b)
      return;
   if (n >= 10) {
      dd_speaker(1);
      for (i = 0; i < 6; i++)
         dd_iodelay(60000);
      dd_speaker(0);
      dd_iodelay(60000);
      n = (USHORT)(n - 10);
   }
   for (i = 0; i < n; i++) {
      dd_speaker(1);
      dd_iodelay(50000);
      dd_speaker(0);
      dd_iodelay(50000);
   }
   for (i = 0; i < 6; i++)
      dd_iodelay(60000);
}

#define STOP_HERE(n)  (g_opt_stop == (n))

static void say(const char *s)
{
   const char *p;

   if (g_opt_q || !s)
      return;
   for (p = s; *p; p++) {
      tcom_always(*p);
      if (g_init16 && g_init16->msg_len < INIT16_MBUF_SZ - 3)
         g_init16->msg_buf[g_init16->msg_len++] = *p;
   }
   tcom_always(13); tcom_always(10);
   if (g_init16 && g_init16->msg_len < INIT16_MBUF_SZ - 2) {
      g_init16->msg_buf[g_init16->msg_len++] = '\r';
      g_init16->msg_buf[g_init16->msg_len++] = '\n';
   }
}

/* ---- Lock 32-bit CODE32 and DGROUP permanently into physical RAM -------------------- */
static int lock_segments32(void)
{
   ULONG b, e, sz;

   b = ((ULONG)_OffBeginDS32) & ~0xFFFUL;
   e = ((ULONG)_OffFinalDS32 + 0xFFFUL) & ~0xFFFUL;
   sz = (e > b) ? (e - b) : 4096UL;
   g_ds32_start = b;
   g_ds32_len   = sz;
   if (KernVMLock(KEE_VML_LONGLOCK, (void *)b, sz, &g_lock_data32, (KEEVMPageList *)-1, NULL))
      return -1;

   b = ((ULONG)_OffBeginCS32) & ~0xFFFUL;
   e = ((ULONG)_OffFinalCS32 + 0xFFFUL) & ~0xFFFUL;
   sz = (e > b) ? (e - b) : 4096UL;
   g_cs32_start = b;
   g_cs32_len   = sz;
   if (KernVMLock(KEE_VML_LONGLOCK, (void *)b, sz, &g_lock_code32, (KEEVMPageList *)-1, NULL))
      return -2;

   return 0;
}

/* ---- DEVICE= switches ------------------------------------------------------------------- */
static void parse_args(const char *p)
{
   char c;

   if (!p)
      return;
   for (; *p; p++) {
      if (*p != '/')
         continue;
      c = (char)(p[1] & 0xDF);
      if (c == 'V')      g_opt_v = 1;
      else if (c == 'Q') g_opt_q = 1;
      else if (c == 'W') g_opt_w = 1;
      else if (c == 'B') g_opt_b = 1;
      else if (c == 'S' && p[2] >= '1' && p[2] <= '9') g_opt_stop = (USHORT)(p[2] - '0');
      else
         g_opt_bad = 1;
   }
}

static void init_fail(const char *why)
{
   say(why);
   if (g_init16)
      g_init16->init_rc = STDON | STERR | ERROR_I24_GEN_FAILURE;
}

/* ---- Ring-0 INIT phase 1 (startup16.asm -> rt32.asm:INIT32_) ---------------------------- */
void __cdecl rt_init32(FARPTR16 rp_fp16, USHORT data16_sel, USHORT off_init16, USHORT off_ndis16)
{
   RP_INIT *rp;
   const char *args = NULL;

   g_data16_sel = data16_sel;
   g_init16 = (INIT16_SHARED *)rt_virt16_to_lin(MAKE_FP16(data16_sel, off_init16));
   ndis_setup_16(data16_sel, off_ndis16);

   if (lock_segments32()) {
      init_fail(DRV_NAME ": not loaded: KernVMLock failed on the 32-bit segments.");
      return;
   }

   rp = (RP_INIT *)rt_virt16_to_lin(rp_fp16);
   if (rp && FP16_VALID(rp->Args))
      args = (const char *)rt_virt16_to_lin(rp->Args);
   parse_args(args);
   if (rp)
      rp->Data1 = 0;

   dd_step(1);
   if (STOP_HERE(1)) { g_init16->init_stop = 1; return; }

   if (pci_find()) {
      init_fail(DRV_NAME ": not loaded: no supported Intel PRO/1000 (em/lem) adapter found.");
      return;
   }
   dd_step(2);
   if (STOP_HERE(2)) { g_init16->init_stop = 2; return; }

   if (mem_init()) {
      init_fail(DRV_NAME ": not loaded: no memory for buffers or selectors.");
      return;
   }
   dd_step(3);
   if (STOP_HERE(3)) { g_init16->init_stop = 3; return; }
   msi_init();
   dd_step(4);
   if (STOP_HERE(4)) { g_init16->init_stop = 4; return; }
}

/* ---- Ring-0 INIT phase 2 (E1KHLP$ CMD_CLOSE, after PROTMAN$ and PROTOCOL.INI) -----------
 * The Protocol Manager now holds pointers into this driver: nothing below may make it fail to load. */
void __cdecl rt_init32_done(void)
{
   USHORT nrc;

   if (!g_init16 || g_init_done || g_init16->init_rc || g_init16->init_stop)
      return;

   nrc = g_init16->ndis_reg_rc;
   ndis_pi_flush();
   g_init_done = 1;
   ndis_set_registered((USHORT)(nrc == 0));
   if (g_cfg_adapter < 1 || g_cfg_adapter > g_nadapt) {
      say(DRV_NAME ": warning - ADAPTER in PROTOCOL.INI is not present, using the first one.");
      g_cfg_adapter = 1;
   }
   pci_select((USHORT)(g_cfg_adapter - 1));
   ndis_set_irq(g_pci_irq);
   if (!g_norm)
      rm_register();
   dd_step(5);

   if (g_opt_bad)
      say(DRV_NAME ": warning - unknown option ignored (valid: /V /Q /W /B /S1../S4).");
   if (g_opt_v) {
      say(DRV_NAME ": Intel PRO/1000 Ethernet NDIS driver " DRV_VERSION " (" __DATE__ ").");
      say(hw_match(g_pci_ven, g_pci_dev));
      say(nrc == 0 ? DRV_NAME ": registered with the Protocol Manager."
                   : DRV_NAME ": NOT registered with the Protocol Manager (no [" DRV_NIF "] in PROTOCOL.INI?).");
   }
   dd_step(6);
}

static void rt_initdone(void)
{
   USHORT i;

   dd_step(8);
   if (g_init_done && !g_hw_ready)
      hw_up();
   if (g_opt_w && !g_opt_q)
      for (i = 0; i < 30 * 20; i++)
         dd_msleep(50);
   dd_step(9);
}

/* ---- post-INIT strategy routine (startup16.asm -> STRATEGY32_) --------------------------
 * Reads and writes the 16:16 request packet directly, so no DevHlp is needed for it. */
USHORT __cdecl rt_strategy32(FARPTR16 rp_fp16)
{
   USHORT sel = FP16_SEL(rp_fp16);
   USHORT off = FP16_OFF(rp_fp16);
   union {
      RPH          rph;
      RP_OPENCLOSE oc;
      RP_RW        rw;
   } rp;

   if (!FP16_VALID(rp_fp16))
      return STDON | STERR | ERROR_I24_GEN_FAILURE;

   copy_from_sel16(&rp.rph, sel, off, (USHORT)sizeof(RPH));

   switch (rp.rph.Cmd) {
   case CMD_INITCOMPLETE:
      rt_initdone();
      break;
   case CMD_OPEN:
      break;
   case CMD_CLOSE:
      copy_from_sel16(&rp.oc, sel, off, (USHORT)sizeof(RP_OPENCLOSE));
      dd_dev_close(rp.oc.sfn);
      break;
   case CMD_WRITE:
      copy_from_sel16(&rp.rw, sel, off, (USHORT)sizeof(RP_RW));
      dd_dev_write(rp.rw.sfn, rp.rw.Xfer, rp.rw.Count);
      break;
   case CMD_READ: {
      USHORT cnt;

      copy_from_sel16(&rp.rw, sel, off, (USHORT)sizeof(RP_RW));
      cnt = dd_dev_read(rp.rw.sfn, rp.rw.Xfer, rp.rw.Count);
      /* Count is at offset 18: RPH(13) + Media(1) + Xfer(4) */
      copy_to_sel16(sel, (USHORT)(off + 18), &cnt, (USHORT)sizeof(cnt));
      break;
   }
   case CMD_GENIOCTL:                           /* no IOCtl interface */
      return STDON | STERR | ERROR_I24_BAD_COMMAND;
   case CMD_SHUTDOWN:
      hw_shutdown();
      break;
   default:
      break;
   }
   return STDON;
}
