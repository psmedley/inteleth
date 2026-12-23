# Architecture

```
  TCP/IP (16-bit NDIS 2.0.1 protocol)
      | TransmitChain, ReceiveRelease, GeneralRequest     ^ ReceiveChain, IndicationComplete
  os2/ndis16.asm   tables, 16-bit entry stubs             |
  os2/rt32.asm     16 <-> 32 stack thunks, DevHlp         |
  os2/ndis.c       buffer pool, filters, PROTOCOL.INI     |
      | drv.h: hw_*
  em/em_main.c     FreeBSD if_em.c / if_lem.c logic: reset, rings, link, interrupt, recovery
      | e1000_api.h
  e1000/*.c        Intel shared code (MAC, PHY, NVM per family), unmodified
      | em/e1000_osdep.h: registers, delays, PCI configuration
```

## Boot

INIT finds the adapters and allocates all memory. Without an adapter the driver refuses to load, before the Protocol Manager
knows it; after registration it never fails to load, because PROTMAN$ keeps pointers into it. The adapter is started at
`CMD_INITCOMPLETE`, before NETBIND, so its address is in the tables when protocols bind.

## Contexts and locks

| Context | Does | Lock |
|---|---|---|
| INITCOMPLETE (task) | whole bring-up; the shared code's delays block | none needed |
| interrupt | reads ICR, masks the adapter, EOI, arms the hook | `g_int_lock`, against the unmask on another CPU |
| timer, 32 ms | once a second asks for housekeeping; polls while no interrupt has ever arrived | - |
| context hook | receive, link, filters, address, resets, then indications | `g_svc_lock`: one pass at a time, a second CPU leaves a note |
| TransmitChain (any) | copies the frame and starts it | `g_tx_lock`, interrupts off |

GeneralRequests only record what is wanted and arm the hook, so nothing but the hook touches the PHY or the receive unit once the
driver runs. Delays in the hook spin: a reset occupies one CPU until it is done.

## Receive

372 buffers of 2 KB in 12 blocks of 64 KB, each with its own GDT selector. 256 are in the ring. A received buffer is replaced
from the pool and lent to the protocol without a copy; it comes back at once or with ReceiveRelease. With no spare buffer the frame is
dropped (`nobuf=`) and its buffer reused. lem parts write legacy descriptors, em parts extended ones.

## Transmit

The frame is copied into a 2 KB buffer that belongs to its descriptor, so TransmitChain finishes synchronously and no
TransmitConfirm is needed. Finished descriptors are collected by the next transmit; there is no transmit interrupt.

## Workarounds kept from FreeBSD

82547 half-duplex FIFO wrap; 82544 on PCI-X address/length terminator (solved by shifting the frame 4 bytes in its buffer instead
of splitting it); 82543/82544 WTHRESH; 82541/82547 SmartSpeed; 82571 RAR[0] loss; 82571/82572 speed mode bit; 82573 RDTR; 82573/82574/
82583 ASPM; 82574 TARC and PHY hang; 80003ES2LAN TARC; 82579 PCIm2PCI arbiter; I219 descriptor ring flush; SPT TARC0.
Differences: no checksum offload, no TSO, no jumbo frames, no Wake-on-LAN set-up, no PCH ECC reporting.
