/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * em_osdep.c - OS-specific functions the e1000 shared code calls (from FreeBSD's e1000_osdep.c), and stubs for the igb
 * class (82575 and later) that e1000_api.c refers to but this driver does not match yet.
 */
#include "e1000_api.h"
#include "drv.h"

/* 82579: wait while the Management Engine owns the PCIm2PCI arbiter, or a CSR write can be lost. The two tail registers
 * are verified; when one was corrupted the unit is stopped before it can fetch a bad descriptor and the adapter reset. */
static void arbiter_wait(struct e1000_osdep *os)
{
   int i = E1000_ICH_FWSM_PCIM2PCI_COUNT;

   while ((os_rd32(os, E1000_FWSM) & E1000_ICH_FWSM_PCIM2PCI) != 0 && --i != 0)
      os_udelay(50);
}

void e1000_pcim2pci_write(struct e1000_osdep *os, u32 reg, u32 v)
{
   u32 creg, en;

   arbiter_wait(os);
   os_wr32raw(os, reg, v);
   if (reg == E1000_TDT(0)) {
      creg = E1000_TCTL;
      en   = E1000_TCTL_EN;
   } else if (reg == E1000_RDT(0)) {
      creg = E1000_RCTL;
      en   = E1000_RCTL_EN;
   } else
      return;
   if (os_rd32(os, reg) == v)
      return;
   v = os_rd32(os, creg);
   arbiter_wait(os);
   os_wr32raw(os, creg, v & ~en);
   hw_request_reset("Management Engine corrupted a tail write");
}

void e1000_write_pci_cfg(struct e1000_hw *hw, u32 reg, u16 *value)
{
   (void)hw;
   pci_cfg_wr16((USHORT)reg, *value);
}

void e1000_read_pci_cfg(struct e1000_hw *hw, u32 reg, u16 *value)
{
   (void)hw;
   *value = pci_cfg_rd16((USHORT)reg);
}

void e1000_pci_set_mwi(struct e1000_hw *hw)
{
   pci_cfg_wr16(PCI_COMMAND_REGISTER, (USHORT)(hw->bus.pci_cmd_word | CMD_MEM_WRT_INVALIDATE));
}

void e1000_pci_clear_mwi(struct e1000_hw *hw)
{
   pci_cfg_wr16(PCI_COMMAND_REGISTER, (USHORT)(hw->bus.pci_cmd_word & ~CMD_MEM_WRT_INVALIDATE));
}

s32 e1000_read_pcie_cap_reg(struct e1000_hw *hw, u32 reg, u16 *value)
{
   USHORT cap = pci_find_cap(0x10);

   (void)hw;
   if (!cap)
      return -E1000_ERR_CONFIG;
   *value = pci_cfg_rd16((USHORT)(cap + reg));
   return E1000_SUCCESS;
}

s32 e1000_write_pcie_cap_reg(struct e1000_hw *hw, u32 reg, u16 *value)
{
   USHORT cap = pci_find_cap(0x10);

   (void)hw;
   if (!cap)
      return -E1000_ERR_CONFIG;
   pci_cfg_wr16((USHORT)(cap + reg), *value);
   return E1000_SUCCESS;
}

/* ---- igb class: not in this driver's device table, so never called ---- */
void e1000_init_function_pointers_82575(struct e1000_hw *hw) { (void)hw; }
void e1000_init_function_pointers_i210(struct e1000_hw *hw)  { (void)hw; }
void e1000_init_function_pointers_vf(struct e1000_hw *hw)    { (void)hw; }
/* The PF/VF mailbox does not exist on em and lem parts, but e1000_setup_init_funcs insists on its init_params. */
void e1000_init_mbx_ops_generic(struct e1000_hw *hw)         { hw->mbx.ops.init_params = e1000_null_ops_generic; }
bool e1000_get_flash_presence_i210(struct e1000_hw *hw)      { (void)hw; return false; }
s32  e1000_read_invm_version(struct e1000_hw *hw, struct e1000_fw_version *v) { (void)hw; (void)v; return -E1000_ERR_CONFIG; }
