/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * pci.c - PCI discovery and configuration, interrupt (MSI through ACPI.PSD, or the INTx line), timer and context hook,
 * Resource Manager registration.
 */
#include "drv.h"

#define PCI_ADDR_PORT   0x0CF8
#define PCI_DATA_PORT   0x0CFC

#define PCI_CMD_IO      0x0001
#define PCI_CMD_MEM     0x0002
#define PCI_CMD_MASTER  0x0004
#define PCI_CMD_INTXDIS 0x0400
#define PCI_CAP_PM      0x01
#define PCI_CAP_EXP     0x10

USHORT g_nadapt, g_adapt_sel;
USHORT g_adapt_bdf[MAX_ADAPTERS], g_adapt_dev[MAX_ADAPTERS];
USHORT g_pci_bdf = 0xFFFF;
USHORT g_pci_ven, g_pci_dev, g_pci_subven, g_pci_subdev;
UCHAR  g_pci_rev, g_pci_irq, g_pci_pin, g_irq_force;
ULONG  g_bar0;
UCHAR  g_msi, g_nomsi, g_norm;                  /* MSI in use; PROTOCOL.INI MSI = 0, RM = 0 */
USHORT g_psd_attach_rc = 0xFFFF, g_msi_stage;
long   g_msi_rc = -99;
static ULONG g_psd_tbl;

USHORT g_irq_hooked, g_tmr_hooked;
ULONG  g_irq_count, g_irq_spurious, g_hook_runs, g_tmr_ticks, g_tmr_found, g_hook_armfail;

/* ---- PCI configuration mechanism #1 ------------------------------------------------- */
static ULONG cfg_addr(USHORT bdf, USHORT reg)
{
   return 0x80000000UL | ((ULONG)bdf << 8) | ((ULONG)(reg & 0xFC));
}

static ULONG cfg_rd(USHORT bdf, USHORT reg)
{
   USHORT fl = rt_irq_save();
   ULONG  v;

   dd_outpd(PCI_ADDR_PORT, cfg_addr(bdf, reg));
   v = dd_inpd(PCI_DATA_PORT);
   rt_irq_restore(fl);
   return v;
}

static void cfg_wr(USHORT bdf, USHORT reg, ULONG v)
{
   USHORT fl = rt_irq_save();

   dd_outpd(PCI_ADDR_PORT, cfg_addr(bdf, reg));
   dd_outpd(PCI_DATA_PORT, v);
   rt_irq_restore(fl);
}

ULONG  pci_cfg_rd32(USHORT reg)          { return cfg_rd(g_pci_bdf, reg); }
void   pci_cfg_wr32(USHORT reg, ULONG v) { cfg_wr(g_pci_bdf, reg, v); }

USHORT pci_cfg_rd16(USHORT reg)
{
   ULONG v = cfg_rd(g_pci_bdf, reg);

   return (USHORT)((reg & 2) ? (v >> 16) : (v & 0xFFFFUL));
}

void pci_cfg_wr16(USHORT reg, USHORT val)
{
   ULONG v = cfg_rd(g_pci_bdf, reg);

   if ((reg & 0xFC) == 0x04)                    /* never write the (write-1-to-clear) status half back */
      v &= 0x0000FFFFUL;
   if (reg & 2) v = (v & 0x0000FFFFUL) | ((ULONG)val << 16);
   else         v = (v & 0xFFFF0000UL) | (ULONG)val;
   cfg_wr(g_pci_bdf, reg, v);
}

int pci_find(void)
{
   USHORT bus, dev, fn, bdf;
   U32    id, r;

   for (bus = 0; bus < 256; bus++)
      for (dev = 0; dev < 32; dev++)
         for (fn = 0; fn < 8; fn++) {
            bdf  = (USHORT)((bus << 8) | (dev << 3) | fn);
            id.l = cfg_rd(bdf, 0x00);
            if (id.w[0] == 0xFFFF) {
               if (fn == 0) break;
               continue;
            }
            if (hw_match(id.w[0], id.w[1]) && g_nadapt < MAX_ADAPTERS) {
               g_adapt_bdf[g_nadapt] = bdf;
               g_adapt_dev[g_nadapt] = id.w[1];
               g_nadapt++;
            }
            if (fn == 0) {
               r.l = cfg_rd(bdf, 0x0C);
               if (!(r.b[2] & 0x80)) break;
            }
         }
   if (!g_nadapt)
      return -1;
   pci_select(0);
   return 0;
}

void pci_select(USHORT n)
{
   U32 r;

   if (n >= g_nadapt)
      n = 0;
   g_adapt_sel  = n;
   g_pci_bdf    = g_adapt_bdf[n];
   r.l          = pci_cfg_rd32(0x00);
   g_pci_ven    = r.w[0];
   g_pci_dev    = r.w[1];
   r.l          = pci_cfg_rd32(0x08);
   g_pci_rev    = r.b[0];
   r.l          = pci_cfg_rd32(0x2C);
   g_pci_subven = r.w[0];
   g_pci_subdev = r.w[1];
   r.l          = pci_cfg_rd32(0x3C);
   g_pci_irq    = r.b[0];
   g_pci_pin    = r.b[1];
   r.l          = pci_cfg_rd32(0x10);
   g_bar0       = r.l & 0xFFFFFFF0UL;
   if ((r.b[0] & 0x06) == 0x04 && pci_cfg_rd32(0x14) != 0UL) {
      dd_err("BAR0 is above 4 GB, not reachable", pci_cfg_rd32(0x14));
      g_bar0 = 0;
   }
}

USHORT pci_find_cap(UCHAR id)
{
   USHORT cap, guard = 0;

   if (!(pci_cfg_rd16(0x06) & 0x0010))
      return 0;
   cap = (USHORT)(pci_cfg_rd16(0x34) & 0xFC);
   while (cap && guard++ < 48) {
      U32 c;

      c.l = pci_cfg_rd32(cap);
      if (c.b[0] == id)
         return cap;
      cap = (USHORT)(c.b[1] & 0xFC);
   }
   return 0;
}

void pci_enable(void)
{
   USHORT cmd, cap;

   cap = pci_find_cap(PCI_CAP_PM);
   if (cap && (pci_cfg_rd16((USHORT)(cap + 4)) & 3)) {
      ULONG save[6];                            /* BARs, and the interrupt line, may be lost on D3 -> D0 */
      USHORT i;
      ULONG intl = pci_cfg_rd32(0x3C);

      for (i = 0; i < 6; i++)
         save[i] = pci_cfg_rd32((USHORT)(0x10 + 4 * i));
      pci_cfg_wr16((USHORT)(cap + 4), (USHORT)(pci_cfg_rd16((USHORT)(cap + 4)) & ~3));
      os_mdelay(20);
      for (i = 0; i < 6; i++)
         pci_cfg_wr32((USHORT)(0x10 + 4 * i), save[i]);
      pci_cfg_wr32(0x3C, intl);
   }
   cmd  = pci_cfg_rd16(0x04);
   cmd |= PCI_CMD_IO | PCI_CMD_MEM | PCI_CMD_MASTER;
   cmd &= ~PCI_CMD_INTXDIS;
   pci_cfg_wr16(0x04, cmd);

   /* No L0s/L1 on the PCIe link: required on 82573/82574/82583 (errata), harmless elsewhere */
   cap = pci_find_cap(PCI_CAP_EXP);
   if (cap)
      pci_cfg_wr16((USHORT)(cap + 0x10), (USHORT)(pci_cfg_rd16((USHORT)(cap + 0x10)) & ~0x0003));
}

void pci_disable_dma(void)
{
   pci_cfg_wr16(0x04, (USHORT)(pci_cfg_rd16(0x04) & ~PCI_CMD_MASTER));
}

/* ---- context hook ---------------------------------------------------------------------
 * All receive processing, link handling and register configuration after bring-up happens here, one pass at a time: the
 * hook can be armed again while it runs, and then run on a second CPU, so a pass is guarded by g_svc_lock and a caller
 * that finds it taken leaves a note for the owner. */
static ULONG  g_hook;
static USHORT g_hook_ok, g_svc_lock;
static volatile UCHAR g_svc_again;

int hook_init(void)
{
   USHORT rc;

   if (g_hook_ok)
      return 0;
   KernSerialize16BitDD();
   rc = dd_dh_alloc_ctxhook(dd_ctxhook_offset(), &g_hook);
   KernUnserialize16BitDD();
   if (rc != 0)
      return -1;
   g_hook_ok = 1;
   return 0;
}

void hook_arm(void)
{
   if (g_hook_ok && dd_dh_arm_ctxhook(0UL, g_hook) != 0)
      g_hook_armfail++;                         /* already armed: it will run */
}

/* Called from startup16.asm:ctxhook_entry_16 -> rt32.asm:CTXHOOK32_. Task time. */
void __cdecl dd_hook_c(void)
{
   g_hook_runs++;
   g_svc_again = 1;
   while (g_svc_again) {
      if (rt_lock_try(&g_svc_lock, 1))
         return;                                /* the owner sees g_svc_again */
      g_svc_again = 0;
      hw_service();
      hw_unmask();
      ndis_deliver();
      rt_lock_release(&g_svc_lock);
   }
}

/* Interrupt time (startup16.asm:irq_entry_16 -> rt32.asm:IRQ32_). A shared line's handler is called with interrupts on. They go
 * off before the EOI and stay off until the kernel is through with this interrupt (IRQ32_ returns that way): otherwise the next one,
 * once the hook on another CPU has unmasked the adapter, comes in on top of this one, and enough of them overflow the interrupt stack. */
USHORT __cdecl dd_irq_c(void)
{
   if (!hw_irq()) {
      g_irq_spurious++;
      if (g_msi) {                              /* an MSI vector is ours alone: always acknowledge it */
         (void)rt_irq_save();
         dd_dh_eoi(g_pci_irq);
         return 1;
      }
      return 0;
   }
   g_irq_count++;
   (void)rt_irq_save();
   dd_dh_eoi(g_pci_irq);
   hook_arm();
   return 1;
}

/* Timer tick (DevHlp_SetTimer, about every 32 ms), interrupt time: the one-second housekeeping, and polling as long as
 * no real interrupt has ever arrived. */
void __cdecl dd_timer_c(void)
{
   static USHORT n;

   g_tmr_ticks++;
   if (!g_hw_ready)
      return;
   if (++n >= 32) {
      n = 0;
      hw_tick();
      hook_arm();
   }
   if (!g_irq_count && hw_irq()) {
      g_tmr_found++;
      hook_arm();
   }
}

/* ---- MSI through ACPI.PSD (the interface OS/2's own AHCI/NVMe/e1000 drivers use: PsdMsiAlloc in Drv32) --------------
 * msi_init (INIT time) attaches the ACPICA$ IDC. msi_alloc (bring-up) fetches the PSD function table, negotiates the interface
 * version and asks function 0 for one MSI vector for our bus/device/function; the PSD programs the card's MSI capability. */
/* Find a device driver's IDC entry by walking the driver chain, like Drv32's Dev32Help_FindDD (DevHlp AttachDD faults inside
 * the kernel on this system when it meets a header whose selector is not valid yet). att = { ofs, cs, idcofs, idccs, 0, ds } */
static UCHAR *rb_lin;
static ULONG  rb_far;
static UCHAR  g_msi_irq;

/* The access rights (LAR) and the limit (LSL) of a selector, 0 when it is not valid: a far call through a bad IDC selector from a
 * driver header traps (000d, seen by the iwlwifi driver on one machine), so every IDC entry is checked before it is used. */
extern ULONG sel_rights(USHORT sel);
#pragma aux sel_rights = "movzx edx,dx" "xor eax,eax" "lar eax,edx" parm [dx] value [eax] modify [edx];
extern ULONG sel_limit(USHORT sel);
#pragma aux sel_limit = "movzx edx,dx" "xor eax,eax" "lsl eax,edx" parm [dx] value [eax] modify [edx];

static int idc_valid(USHORT sel, USHORT ofs, USHORT dsel)
{
   if (!sel || !(sel & 0xFFF8U) || (sel & 7))              /* null, LDT, or non-Ring-0 RPL selector */
      return 0;
   if ((sel_rights(sel) & 0xF800UL) != 0x9800UL)           /* present, DPL=0, code */
      return 0;
   if (ofs > sel_limit(sel))
      return 0;
   if (dsel && ((sel_rights(dsel) & 0x9000UL) != 0x9000UL))
      return 0;
   return 1;
}

static int idc_setup(void)
{
   if (rb_lin)
      return 0;
   rb_far = dd_rm16_far();
   rb_lin = (UCHAR *)rt_virt16_to_lin(rb_far);
   return rb_lin ? 0 : -1;
}

static int drv_find(const char *name8, USHORT *att)
{
   UCHAR *base, *h;
   ULONG  nx;
   USHORT n, i;

   base = (UCHAR *)KernSelToFlat(0x700000UL);
   if (!base)
      return -1;
   h = base + *(USHORT *)(base + *(USHORT *)(base + 0x0A));
   for (n = 0; n < 64 && h; n++) {
      for (i = 0; i < 8 && h[0x0A + i] == (UCHAR)name8[i]; i++) ;
      if (i == 8) {
         att[0] = *(USHORT *)(h + 6);
         att[1] = *(USHORT *)(h + 0x12);
         att[2] = *(USHORT *)(h + 8);
         att[3] = *(USHORT *)(h + 0x12);
         att[4] = 0;
         att[5] = *(USHORT *)(h + 0x14);
         if (!idc_valid(att[3], att[2], att[5]))
            return -3;                                  /* the header has no usable IDC entry (never call it) */
         return 0;
      }
      nx = *(ULONG *)h;
      if (nx == 0xFFFFFFFFUL)
         break;
      h = (UCHAR *)KernSelToFlat(nx);
   }
   return -2;
}

/* ---- Resource Manager registration (RESMGR$), the same calls Drv32's Rm1* wrappers make --------------------------------
 * The structures live in the DATA16 block rm_blk (the RM wants 16:16 pointers). Layout of that 384-byte block: */
#define RB_HDRV     0x000     /* ULONG driver handle                    */
#define RB_HADP     0x004     /* ULONG adapter handle                   */
#define RB_AHRES    0x008     /* AHRESOURCE: ULONG count, handles       */
#define RB_DRV      0x020     /* DRIVERSTRUCT (28 bytes)                */
#define RB_ADS      0x040     /* ADAPTERSTRUCT (24 bytes)               */
#define RB_ADJ      0x058     /* ADJUNCT (10 bytes)                     */
#define RB_RES      0x068     /* RESOURCESTRUCT (20 bytes)              */
#define RB_HRES     0x080     /* ULONG resource handle (out)            */
#define RB_NAME     0x090     /* 16 bytes                               */
#define RB_DESC     0x0A0     /* 32 bytes                               */
#define RB_VEND     0x0C0     /* 16 bytes                               */
#define RB_ADESC    0x0D0     /* 176 bytes (up to RB_RM_ATT)            */
#define RB_RM_ATT   384       /* rm_att (6 USHORTs, immediately after rm_blk) */
#define RB_PSD_ATT  396       /* psd_att (6 USHORTs, immediately after rm_att) */
USHORT g_rm_stage;
long   g_rm_rc = -1, g_rm_irq_rc = -1;
static void rb_str(USHORT off, USHORT max, const char *s)
{
   UCHAR *d = rb_lin + off;
   USHORT n = 0;
   if (!max)
      return;
   while (n + 1 < max && s[n]) {
      d[n] = (UCHAR)s[n];
      n++;
   }
   d[n] = 0;
}

static ULONG rb_rd(UCHAR off) { return *(ULONG *)(rb_lin + off); }
static void  rb_wr16(USHORT off, USHORT v) { *(USHORT *)(rb_lin + off) = v; }
static void  rb_wr32(USHORT off, ULONG v) { *(ULONG *)(rb_lin + off) = v; }

/* RM calls take C-ordered argument bytes (first argument first) */
static long rm_call2(ULONG fn, ULONG a, ULONG b)
{
   ULONG buf[2];
   long  rc;
   buf[0] = a; buf[1] = b;
   KernSerialize16BitDD();
   rc = (long)dd_rm_call(fn, buf, 8);
   KernUnserialize16BitDD();
   return rc;
}

static long rm_call2x(ULONG fn, ULONG a, ULONG b, ULONG c)
{
   ULONG buf[3];
   long  rc;
   buf[0] = a; buf[1] = b; buf[2] = c;
   KernSerialize16BitDD();
   rc = (long)dd_rm_call(fn, buf, 12);
   KernUnserialize16BitDD();
   return rc;
}

/* Register the driver and the adapter (PCI network controller) with the Resource Manager. INIT time. */
void rm_register(void)
{
   ULONG buf[5];
   long  rc;

   g_rm_stage = 1;
   if (idc_setup() || drv_find("RESMGR$ ", (USHORT *)(rb_lin + RB_RM_ATT)))
      return;
   g_rm_stage = 2;
   rb_str(RB_NAME,  RB_DESC   - RB_NAME,  "E1000EM.OS2");
   rb_str(RB_DESC,  RB_VEND   - RB_DESC,  "Intel PRO/1000 NDIS MAC driver");
   rb_str(RB_VEND,  RB_ADESC  - RB_VEND,  "psmedley");
   rb_str(RB_ADESC, RB_RM_ATT - RB_ADESC, hw_match(g_pci_ven, g_pci_dev));
   rb_wr32(RB_DRV + 0, rb_far + RB_NAME);             /* DrvrName     */
   rb_wr32(RB_DRV + 4, rb_far + RB_DESC);             /* DrvrDescript */
   rb_wr32(RB_DRV + 8, rb_far + RB_VEND);             /* VendorName   */
   rb_lin[RB_DRV + 12] = 0;                           /* MajorVer     */
   rb_lin[RB_DRV + 13] = 1;                           /* MinorVer     */
   rb_wr16(RB_DRV + 14, 2026);                        /* Date: year, month, day */
   rb_lin[RB_DRV + 16] = 12;
   rb_lin[RB_DRV + 17] = 1;
   rb_wr16(RB_DRV + 18, 0);                           /* DrvrFlags  DRF_STATIC  */
   rb_wr16(RB_DRV + 20, 4);                           /* DrvrType   DRT_NETWORK */
   rb_wr16(RB_DRV + 22, 0);                           /* DrvrSubType            */
   rb_wr32(RB_DRV + 24, 0);                           /* DrvrCallback           */
   rc = rm_call2(2, rb_far + RB_DRV, rb_far + RB_HDRV);          /* RMCreateDriver(pDriver, &hDriver) */
   g_rm_rc = rc;
   if (rc)
      return;
   g_rm_stage = 3;
   rb_wr32(RB_ADJ + 0, 0);                            /* ADJUNCT: pNextAdj, AdjLength, AdjType, Adapter_Number */
   rb_wr16(RB_ADJ + 4, 10);
   rb_wr16(RB_ADJ + 6, 2);                            /* ADJ_ADAPTER_NUMBER */
   rb_wr16(RB_ADJ + 8, g_adapt_sel);
   rb_wr32(RB_ADS + 0, rb_far + RB_ADESC);            /* AdaptDescriptName */
   rb_wr16(RB_ADS + 4, 0);                            /* AdaptFlags: AS_NO16MB_ADDRESS_LIMIT */
   rb_wr16(RB_ADS + 6, 2);                            /* BaseType AS_BASE_NETWORK */
   rb_wr16(RB_ADS + 8, 0);                            /* SubType  AS_SUB_ETHERNET */
   rb_wr16(RB_ADS + 10, 0);                           /* InterfaceType */
   rb_wr16(RB_ADS + 12, 4);                           /* HostBusType AS_HOSTBUS_PCI */
   rb_wr16(RB_ADS + 14, 0x30);                        /* HostBusWidth 32 bit */
   rb_wr32(RB_ADS + 16, rb_far + RB_ADJ);             /* pAdjunctList */
   rb_wr32(RB_ADS + 20, 0);
   rb_wr32(RB_AHRES, 0);                              /* no resources yet: the interrupt is added once it is hooked */
   /* RMCreateAdapter(hDriver, &hAdapter, pAdapter, hDevice, pAhResources) */
   buf[0] = rb_rd(RB_HDRV);
   buf[1] = rb_far + RB_HADP;
   buf[2] = rb_far + RB_ADS;
   buf[3] = 0;
   buf[4] = rb_far + RB_AHRES;
   KernSerialize16BitDD();
   rc = (long)dd_rm_call(4, buf, 20);
   KernUnserialize16BitDD();
   g_rm_rc = rc;
   if (rc)
      return;
   g_rm_stage = 4;
}

/* Add the interrupt we hooked (legacy line with its PCI pin, or the MSI vector) to the adapter's RM resources. */
void rm_irq_register(UCHAR level, UCHAR shared)
{
   USHORT i;
   long   rc;

   if (g_rm_stage < 4)
      return;
   for (i = 0; i < 20; i += 4)
      rb_wr32(RB_RES + i, 0);
   rb_wr32(RB_RES + 0, 2);                            /* RS_TYPE_IRQ */
   rb_wr16(RB_RES + 4, level);                        /* IRQLevel    */
   rb_wr16(RB_RES + 6, g_msi ? 0 : g_pci_pin);        /* PCIIrqPin (1 = INTA ...), 0 for MSI */
   rb_wr16(RB_RES + 8, shared ? 4 : 1);               /* RS_IRQ_SHARED / RS_IRQ_EXCLUSIVE */
   rb_wr32(RB_HRES, 0);
   rc = rm_call2x(8, rb_rd(RB_HDRV), rb_far + RB_HRES, rb_far + RB_RES);   /* RMAllocResource(hDriver, &hRes, pRes) */
   g_rm_irq_rc = rc;
   if (rc)
      return;
   {                                                   /* RMModifyResources(hDriver, hAdapter, RM_MODIFY_ADD, hRes) */
      UCHAR a[16];
      ULONG v;
      USHORT k;

      for (k = 0; k < 16; k++)
         a[k] = 0;
      v = rb_rd(RB_HDRV);   for (k = 0; k < 4; k++) a[k]     = (UCHAR)(v >> (8 * k));
      v = rb_rd(RB_HADP);   for (k = 0; k < 4; k++) a[4 + k] = (UCHAR)(v >> (8 * k));
      v = rb_rd(RB_HRES);   for (k = 0; k < 4; k++) a[10 + k] = (UCHAR)(v >> (8 * k));
      KernSerialize16BitDD();
      rc = (long)dd_rm_call(0x1B, a, 14);
      KernUnserialize16BitDD();
      g_rm_irq_rc = rc;
   }
}

/* The PSD is cdecl but does not preserve ebx/esi/edi (and its stack handling is not trusted): save every register and the stack pointer
 * in globals around the call and restore them after it. Serialised by KernSerialize16BitDD / single bring-up thread. */
ULONG g_psd_esp, g_psd_ret, g_msi_cnt, g_psd_req[2];
USHORT g_msi_addr[4];
UCHAR g_msi_v;
extern int psd_call3(ULONG fn, void *a, void *b, void *c);
#pragma aux psd_call3 = "pushad" "mov g_psd_esp,esp" "push ecx" "push ebx" "push edx" "call eax" "mov esp,g_psd_esp" "mov g_psd_ret,eax" "popad" "mov eax,g_psd_ret" parm [eax] [edx] [ebx] [ecx] value [eax] modify [eax ebx ecx edx esi edi];
extern int psd_call1(ULONG fn, void *a);
#pragma aux psd_call1 = "pushad" "mov g_psd_esp,esp" "push edx" "call eax" "mov esp,g_psd_esp" "mov g_psd_ret,eax" "popad" "mov eax,g_psd_ret" parm [eax] [edx] value [eax] modify [eax ebx ecx edx esi edi];
static UCHAR g_psd_ver[0x24];

void msi_init(void)
{
   g_psd_attach_rc = (USHORT)(idc_setup() || drv_find("ACPICA$ ", (USHORT *)(rb_lin + RB_PSD_ATT)));
}

static int msi_alloc(UCHAR *irq)
{
   ULONG  tbl;
   int    rc;

   g_msi_cnt = 1; g_msi_v = 0;
   g_msi_stage = 1;
   if (g_psd_attach_rc)
      return -1;
   if (!g_psd_tbl) {
      KernSerialize16BitDD();
      tbl = dd_psd_call();
      KernUnserialize16BitDD();
      g_msi_stage = 2;
      if (!tbl || *(ULONG *)tbl != 0x8CUL)
         return -2;
      g_psd_req[0] = 0x8DUL;
      g_psd_req[1] = (ULONG)(void *)g_psd_ver;
      psd_call1(*(ULONG *)(tbl + 0x84), g_psd_req);
      g_psd_tbl = tbl;
   }
   g_msi_stage = 3;
   g_msi_addr[0] = 0;
   g_msi_addr[1] = (USHORT)(g_pci_bdf >> 8);
   g_msi_addr[2] = (USHORT)((g_pci_bdf >> 3) & 0x1F);
   g_msi_addr[3] = (USHORT)(g_pci_bdf & 7);
   rc = psd_call3(*(ULONG *)(g_psd_tbl + 4), g_msi_addr, &g_msi_cnt, &g_msi_v);
   g_msi_rc = rc;
   if (rc || !g_msi_v)
      return -3;
   *irq = g_msi_v;
   g_msi_stage = 4;
   return 0;
}

int irq_hook(int allow_msi)
{
   USHORT rc;
   UCHAR  mv = 0;

   if (g_irq_hooked)
      return 0;
   if (g_irq_force)                             /* PROTOCOL.INI IRQ = n */
      g_pci_irq = g_irq_force;
   else if (allow_msi && !g_nomsi && msi_alloc(&mv) == 0) {
      KernSerialize16BitDD();
      rc = dd_dh_setirq(dd_irq_offset(), mv, 0);
      KernUnserialize16BitDD();
      if (rc == 0) {
         g_msi = 1;
         g_pci_irq = g_msi_irq = mv;
         g_irq_hooked = 1;
         rm_irq_register(mv, 0);
         return 0;
      }
      /* The PSD has switched the function to MSI; without a handler for the vector go back to INTx */
      g_msi_stage = 5;
      {
         USHORT cap = pci_find_cap(0x05);

         if (cap)
            pci_cfg_wr16((USHORT)(cap + 2), (USHORT)(pci_cfg_rd16((USHORT)(cap + 2)) & ~1));
         pci_cfg_wr16(0x04, (USHORT)(pci_cfg_rd16(0x04) & ~PCI_CMD_INTXDIS));
      }
   }
   if (g_pci_irq == 0 || g_pci_irq == 0xFF)
      return -1;
   KernSerialize16BitDD();
   rc = dd_dh_setirq(dd_irq_offset(), g_pci_irq, 1);
   KernUnserialize16BitDD();
   if (rc)
      return -2;
   g_irq_hooked = 1;
   rm_irq_register(g_pci_irq, 1);
   return 0;
}

int timer_hook(void)
{
   USHORT rc;

   if (g_tmr_hooked)
      return 0;
   KernSerialize16BitDD();
   rc = dd_dh_settimer(dd_timer_offset());
   KernUnserialize16BitDD();
   g_tmr_hooked = (USHORT)(rc == 0);
   return rc ? -1 : 0;
}

void irq_unhook(void)
{
   KernSerialize16BitDD();
   if (g_tmr_hooked) {
      dd_dh_resettimer(dd_timer_offset());
      g_tmr_hooked = 0;
   }
   if (g_irq_hooked) {
      dd_dh_unsetirq(g_pci_irq);
      g_irq_hooked = 0;
   }
   KernUnserialize16BitDD();
}
