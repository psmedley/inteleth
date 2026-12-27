# Next

1. Reports from real hardware: a PCI card (82540/82541), a PCIe card (82571/82574), one ICH machine and other PCH parts (one I219-V works).
2. igb class (82575 to I211). Add FreeBSD's `e1000_82575.c`, `e1000_i210.c`, `e1000_base.c`, `e1000_mbx.c` and `e1000_vf.c`, drop the stubs in
   `em_osdep.c`, and give `em_main.c` advanced descriptors, SRRCTL/RXDCTL queue set-up and the igb interrupt mask.
3. Several adapters at once: a second copy of the driver needs its own device, helper and NIF names.
4. Transmit without the copy: physical blocks straight into descriptors, REQUEST_QUEUED and TransmitConfirm.
5. Wake-on-LAN (`em_enable_wakeup`); suspend and resume.
