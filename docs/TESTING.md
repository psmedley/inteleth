# Testing

## What has been tested

### On OS/2

| Date | Version | Machine | Result |
|---|---|---|---|
| 28 Dec 2026 | 0.3.0 | Lenovo PC (subsystem 17AA:3111), I219-V 8086:15B8, MSI through `irq_attach_msi` | first boot, about 13 minutes: 103395 frames / 144 MB received, 35345 frames / 13 MB sent; none lost, damaged or refused, no reset; 21805 interrupts, none missed. OS2TCPIP version, number of CPUs and speed not recorded |

The adapter code is the same as in the NDIS driver on `main`, which works on the same machine and in VirtualBox (82540EM).

### In emulation

`tests/sim/run.sh` boots a small kernel in QEMU that loads the built `E1KEM32.OS2`, applies its LX fixups, provides the KEE, DevHlp and
16-bit DOSCALLS services it uses, and plays CONFIG.SYS, PROTMAN's MAC32$ and the stack. These are imitations written from the draft, not
OS2TCPIP itself. Another process is the other end of the wire. For each of 82540EM, 82544GC, 82545EM and 82574L:

* registration, `open`, `close`, `open` again; nothing in or out while closed; link told once after open and on each change
* frames of 21 to 1514 bytes echoed; 5000 frame receive burst and transmit flood: complete, in order, undamaged
* transmit from inside `rx_deliver` and from inside `tx_ready`; the stack without buffers
* all filters and the multicast list; `set_station_addr`; `reset` under traffic
* full ring: MAC32_BUSY, no interrupt storm, one `tx_ready` when there is room; watchdog recovery; cable out and in; silence after shutdown

and in further runs: no adapter (and its status text), polling with a dead interrupt line, choice of the second adapter, NETADDRESS.

The 82574L runs on MSI, delivered by the emulated card, and once more on its line with a PROTMAN of MAC32 1.0. Further runs: an MSI that never arrives,
none to be had, `MSI = 0`. The second `DEVICE=` line: it takes the second adapter, fails when there is only one, and leaves an adapter alone that another
copy runs. The two copies were not run at the same time.

The run stops when the driver breaks a rule of the draft: a call into the stack at interrupt time or with a spinlock held, a spinlock taken
twice or with interrupts on, a handler that leaves the adapter unmasked, more than 256 frames without `rx_deliver`, a receive buffer overrun, `irq_attach_msi` or
`irq_detach` with the adapter unmasked, a 1.1 service on a 1.0 PROTMAN, a service other than `log` and `ini_get` after a failed start,
a frame changed by `transmit`, `tx_ready` without a MAC32_BUSY before it.
Drivers broken on purpose were each caught.

`tests/rt64/run.sh` checks the 64-bit arithmetic helpers.

## What has not

* on OS/2: version 0.4.0, two copies for two adapters, bulk sending, cable out and in, a reset, a warm restart, the interrupt line instead of MSI, runs longer than some minutes
* **two CPUs**: the harness has one, and the MAC32 guide asks for a run on two after every change to locking
* any real adapter but one I219-V; shared interrupt lines; every family other than the four above, in particular **all ICH and PCH parts but that I219-V** (82566 to I219)
* real link negotiation, 10/100 Mbit/s and half duplex, fiber, and the errata workarounds; throughput

## First run on a machine

Use OS2TCPIP 1.0.0.15 or later: with a MAC32 card 1.0.0.14 can stop with TRAP 000E when much data comes in (a fault in its AFINETK, say its authors). MSI needs 1.0.0.17.

`copy \DEV\E1KEM$ con`; please send all of it with a report. COM1 carries `[Snn]` steps and errors, and the stack's log (`m32log`, in the draft's `tests/mac32nul`) the start-up line.

| Text | Meaning |
|---|---|
| `STATE=10 READY` | running. 3 shared code / PHY set-up, 4 reset, 5 EEPROM, 7 start-up; `LASTERR=` has the reason |
| `LINK=1000 full` | negotiated link; `changes=` counts transitions, `resets=` with the last reason in brackets |
| `MAC32 OPEN filter=DB` | the stack has opened the driver, and the filter it wants |
| `IRQ=MSI` or `IRQ=11 INTx` | the interrupt in use |
| `count=` | interrupts taken. 0 with traffic: the driver polls (slow); try `IRQ = n` |
| `LASTERR=MSI never came` | the MSI was attached but did not work; the line is used now. Please report it |
| `nobuf=`, `overruns=` | frames lost because the stack had no buffer, or the defer was too slow |
| `busy=` | MAC32_BUSY answers |
| `watchdog=` | transmitter hung and was reset |

If the driver does not start the text can still be read (since 0.3.0): `STATE=` and `LASTERR=` say where and why. The stack's log and COM1 have it too.

`echo reset > \DEV\E1KEM$` restarts the adapter; `echo r 00008 > \DEV\E1KEM$` reads a register into the `DBG` line.

## VirtualBox

Choose *Intel PRO/1000 MT Desktop (82540EM)*. Compared with QEMU (from reading VirtualBox's `DevE1000.cpp`):

* The link comes up 5 seconds after the last reset (`LinkUpDelay`), so `LINK=down` right after boot is normal, and frames sent before
  that are dropped (`nolink=`). DHCP started early has to retry.
* The adapter is reset through its I/O ports, a path QEMU ignores. It works in VirtualBox; a failure would show as `STATE=4` or
  `STATE=7 FAILED`.
* COM1 to a file (Settings, Serial Ports, Raw File) captures the driver's `[Snn]` steps even if the boot hangs.

## I219-V

8086:15B8 works, with MSI (OS2TCPIP 1.0.0.17 or later); the others are untested.
If `count=` stays 0 with traffic, try `MSI = 0`, then `IRQ = n`. If the link does not come up, compare a cold power-on
with a restart from another operating system: the PHY is shared with the Management Engine. `LASTERR=BAR0 is above 4 GB` means the BIOS must keep
PCI devices below 4 GB ("Above 4G Decoding" off).
