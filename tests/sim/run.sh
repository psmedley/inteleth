#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Run src/E1KEM32.OS2 against QEMU's emulated adapters. Needs nasm, gcc -m32, qemu-system-i386, python3.
#   sh tests/sim/run.sh [device ...]      default: all of the cases below
#   e1000 (82540EM) e1000-82544gc e1000-82545em e1000e (82574L)   the full test
#   e1000e above runs on MSI. msi-dead: the MSI never arrives; msi-none: PROTMAN has none; msi-off: PROTOCOL.INI MSI = 0
#   svc10   the full test on the 82574L with a PROTMAN of MAC32 1.0
#   card2   the second DEVICE= line (E1KEM2$) without ADAPTER takes adapter 2; card2-none: there is only one; card2-taken: ADAPTER
#           names the one that the first copy runs
#   none    no adapter            poll   PROTOCOL.INI IRQ = 5: no interrupt ever arrives
#   second  two adapters, ADAPTER = 2 and NETADDRESS
cd "$(dirname "$0")" || exit 1
T=${TMPDIR:-/tmp}/e1kem32-sim; mkdir -p "$T"
nasm -f elf32 low.asm -o "$T/low.o" &&
gcc -m32 -O1 -ffreestanding -fno-pic -fno-pie -fno-stack-protector -mno-sse -mno-mmx -fno-asynchronous-unwind-tables \
    -Wall -Wno-main -Wno-misleading-indentation -c sim.c -o "$T/sim.o" &&
ld -m elf_i386 -z noexecstack --no-warn-rwx-segments -T link.ld -o "$T/sim.elf" "$T/low.o" "$T/sim.o" || exit 1
rc=0
[ $# -gt 0 ] || set -- e1000 e1000-82544gc e1000-82545em e1000e svc10 msi-dead msi-none msi-off none poll second card2 card2-none card2-taken
for dev; do
   ini=protocol.ini
   case $dev in
   none)   d="-net none"; m=pc; a=noadapter ;;
   poll)   d="-device e1000,netdev=n0,mac=52:54:00:12:34:56"; m=pc; a="basic expect=IRQ=5 INTx hooked count=0,"
           ini="$T/poll.ini"; { cat protocol.ini; echo "IRQ = 5"; } >"$ini" ;;
   second) d="-nic none -device e1000,addr=5 -device e1000e,addr=6,netdev=n0,mac=52:54:00:12:34:56"; m=q35; a="basic expect=MAC=02:AA:BB:CC:DD:01 PERMANENT=52:54:00:12:34:56,"
           ini="$T/second.ini"; { cat protocol.ini; printf 'Adapter=2 ; the 82574L\r\nNetAddress = "02AABBCCDD01"'; } >"$ini" ;;
   card2*) d="-nic none -device e1000,addr=5 -device e1000e,addr=6,netdev=n0,mac=52:54:00:12:34:56"; m=q35; a="basic inst2 expect=MAC32 E1KEM2$ OPEN,"
           ini="$T/card2.ini"; { cat protocol.ini; printf '\r\n[E1KEM322_NIF]\r\n   DriverName = E1KEM2$\r\n'; } >"$ini"
           case $dev in
           card2-none) d="-device e1000,netdev=n0"; a="noadapter inst2" ;;
           card2-taken) a="noadapter inst2 taken"; echo '   ADAPTER = 2' >>"$ini" ;;
           esac ;;
   e1000e) d="-device $dev,netdev=n0,mac=52:54:00:12:34:56"; m=q35; a="linktest expect=IRQ=MSI hooked," ;;
   svc10)  d="-device e1000e,netdev=n0,mac=52:54:00:12:34:56"; m=q35; a="linktest svc10 expect= INTx hooked," ;;
   msi-dead) d="-device e1000e,netdev=n0,mac=52:54:00:12:34:56"; m=q35; a="basic msidead expect= INTx hooked," ;;
   msi-none) d="-device e1000e,netdev=n0,mac=52:54:00:12:34:56"; m=q35; a="basic nomsi expect= INTx hooked," ;;
   msi-off) d="-device e1000e,netdev=n0,mac=52:54:00:12:34:56"; m=q35; a="basic expect= INTx hooked,"
           ini="$T/msioff.ini"; { cat protocol.ini; echo "MSI = 0"; } >"$ini" ;;
   *)      d="-device $dev,netdev=n0,mac=52:54:00:12:34:56"; m=pc; a=linktest ;;
   esac
   [ $dev = none ] || d="-netdev socket,id=n0,udp=127.0.0.1:5561,localaddr=127.0.0.1:5562 $d"
   python3 -I peer.py 5561 5562 5563 & peer=$!
   timeout 300 qemu-system-i386 -M $m -m 128 -display none -no-reboot -kernel "$T/sim.elf" -append "$a" \
      -initrd "../../src/E1KEM32.OS2,$ini" -debugcon "file:$T/$dev.log" -serial "file:$T/$dev.com1" \
      -device isa-debug-exit,iobase=0xf4,iosize=1 -qmp tcp:127.0.0.1:5563,server=on,wait=off $d $QEMU_EXTRA 2>"$T/$dev.err"
   kill $peer; wait $peer 2>/dev/null
   if grep -q "SIM: ALL PASSED" "$T/$dev.log"; then echo "$dev: passed ($(grep -c '^  ok' "$T/$dev.log") checks)"
   else echo "$dev: FAILED, see $T/$dev.log"; grep -E "FAIL|PANIC" "$T/$dev.log" | head; rc=1; fi
done
exit $rc
