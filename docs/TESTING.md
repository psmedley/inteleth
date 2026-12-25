# Testing

## What has been tested

**Nothing on OS/2 yet.** The adapter code is the same as in the NDIS driver on `main`, which works on OS/2 in VirtualBox (82540EM).

`tests/sim/run.sh` boots a small kernel in QEMU that loads the built `E1KEM32.OS2`, applies its LX fixups, provides the KEE, DevHlp and
16-bit DOSCALLS services it uses, and plays CONFIG.SYS, PROTMAN's MAC32$ and the stack. These are imitations written from the draft, not
OS2TCPIP itself. Another process is the other end of the wire. For each of 82540EM, 82544GC, 82545EM and 82574L:

* registration, `open`, `close`, `open` again; nothing in or out while closed; link told once after open and on each change
* frames of 21 to 1514 bytes echoed; 5000 frame receive burst and transmit flood: complete, in order, undamaged
* transmit from inside `rx_deliver` and from inside `tx_ready`; the stack without buffers
* all filters and the multicast list; `set_station_addr`; `reset` under traffic
* full ring: MAC32_BUSY, no interrupt storm, one `tx_ready` when there is room; watchdog recovery; cable out and in; silence after shutdown

and in further runs: no adapter, polling with a dead interrupt line, choice of the second adapter, NETADDRESS.

The run stops when the driver breaks a rule of the draft: a call into the stack at interrupt time or with a spinlock held, a spinlock taken
twice or with interrupts on, a handler that leaves the adapter unmasked, more than 16 frames without `rx_deliver`, a receive buffer overrun.
Five drivers broken on purpose were each caught.

`tests/rt64/run.sh` checks the 64-bit arithmetic helpers.

## What has not

* OS2TCPIP's real PROTMAN.OS2 and AFINETK.SYS; the kernel's own context hooks, spinlocks and interrupt handling
* **two CPUs**: the harness has one, and the MAC32 guide asks for a run on two after every change to locking
* any real adapter; shared interrupt lines; every family other than the four above, in particular **all ICH and PCH parts** (82566 to I219)
* real link negotiation, 10/100 Mbit/s and half duplex, fiber, and the errata workarounds; throughput

## First run on a machine

Use OS2TCPIP 1.0.0.15 or later: with a MAC32 card 1.0.0.14 can stop with TRAP 000E when much data comes in (a fault in its AFINETK, says draft 0.4).

`copy \DEV\E1KEM$ con`; please send all of it with a report. COM1 carries `[Snn]` steps and errors, and the stack's log (`m32log`, in the draft's `tests/mac32nul`) the start-up line.

| Text | Meaning |
|---|---|
| `STATE=10 READY` | running. 3 shared code / PHY set-up, 4 reset, 5 EEPROM, 7 start-up; `LASTERR=` has the reason |
| `LINK=1000 full` | negotiated link; `changes=` counts transitions, `resets=` with the last reason in brackets |
| `MAC32 OPEN filter=DB` | the stack has opened the driver, and the filter it wants |
| `IRQ=.. count=` | interrupts taken. 0 with traffic: the line is dead and the driver polls (slow); try `IRQ = n` |
| `nobuf=`, `overruns=` | frames lost because the stack had no buffer, or the defer was too slow |
| `busy=` | MAC32_BUSY answers |
| `watchdog=` | transmitter hung and was reset |

If `mac32_init` fails the template answers for the device and the text cannot be read; the reason is in the stack's log and on COM1.

`echo reset > \DEV\E1KEM$` restarts the adapter; `echo r 00008 > \DEV\E1KEM$` reads a register into the `DBG` line.

## VirtualBox

Choose *Intel PRO/1000 MT Desktop (82540EM)*. Compared with QEMU (from reading VirtualBox's `DevE1000.cpp`):

* The link comes up 5 seconds after the last reset (`LinkUpDelay`), so `LINK=down` right after boot is normal, and frames sent before
  that are dropped (`nolink=`). DHCP started early has to retry.
* The adapter is reset through its I/O ports, a path QEMU ignores. It works in VirtualBox; a failure would show as `STATE=4` or
  `STATE=7 FAILED`.
* COM1 to a file (Settings, Serial Ports, Raw File) captures the driver's `[Snn]` steps even if the boot hangs.

## I219-V

Untested code path, and INTx only. If `IRQ= count=` stays 0 with traffic, try `IRQ = n`. If the link does not come up, compare a cold power-on
with a restart from another operating system: the PHY is shared with the Management Engine. `LASTERR=BAR0 is above 4 GB` means the BIOS must keep
PCI devices below 4 GB ("Above 4G Decoding" off). Try this machine with `main` first: it is the better-tested driver and has MSI.
