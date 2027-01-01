/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * drv.h - the contract between the modules of the MAC32 build: the stack side (os2/mac32.c), the driver shell
 * (os2/shell.c, on PROTMAN's services), status and trace (os2/dbg.c), time (os2/time.c) and the adapter (em/).
 */
#ifndef DRV_H
#define DRV_H

#include "os2dd.h"

#define DRV_NAME        "E1KEM32"
#define DRV_VERSION     "0.4.0"

/* ---- trace, status text (dbg.c) ---------------------------------------------------------------- */
void   tstr(const char *s);                     /* COM1 */
void   dd_err(const char *what, ULONG v);       /* COM1, the stack's log, and LASTERR= in the status text */
void   dd_step(USHORT n);                       /* [Snn] on COM1 */
void   dd_dev_close(USHORT sfn);
void   dd_dev_write(USHORT sfn, ULONG phys, USHORT n);
USHORT dd_dev_read(USHORT sfn, ULONG phys, USHORT n);
extern ULONG       g_last_err;
extern const char *g_last_err_txt;
void   ps(const char *s);                       /* status text output, for hw_status() and stk_status() */
void   ph(ULONG v, USHORT digits);
void   pd(ULONG v);
void   nl(void);

/* ---- time (time.c) ----------------------------------------------------------------------------- */
ULONG  dd_ms(void);
void   dd_msleep(USHORT ms);                    /* task time only: blocks */
void   os_udelay(ULONG us);                     /* spins */
void   os_mdelay(ULONG ms);                     /* blocks while g_can_sleep, else spins */
void   time_calibrate(void);                    /* task time, interrupts on */
extern USHORT g_can_sleep;
extern ULONG  g_tsc_mhz;

/* ---- driver shell (shell.c) -------------------------------------------------------------------- */
#define MAX_ADAPTERS 8
extern USHORT g_nadapt, g_adapt_sel;            /* adapters found; the one used (0-based) */
extern USHORT g_adapt_bdf[MAX_ADAPTERS], g_adapt_dev[MAX_ADAPTERS];
extern USHORT g_pci_bdf, g_pci_ven, g_pci_dev, g_pci_subven, g_pci_subdev;
extern UCHAR  g_pci_rev, g_pci_irq;
extern ULONG  g_bar0;
int    pci_find(void);                          /* fills the table; 0 = at least one adapter */
void   pci_select(USHORT n);
/* PCI configuration goes through OEMHLP$: task time only, never under the card's lock */
ULONG  pci_cfg_rd32(USHORT reg);
void   pci_cfg_wr32(USHORT reg, ULONG v);
USHORT pci_cfg_rd16(USHORT reg);
void   pci_cfg_wr16(USHORT reg, USHORT v);
USHORT pci_find_cap(UCHAR id);                  /* offset, 0 = none */
void   pci_enable(void);                        /* D0, memory, bus master, INTx on, ASPM off */
void   pci_disable_dma(void);
int    lock_segments(void);                     /* 0 = the 32-bit objects are locked in memory */
extern ULONG g_cs32_start, g_cs32_len, g_ds32_start, g_ds32_len;

/* The card's one lock: interrupts off and a KEE spinlock. Not recursive. Never held across a call into the stack. */
void   card_lock_init(void);
ULONG  card_lock(void);
void   card_unlock(ULONG fl);

typedef struct { UCHAR *va; ULONG phys; } DMA;

#define BUFSZ        2048
#define BUFS_PERBLK  32                         /* per 64 KB block */
#define RX_BLOCKS    8
#define TX_BLOCKS    8
#define TX_PERBLK    BUFS_PERBLK
#define TX_BUFSZ     BUFSZ

int    mem_init(void);
void   mem_free(void);
void  *phys_ioremap(ULONG phys, ULONG size);
void   phys_iounmap(void *va, ULONG phys, ULONG size);
void  *xfer_map(ULONG phys, ULONG size);        /* a READ or WRITE buffer: on KEE, so it also works after a failed start */
void   xfer_unmap(void *va);
extern DMA    g_rings;                          /* 8 KB, page aligned: transmit ring, receive ring */
extern DMA    g_txblk[TX_BLOCKS], g_rxblk[RX_BLOCKS];
extern USHORT g_ntxblk, g_nrxblk;

/* ---- the stack side (mac32.c) ------------------------------------------------------------------ */
extern UCHAR  g_cfgmac;                         /* NETADDRESS given */
extern UCHAR  g_mymac[6];                       /* the address in use */
extern USHORT g_cfg_adapter, g_cfg_speed, g_cfg_duplex, g_cfg_fc, g_cfg_irq, g_cfg_msi;
void   stk_set_mac(const UCHAR *perm, const UCHAR *curr);
void   stk_log(const char *what, ULONG v);
int    irq_hook(void);
int    timer_hook(void);
int    hook_init(void);
void   irq_unhook(void);
void   hook_arm(void);                          /* any time */
/* from the defer only, the card's lock released */
void   stk_rx(const UCHAR *frame, USHORT len);  /* filter, copy into a stack buffer, queue */
void   stk_rx_err(ULONG crc, ULONG hw, ULONG nobuf);
void   stk_deliver(void);                       /* once, at the end of a pass of at most RX_RING_MAX frames */
void   stk_filter_read(void);                   /* the stack's filter and multicast list into the copies below */
extern UCHAR  g_want_promisc, g_want_allmulti;
USHORT stk_mc_list(UCHAR *out);                 /* packed 6-byte addresses, returns the count (at most MC_MAX) */
#define MC_MAX       32
void   stk_status(void);
extern USHORT g_irq_hooked, g_tmr_hooked;
extern UCHAR  g_msi;                            /* the interrupt is an MSI */
extern ULONG  g_irq_count, g_irq_spurious, g_hook_runs, g_tmr_ticks, g_tmr_found;

/* ---- the adapter (em/em_main.c) ---------------------------------------------------------------- */
#define RX_BATCH     16                         /* frames after which the buffers go back to the adapter */
const char *hw_match(USHORT ven, USHORT dev);   /* the adapter's name, NULL = not one of ours */
USHORT hw_id(USHORT i);                         /* the i-th device id, 0 = end */
extern USHORT g_hw_ready, g_hw_failed, g_hw_state;
extern ULONG  g_link_speed;                     /* 0 = no link, else 10 / 100 / 1000 */
int    hw_taken(void);                          /* 1 = the selected adapter runs already, with rings like ours; only looks */
int    hw_up(void);                             /* INITCOMPLETE, task time: may block */
void   hw_shutdown(void);
int    hw_irq(void);                            /* INTERRUPT TIME: 1 = ours (adapter now masked) */
int    hw_service(void);                        /* the defer: 1 = more is waiting, run again with the card masked */
void   hw_unmask(void);                         /* card's lock held */
void   hw_mask(void);                           /* task time, lock not held; the end of the defer unmasks */
int    hw_msi_ok(void);                         /* 1 = this adapter's MSI may be used */
void   hw_tick(void);                           /* note a one-second tick for the next hw_service */
void   hw_request_reset(const char *why);
void   hw_filter_dirty(void);
void   hw_addr_dirty(void);
/* Transmit: with the card's lock held. */
int    hw_tx_slot(USHORT len, UCHAR **buf);     /* 0 = *buf is valid, -1 = no link, -2 = no room */
void   hw_tx_commit(USHORT len);
void   hw_tx_want_room(void);                   /* after -2: the defer will find hw_tx_room() */
int    hw_tx_room(void);                        /* 1 = there was a -2 and there is room again (or no link): once */
int    hw_tx_waiting(void);
void   hw_status(void);
ULONG  hw_reg_read(ULONG off);

#endif
