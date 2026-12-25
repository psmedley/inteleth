# Testing

## What has been tested

`tests/sim/run.sh` boots a small kernel in QEMU that loads the built `E1000EM.OS2`, applies its LX fixups, provides the DevHlp,
KEE and 16-bit DOSCALLS services it uses, goes through INIT, PROTMAN$ registration and INITCOMPLETE, and binds as a 16-bit NDIS
protocol. Another process is the other end of the wire. For each of 82540EM, 82544GC, 82545EM and 82574L it checks:

* frames of 21 to 1514 bytes echoed, with immediate data, physical and GDT blocks
* 5000 frame receive burst and 5000 frame transmit flood: complete, in order, undamaged
* transmit from inside ReceiveChain; buffers held and released; the pool exhausted; IndicationOff / On
* multicast list, broadcast, directed and promiscuous filters; SetStationAddress; ResetMAC under traffic
* full transmit ring and watchdog recovery; cable out and in; silence after shutdown
* interrupts off from the EOI until the handler returns (0.1.2)

and in further runs: no adapter, polling with a dead interrupt line, choice of the second adapter, NETADDRESS.
`tests/rt64/run.sh` checks the 64-bit arithmetic helpers.

### On OS/2

| Date | Version | Machine | Result |
|---|---|---|---|
| 24 Dec 2026 | 0.1.0 | VirtualBox with 2 processors, PRO/1000 MT Desktop (82540EM), INTx on IRQ 19 | 608430 frames / 856 MB received, none lost or damaged, all buffers returned; 93775 frames sent, nearly all small; `echo reset` recovers; Resource Manager registration succeeds |

## What has not

* any real adapter
* on OS/2: bulk sending (large frames), also while receiving on more than one CPU; cable out and in
* MSI through ACPI.PSD (code taken over from iwlwifi; the harness has no PSD, and the 82540EM does not use MSI)
* shared interrupt lines
* every family other than the four above, in particular **all ICH and PCH parts** (82566 to I219): their PHY and flash access
  depends on hardware QEMU does not have
* real link negotiation, 10/100 Mbit/s and half duplex, fiber, and the errata workarounds
* throughput

## First run on a machine

`DEVICE=C:\IBMCOM\MACS\E1000EM.OS2 /V`. If the boot stops, `/S1` to `/S4` end INIT after a step (1 segments locked, 2 adapters found,
3 memory, 4 ACPI.PSD looked up) and `/B` beeps the step number; COM1 carries `[Snn]` steps and errors.

Then `copy \DEV\E1KEM$ con`. Please send all of it with a report. What to look at:

| Text | Meaning |
|---|---|
| `STATE=10 READY` | running. 3 shared code / PHY set-up, 4 reset, 5 EEPROM, 7 start-up; `LASTERR=` has the reason |
| `LINK=1000 full` | negotiated link; `changes=` counts transitions, `resets=` with the last reason in brackets |
| `IRQ=.. count=` | interrupts taken. 0 with traffic: the line is dead, the driver polls (slow); try `MSI = 0` or `IRQ = n` |
| `nobuf=`, `overruns=` | frames lost because the protocol or the hook was too slow |
| `watchdog=` | transmitter hung and was reset |
| `RXPOOL free=` | should return to 116 (372 less 256 in the ring) when idle; if it only falls, buffers are not being released |

`echo reset > \DEV\E1KEM$` restarts the adapter; `echo r 00008 > \DEV\E1KEM$` reads a register into the `DBG` line.

## VirtualBox

Choose *Intel PRO/1000 MT Desktop (82540EM)*. Compared with QEMU (from reading VirtualBox's `DevE1000.cpp`):

* The link comes up 5 seconds after the last reset (`LinkUpDelay`), so `LINK=down` right after boot is normal, and frames sent before
  that are dropped (`nolink=`). DHCP started early has to retry.
* The adapter is reset through its I/O ports, a path QEMU ignores. It works in VirtualBox; a failure would show as `STATE=4` or
  `STATE=7 FAILED`.
* COM1 to a file (Settings, Serial Ports, Raw File) captures the driver's `[Snn]` steps even if the boot hangs.

## I219-V

Untested code path. Before installing, note the PCI id (`8086:....`). If the link does not come up, compare a cold power-on with a
restart from another operating system: the PHY is shared with the Management Engine and can be left in a low-power state.
If `IRQ= count=` stays 0, try `MSI = 0`. `LASTERR=BAR0 is above 4 GB` means the BIOS must be set to keep PCI devices below 4 GB
("Above 4G Decoding" off).
