# Next

1. A run with OS2TCPIP's PROTMAN.OS2 and AFINETK.SYS in VirtualBox, then on real hardware.
2. MSI on a real PCI Express adapter. Once MAC32 has them: Resource Manager registration, more than one card.
3. MAC32 offload (the draft's section 2.7): transmit and receive checksums and TSO; the 8254x and later parts have all three.
4. Receive straight into the stack's buffers, if `rx_get` can give physical addresses.
5. igb class (82575 to I211), as described in `docs/NEXT.md` on `main`. The adapter code is shared, so do it there and merge.
6. A reset runs in the defer in one piece and holds up 16-bit drivers. The guide asks for short steps armed from the timer; the shared code's
   reset functions do not divide that way without changing them.
7. Fixes to `src/em` and `src/e1000` belong on `main` first.
