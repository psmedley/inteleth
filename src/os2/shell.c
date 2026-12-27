/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * shell.c - what the adapter code needs from OS/2, on the services PROTMAN offers a MAC32 driver (struct mac32_svc):
 * PCI configuration, DMA memory, register mapping. And the card's lock, on KEE.
 */
#include "mac32.h"
#include "drv.h"

#define M     (&mac32_card)
#define SVC   (mac32_card.svc)

#define PCI_CMD_IO      0x0001
#define PCI_CMD_MEM     0x0002
#define PCI_CMD_MASTER  0x0004
#define PCI_CMD_INTXDIS 0x0400
#define PCI_CAP_PM      0x01
#define PCI_CAP_EXP     0x10

/* ---- the card's lock ------------------------------------------------------------------------------ */
static KEESpinLock g_lock;

void card_lock_init(void) { KernAllocSpinLock(&g_lock); }

ULONG card_lock(void)
{
   ULONG fl = rt_cli_save();

   KernAcquireSpinLock(&g_lock);
   return fl;
}

void card_unlock(ULONG fl)
{
   KernReleaseSpinLock(&g_lock);
   rt_flags_restore(fl);
}

/* ---- PCI configuration ----------------------------------------------------------------------------- */
USHORT g_nadapt, g_adapt_sel;
USHORT g_adapt_bdf[MAX_ADAPTERS], g_adapt_dev[MAX_ADAPTERS];
USHORT g_pci_bdf;
USHORT g_pci_ven, g_pci_dev, g_pci_subven, g_pci_subdev;
UCHAR  g_pci_rev, g_pci_irq;
ULONG  g_bar0;

static ULONG cfg_rd(USHORT reg, unsigned size)
{
   uint32_t v = 0;

   if (SVC->pci_read(M, g_pci_bdf, reg, size, &v) != 0)
      return 0xFFFFFFFFUL;
   return v;
}

ULONG  pci_cfg_rd32(USHORT reg)            { return cfg_rd(reg, 4); }
USHORT pci_cfg_rd16(USHORT reg)            { return (USHORT)cfg_rd(reg, 2); }
void   pci_cfg_wr32(USHORT reg, ULONG v)   { (void)SVC->pci_write(M, g_pci_bdf, reg, 4, v); }
void   pci_cfg_wr16(USHORT reg, USHORT v)  { (void)SVC->pci_write(M, g_pci_bdf, reg, 2, v); }

/* Kept in bus order, as the NDIS driver counts them. */
static void pci_add(USHORT bdf, USHORT dev)
{
   USHORT j;

   for (j = 0; j < g_nadapt && g_adapt_bdf[j] != bdf; j++) ;
   if (j < g_nadapt || g_nadapt >= MAX_ADAPTERS)
      return;
   for (j = g_nadapt++; j > 0 && g_adapt_bdf[j - 1] > bdf; j--) {
      g_adapt_bdf[j] = g_adapt_bdf[j - 1];
      g_adapt_dev[j] = g_adapt_dev[j - 1];
   }
   g_adapt_bdf[j] = bdf;
   g_adapt_dev[j] = dev;
}

/* MAC32 1.1 can walk the bus. With 1.0 ask for each id of ours. */
int pci_find(void)
{
   USHORT   i, id, k;
   uint32_t loc, v;

   if (MAC32_HAS(M, pci_next)) {
      loc = MAC32_PCI_FIRST;
      while (SVC->pci_next(M, &loc, &v) == 0)
         if ((v & 0xFFFF) == 0x8086 && hw_match(0x8086, (USHORT)(v >> 16)))
            pci_add((USHORT)loc, (USHORT)(v >> 16));
   } else
      for (i = 0; (id = hw_id(i)) != 0; i++)
         for (k = 0; k < MAX_ADAPTERS && SVC->pci_find(M, 0x8086, id, k, &loc) == 0; k++)
            pci_add((USHORT)loc, id);
   return g_nadapt ? 0 : -1;
}

void pci_select(USHORT n)
{
   ULONG r;

   if (n >= g_nadapt)
      n = 0;
   g_adapt_sel  = n;
   g_pci_bdf    = g_adapt_bdf[n];
   g_pci_ven    = pci_cfg_rd16(0x00);
   g_pci_dev    = pci_cfg_rd16(0x02);
   g_pci_rev    = (UCHAR)cfg_rd(0x08, 1);
   g_pci_subven = pci_cfg_rd16(0x2C);
   g_pci_subdev = pci_cfg_rd16(0x2E);
   g_pci_irq    = (UCHAR)cfg_rd(0x3C, 1);
   r            = pci_cfg_rd32(0x10);
   g_bar0       = r & 0xFFFFFFF0UL;
   if ((r & 0x06) == 0x04 && pci_cfg_rd32(0x14) != 0UL) {
      dd_err("BAR0 is above 4 GB, not reachable", pci_cfg_rd32(0x14));
      g_bar0 = 0;
   }
}

USHORT pci_find_cap(UCHAR id)
{
   USHORT cap, guard = 0, c;

   if (!(pci_cfg_rd16(0x06) & 0x0010))
      return 0;
   cap = (USHORT)(cfg_rd(0x34, 1) & 0xFC);
   while (cap && guard++ < 48) {
      c = pci_cfg_rd16(cap);
      if ((c & 0xFF) == id)
         return cap;
      cap = (USHORT)((c >> 8) & 0xFC);
   }
   return 0;
}

void pci_enable(void)
{
   USHORT cmd, cap;

   cap = pci_find_cap(PCI_CAP_PM);
   if (cap && (pci_cfg_rd16((USHORT)(cap + 4)) & 3)) {
      ULONG  save[6], intl = pci_cfg_rd32(0x3C);  /* BARs and the interrupt line may be lost on D3 -> D0 */
      USHORT i;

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

/* ---- memory -------------------------------------------------------------------------------------------- */
#define BLK_SZ 0x10000UL
#define RING_SZ 8192UL

DMA    g_rings;
DMA    g_txblk[TX_BLOCKS], g_rxblk[RX_BLOCKS];
USHORT g_ntxblk, g_nrxblk;

/* The rings must be aligned, and on some chips no buffer may cross a 64 KB boundary: both hold for page aligned memory,
 * which is what mac32.h promises since 1.1; checked, for a PROTMAN of 1.0. */
static int dma_get(ULONG size, DMA *d)
{
   uint32_t ph = 0;
   void    *p  = SVC->dma_alloc(M, size, 0, &ph);

   if (!p)
      return -1;
   if (ph & 0xFFF) {
      dd_err("dma_alloc: not page aligned", ph);
      SVC->dma_free(M, p, size);
      return -1;
   }
   d->va   = (UCHAR *)p;
   d->phys = ph;
   os_memset(p, 0, size);
   return 0;
}

int mem_init(void)
{
   if (dma_get(RING_SZ, &g_rings))
      return -1;
   while (g_ntxblk < TX_BLOCKS && dma_get(BLK_SZ, &g_txblk[g_ntxblk]) == 0)
      g_ntxblk++;
   while (g_nrxblk < RX_BLOCKS && dma_get(BLK_SZ, &g_rxblk[g_nrxblk]) == 0)
      g_nrxblk++;
   return (g_ntxblk && g_nrxblk) ? 0 : -1;
}

void mem_free(void)
{
   while (g_ntxblk) {
      g_ntxblk--;
      SVC->dma_free(M, g_txblk[g_ntxblk].va, BLK_SZ);
   }
   while (g_nrxblk) {
      g_nrxblk--;
      SVC->dma_free(M, g_rxblk[g_nrxblk].va, BLK_SZ);
   }
   if (g_rings.va)
      SVC->dma_free(M, g_rings.va, RING_SZ);
   g_rings.va = NULL;
}

/* Whole pages: only since 1.1 mac32.h says what mmio_map does with an address inside a page. */
#define PG_SPAN(phys, size)  (((size) + ((phys) & 0xFFFUL) + 0xFFFUL) & ~0xFFFUL)

void *phys_ioremap(ULONG phys, ULONG size)
{
   void *va = SVC->mmio_map(M, phys & ~0xFFFUL, PG_SPAN(phys, size));

   return va ? (void *)((UCHAR *)va + (phys & 0xFFFUL)) : NULL;
}

void phys_iounmap(void *va, ULONG phys, ULONG size)
{
   if (va)
      SVC->mmio_unmap(M, (UCHAR *)va - (phys & 0xFFFUL), PG_SPAN(phys, size));
}

/* After a mac32_init that failed only svc->log and ini_get may be used, but the status text must still be readable. */
void *xfer_map(ULONG phys, ULONG size)
{
   ULONG base = phys & ~0xFFFUL;
   void *va   = NULL;
   short sel  = 0;

   if (KernVMAlloc(PG_SPAN(phys, size), KEE_VMA_PHYS, &va, (void **)&base, &sel) != 0 || !va)
      return NULL;
   return (void *)((UCHAR *)va + (phys & 0xFFFUL));
}

void xfer_unmap(void *va)
{
   if (va)
      KernVMFree((void *)((ULONG)va & ~0xFFFUL));
}

/* ---- the 32-bit objects stay in memory -------------------------------------------------------------------
 * They must be, and mac32.h leaves open whether every loader sees to it; locking them here does no harm, it says. */
extern UCHAR _seg_code_begin[], _seg_code_end[], _seg_data_begin[], _seg_data_end[];
#pragma aux _seg_code_begin "*"
#pragma aux _seg_code_end   "*"
#pragma aux _seg_data_begin "*"
#pragma aux _seg_data_end   "*"

ULONG g_cs32_start, g_cs32_len, g_ds32_start, g_ds32_len;
static KEEVMLock g_lk_code, g_lk_data;

int lock_segments(void)
{
   g_cs32_start = (ULONG)_seg_code_begin & ~0xFFFUL;    /* the template's code before it is in the same page */
   g_cs32_len   = (((ULONG)_seg_code_end + 0x1000UL) & ~0xFFFUL) - g_cs32_start;
   g_ds32_start = (ULONG)_seg_data_begin & ~0xFFFUL;
   g_ds32_len   = (((ULONG)_seg_data_end + 0x1000UL) & ~0xFFFUL) - g_ds32_start;
   if (KernVMLock(KEE_VML_LONGLOCK, (void *)g_ds32_start, g_ds32_len, &g_lk_data, (KEEVMPageList *)-1, NULL))
      return -1;
   if (KernVMLock(KEE_VML_LONGLOCK, (void *)g_cs32_start, g_cs32_len, &g_lk_code, (KEEVMPageList *)-1, NULL))
      return -2;
   return 0;
}
