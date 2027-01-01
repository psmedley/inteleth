# Next

1. Bulk sending, cable out and in and longer runs on the I219-V; a run in VirtualBox with 2 processors;
   two adapters in one machine.
2. Once MAC32 has them: Resource Manager registration.
3. MAC32 offload (the draft's section 2.7): transmit and receive checksums and TSO; the 8254x and later parts have all three.
4. Receive straight into the stack's buffers, if `rx_get` can give physical addresses.
5. igb class (82575 to I211), as described in `docs/NEXT.md` on `main`. The adapter code is shared, so do it there and merge.
6. A reset runs in the defer in one piece and holds up 16-bit drivers. The guide asks for short steps armed from the timer; the shared code's
   reset functions do not divide that way without changing them.
7. Fixes to `src/em` and `src/e1000` belong on `main` first.
