# E1000EM - Intel PRO/1000 Ethernet for OS/2 and ArcaOS

An NDIS 2.0.1 MAC driver for the Intel gigabit adapters that FreeBSD drives with **lem(4)** and **em(4)**. The OS/2 side
comes from the [iwlwifi driver](https://github.com/psmedley/iwlwifi) (mixed 16/32-bit LX physical device driver, Open Watcom,
no IBM DDK); the adapter side is FreeBSD's Intel shared code, compiled unmodified. There is no GenMAC interface.

> **Status: 0.1.2 works on a real I219-V** (8086:15B8) with MSI: file transfers at about 60 MB/s, on a machine that managed about 1.5 MB/s
> before, and no lost frame. 0.1.0 works in VirtualBox (82540EM, 2 processors): 856 MB received without a loss, and recovery after a
> reset. Cable unplug and long runs are still to be tested on OS/2. The binary also
> passes `tests/sim`, which runs `E1000EM.OS2` under QEMU against emulated 82540EM, 82544GC, 82545EM and 82574L adapters with OS/2's
> services imitated. Keep a CONFIG.SYS you can go back to. [docs/TESTING.md](docs/TESTING.md) says what was and was not covered.

## Adapters

| Class | Families | State |
|---|---|---|
| lem | 82540, 82544, 82545 | 82540EM works on OS/2 in VirtualBox; 82544GC, 82545EM tested in emulation only |
| lem | 82542, 82543, 82541, 82546, 82547 | built, untested |
| em | 82574 | 82574L tested in emulation |
| em | 82571, 82572, 82573, 82583, 80003ES2LAN | built, untested |
| em | ICH8, ICH9, ICH10 (82566, 82567, 82562) | built, untested |
| em | I219 | I219-V (8086:15B8) works on OS/2 on a real machine; the other I219 untested |
| em | 82577, 82578, 82579, I217, I218 | built, untested |

`src/em/em_ids.c` is the full list of PCI ids. The igb class (82575, 82576, 82580, I350, I210, I211) is not included; see
[docs/NEXT.md](docs/NEXT.md).

## Install

1. Remove any other driver for the same adapter.
2. Copy `bin\E1000EM.OS2` and `bin\E1000EM.NIF` to `C:\IBMCOM\MACS`.
3. In MPTS / NAPS add *Intel PRO/1000 Gigabit Ethernet (FreeBSD em/lem based)* and bind TCP/IP to it.
4. Reboot. `copy \DEV\E1KEM$ con` prints the driver's state.

`DEVICE=` switches: `/V` banner, `/Q` quiet, `/W` pause 30 s after boot, `/B` beep at each INIT step, `/S1`..`/S4` stop INIT after
that step. PROTOCOL.INI options are described in `install/PROTOCOL.INI.example`.

One adapter per system: with several, `ADAPTER = n` chooses. Frames are at most 1514 bytes (no jumbo frames, no VLAN tags).

## Building

    export WATCOM=/path/to/open-watcom-2 PATH=$WATCOM/binl64:$WATCOM/binl:$PATH INCLUDE=
    make -C src                  # -> src/E1000EM.OS2
    sh tests/sim/run.sh          # needs nasm, gcc -m32, qemu-system-i386, python3
    sh tests/rt64/run.sh

On OS/2: `build.cmd` in `src` (not tried yet).

## Licence

GPL-2.0-only as a whole (`COPYING`); the FreeBSD/Intel parts are BSD-3-Clause (`src/e1000/LICENSE`).
See [PROVENANCE.md](PROVENANCE.md).
