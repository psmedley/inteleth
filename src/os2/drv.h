/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * drv.h - OS/2 services shared by every module of the E1000EM driver, and the contract between the OS/2 plumbing
 * (os2/) and the adapter code (em/).
 */
#ifndef DRV_H
#define DRV_H

#include "os2dd.h"

#define DRV_NAME        "E1000EM"
#define DRV_VERSION     "0.1.2"
#define DRV_NIF         "E1000EM_NIF"
#define DRV_NIF_LC      "e1000em_nif"

typedef union { ULONG l; USHORT w[2]; UCHAR b[4]; } U32;

/* ---- trace, status text (dbg.c) ---------------------------------------------------------------- */
void   tstr(const char *s);
void   th16(USHORT w);
void   th32(ULONG v);
void   tnl(void);
void   dd_err(const char *what, ULONG v);       /* remembered for the status text (LASTERR=) */
void   dd_step(USHORT n);
void   dd_dev_close(USHORT sfn);
void   dd_dev_write(USHORT sfn, ULONG phys, USHORT n);
USHORT dd_dev_read(USHORT sfn, ULONG phys, USHORT n);
extern ULONG       g_last_err;
extern const char *g_last_err_txt;
/* status text output, used by hw_status() and ndis_status() */
void   ps(const char *s);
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

/* ---- PCI, interrupt, timer, context hook (pci.c) ----------------------------------------------- */
#define MAX_ADAPTERS 8
extern USHORT g_nadapt, g_adapt_sel;            /* adapters found; the one used (0-based) */
extern USHORT g_adapt_bdf[MAX_ADAPTERS], g_adapt_dev[MAX_ADAPTERS];
extern USHORT g_pci_bdf, g_pci_ven, g_pci_dev, g_pci_subven, g_pci_subdev;
extern UCHAR  g_pci_rev, g_pci_irq, g_pci_pin, g_irq_force;
extern ULONG  g_bar0;
int    pci_find(void);                          /* fills the table; 0 = at least one adapter     */
void   pci_select(USHORT n);                    /* makes adapter n (0-based) the current one     */
ULONG  pci_cfg_rd32(USHORT reg);
void   pci_cfg_wr32(USHORT reg, ULONG v);
USHORT pci_cfg_rd16(USHORT reg);
void   pci_cfg_wr16(USHORT reg, USHORT v);
USHORT pci_find_cap(UCHAR id);                  /* offset, 0 = none */
void   pci_enable(void);                        /* D0, memory, bus master, INTx on, ASPM off     */
void   pci_disable_dma(void);
int    irq_hook(int allow_msi);
int    timer_hook(void);
void   irq_unhook(void);
int    hook_init(void);
void   hook_arm(void);
extern USHORT g_irq_hooked, g_tmr_hooked;
extern ULONG  g_irq_count, g_irq_spurious, g_hook_runs, g_tmr_ticks, g_tmr_found, g_hook_armfail;
extern UCHAR  g_msi, g_nomsi, g_norm;
extern USHORT g_msi_stage, g_psd_attach_rc;
extern long   g_msi_rc, g_rm_rc, g_rm_irq_rc;
extern USHORT g_rm_stage;
void   msi_init(void);
void   rm_register(void);

/* ---- memory (mem.c) ---------------------------------------------------------------------------- */
typedef struct { UCHAR *va; ULONG phys; } DMA;

#define RXP_BLOCKS   12                         /* 64 KB blocks, one GDT selector each              */
#define RXP_PERBLK   31
#define RXP_N        (RXP_BLOCKS * RXP_PERBLK)  /* = RXP_N in ndis16.asm                            */
#define RXP_SIZE     2048

#define TX_BLOCKS    8
#define TX_PERBLK    32
#define TX_MAX       (TX_BLOCKS * TX_PERBLK)
#define TX_BUFSZ     2048

int    mem_init(void);                          /* INIT: selectors, receive pool, transmit buffers  */
void  *phys_ioremap(ULONG phys, ULONG size);
void   phys_iounmap(void *va);
extern DMA    g_rings;                          /* 8 KB, page aligned: transmit ring, receive ring  */
extern DMA    g_txblk[TX_BLOCKS];
extern USHORT g_ntxblk;
extern DMA    g_rxblk[RXP_BLOCKS];
extern USHORT g_rxblk_sel[RXP_BLOCKS];
extern USHORT g_nrxblk;
extern USHORT g_scr_tx_sel;                     /* scratch selector for physical transmit blocks    */

/* ---- NDIS (ndis.c) ----------------------------------------------------------------------------- */
extern USHORT g_init_done;                      /* INIT is over: ignore the helper device */
extern USHORT g_lannum;
extern UCHAR  g_cfgmac;                         /* NETADDRESS given in PROTOCOL.INI                 */
extern UCHAR  g_mymac[6];
extern USHORT g_cfg_adapter, g_cfg_speed, g_cfg_duplex, g_cfg_fc;
void   ndis_setup_16(USHORT data16_sel, USHORT off_ndis16);
void   ndis_set_irq(UCHAR irq);
void   ndis_set_speed(ULONG bps);
void   ndis_set_registered(USHORT ok);
void   ndis_set_mac(const UCHAR *perm, const UCHAR *curr);
void   ndis_pi_flush(void);
void   ndis_status(void);
/* Receive buffers. Get is only called under the service lock; free from anywhere. */
int    ndis_rx_get(USHORT *h);                  /* 0 = got one                                      */
void   ndis_rx_free(USHORT h);
void   ndis_rx_nobuf(void);
void   ndis_rx_err(ULONG crc, ULONG hw, ULONG nobuf);
ULONG  ndis_rx_phys(USHORT h);
UCHAR *ndis_rx_va(USHORT h);
void   ndis_rx_put(USHORT h, USHORT len);       /* queue a received frame for the protocol          */
void   ndis_deliver(void);                      /* hand queued frames up; IndicationComplete        */
/* What the protocol asked for; read by hw_filter() under the service lock */
extern UCHAR  g_want_promisc, g_want_bcast, g_want_direct;
USHORT ndis_mc_list(UCHAR *out);                /* packed 6-byte addresses, returns the count       */

/* ---- the adapter (em/em_main.c) ---------------------------------------------------------------- */
const char *hw_match(USHORT ven, USHORT dev);   /* the adapter's name, NULL = not one of ours       */
extern USHORT g_hw_ready, g_hw_failed, g_hw_state;
extern ULONG  g_link_speed;                     /* 0 = no link, else 10 / 100 / 1000                */
int    hw_up(void);                             /* CMD_INITCOMPLETE, task time: may block           */
void   hw_shutdown(void);
int    hw_irq(void);                            /* INTERRUPT TIME: 1 = ours (adapter now masked)    */
void   hw_service(void);                        /* context hook, under the service lock             */
void   hw_unmask(void);
void   hw_tick(void);                           /* note a one-second tick for the next hw_service   */
void   hw_request_reset(const char *why);
void   hw_filter_dirty(void);
void   hw_addr_dirty(void);
/* Transmit: called between hw_tx_lock and hw_tx_unlock (interrupts off). */
#define HW_TX_REENTRY 0x8000
USHORT hw_tx_lock(void);                        /* flags; HW_TX_REENTRY set: not taken, back off   */
void   hw_tx_unlock(USHORT fl);
int    hw_tx_slot(USHORT len, UCHAR **buf);     /* 0 = *buf is valid, -1 = no link, -2 = ring full  */
void   hw_tx_commit(USHORT len);
void   hw_status(void);
ULONG  hw_reg_read(ULONG off);

/* ---- entered from rt32.asm --------------------------------------------------------------------- */
USHORT __cdecl dd_irq_c(void);
void   __cdecl dd_hook_c(void);
void   __cdecl dd_timer_c(void);

#endif
