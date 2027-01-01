# Architecture

```
  AFINETK.SYS / PROTMAN.OS2 (OS2TCPIP, 32-bit)
      | struct mac32_ops: open transmit set_rx_mode ...    ^ struct mac32_svc: rx_put rx_deliver tx_ready link, PCI, IRQ, DMA ...
  mac32/mac32hdr.asm   device header, INIT, registration, 16 -> 32 thunk (the draft's template, unmodified)
  os2/mac32.c          the ops, interrupt handler, defer, timer, filters, PROTOCOL.INI, status text
  os2/shell.c          the card lock, PCI, memory and register mapping through svc, locking of the 32-bit objects
      | drv.h: hw_*
  em/em_main.c         FreeBSD if_em.c / if_lem.c logic: reset, rings, link, interrupt, recovery
      | e1000_api.h
  e1000/*.c            Intel shared code (MAC, PHY, NVM per family), unmodified
      | em/e1000_osdep.h: registers, delays, PCI configuration
```

## Start

The template registers `mac32_card` with `\DEV\MAC32$` at INIT and calls `mac32_init` at INITCOMPLETE. That finds the adapter, allocates
memory and starts it, so the link is usually up when the stack calls `open`. Frames that arrive before are dropped. Without an adapter
`mac32_init` gives everything back and fails, and the template unregisters the driver. The status text can still be read then (MAC32_FAILCALLS):
its buffer is mapped through KEE, because PROTMAN's services are gone except `log` and `ini_get`.

## Several adapters

Each `DEVICE=` line is a copy of the driver with its own data; PROTMAN puts `E1KEM2$`, ... into `mac32_card.name`. The digit is the default of
ADAPTER. A later copy whose adapter does not exist does not fall back to the first, and it refuses one that already runs with rings like ours
(`hw_taken`, which only reads).

## Contexts and locks

| Context | Does |
|---|---|
| `mac32_init` (task) | whole bring-up; the shared code's delays block |
| interrupt | reads ICR, masks the adapter, arms the defer, returns 1 |
| timer, 32 ms | once a second asks for housekeeping; again for a send that waits for room; polls while no interrupt has ever arrived |
| defer (context hook) | receive, link, filters, address, resets, `tx_ready`; one pass at a time, a second CPU leaves a note |
| `transmit` (any CPU) | copies the frame and starts it |
| other ops | leave a note and arm the defer |

One lock, `card_lock`: interrupts off and a KEE spinlock. It guards the interrupt mask and the transmit ring. The receive ring belongs to
the defer. The stack is only ever called from the defer, with the lock released, and from its top level: `rx_deliver` runs the
stack's whole input path on what is left of a 4 KB kernel stack. The defer re-enables the adapter's interrupts when it has
finished; while there is more to do it arms itself again with the adapter still masked.

PROTMAN also holds the kernel's 16-bit driver lock around the defer. That protects the stack's queues, not the adapter: the handler, the timer
and possibly `transmit` run without it. It also means that a long defer (a reset) holds up 16-bit drivers.

## Interrupt

An adapter of the em class (PCI Express) gets an MSI when MAC32 is 1.1 or later and ACPI.PSD has a vector, else the line in PCI register 3Ch or `IRQ = n`. The
adapter is masked around attaching and detaching. While no interrupt has ever arrived the timer looks for causes itself; if it finds eight and still no
MSI came, the defer goes back to the interrupt line.

## Receive

256 buffers of 2 KB, the driver's own. The defer copies each frame into a buffer from `rx_get`, gives the adapter its buffers back,
and calls `rx_deliver` once, at the end of a pass of at most 256 frames. A link that came up is told before that, a link loss after it, because the
stack drops frames while the link is down. Without a buffer the frame is dropped (`nobuf=`).

## Transmit

The frame is copied into a 2 KB buffer that belongs to its descriptor. Finished descriptors are collected by the next transmit, so there
is normally no transmit interrupt. When the ring is full, `transmit` answers MAC32_BUSY and enables that interrupt; the defer calls `tx_ready`
once a quarter of the ring is free (or the link is gone) and turns it off again.

## Workarounds kept from FreeBSD

82547 half-duplex FIFO wrap; 82544 on PCI-X address/length terminator (solved by shifting the frame 4 bytes in its buffer instead
of splitting it); 82543/82544 WTHRESH; 82541/82547 SmartSpeed; 82571 RAR[0] loss; 82571/82572 speed mode bit; 82573 RDTR; 82573/82574/
82583 ASPM; 82574 TARC and PHY hang; 80003ES2LAN TARC; 82579 PCIm2PCI arbiter; I219 descriptor ring flush; SPT TARC0.
Differences: no checksum offload, no TSO, no jumbo frames, no Wake-on-LAN set-up, no PCH ECC reporting.
