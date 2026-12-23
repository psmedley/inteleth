/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * mem.c - flat 32-bit DMA memory and physical MMIO mapping (OS/2 KEE).
 *
 * Everything the adapter reads or writes is allocated once, at INIT: the descriptor rings, transmit buffers, and the
 * receive buffers. Receive buffers are written by the adapter and read by the 16-bit protocol stack without a copy, so
 * every 64 KB block of them is physically contiguous and has a GDT selector of its own.
 */
#include "drv.h"

#define BLK_SZ 0x10000UL

DMA    g_rings;
DMA    g_txblk[TX_BLOCKS];
USHORT g_ntxblk;
DMA    g_rxblk[RXP_BLOCKS];
USHORT g_rxblk_sel[RXP_BLOCKS];
USHORT g_nrxblk;
USHORT g_scr_tx_sel;

/* Fixed, physically contiguous memory. high = the linear address may be above 512 MB. */
static int dma_alloc(ULONG size, int high, DMA *d)
{
   void          *va  = NULL;
   short          sel = 0;
   ULONG          flags = KEE_VMA_FIXED | KEE_VMA_CONTIG | (high ? KEE_VMA_USEHIGHMEM : 0UL);
   KEEVMPageList  pl;
   unsigned long  n = 0;
   APIRET         rc;

   rc = KernVMAlloc(size, flags, &va, (void **)-1, &sel);
   if (rc == 87 && high)                        /* kernel without EARLYMEMINIT / high memory support */
      rc = KernVMAlloc(size, flags & ~KEE_VMA_USEHIGHMEM, &va, (void **)-1, &sel);
   if (rc != 0 || !va)
      return -1;
   if (KernLinToPageList(va, 4096UL, &pl, &n) != 0) {
      KernVMFree(va);
      return -2;
   }
   d->va   = (UCHAR *)va;
   d->phys = pl.addr;
   os_memset(va, 0, size);
   return 0;
}

int mem_init(void)
{
   USHORT i;

   if (!g_init16 || rt_dh_alloc_gdt16(RXP_BLOCKS + 1))
      return -1;
   g_scr_tx_sel = g_init16->gdt_sels[RXP_BLOCKS];
   if (dma_alloc(8192UL, 1, &g_rings))
      return -2;
   for (i = 0; i < TX_BLOCKS; i++)
      if (dma_alloc(BLK_SZ, 1, &g_txblk[g_ntxblk]) == 0)
         g_ntxblk++;
   for (i = 0; i < RXP_BLOCKS; i++) {
      DMA d;

      if (dma_alloc(BLK_SZ, 0, &d))             /* low linear memory: 16-bit code reads it */
         break;
      if (rt_dh_lin_to_gdt(g_init16->gdt_sels[i], (ULONG)d.va, (ULONG)RXP_PERBLK * RXP_SIZE)) {
         KernVMFree(d.va);
         break;
      }
      g_rxblk[g_nrxblk]     = d;
      g_rxblk_sel[g_nrxblk] = g_init16->gdt_sels[i];
      g_nrxblk++;
   }
   return (g_ntxblk && g_nrxblk) ? 0 : -3;
}

void *phys_ioremap(ULONG phys, ULONG size)
{
   ULONG off  = phys & 0xFFFUL;
   ULONG base = phys & ~0xFFFUL;
   ULONG len  = (size + off + 0xFFFUL) & ~0xFFFUL;
   void *va   = NULL;
   short sel  = 0;

   if (!len)
      len = 4096UL;
   if (KernVMAlloc(len, KEE_VMA_PHYS, &va, (void **)&base, &sel) != 0 || !va)
      return NULL;
   return (void *)((UCHAR *)va + off);
}

void phys_iounmap(void *va)
{
   if (va)
      KernVMFree((void *)(((ULONG)va) & ~0xFFFUL));
}
