/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * dbg.c - COM1 trace, and \DEV\E1KEM$: reading it returns the status text, writing it takes debug commands.
 */
#include "drv.h"

extern ULONG  g_cs32_start, g_cs32_len, g_ds32_start, g_ds32_len;

ULONG       g_last_err;
const char *g_last_err_txt = "none";

static const char hx[] = "0123456789ABCDEF";

/* ---- trace -------------------------------------------------------------------------- */
void tstr(const char *s)
{
   while (*s)
      tcom_always(*s++);
}

void th32(ULONG v)
{
   USHORT i;

   for (i = 8; i > 0; i--)
      tcom_always(hx[(v >> ((i - 1) * 4)) & 15]);
}

void th16(USHORT v)
{
   USHORT i;

   for (i = 4; i > 0; i--)
      tcom_always(hx[(v >> ((i - 1) * 4)) & 15]);
}

void tnl(void)      { tcom_always(13); tcom_always(10); }

void dd_err(const char *what, ULONG v)
{
   g_last_err_txt = what;
   g_last_err = v;
   tstr("[" DRV_NAME ": ");
   tstr(what);
   tcom_always(' ');
   th32(v);
   tcom_always(']');
   tnl();
}

/* ---- one request at a time ----------------------------------------------------------- */
#define DEV_EVENT 0x45314B44UL
static UCHAR g_dev_busy;

static void dev_lock(void)
{
   while (rt_tas(&g_dev_busy))
      KernBlock(DEV_EVENT, 50UL, KEE_BLOCK_NOSIGNALS, NULL, NULL);
}

static void dev_unlock(void)
{
   g_dev_busy = 0;
   KernWakeup(DEV_EVENT, 0UL, NULL, 0UL);
}

/* ---- commands ------------------------------------------------------------------------
 *   echo reset > \DEV\E1KEM$     reset and restart the adapter
 *   echo r 00008 > \DEV\E1KEM$   read a register (hex offset); the value is in the status text (DBG=) */
static char   g_cmd[64];
static USHORT g_cmdn;
static ULONG  g_dbg_addr, g_dbg_val;

static void run_cmd(void)
{
   char *c = g_cmd;

   g_cmd[g_cmdn] = 0;
   g_cmdn = 0;
   while (*c == ' ') c++;
   if (c[0] == 'r' && c[1] == 'e')
      hw_request_reset("reset command");
   else if (c[0] == 'r' && c[1] == ' ') {
      ULONG v = 0;

      for (c += 2; ; c++) {
         if (*c >= '0' && *c <= '9')      v = (v << 4) | (ULONG)(*c - '0');
         else if (*c >= 'a' && *c <= 'f') v = (v << 4) | (ULONG)(*c - 'a' + 10);
         else if (*c >= 'A' && *c <= 'F') v = (v << 4) | (ULONG)(*c - 'A' + 10);
         else if (*c != ' ') break;
      }
      g_dbg_addr = v;
      g_dbg_val  = hw_reg_read(v);
   }
}

void dd_dev_write(USHORT sfn, ULONG phys, USHORT n)
{
   UCHAR *va;
   USHORT i;

   (void)sfn;
   if (!n)
      return;
   va = (UCHAR *)phys_ioremap(phys, n);
   if (!va)
      return;
   dev_lock();
   for (i = 0; i < n; i++) {
      char c = (char)va[i];

      if (c == '\r' || c == '\n') {
         if (g_cmdn)
            run_cmd();
      } else if (g_cmdn < sizeof(g_cmd) - 1)
         g_cmd[g_cmdn++] = c;
   }
   dev_unlock();
   phys_iounmap(va);
}

/* ---- status text --------------------------------------------------------------------- */
static char   g_txt[6144];
static USHORT g_tn, g_tpos;
static USHORT g_rd_sfn = 0xFFFF;

void ps(const char *s) { while (s && *s && g_tn < sizeof(g_txt) - 1) g_txt[g_tn++] = *s++; }

void ph(ULONG v, USHORT digits)
{
   char b[2];

   b[1] = 0;
   while (digits--) {
      b[0] = hx[(v >> (digits * 4)) & 15];
      ps(b);
   }
}

void pd(ULONG v)
{
   char  b[12];
   int   i = 11;

   b[11] = 0;
   do {
      b[--i] = (char)('0' + v % 10);
      v /= 10;
   } while (v);
   ps(b + i);
}

void nl(void) { ps("\r\n"); }

static void build_status(void)
{
   USHORT i;

   g_tn = 0;
   ps("DRIVER=" DRV_NAME " " DRV_VERSION " built " __DATE__ " " __TIME__); nl();
   ps("ADAPTER="); ps(hw_match(g_pci_ven, g_pci_dev)); nl();
   ps("PCI="); ph(g_pci_bdf >> 8, 2); ps(":"); ph((g_pci_bdf >> 3) & 31, 2); ps("."); ph(g_pci_bdf & 7, 1);
   ps(" ID="); ph(g_pci_ven, 4); ps(":"); ph(g_pci_dev, 4); ps(" SUB="); ph(g_pci_subven, 4); ps(":"); ph(g_pci_subdev, 4);
   ps(" REV="); ph(g_pci_rev, 2); ps(" BAR0="); ph(g_bar0, 8); nl();
   ps("FOUND="); pd(g_nadapt);
   for (i = 0; i < g_nadapt; i++) {
      ps(i == g_adapt_sel ? " *" : " "); pd(i + 1); ps("="); ph(g_adapt_bdf[i], 4); ps("/"); ph(g_adapt_dev[i], 4);
   }
   nl();
   ps("LASTERR="); ps(g_last_err_txt); ps(" "); ph(g_last_err, 8); nl();
   hw_status();
   ndis_status();
   ps("IRQ="); pd(g_pci_irq); ps(g_msi ? " MSI" : " INTx"); ps(g_irq_hooked ? " hooked" : " NOT-HOOKED");
   ps(" count="); pd(g_irq_count); ps(" notours="); pd(g_irq_spurious); ps(" hooks="); pd(g_hook_runs);
   ps(" armfail="); pd(g_hook_armfail); ps(" timer="); pd(g_tmr_ticks); ps("/"); pd(g_tmr_found); nl();
   ps("MSI stage="); pd(g_msi_stage); ps(" psd="); ph(g_psd_attach_rc, 4); ps(" rc="); ph((ULONG)g_msi_rc, 8);
   ps(" RM stage="); pd(g_rm_stage); ps(" rc="); ph((ULONG)g_rm_rc, 4); ps("/"); ph((ULONG)g_rm_irq_rc, 4); nl();
   ps("CODE32="); ph(g_cs32_start, 8); ps("+"); ph(g_cs32_len, 6); ps(" DATA32="); ph(g_ds32_start, 8); ps("+");
   ph(g_ds32_len, 6); ps(" DATA16="); ph(g_data16_sel, 4); ps(" TSCMHZ="); pd(g_tsc_mhz); nl();
   ps("DBG "); ph(g_dbg_addr, 5); ps("="); ph(g_dbg_val, 8); nl();
}

/* The text is built when a new open file reads for the first time; further reads continue in it. */
USHORT dd_dev_read(USHORT sfn, ULONG phys, USHORT n)
{
   UCHAR *va;
   USHORT k;

   dev_lock();
   if (sfn != g_rd_sfn) {
      g_rd_sfn = sfn;
      g_tpos = 0;
      build_status();
   }
   k = (USHORT)(g_tn - g_tpos);
   if (k > n)
      k = n;
   if (k) {
      va = (UCHAR *)phys_ioremap(phys, k);
      if (va) {
         rt_movmem(va, g_txt + g_tpos, k);
         phys_iounmap(va);
         g_tpos = (USHORT)(g_tpos + k);
      } else
         k = 0;
   }
   dev_unlock();
   return k;
}

void dd_dev_close(USHORT sfn)
{
   if (sfn == g_rd_sfn)
      g_rd_sfn = 0xFFFF;
   if (g_cmdn) {
      dev_lock();
      if (g_cmdn)
         run_cmd();
      dev_unlock();
   }
}
