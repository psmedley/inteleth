#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Needs Open Watcom and JWasm on the PATH and WATCOM set, on Linux. sh tests/rt64/run.sh
cd "$(dirname "$0")" || exit 1
T=${TMPDIR:-/tmp}/e1kem32-rt64; mkdir -p "$T"
jwasm -q -Cp -Fo"$T/rt64.obj" ../../src/os2/rt64.asm &&
wcc386 -bt=linux -zq -5r -i="$WATCOM/lh" -fo="$T/test.obj" test.c &&
wlink option quiet,map="$T/test.map" system linux name "$T/test" file "$T/test.obj" file "$T/rt64.obj" && grep -q "CODE32.*" "$T/test.map" && "$T/test"
