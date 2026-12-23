/* SPDX-License-Identifier: BSD-3-Clause */
/* em.h - private to em/: the device table and constants from FreeBSD's if_em.h / if_lem.h. */
#ifndef EM_H
#define EM_H

struct em_id { unsigned short dev; const char *name; };
extern const struct em_id em_ids[];

#define EM_FC_PAUSE_TIME        0x0680
#define EM_TX_PTHRESH           31
#define EM_TX_HTHRESH           1
#define EM_TX_WTHRESH           1
#define EM_82574_RX_PTHRESH     32
#define EM_82574_RX_HTHRESH     4
#define EM_82574_RX_WTHRESH     4
#define EM_RXDCTL_THRESH_MASK   0x003F3F3FUL
#define EM_INTS_DEFAULT         8000
#define EM_INTS_TO_ITR(i)       (1000000000UL / ((i) * 256UL))
#define EM_SMARTSPEED_DOWNSHIFT 3
#define EM_SMARTSPEED_MAX       15
#define TARC_SPEED_MODE_BIT     (1UL << 21)
#define TARC_ERRATA_BIT         (1UL << 26)
#define PCICFG_DESC_RING_STATUS 0xe4
#define FLUSH_DESC_REQUIRED     0x100

/* 82547 half-duplex transmit FIFO workaround (if_lem.h) */
#define EM_FIFO_HDR             0x10
#define EM_82547_PKT_THRESH     0x3e0
#define EM_82547_TX_FIFO_SIZE   0x2800          /* 40 KB packet buffer - 30 KB receive (E1000_PBA_30K) */
#define EM_82547_TX_FIFO_START  (0x1E << 7)     /* first dword of the transmit FIFO: PBA << EM_TX_HEAD_ADDR_SHIFT */

#endif
