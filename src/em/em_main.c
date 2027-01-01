/* SPDX-License-Identifier: BSD-3-Clause AND GPL-2.0-only */
/*
 * em_main.c - Intel PRO/1000 adapters of FreeBSD's em(4) and lem(4) classes: bring-up, descriptor rings, interrupt,
 * link, filters, recovery.
 *
 * Ported from FreeBSD sys/dev/e1000/if_em.c and em_txrx.c (main), with the 82547 and 82544 transmit workarounds of
 * if_lem.c (releng/11.4). Those files are Copyright (c) 2001-2024 Intel Corporation and others, BSD-3-Clause; the
 * licence text is in src/e1000/LICENSE.
 *
 *   lem class: 82542 .. 82547 (PCI, PCI-X, CSA), legacy receive descriptors, INTx only
 *   em class:  82571 .. 82583, 80003ES2LAN, ICH8 .. PCH I219 (PCIe), extended receive descriptors, INTx
 *
 * Who runs where:
 *   hw_up          task time (CMD_INITCOMPLETE), before interrupt, timer and defer exist
 *   hw_service     the defer (task time), one at a time (os2/mac32.c): receive, link, filters, resets
 *   hw_irq         interrupt time: read ICR, mask, leave a note
 *   hw_tx_*        any CPU, from the stack
 * The interrupt mask and the transmit ring are guarded by the card's lock (card_lock). The receive ring and everything that
 * talks to the PHY or the EEPROM belong to hw_service and are not: that code takes milliseconds.
 */
#include "e1000_api.h"
#include "e1000_82571.h"
#include "em.h"
#include "drv.h"

#define EM_CLASS(hw)   ((hw)->mac.type >= e1000_82571)          /* else lem class */
#define BAR0_LEN       0x20000UL
#define RX_RING_MAX    256

USHORT g_hw_ready, g_hw_failed, g_hw_state;
ULONG  g_link_speed;

static struct e1000_hw    g_hw;
static struct e1000_osdep g_os;
static const char        *g_name;

static UCHAR  g_has_manage, g_has_amt, g_pcix_82544;
static USHORT g_duplex, g_smartspeed, g_phy_hang;
static USHORT g_link_up;

/* notes left for hw_service */
static volatile UCHAR g_n_tick, g_n_link, g_n_filter, g_n_addr, g_n_reset;
static const char *g_reset_why = "none";
static ULONG  g_resets, g_link_changes;

/* interrupt */
#define IMS_WANTED (E1000_IMS_RXT0 | E1000_IMS_RXDMT0 | E1000_IMS_RXSEQ | E1000_IMS_LSC | E1000_IMS_RXO)
static volatile UCHAR g_int_off = 1;            /* masked: waiting for hw_unmask */
static ULONG  g_ims;                            /* causes enabled at the last unmask */
static ULONG  g_last_icr, g_rxo;

/* transmit: buffer i belongs to descriptor i */
static struct e1000_tx_desc *g_txd;
static ULONG  g_txd_phys;
static USHORT g_tx_n, g_tx_next, g_tx_clean;
static volatile UCHAR g_tx_on;
static volatile UCHAR g_tx_want;                /* the stack got BUSY and waits for tx_ready */
static ULONG  g_tx_t;                           /* ms: last progress */
static USHORT g_tx_off;                         /* 82544 on PCI-X: offset of the frame in its buffer */
static ULONG  g_tx_wdog;
static USHORT g_fifo_head;                      /* 82547 */
static ULONG  g_fifo_resets, g_fifo_stalls;

/* receive */
static union e1000_rx_desc_extended *g_rxd;
static ULONG  g_rxd_phys;
static USHORT g_rx_n, g_rx_next;
static ULONG  g_rx_err, g_rx_long;

/* ---- identity ----------------------------------------------------------------------------------------------------- */
USHORT hw_id(USHORT i) { return em_ids[i].dev; }

const char *hw_match(USHORT ven, USHORT dev)
{
   const struct em_id *p;

   if (ven == 0x8086)
      for (p = em_ids; p->name; p++)
         if (p->dev == dev)
            return p->name;
   return NULL;
}

/* ---- management firmware ------------------------------------------------------------------------------------------- */
static void get_hw_control(struct e1000_hw *hw)         /* tell the firmware a driver is loaded */
{
   if (hw->mac.type == e1000_82573)
      E1000_WRITE_REG(hw, E1000_SWSM, E1000_READ_REG(hw, E1000_SWSM) | E1000_SWSM_DRV_LOAD);
   else
      E1000_WRITE_REG(hw, E1000_CTRL_EXT, E1000_READ_REG(hw, E1000_CTRL_EXT) | E1000_CTRL_EXT_DRV_LOAD);
}

static void release_hw_control(struct e1000_hw *hw)
{
   if (!g_has_manage)
      return;
   if (hw->mac.type == e1000_82573)
      E1000_WRITE_REG(hw, E1000_SWSM, E1000_READ_REG(hw, E1000_SWSM) & ~E1000_SWSM_DRV_LOAD);
   else
      E1000_WRITE_REG(hw, E1000_CTRL_EXT, E1000_READ_REG(hw, E1000_CTRL_EXT) & ~E1000_CTRL_EXT_DRV_LOAD);
}

static void init_manageability(struct e1000_hw *hw)
{
   if (g_has_manage) {
      u32 manc2h = E1000_READ_REG(hw, E1000_MANC2H);
      u32 manc   = E1000_READ_REG(hw, E1000_MANC);

      manc   &= ~E1000_MANC_ARP_EN;                     /* no hardware interception of ARP */
      manc   |= E1000_MANC_EN_MNG2HOST;
      manc2h |= (1 << 5) | (1 << 6);                    /* ports 623 and 664 to the host too */
      E1000_WRITE_REG(hw, E1000_MANC2H, manc2h);
      E1000_WRITE_REG(hw, E1000_MANC, manc);
   }
}

static void release_manageability(struct e1000_hw *hw)
{
   if (g_has_manage) {
      u32 manc = E1000_READ_REG(hw, E1000_MANC);

      manc |= E1000_MANC_ARP_EN;
      manc &= ~E1000_MANC_EN_MNG2HOST;
      E1000_WRITE_REG(hw, E1000_MANC, manc);
   }
}

/* ---- I219: the descriptor rings must be empty before a reset, or the unit hangs until a PCI reset -------------------- */
static void flush_desc_rings(struct e1000_hw *hw)
{
   struct e1000_tx_desc *txd;
   u32 v, tdlen;

   if (hw->mac.type < e1000_pch_spt || !g_txd)
      return;
   v = E1000_READ_REG(hw, E1000_FEXTNVM11);
   E1000_WRITE_REG(hw, E1000_FEXTNVM11, v | E1000_FEXTNVM11_DISABLE_MULR_FIX);

   tdlen = E1000_READ_REG(hw, E1000_TDLEN(0));
   if (!(pci_cfg_rd16(PCICFG_DESC_RING_STATUS) & FLUSH_DESC_REQUIRED) || !tdlen)
      return;

   /* transmit ring: one dummy descriptor makes the hardware read past the pending ones */
   v = E1000_READ_REG(hw, E1000_TCTL);
   E1000_WRITE_REG(hw, E1000_TCTL, v | E1000_TCTL_EN);
   v = E1000_READ_REG(hw, E1000_TDT(0));
   if (v < g_tx_n) {
      txd = &g_txd[v];
      txd->buffer_addr = (u64)g_txd_phys;
      txd->lower.data  = E1000_TXD_CMD_IFCS | 512;
      txd->upper.data  = 0;
      E1000_WRITE_REG(hw, E1000_TDT(0), (v + 1 == g_tx_n) ? 0 : v + 1);
      usec_delay(250);
   }
   if (!(pci_cfg_rd16(PCICFG_DESC_RING_STATUS) & FLUSH_DESC_REQUIRED))
      return;

   /* receive ring */
   v = E1000_READ_REG(hw, E1000_RCTL);
   E1000_WRITE_REG(hw, E1000_RCTL, v & ~E1000_RCTL_EN);
   E1000_WRITE_FLUSH(hw);
   usec_delay(150);
   tdlen  = E1000_READ_REG(hw, E1000_RXDCTL(0)) & 0xffffc000;
   tdlen |= 0x1F | (1 << 8) | E1000_RXDCTL_THRESH_UNIT_DESC;
   E1000_WRITE_REG(hw, E1000_RXDCTL(0), tdlen);
   E1000_WRITE_REG(hw, E1000_RCTL, v | E1000_RCTL_EN);
   E1000_WRITE_FLUSH(hw);
   usec_delay(150);
   E1000_WRITE_REG(hw, E1000_RCTL, v & ~E1000_RCTL_EN);
}

/* ---- em_reset: packet buffer split, flow control thresholds, global reset, init --------------------------------------- */
static s32 em_reset(struct e1000_hw *hw)
{
   u32 pba;
   s32 rc;

   get_hw_control(hw);

   if (hw->mac.type == e1000_82571 || hw->mac.type == e1000_82572) {
      u16 phy = 0;                                      /* smart power down off: faster link */

      e1000_read_phy_reg(hw, IGP02E1000_PHY_POWER_MGMT, &phy);
      phy &= ~IGP02E1000_PM_SPD;
      e1000_write_phy_reg(hw, IGP02E1000_PHY_POWER_MGMT, phy);
   }

   /* The receive share of the packet buffer, for standard frames; the rest is for transmit */
   switch (hw->mac.type) {
   case e1000_82547:
   case e1000_82547_rev_2:
      pba = E1000_PBA_30K;
      break;
   case e1000_82571:
   case e1000_82572:
   case e1000_80003es2lan:
   case e1000_82574:
   case e1000_82583:
      pba = E1000_PBA_32K;
      break;
   case e1000_82573:
      pba = E1000_PBA_12K;
      break;
   case e1000_ich8lan:
      pba = E1000_PBA_8K;
      break;
   case e1000_ich9lan:
   case e1000_ich10lan:
      pba = E1000_PBA_10K;
      break;
   default:
      pba = (hw->mac.type >= e1000_pchlan) ? E1000_PBA_26K : E1000_PBA_48K;
   }
   E1000_WRITE_REG(hw, E1000_PBA, pba);

   hw->fc.high_water = ((pba & 0xffff) << 10) - 2048;   /* less one frame, rounded up to 1 KB */
   hw->fc.low_water  = hw->fc.high_water - 1500;
   hw->fc.requested_mode = (enum e1000_fc_mode)g_cfg_fc;
   hw->fc.pause_time = (hw->mac.type == e1000_80003es2lan) ? 0xFFFF : EM_FC_PAUSE_TIME;
   hw->fc.send_xon   = true;
   if (hw->mac.type == e1000_pchlan) {                  /* workaround: no transmit flow control */
      if (hw->fc.requested_mode == e1000_fc_full)
         hw->fc.requested_mode = e1000_fc_rx_pause;
      else if (hw->fc.requested_mode == e1000_fc_tx_pause)
         hw->fc.requested_mode = e1000_fc_none;
      hw->fc.pause_time   = 0xFFFF;
      hw->fc.high_water   = 0x5000;
      hw->fc.low_water    = 0x3000;
      hw->fc.refresh_time = 0x1000;
   } else if (hw->mac.type >= e1000_pch2lan) {
      hw->fc.high_water   = 0x5C20;
      hw->fc.low_water    = 0x5048;
      hw->fc.pause_time   = 0xFFFF;
      hw->fc.refresh_time = 0xFFFF;
   }

   flush_desc_rings(hw);
   rc = e1000_reset_hw(hw);
   if (rc != E1000_SUCCESS) {
      dd_err("hardware reset failed", (ULONG)rc);
      return rc;
   }
   E1000_WRITE_REG(hw, E1000_WUFC, 0);
   rc = e1000_init_hw(hw);
   if (rc != E1000_SUCCESS) {
      dd_err("hardware initialization failed", (ULONG)rc);
      return rc;
   }
   E1000_WRITE_REG(hw, E1000_VET, 0x8100);
   e1000_get_phy_info(hw);
   e1000_check_for_link(hw);
   g_phy_hang = 0;
   return E1000_SUCCESS;
}

/* ---- transmit unit ------------------------------------------------------------------------------------------------- */
static void init_tx(struct e1000_hw *hw)
{
   u32    tctl, tarc, tipg, txdctl;
   USHORT i;

   os_memset(g_txd, 0, (ULONG)g_tx_n * sizeof(struct e1000_tx_desc));
   for (i = 0; i < g_tx_n; i++)
      g_txd[i].buffer_addr = (u64)(g_txblk[i / TX_PERBLK].phys + (ULONG)(i % TX_PERBLK) * TX_BUFSZ);
   g_tx_next = g_tx_clean = 0;
   g_fifo_head = 0;

   E1000_WRITE_REG(hw, E1000_TDLEN(0), (u32)g_tx_n * sizeof(struct e1000_tx_desc));
   E1000_WRITE_REG(hw, E1000_TDBAH(0), 0);
   E1000_WRITE_REG(hw, E1000_TDBAL(0), g_txd_phys);
   E1000_WRITE_REG(hw, E1000_TDT(0), 0);
   E1000_WRITE_REG(hw, E1000_TDH(0), 0);

   /* Descriptor write-back policy: every finished descriptor at once, except where errata forbid it */
   txdctl = EM_TX_PTHRESH | (EM_TX_HTHRESH << 8) | (EM_TX_WTHRESH << 16) | E1000_TXDCTL_GRAN;
   if (hw->mac.type <= e1000_82544)
      txdctl = 0;                                       /* 82543 erratum 35, 82544 erratum 20 */
   else if (EM_CLASS(hw))
      txdctl |= (1UL << 22);                            /* COUNT_DESC; on ICH/PCH a required reserved bit */
   E1000_WRITE_REG(hw, E1000_TXDCTL(0), txdctl);

   if (hw->mac.type == e1000_80003es2lan)
      tipg = DEFAULT_82543_TIPG_IPGR1 | (DEFAULT_80003ES2LAN_TIPG_IPGR2 << E1000_TIPG_IPGR2_SHIFT);
   else if (hw->mac.type == e1000_82542)
      tipg = DEFAULT_82542_TIPG_IPGT | (DEFAULT_82542_TIPG_IPGR1 << E1000_TIPG_IPGR1_SHIFT) |
             (DEFAULT_82542_TIPG_IPGR2 << E1000_TIPG_IPGR2_SHIFT);
   else {
      tipg = (hw->phy.media_type == e1000_media_type_fiber || hw->phy.media_type == e1000_media_type_internal_serdes)
             ? DEFAULT_82543_TIPG_IPGT_FIBER : DEFAULT_82543_TIPG_IPGT_COPPER;
      tipg |= (DEFAULT_82543_TIPG_IPGR1 << E1000_TIPG_IPGR1_SHIFT) | (DEFAULT_82543_TIPG_IPGR2 << E1000_TIPG_IPGR2_SHIFT);
   }
   E1000_WRITE_REG(hw, E1000_TIPG, tipg);
   E1000_WRITE_REG(hw, E1000_TIDV, 64);
   if (hw->mac.type >= e1000_82540)
      E1000_WRITE_REG(hw, E1000_TADV, 64);

   tarc = EM_CLASS(hw) ? E1000_READ_REG(hw, E1000_TARC(0)) : 0;
   if (hw->mac.type == e1000_82571 || hw->mac.type == e1000_82572)
      E1000_WRITE_REG(hw, E1000_TARC(0), tarc | TARC_SPEED_MODE_BIT);
   else if (hw->mac.type == e1000_80003es2lan) {
      E1000_WRITE_REG(hw, E1000_TARC(0), tarc | 1);     /* errata: both queues unweighted round robin */
      E1000_WRITE_REG(hw, E1000_TARC(1), E1000_READ_REG(hw, E1000_TARC(1)) | 1);
   } else if (hw->mac.type == e1000_82574)
      E1000_WRITE_REG(hw, E1000_TARC(0), tarc | TARC_ERRATA_BIT);

   tctl  = E1000_READ_REG(hw, E1000_TCTL);
   tctl &= ~E1000_TCTL_CT;
   tctl |= E1000_TCTL_PSP | E1000_TCTL_RTLC | E1000_TCTL_EN | (E1000_COLLISION_THRESHOLD << E1000_CT_SHIFT);
   if (EM_CLASS(hw))
      tctl |= E1000_TCTL_MULR;
   E1000_WRITE_REG(hw, E1000_TCTL, tctl);

   if (hw->mac.type == e1000_pch_spt) {                 /* i218-i219 Specification Update 1.5.4.5 */
      E1000_WRITE_REG(hw, E1000_IOSFPC, E1000_READ_REG(hw, E1000_IOSFPC) | E1000_RCTL_RDMTS_HEX);
      tarc  = E1000_READ_REG(hw, E1000_TARC(0));
      tarc &= ~E1000_TARC0_CB_MULTIQ_3_REQ;
      tarc |= E1000_TARC0_CB_MULTIQ_2_REQ;
      E1000_WRITE_REG(hw, E1000_TARC(0), tarc);
   }
}

/* ---- receive unit -------------------------------------------------------------------------------------------------- */
/* Buffer i belongs to descriptor i: a frame is copied out of it into the stack's buffer.
 * A lem-class (legacy) descriptor is the same size: address first, status in byte 12 */
static void rx_post(USHORT i)
{
   g_rxd[i].read.buffer_addr = (u64)(g_rxblk[i / BUFS_PERBLK].phys + (ULONG)(i % BUFS_PERBLK) * BUFSZ);
   g_rxd[i].read.reserved    = 0;                       /* clears DD in either format */
}

static void init_rx(struct e1000_hw *hw)
{
   u32    rctl, v;
   USHORT i;

   rctl = E1000_READ_REG(hw, E1000_RCTL);
   if (hw->mac.type != e1000_82574 && hw->mac.type != e1000_82583)
      E1000_WRITE_REG(hw, E1000_RCTL, rctl & ~E1000_RCTL_EN);

   rctl &= ~(3UL << E1000_RCTL_MO_SHIFT);
   rctl |= E1000_RCTL_EN | E1000_RCTL_BAM | E1000_RCTL_LBM_NO | E1000_RCTL_RDMTS_HALF |
           (hw->mac.mc_filter_type << E1000_RCTL_MO_SHIFT);
   rctl &= ~(E1000_RCTL_SBP | E1000_RCTL_LPE | E1000_RCTL_VFE | E1000_RCTL_BSEX | 0x00000C00UL);
   rctl |= E1000_RCTL_SECRC | E1000_RCTL_SZ_2048;

   if (hw->mac.type >= e1000_82540) {
      E1000_WRITE_REG(hw, E1000_RADV, 64);
      E1000_WRITE_REG(hw, E1000_ITR, EM_INTS_TO_ITR(EM_INTS_DEFAULT));
   }
   E1000_WRITE_REG(hw, E1000_RDTR, hw->mac.type == e1000_82573 ? 0x20 : 0);

   if (EM_CLASS(hw)) {
      v = E1000_READ_REG(hw, E1000_RFCTL) | E1000_RFCTL_EXTEN;
      if (hw->mac.type == e1000_82574) {
         for (i = 0; i < 4; i++)
            E1000_WRITE_REG(hw, E1000_EITR_82574(i), EM_INTS_TO_ITR(EM_INTS_DEFAULT));
         v |= E1000_RFCTL_ACK_DIS;
      }
      E1000_WRITE_REG(hw, E1000_RFCTL, v);
   }
   if (hw->mac.type >= e1000_82543) {                   /* no checksum offload: MAC32 1.0 has no way to use it */
      v = E1000_READ_REG(hw, E1000_RXCSUM);
      E1000_WRITE_REG(hw, E1000_RXCSUM, v & ~(E1000_RXCSUM_IPOFL | E1000_RXCSUM_TUOFL));
   }

   for (i = 0; i < g_rx_n; i++)
      rx_post(i);
   g_rx_next = 0;
   E1000_WRITE_REG(hw, E1000_RDLEN(0), (u32)g_rx_n * 16);
   E1000_WRITE_REG(hw, E1000_RDBAH(0), 0);
   E1000_WRITE_REG(hw, E1000_RDBAL(0), g_rxd_phys);
   E1000_WRITE_REG(hw, E1000_RDH(0), 0);
   E1000_WRITE_REG(hw, E1000_RDT(0), 0);

   if (hw->mac.type == e1000_82574) {
      v  = E1000_READ_REG(hw, E1000_RXDCTL(0)) & ~EM_RXDCTL_THRESH_MASK;
      v |= EM_82574_RX_PTHRESH | (EM_82574_RX_HTHRESH << 8) | (EM_82574_RX_WTHRESH << 16) | E1000_RXDCTL_THRESH_UNIT_DESC;
      E1000_WRITE_REG(hw, E1000_RXDCTL(0), v);
   } else if (hw->mac.type >= e1000_pch2lan)
      e1000_lv_jumbo_workaround_ich8lan(hw, false);

   E1000_WRITE_REG(hw, E1000_RCTL, rctl);
   E1000_WRITE_REG(hw, E1000_RDT(0), g_rx_n - 1);
}

/* ---- receive filter and station address ------------------------------------------------------------------------------ */
static u8 g_mta[MC_MAX * 6];

static void set_filter(struct e1000_hw *hw)
{
   u32    rctl, old_rctl;
   USHORT n;
   int    old = (hw->mac.type == e1000_82542 && hw->revision_id == E1000_REVISION_2);

   if (old) {                                           /* the first chip wants its receiver held in reset for this */
      if (hw->bus.pci_cmd_word & CMD_MEM_WRT_INVALIDATE)
         e1000_pci_clear_mwi(hw);
      E1000_WRITE_REG(hw, E1000_RCTL, E1000_READ_REG(hw, E1000_RCTL) | E1000_RCTL_RST);
      msec_delay(5);
   }
   n = stk_mc_list(g_mta);
   e1000_update_mc_addr_list(hw, g_mta, n);
   old_rctl = E1000_READ_REG(hw, E1000_RCTL);
   rctl     = old_rctl & ~(E1000_RCTL_UPE | E1000_RCTL_MPE | E1000_RCTL_SBP);
   if (g_want_promisc)
      rctl |= E1000_RCTL_UPE | E1000_RCTL_MPE;
   else if (g_want_allmulti)
      rctl |= E1000_RCTL_MPE;
   if (rctl != old_rctl)                                /* a multicast change alone does not disturb the receiver */
      E1000_WRITE_REG(hw, E1000_RCTL, rctl);
   if (old) {
      E1000_WRITE_REG(hw, E1000_RCTL, E1000_READ_REG(hw, E1000_RCTL) & ~E1000_RCTL_RST);
      msec_delay(5);
      if (hw->bus.pci_cmd_word & CMD_MEM_WRT_INVALIDATE)
         e1000_pci_set_mwi(hw);
   }
}

static void set_addr(struct e1000_hw *hw)
{
   rt_movmem(hw->mac.addr, g_mymac, 6);
   e1000_rar_set(hw, hw->mac.addr, 0);
   if (hw->mac.type == e1000_82571) {                   /* RAR[0] can be lost when the other port is reset: keep a copy */
      e1000_set_laa_state_82571(hw, true);
      e1000_rar_set(hw, hw->mac.addr, E1000_RAR_ENTRIES - 1);
   }
}

/* ---- start (em_if_init): used at bring-up and after every reset -------------------------------------------------------- */
static int em_start(struct e1000_hw *hw)
{
   set_addr(hw);
   if (em_reset(hw) != E1000_SUCCESS)
      return -1;
   init_manageability(hw);
   init_tx(hw);
   init_rx(hw);
   set_filter(hw);
   if (hw->mac.ops.clear_hw_cntrs)
      hw->mac.ops.clear_hw_cntrs(hw);
   if (hw->mac.type == e1000_82574) {
      E1000_WRITE_REG(hw, E1000_CTRL_EXT, E1000_READ_REG(hw, E1000_CTRL_EXT) | E1000_CTRL_EXT_PBA_CLR);
      E1000_WRITE_REG(hw, E1000_IVAR, 0);
   }
   if (g_has_manage && g_has_amt)
      get_hw_control(hw);
   return 0;
}

static void tx_reap(void);

/* ---- link (em_if_update_admin_status) ----------------------------------------------------------------------------------- */
static void link_check(struct e1000_hw *hw, int lsc)
{
   int up = 0;

   switch (hw->phy.media_type) {
   case e1000_media_type_copper:
      if (hw->mac.get_link_status) {
         if (lsc && hw->mac.type == e1000_pch_spt)
            msec_delay(50);
         e1000_check_for_link(hw);
         up = !hw->mac.get_link_status;
         if (up)
            e1000_cfg_on_link_up(hw);
      } else
         up = 1;
      break;
   case e1000_media_type_fiber:
      e1000_check_for_link(hw);
      up = (E1000_READ_REG(hw, E1000_STATUS) & E1000_STATUS_LU) != 0;
      break;
   case e1000_media_type_internal_serdes:
      e1000_check_for_link(hw);
      up = hw->mac.serdes_has_link != 0;
      break;
   default:
      break;
   }

   if (up && !g_link_up) {
      u16 speed = 0, duplex = 0;

      e1000_get_speed_and_duplex(hw, &speed, &duplex);
      if (speed != SPEED_1000 && (hw->mac.type == e1000_82571 || hw->mac.type == e1000_82572))
         E1000_WRITE_REG(hw, E1000_TARC(0), E1000_READ_REG(hw, E1000_TARC(0)) & ~TARC_SPEED_MODE_BIT);
      g_duplex     = duplex;
      g_link_speed = speed;
      g_smartspeed = 0;
      g_link_up    = 1;
      g_link_changes++;
      g_tx_t = dd_ms();
      g_tx_on = 1;
   } else if (!up && g_link_up) {
      ULONG  fl = card_lock();
      int    pending;

      g_tx_on = 0;
      tx_reap();                                        /* finished ones are otherwise only collected by the next transmit */
      pending = (g_tx_clean != g_tx_next);
      card_unlock(fl);
      g_link_up    = 0;
      g_link_speed = 0;
      g_link_changes++;
      if (pending)                                      /* frames stuck in the ring: only a reset gets them out */
         hw_request_reset("link lost with transmits pending");
   }
}

/* Workaround for SmartSpeed on 82541 and 82547 (lem_smartspeed): gigabit negotiation over a bad cable */
static void smartspeed(struct e1000_hw *hw)
{
   u16 r;

   if (g_link_up || hw->phy.type != e1000_phy_igp || !hw->mac.autoneg ||
       !(hw->phy.autoneg_advertised & ADVERTISE_1000_FULL))
      return;
   if (g_smartspeed == 0) {
      e1000_read_phy_reg(hw, PHY_1000T_STATUS, &r);     /* a master/slave fault reported twice */
      if (!(r & SR_1000T_MS_CONFIG_FAULT))
         return;
      e1000_read_phy_reg(hw, PHY_1000T_STATUS, &r);
      if (!(r & SR_1000T_MS_CONFIG_FAULT))
         return;
      e1000_read_phy_reg(hw, PHY_1000T_CTRL, &r);
      if (!(r & CR_1000T_MS_ENABLE))
         return;
      r &= ~CR_1000T_MS_ENABLE;
      e1000_write_phy_reg(hw, PHY_1000T_CTRL, r);
      g_smartspeed++;
   } else {
      if (g_smartspeed == EM_SMARTSPEED_DOWNSHIFT) {    /* still no link: perhaps a 2 or 3 pair cable */
         e1000_read_phy_reg(hw, PHY_1000T_CTRL, &r);
         e1000_write_phy_reg(hw, PHY_1000T_CTRL, (u16)(r | CR_1000T_MS_ENABLE));
      } else {
         if (g_smartspeed++ == EM_SMARTSPEED_MAX)
            g_smartspeed = 0;
         return;
      }
      g_smartspeed++;
   }
   if (!e1000_copper_link_autoneg(hw) && !e1000_read_phy_reg(hw, PHY_CONTROL, &r))
      e1000_write_phy_reg(hw, PHY_CONTROL, (u16)(r | MII_CR_AUTO_NEG_EN | MII_CR_RESTART_AUTO_NEG));
}

/* ---- transmit path: the card's lock held ------------------------------------------------------------------------------ */
static void tx_reap(void)
{
   int moved = 0;

   while (g_tx_clean != g_tx_next && (((volatile struct e1000_tx_desc *)g_txd)[g_tx_clean].upper.data & E1000_TXD_STAT_DD)) {
      if (++g_tx_clean == g_tx_n)
         g_tx_clean = 0;
      moved = 1;
   }
   if (moved)
      g_tx_t = dd_ms();
}

/* 82547 in half duplex hangs when a frame wraps around the end of its internal transmit FIFO. Follow the write position;
 * before a frame that would wrap, wait for the FIFO to drain and restart it at the beginning. 0 = go. */
static int fifo_82547(struct e1000_hw *hw, USHORT len)
{
   u32 tctl, plen = ((u32)len + EM_FIFO_HDR + EM_FIFO_HDR - 1) & ~(u32)(EM_FIFO_HDR - 1);

   if (g_duplex != HALF_DUPLEX || plen < EM_82547_PKT_THRESH + (u32)(EM_82547_TX_FIFO_SIZE - g_fifo_head))
      return 0;
   if (E1000_READ_REG(hw, E1000_TDT(0)) != E1000_READ_REG(hw, E1000_TDH(0)) ||
       E1000_READ_REG(hw, E1000_TDFT) != E1000_READ_REG(hw, E1000_TDFH) ||
       E1000_READ_REG(hw, E1000_TDFTS) != E1000_READ_REG(hw, E1000_TDFHS) ||
       E1000_READ_REG(hw, E1000_TDFPC) != 0) {
      g_fifo_stalls++;
      return -1;
   }
   tctl = E1000_READ_REG(hw, E1000_TCTL);
   E1000_WRITE_REG(hw, E1000_TCTL, tctl & ~E1000_TCTL_EN);
   E1000_WRITE_REG(hw, E1000_TDFT, EM_82547_TX_FIFO_START);
   E1000_WRITE_REG(hw, E1000_TDFH, EM_82547_TX_FIFO_START);
   E1000_WRITE_REG(hw, E1000_TDFTS, EM_82547_TX_FIFO_START);
   E1000_WRITE_REG(hw, E1000_TDFHS, EM_82547_TX_FIFO_START);
   E1000_WRITE_REG(hw, E1000_TCTL, tctl);
   E1000_WRITE_FLUSH(hw);
   g_fifo_head = 0;
   g_fifo_resets++;
   return 0;
}

int hw_tx_slot(USHORT len, UCHAR **buf)
{
   USHORT nx;

   if (!g_tx_on)
      return -1;
   nx = (USHORT)(g_tx_next + 1);
   if (nx == g_tx_n)
      nx = 0;
   tx_reap();
   if (nx == g_tx_clean)
      return -2;
   if (len < 60)
      len = 60;
   if (g_hw.mac.type == e1000_82547 && fifo_82547(&g_hw, len))
      return -2;
   g_tx_off = 0;
   if (g_pcix_82544) {                                  /* erratum: some address/length combinations hang the DMA engine */
      USHORT t = (USHORT)(len & 0xF);

      if ((t >= 1 && t <= 4) || (t >= 9 && t <= 12))
         g_tx_off = 4;                                  /* moves (address & 7) + (length & 15) into the safe range */
   }
   *buf = g_txblk[g_tx_next / TX_PERBLK].va + (ULONG)(g_tx_next % TX_PERBLK) * TX_BUFSZ + g_tx_off;
   return 0;
}

void hw_tx_commit(USHORT len)
{
   struct e1000_tx_desc *d = &g_txd[g_tx_next];

   if (len < 60) {
      rt_setmem(g_txblk[g_tx_next / TX_PERBLK].va + (ULONG)(g_tx_next % TX_PERBLK) * TX_BUFSZ + g_tx_off + len, 0,
                (USHORT)(60 - len));
      len = 60;
   }
   d->buffer_addr = (u64)(g_txblk[g_tx_next / TX_PERBLK].phys + (ULONG)(g_tx_next % TX_PERBLK) * TX_BUFSZ + g_tx_off);
   d->upper.data  = 0;
   *(volatile u32 *)&d->lower.data = E1000_TXD_CMD_EOP | E1000_TXD_CMD_IFCS | E1000_TXD_CMD_RS | len;
   if (g_tx_clean == g_tx_next)
      g_tx_t = dd_ms();                                 /* the ring was empty: the watchdog starts now */
   if (++g_tx_next == g_tx_n)
      g_tx_next = 0;
   if (g_hw.mac.type == e1000_82547) {
      g_fifo_head = (USHORT)(g_fifo_head + ((len + EM_FIFO_HDR + EM_FIFO_HDR - 1) & ~(EM_FIFO_HDR - 1)));
      if (g_fifo_head >= EM_82547_TX_FIFO_SIZE)
         g_fifo_head = (USHORT)(g_fifo_head - EM_82547_TX_FIFO_SIZE);
   }
   E1000_WRITE_REG(&g_hw, E1000_TDT(0), g_tx_next);     /* x86 stores are not reordered: the descriptor is visible first */
}

/* No room: ask for the transmit interrupt. Every descriptor reports, so ICR has TXDW set by the time it is enabled and the
 * defer runs at once; it keeps the interrupt enabled until a quarter of the ring is free. Without a BUSY it stays off. */
void hw_tx_want_room(void)
{
   g_tx_want = 1;
   if (g_hw_ready && !g_int_off) {
      g_ims |= E1000_IMS_TXDW;
      E1000_WRITE_REG(&g_hw, E1000_IMS, E1000_IMS_TXDW);
   }
}

int hw_tx_waiting(void) { return g_tx_want; }

int hw_tx_room(void)
{
   USHORT used;

   if (!g_tx_want)
      return 0;
   if (g_tx_on) {
      tx_reap();
      used = (USHORT)(g_tx_next >= g_tx_clean ? g_tx_next - g_tx_clean : g_tx_next + g_tx_n - g_tx_clean);
      if (g_tx_n - 1 - used < g_tx_n / 4)
         return 0;
   }                                                    /* no link: let the stack send and be told so */
   g_tx_want = 0;
   return 1;
}

/* ---- receive path: the defer ------------------------------------------------------------------------------------------------ */
/* Queues the frames; the defer hands them up afterwards. At most one ring of frames: the adapter fills the buffers given back meanwhile, and a flood would never let the pass end.
 * Returns 1 when it stopped for that reason. */
static int rx_service(struct e1000_hw *hw)
{
   USHORT n, done = 0, len;
   int    em = EM_CLASS(hw), err;
   u32    st;

   for (n = 0; n < RX_RING_MAX; n++) {
      volatile union e1000_rx_desc_extended *d = &g_rxd[g_rx_next];

      if (em) {
         st  = d->wb.upper.status_error;
         if (!(st & E1000_RXD_STAT_DD))
            break;
         len = d->wb.upper.length;
         err = (st & E1000_RXDEXT_ERR_FRAME_ERR_MASK) != 0;
      } else {
         volatile struct e1000_rx_desc *l = (volatile struct e1000_rx_desc *)d;

         st  = l->status;
         if (!(st & E1000_RXD_STAT_DD))
            break;
         len = l->length;
         err = (l->errors & E1000_RXD_ERR_FRAME_ERR_MASK) != 0;
         if (hw->mac.type == e1000_82542)
            len = (USHORT)(len > 4 ? len - 4 : 0);      /* cannot strip the CRC */
      }
      if (err)
         g_rx_err++;
      else if (!(st & E1000_RXD_STAT_EOP) || len > 1514 || len < 14)
         g_rx_long++;                                   /* longer than MAC32 1.0 can take (a VLAN tag, or jumbo) */
      else
         stk_rx(g_rxblk[g_rx_next / BUFS_PERBLK].va + (ULONG)(g_rx_next % BUFS_PERBLK) * BUFSZ, len);
      rx_post(g_rx_next);
      if (++done == RX_BATCH) {                         /* buffers back to the adapter */
         done = 0;
         E1000_WRITE_REG(hw, E1000_RDT(0), g_rx_next);
      }
      if (++g_rx_next == g_rx_n)
         g_rx_next = 0;
   }
   if (done)
      E1000_WRITE_REG(hw, E1000_RDT(0), g_rx_next ? g_rx_next - 1 : g_rx_n - 1);
   return n == RX_RING_MAX;
}

/* ---- once a second ----------------------------------------------------------------------------------------------------------- */
static void housekeeping(struct e1000_hw *hw)
{
   ULONG  fl;
   ULONG  crc, miss, rxe;
   int    hung = 0;

   fl = card_lock();
   if (g_tx_on) {
      tx_reap();
      if (g_tx_clean != g_tx_next && dd_ms() - g_tx_t > 5000UL) {
         if (E1000_READ_REG(hw, E1000_STATUS) & E1000_STATUS_TXOFF)
            g_tx_t = dd_ms();                           /* paused by the switch, not hung */
         else {
            g_tx_wdog++;
            hung = 1;
         }
      }
   }
   card_unlock(fl);
   if (hung)
      hw_request_reset("transmit watchdog");

   crc   = E1000_READ_REG(hw, E1000_CRCERRS);
   miss  = E1000_READ_REG(hw, E1000_MPC);
   rxe   = 0;
   if (hw->mac.type >= e1000_82543)
      rxe = E1000_READ_REG(hw, E1000_RXERRC) + E1000_READ_REG(hw, E1000_ALGNERRC);
   stk_rx_err(crc, rxe, miss);

   if (hw->mac.type == e1000_82574) {                   /* PHY hang: receive error and idle error counters saturated twice */
      if (e1000_check_phy_82574(hw)) {
         if (++g_phy_hang > 1) {
            g_phy_hang = 0;
            hw_request_reset("82574 PHY hung");
         }
      } else
         g_phy_hang = 0;
   }
   if (hw->mac.type == e1000_82571 && e1000_get_laa_state_82571(hw))
      e1000_rar_set(hw, hw->mac.addr, 0);
   if (!EM_CLASS(hw))
      smartspeed(hw);
}

static void int_mask_all(struct e1000_hw *hw)
{
   ULONG fl = card_lock();

   g_int_off = 1;
   E1000_WRITE_REG(hw, E1000_IMC, 0xffffffff);
   E1000_WRITE_FLUSH(hw);
   card_unlock(fl);
}

void hw_mask(void)  { int_mask_all(&g_hw); }

/* PCI Express parts only: the PCI and PCI-X ones that announce MSI are known not to do it properly. */
int hw_msi_ok(void) { return EM_CLASS(&g_hw); }

static void do_reset(struct e1000_hw *hw)
{
   ULONG fl;

   fl = card_lock();
   g_tx_on = 0;
   card_unlock(fl);
   int_mask_all(hw);
   g_link_up    = 0;
   g_link_speed = 0;
   g_resets++;
   if (em_start(hw)) {                                  /* dead: stop its DMA, the buffers stay ours */
      pci_disable_dma();
      g_hw_failed = 1;
      g_hw_ready  = 0;
      return;
   }
   hw->mac.get_link_status = true;
   g_n_link = 1;
}

int hw_service(void)
{
   struct e1000_hw *hw = &g_hw;
   UCHAR tick, lsc;

   if (!g_hw_ready)
      return 0;
   if (g_n_reset) {
      g_n_reset = 0;
      do_reset(hw);
      if (!g_hw_ready)
         return 0;
   }
   if (g_n_addr) {
      g_n_addr = 0;
      set_addr(hw);
   }
   if (g_n_filter) {
      g_n_filter = 0;
      stk_filter_read();
      set_filter(hw);
   }
   tick = g_n_tick;
   if (tick)
      g_n_tick = 0;
   lsc = g_n_link;
   if (lsc) {
      g_n_link = 0;
      hw->mac.get_link_status = true;
   }
   if (lsc || tick)
      link_check(hw, lsc);
   if (tick)
      housekeeping(hw);
   return rx_service(hw) || g_n_reset;                  /* last: nothing slow between it and stk_deliver */
}

/* ---- interrupt ------------------------------------------------------------------------------------------------------------------ */
int hw_irq(void)
{
   struct e1000_hw *hw = &g_hw;
   ULONG  fl;
   u32    icr;
   int    ours = 0;

   if (!g_hw_ready)
      return 0;
   fl = card_lock();
   if (!g_int_off) {                                    /* while masked the line cannot be ours, and reading ICR loses causes */
      icr = E1000_READ_REG(hw, E1000_ICR);
      if (icr != 0 && icr != 0xffffffff) {
         if (icr & (E1000_ICR_RXSEQ | E1000_ICR_LSC))
            g_n_link = 1;
         if (icr & E1000_ICR_RXO)
            g_rxo++;
         /* from the 82571 on bit 31 says whether this function asserts the line; an MSI is ours alone */
         if (EM_CLASS(hw) && !g_msi ? (icr & E1000_ICR_INT_ASSERTED) != 0 : (icr & g_ims) != 0) {
            g_last_icr = icr;
            g_int_off  = 1;
            E1000_WRITE_REG(hw, E1000_IMC, 0xffffffff);
            E1000_WRITE_FLUSH(hw);
            ours = 1;
         }
      }
   }
   card_unlock(fl);
   return ours;
}

/* The end of the defer, the card's lock held */
void hw_unmask(void)
{
   if (!g_hw_ready)
      return;
   g_int_off = 0;
   g_ims     = IMS_WANTED | (g_tx_want ? E1000_IMS_TXDW : 0);
   E1000_WRITE_REG(&g_hw, E1000_IMS, g_ims);
   E1000_WRITE_FLUSH(&g_hw);
}

/* ---- requests from elsewhere ------------------------------------------------------------------------------------------------------- */
void hw_tick(void)          { g_n_tick = 1; }

static void kick(void)
{
   if (g_hw_ready)
      hook_arm();
}

void hw_filter_dirty(void)  { g_n_filter = 1; kick(); }
void hw_addr_dirty(void)    { g_n_addr = 1; kick(); }

void hw_request_reset(const char *why)
{
   g_reset_why = why;
   g_n_reset = 1;
   kick();
}

ULONG hw_reg_read(ULONG off)
{
   if (!g_os.mem || (off & 3) || off >= BAR0_LEN || off == E1000_ICR)
      return 0xFFFFFFFFUL;
   return os_rd32(&g_os, off);
}

/* ---- bring-up (em_if_attach_pre) ------------------------------------------------------------------------------------------------------ */
static void io_bar(void)                                /* 82544 .. 82547 are reset through I/O space */
{
   USHORT r;

   for (r = 0x10; r < 0x28; r += 4) {
      ULONG v = pci_cfg_rd32(r);

      if (v & 1) {
         g_os.io = (USHORT)(v & 0xFFFCUL);
         return;
      }
      if ((v & 6) == 4)
         r += 4;
   }
}

static void get_manage(struct e1000_hw *hw)
{
   g_has_manage = (UCHAR)(e1000_enable_mng_pass_thru(hw) ? 1 : 0);
   g_has_amt    = (UCHAR)(hw->mac.type == e1000_82573 || hw->mac.type == e1000_82583 || hw->mac.type >= e1000_ich8lan);
}

static int good_mac(const u8 *a)
{
   return !(a[0] & 1) && (a[0] | a[1] | a[2] | a[3] | a[4] | a[5]);
}

static int attach(struct e1000_hw *hw)
{
   s32 rc;

   g_hw_state = 1;
   if (!g_bar0) {
      dd_err("BAR0 not usable", 0);
      return -1;
   }
   pci_enable();
   g_os.mem = (volatile UCHAR *)phys_ioremap(g_bar0, BAR0_LEN);
   if (!g_os.mem) {
      dd_err("cannot map BAR0", g_bar0);
      return -1;
   }
   g_hw_state = 2;
   hw->back                = &g_os;
   hw->hw_addr             = (u8 *)g_os.mem;
   hw->vendor_id           = g_pci_ven;
   hw->device_id           = g_pci_dev;
   hw->revision_id         = g_pci_rev;
   hw->subsystem_vendor_id = g_pci_subven;
   hw->subsystem_device_id = g_pci_subdev;
   hw->bus.pci_cmd_word    = pci_cfg_rd16(0x04);
   rc = e1000_set_mac_type(hw);
   if (rc) {
      dd_err("unknown MAC type", (ULONG)rc);
      return -1;
   }

   if (hw->mac.type > e1000_82543 && !EM_CLASS(hw)) {
      io_bar();
      if (!g_os.io) {
         dd_err("no I/O BAR", 0);
         return -1;
      }
      hw->io_base = g_os.io;
   }
   if (hw->mac.type == e1000_pch2lan && (E1000_READ_REG(hw, E1000_FWSM) & E1000_ICH_FWSM_FW_VALID))
      g_os.pcim2pci_wa = 1;
   if (hw->mac.type >= e1000_pch_spt)
      g_os.flash = g_os.mem + E1000_FLASH_BASE_ADDR;
   else if (hw->mac.type >= e1000_ich8lan) {
      ULONG f = pci_cfg_rd32(0x14) & 0xFFFFFFF0UL;

      if (f)
         g_os.flash = (volatile UCHAR *)phys_ioremap(f, 0x1000UL);
      if (!g_os.flash) {
         dd_err("cannot map the flash registers", f);
         return -1;
      }
   }
   hw->flash_address = (u8 *)g_os.flash;

   g_hw_state = 3;
   rc = e1000_setup_init_funcs(hw, true);
   if (rc) {
      dd_err("shared code setup failed", (ULONG)rc);
      return -1;
   }
   e1000_get_bus_info(hw);
   g_pcix_82544 = (UCHAR)(hw->mac.type == e1000_82544 && hw->bus.type == e1000_bus_type_pcix);

   hw->mac.autoneg = true;
   hw->phy.autoneg_wait_to_complete = false;
   hw->phy.autoneg_advertised = ADVERTISE_10_HALF | ADVERTISE_10_FULL | ADVERTISE_100_HALF | ADVERTISE_100_FULL |
                                ADVERTISE_1000_FULL;
   /* SPEED and DUPLEX restrict what is offered in auto-negotiation: no duplex mismatch with a negotiating switch */
   if (hw->phy.media_type == e1000_media_type_copper) {
      if (g_cfg_speed == 10)
         hw->phy.autoneg_advertised = (u16)(g_cfg_duplex == 1 ? ADVERTISE_10_HALF : ADVERTISE_10_FULL);
      else if (g_cfg_speed == 100)
         hw->phy.autoneg_advertised = (u16)(g_cfg_duplex == 1 ? ADVERTISE_100_HALF : ADVERTISE_100_FULL);
      else if (g_cfg_speed == 1000)
         hw->phy.autoneg_advertised = ADVERTISE_1000_FULL;
      hw->phy.mdix = 0;                                 /* automatic */
      hw->phy.disable_polarity_correction = false;
      hw->phy.ms_type = e1000_ms_hw_default;
   }
   if (!EM_CLASS(hw)) {
      e1000_init_script_state_82541(hw, true);
      e1000_set_tbi_compatibility_82543(hw, true);
   }
   hw->mac.max_frame_size  = 1518;
   hw->mac.report_tx_early = 1;
   if (hw->mac.type >= e1000_ich8lan)
      hw->dev_spec.ich8lan.eee_disable = true;          /* FreeBSD's default */

   g_hw_state = 4;
   rc = e1000_reset_hw(hw);
   if (rc) {
      dd_err("hardware reset failed", (ULONG)rc);
      return -1;
   }
   g_hw_state = 5;
   if (e1000_validate_nvm_checksum(hw) < 0 && e1000_validate_nvm_checksum(hw) < 0) {   /* the first try may find the link asleep */
      dd_err("EEPROM checksum is not valid", 0);
      return -1;
   }
   if (e1000_read_mac_addr(hw) < 0) {
      dd_err("cannot read the MAC address", 0);
      return -1;
   }
   if (!good_mac(hw->mac.addr) && !g_cfgmac) {
      dd_err("the EEPROM holds no valid MAC address", 0);
      return -1;
   }
   get_manage(hw);
   {
      UCHAR perm[6];

      rt_movmem(perm, hw->mac.addr, 6);
      if (!g_cfgmac)
         rt_movmem(g_mymac, perm, 6);
      {
         UCHAR curr[6];

         rt_movmem(curr, g_mymac, 6);
         stk_set_mac(perm, curr);
      }
   }

   g_hw_state = 6;
   g_tx_n     = (USHORT)(g_ntxblk * TX_PERBLK);
   g_txd      = (struct e1000_tx_desc *)g_rings.va;
   g_txd_phys = g_rings.phys;
   g_rxd      = (union e1000_rx_desc_extended *)(g_rings.va + 4096);
   g_rxd_phys = g_rings.phys + 4096;
   g_rx_n     = (USHORT)(g_nrxblk * BUFS_PERBLK);

   g_hw_state = 7;
   return em_start(hw);
}

/* Before anything is written to the adapter. Firmware and boot ROMs use much smaller rings. */
int hw_taken(void)
{
   volatile UCHAR *r;
   int taken;

   if (!g_bar0 || !(pci_cfg_rd16(0x04) & 0x0002))       /* memory space off: nobody uses it */
      return 0;
   r = (volatile UCHAR *)phys_ioremap(g_bar0, 0x4000UL);
   if (!r)
      return 0;
   taken = (*(volatile ULONG *)(r + E1000_RCTL) & E1000_RCTL_EN) && (*(volatile ULONG *)(r + E1000_TCTL) & E1000_TCTL_EN) &&
           *(volatile ULONG *)(r + E1000_RDLEN(0)) == RX_RING_MAX * 16UL &&
           *(volatile ULONG *)(r + E1000_TDLEN(0)) == (ULONG)TX_BLOCKS * TX_PERBLK * 16UL;
   phys_iounmap((void *)r, g_bar0, 0x4000UL);
   return taken;
}

int hw_up(void)
{
   struct e1000_hw *hw = &g_hw;
   int rc;

   g_name = hw_match(g_pci_ven, g_pci_dev);
   time_calibrate();
   g_can_sleep = 1;
   rc = attach(hw);
   g_can_sleep = 0;
   if (rc) {
      if (g_os.mem && hw->back && hw->mac.type)
         release_hw_control(hw);
      pci_disable_dma();
      if (g_os.flash && hw->mac.type < e1000_pch_spt)
         phys_iounmap((void *)g_os.flash, pci_cfg_rd32(0x14) & 0xFFFFFFF0UL, 0x1000UL);
      phys_iounmap((void *)g_os.mem, g_bar0, BAR0_LEN);
      g_os.mem = g_os.flash = NULL;
      g_hw_failed = 1;
      return -1;
   }

   g_hw_state = 8;
   int_mask_all(hw);
   (void)E1000_READ_REG(hw, E1000_ICR);
   hw->mac.get_link_status = true;
   if (hook_init()) {
      dd_err("no defer", 0);
      release_hw_control(hw);
      pci_disable_dma();
      if (g_os.flash && hw->mac.type < e1000_pch_spt)
         phys_iounmap((void *)g_os.flash, pci_cfg_rd32(0x14) & 0xFFFFFFF0UL, 0x1000UL);
      phys_iounmap((void *)g_os.mem, g_bar0, BAR0_LEN);
      g_os.mem = g_os.flash = NULL;
      g_hw_failed = 1;
      return -1;
   }
   g_hw_state = 9;
   if (irq_hook())
      dd_err("interrupt not attached, polling", g_pci_irq);
   if (timer_hook())
      dd_err("no timer", 0);
   g_hw_state = 10;
   g_n_link   = 1;
   g_hw_ready = 1;
   hook_arm();                                          /* the first pass checks the link and unmasks */
   return 0;
}

void hw_shutdown(void)
{
   struct e1000_hw *hw = &g_hw;
   ULONG fl;

   if (!g_hw_ready)
      return;
   fl = card_lock();
   g_tx_on = 0;
   card_unlock(fl);
   int_mask_all(hw);
   g_hw_ready = 0;
   irq_unhook();
   flush_desc_rings(hw);
   e1000_reset_hw(hw);
   E1000_WRITE_REG(hw, E1000_WUFC, 0);
   release_manageability(hw);
   release_hw_control(hw);
   pci_disable_dma();
}

/* ---- status text -------------------------------------------------------------------------------------------------------------------------- */
void hw_status(void)
{
   struct e1000_hw *hw = &g_hw;
   USHORT i;

   ps("STATE="); pd(g_hw_state); ps(g_hw_ready ? " READY" : (g_hw_failed ? " FAILED" : " DOWN"));
   ps(EM_CLASS(hw) ? " class=em" : " class=lem"); ps(" mactype="); pd((ULONG)hw->mac.type);
   ps(" phytype="); pd((ULONG)hw->phy.type); ps(" phyid="); ph(hw->phy.id, 8);
   ps(hw->phy.media_type == e1000_media_type_copper ? " copper" : " fiber/serdes");
   ps(" manage="); pd(g_has_manage); ps(" amt="); pd(g_has_amt); nl();
   ps("MAC=");
   for (i = 0; i < 6; i++) { ph(g_mymac[i], 2); if (i < 5) ps(":"); }
   ps(" PERMANENT=");
   for (i = 0; i < 6; i++) { ph(hw->mac.perm_addr[i], 2); if (i < 5) ps(":"); }
   nl();
   ps("LINK=");
   if (g_link_up) {
      pd(g_link_speed); ps(g_duplex == HALF_DUPLEX ? " half" : " full");
      ps(" flow="); ps(hw->fc.current_mode == e1000_fc_full ? "rx+tx" : hw->fc.current_mode == e1000_fc_rx_pause ? "rx" :
                       hw->fc.current_mode == e1000_fc_tx_pause ? "tx" : "none");
   } else
      ps("down");
   ps(" changes="); pd(g_link_changes); ps(" resets="); pd(g_resets); ps(" ("); ps(g_reset_why); ps(")"); nl();
   if (g_os.mem) {
      ps("REGS STATUS="); ph(hw_reg_read(E1000_STATUS), 8); ps(" CTRL="); ph(hw_reg_read(E1000_CTRL), 8);
      ps(" RCTL="); ph(E1000_READ_REG(hw, E1000_RCTL), 8); ps(" TCTL="); ph(E1000_READ_REG(hw, E1000_TCTL), 8);
      ps(" IMS="); ph(E1000_READ_REG(hw, E1000_IMS), 8); ps(" lastICR="); ph(g_last_icr, 8); nl();
      ps("TXRING n="); pd(g_tx_n); ps(" next="); pd(g_tx_next); ps(" clean="); pd(g_tx_clean);
      ps(" TDH="); pd(E1000_READ_REG(hw, E1000_TDH(0))); ps(" TDT="); pd(E1000_READ_REG(hw, E1000_TDT(0)));
      ps(" watchdog="); pd(g_tx_wdog);
      if (hw->mac.type == e1000_82547) { ps(" fiforesets="); pd(g_fifo_resets); ps(" stalls="); pd(g_fifo_stalls); }
      nl();
      ps("RXRING n="); pd(g_rx_n); ps(" next="); pd(g_rx_next);
      ps(" RDH="); pd(E1000_READ_REG(hw, E1000_RDH(0))); ps(" RDT="); pd(E1000_READ_REG(hw, E1000_RDT(0)));
      ps(" errors="); pd(g_rx_err); ps(" badlen="); pd(g_rx_long); ps(" overruns="); pd(g_rxo); nl();
   }
}
