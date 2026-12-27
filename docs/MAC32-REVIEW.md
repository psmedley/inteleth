# Review of MAC32 draft 0.6 (interface 1.1)

From an Intel PRO/1000 driver (151 PCI ids) ported from NDIS 2. The first review was of draft 0.3; most of it is settled by 0.5 and 0.6, thank you.
The port was tested against an imitation of PROTMAN and the stack written from the draft. On 28 December 2026 version 0.3.0 ran on OS/2 on a real I219-V
(8086:15B8): **MSI through `irq_attach_msi` works there**, with 21805 interrupts, 144 MB received and no lost frame.

## Settled

| Question | Answer in 0.5 / 0.6 | What the driver does now |
|---|---|---|
| MSI | `irq_attach_msi`, else `irq_attach` | uses it for PCI Express adapters |
| 151 `pci_find` calls | `pci_next` | uses it, `pci_find` with a 1.0 PROTMAN |
| no status after a failed start | `MAC32_FAILCALLS` | set; the status text says why |
| late calls after `close`, `irq_detach`, `timer(0)` | they can come; the stack accepts its own after `close` | card stopped first, memory kept |
| resident objects | must be; locking them does no harm | locks them |
| stack sizes | 4 KB for a thread, 8 KB for interrupts | `rx_deliver` once per pass, from the top of the defer |
| `dma_alloc`, `mmio_map`, `ini_get`, `poll`, counters, SHUTDOWN | specified | nothing to change |
| long work | not in one piece in a defer | **not followed yet**, see 2 |

## Open

1. **An MSI that is attached but never arrives.** `irq_attach_msi` can return 0 on a board whose MSIs do not work. This driver notices (its timer finds causes
   but no interrupt came), detaches and takes the line. Worth recommending in the guide, since MSI has run on one real machine only.
2. **Long work.** The advice is short steps armed from the timer. Vendor reset code comes as one function of some 10 to several 100 ms of delays, and cannot be
   cut without rewriting it. A way to run one function on a thread without the driver lock would solve it for every ported driver.
3. **READ and WRITE after a failed `mac32_init`.** With `MAC32_FAILCALLS` only `log` and `ini_get` may be used, but READ brings a physical address, which has
   to be mapped to answer it. `mmio_map` is not allowed then; this driver uses KernVMAlloc with VMDHA_PHYS. Please mention that in the guide, or allow
   `mmio_map` there.
4. **Link and frames of one pass.** The stack drops received frames while the link is down. So a MAC should tell a new link *before* `rx_deliver` and a loss
   *after* it. The guide could say so.
5. **More than one card per MAC, and Resource Manager registration:** still wanted, for a later version.
6. **Receive buffers with a physical address:** these cards could then receive straight into them. They need them contiguous, at least 2048 bytes, and some 256
   at a time.
7. **Offload (2.7):** the shape fits the 8254x and later. For TSO they want the sum without the length, and an IP length and checksum of 0, as written. Copying the
   pieces is acceptable.

## Toolchain

JWlink still crashes (segmentation fault) on the VTNET32 example here, with 0.6 too. It is a 64-bit Linux build made here, so the fault may be in that
build. Open Watcom's `wlink` links this driver without trouble.

## The test harness

`tests/sim` runs the built driver under QEMU and stops when a rule of the draft is broken. It delivers real MSIs from an emulated 82574L. It may be useful for
other MACs.
