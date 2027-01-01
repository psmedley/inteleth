# E1KEM32 - Intel PRO/1000 Ethernet for OS/2 and ArcaOS, 32-bit interface

**Branch `mac32`.** The driver of `main` without NDIS 2: it talks to the network stack through **MAC32**, the flat 32-bit driver
interface of Michael Greene's OS2TCPIP project (draft 0.9, interface version 1.2). The adapter side is the same FreeBSD em(4)/lem(4) and Intel shared code.
All of the driver's own code is 32-bit; the only 16-bit code is MAC32's ready-made template header (`src/mac32/mac32hdr.asm`),
because OS/2 enters a DEVICE= driver in 16-bit mode.

> **Status: 0.4.0, tested in emulation only.** 0.3.0, the same but for the support of a second card, works on a real I219-V (8086:15B8) with MSI:
> 144 MB received on its first boot without a lost frame. Bulk sending, cable
> unplug and long runs are still to be tested. It needs OS2TCPIP **1.0.0.15 or later** (TRAP 000E under heavy receive with 1.0.0.14, say
> its authors), **1.0.0.17 for MSI**, and one **newer than 1.0.0.19 for a second card**:
> its own `PROTMAN.OS2` (device `MAC32$`) and `AFINETK.SYS`, which are not part of
> this repository or of the draft. **It does not work with IBM's PROTMAN or TCP/IP: use `main` (E1000EM.OS2) there.**
> It passes `tests/sim`, which runs the built `E1KEM32.OS2` under QEMU with OS/2 and the stack imitated.

[docs/MAC32-REVIEW.md](docs/MAC32-REVIEW.md) is the feedback on the draft that came out of the port.

## Compared with `main`

| | `main`, E1000EM.OS2 | this branch, E1KEM32.OS2 |
|---|---|---|
| Interface | NDIS 2.0.1, any OS/2 stack | MAC32 1.0 to 1.2 (draft 0.9); OS2TCPIP only |
| 16-bit code of its own | startup16, ndis16, rt32, segments | none |
| Receive | buffers lent to the protocol, no copy in the driver | one copy into the stack's buffer |
| Interrupts | MSI for PCI Express parts through ACPI.PSD, else INTx | the same, through MAC32's `irq_attach_msi`; back to INTx when no MSI ever arrives |
| Adapters per system | one | several, one `DEVICE=` line each |
| Resource Manager | registers adapter and resources | no: MAC32 has no service for it |
| Adapters, SPEED, DUPLEX, FLOWCONTROL, ADAPTER, IRQ, MSI, NETADDRESS | yes | the same |
| `copy \DEV\E1KEM$ con`, `echo reset` | yes | the same |

Both use the device name `E1KEM$`: load only one of them.

## Adapters

As on `main`: lem class 82540 to 82547, em class 82571 to 82583, ICH8 to ICH10, 82577 to I219. `src/em/em_ids.c` lists the PCI ids. Tested
in emulation: 82540EM, 82544GC, 82545EM, 82574L. Frames up to 1514 bytes.

## Install

With OS2TCPIP installed and working:

1. Copy `bin\E1KEM32.OS2` (and `bin\E1KEM32.NIF`) to `C:\IBMCOM\MACS`, and remove any other driver for the adapter from CONFIG.SYS.
2. Add `DEVICE=C:\IBMCOM\MACS\E1KEM32.OS2` after OS2TCPIP's PROTMAN.OS2.
3. PROTOCOL.INI: a section with `DriverName = E1KEM$`, named in the protocol's `Bindings`; see `install/PROTOCOL.INI.example`.
4. Reboot. `copy \DEV\E1KEM$ con` prints the driver's state.

**A second adapter** is a second, identical `DEVICE=` line. That copy is called `E1KEM2$` (then `E1KEM3$`, ...): it needs a PROTOCOL.INI section of its own
with `DriverName = E1KEM2$`, also named in `Bindings`, and prints its state from `\DEV\E1KEM2$`. Copy n takes the nth adapter on the PCI bus. To choose
yourself, give `ADAPTER = n` in **every** section: a copy refuses an adapter that an earlier one runs.

## Building

Open Watcom 2.0 and [JWasm](https://github.com/Baron-von-Riedesel/JWasm); the template header needs JWasm's syntax.

    export WATCOM=/path/to/open-watcom-2 PATH=$WATCOM/binl64:$WATCOM/binl:/path/to/jwasm:$PATH INCLUDE=
    make -C src                  # -> src/E1KEM32.OS2
    sh tests/sim/run.sh          # needs nasm, gcc -m32, qemu-system-i386, python3
    sh tests/rt64/run.sh

On OS/2: `build.cmd` in `src` (not tried yet).

## Licence

GPL-2.0-only as a whole (`COPYING`); the FreeBSD/Intel parts are BSD-3-Clause (`src/e1000/LICENSE`), the MAC32 files 0BSD
(`src/mac32/LICENSE.txt`). See [PROVENANCE.md](PROVENANCE.md).
