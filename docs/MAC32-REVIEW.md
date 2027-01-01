# Review of MAC32 draft 0.9 (interface 1.2)

From an Intel PRO/1000 driver (151 PCI ids) ported from NDIS 2. The first review was of draft 0.3; most of it is settled, thank you.
The port was tested against an imitation of PROTMAN and the stack written from the draft. On 28 December 2026 version 0.3.0 ran on OS/2 on a real I219-V
(8086:15B8): **MSI through `irq_attach_msi` works there**, with 21805 interrupts, 144 MB received and no lost frame.

## Settled

| Question | Answer | What the driver does now |
|---|---|---|
| MSI | `irq_attach_msi`, else `irq_attach` | uses it for PCI Express adapters |
| 151 `pci_find` calls | `pci_next` | uses it, `pci_find` with a 1.0 PROTMAN |
| no status after a failed start | `MAC32_FAILCALLS` | set; the status text says why |
| late calls after `close`, `irq_detach`, `timer(0)` | they can come; the stack accepts its own after `close` | card stopped first, memory kept |
| resident objects | must be; locking them does no harm | locks them |
| stack sizes | 4 KB for a thread, 8 KB for interrupts | `rx_deliver` once per pass, from the top of the defer |
| `dma_alloc`, `mmio_map`, `ini_get`, `poll`, counters, SHUTDOWN | specified | nothing to change |
| more than one card | a second `DEVICE=` line, `NAME2$` (0.9) | copy n takes adapter n; refuses one that another copy runs |
| the frame is read-only; `tx_ready` means room (0.9) | written down | checked: both held already, and the harness tests them now |
| long work | not in one piece in a defer | **not followed yet**, see 2 |

## Open

1. **An MSI that is attached but never arrives.** `irq_attach_msi` can return 0 on a board whose MSIs do not work. This driver notices (its timer finds causes
   but no interrupt came), detaches and takes the line. Worth recommending in the guide, since MSI has run on few real machines only.
2. **Long work.** The advice is short steps armed from the timer. Vendor reset code comes as one function of some 10 to several 100 ms of delays, and cannot be
   cut without rewriting it. A way to run one function on a thread without the driver lock would solve it for every ported driver.
3. **READ and WRITE after a failed `mac32_init`.** With `MAC32_FAILCALLS` only `log` and `ini_get` may be used, but READ brings a physical address, which has
   to be mapped to answer it. `mmio_map` is not allowed then; this driver uses KernVMAlloc with VMDHA_PHYS. Please mention that in the guide, or allow
   `mmio_map` there.
4. **Link and frames of one pass.** The stack drops received frames while the link is down. So a MAC should tell a new link *before* `rx_deliver` and a loss
   *after* it. The guide could say so.
5. **Two copies on one card.** With two `DEVICE=` lines and a keyword in only one section, both copies can choose the same card. Each MAC has to find that out
   from the card's registers. PROTMAN could know it: it has seen `irq_attach_msi`'s `loc`, or a `pci_claim(m, loc)` could refuse a card that is taken.
6. **Resource Manager registration:** still wanted.
7. **Receive buffers with a physical address:** these cards could then receive straight into them. They need them contiguous, at least 2048 bytes, and some 256
   at a time.
8. **Offload (2.7):** the shape fits the 8254x and later. For TSO they want the sum without the length, and an IP length and checksum of 0, as written. Copying the
   pieces is acceptable.

## A contradiction in the documents

`MAC32-answers.pdf` of 0.9 still says under 10 that a second adapter needs a second file with names of its own; the draft and `mac32.h` say a second
`DEVICE=` line is enough.

## Toolchain

JWlink still crashes (segmentation fault) on the VTNET32 example here, with 0.6 too (not tried again with 0.9). It is a 64-bit Linux build made here, so the fault may be in that
build. Open Watcom's `wlink` links this driver without trouble.

## The test harness

`tests/sim` runs the built driver under QEMU and stops when a rule of the draft is broken. It delivers real MSIs from an emulated 82574L. It may be useful for
other MACs.
