# SPDX-License-Identifier: GPL-2.0-only
# Mixed 16/32-bit LX PHYSDEVICE build with Open Watcom 2.0 (wcc386, wasm, wlink).
# Cross build on Linux (binl64 on PATH, WATCOM set):  make
# Native build on OS/2 / ArcaOS:  build.cmd
CFLAGS = -bt=os2v2 -5r -omlinear -s -wx -ze -zl -zq -zdp -zff -zgf -mf -zp1 -j -nt=CODE32 -i=em -i=os2 -i=e1000
# FreeBSD's files are kept unmodified: W302 (register reads for their side effect) and W303 (unused parameters) are expected
FBFLAGS = $(CFLAGS) -wcd=302 -wcd=303 -wcd=202
AFLAGS = -5p -bt=os2 -zq -i=os2

ASM    = startup16 ndis16 rt32 rt64 end16
OS2C   = strat pci mem ndis dbg time
EMC    = em_main em_osdep em_ids
FBC    = e1000_api e1000_mac e1000_nvm e1000_phy e1000_manage e1000_82540 e1000_82541 e1000_82542 e1000_82543 \
         e1000_82571 e1000_80003es2lan e1000_ich8lan
HDRS   = $(wildcard os2/*.h em/*.h e1000/*.h)

OBJS   = $(addprefix obj/,$(addsuffix .obj,$(ASM) $(OS2C) $(EMC) $(FBC)))

E1000EM.OS2: $(OBJS) e1000em.lnk
	wlink @e1000em.lnk

$(OBJS): | obj

obj:
	mkdir -p obj

obj/%.obj: os2/%.asm os2/segments.inc
	wasm $(AFLAGS) -fo=$@ $<

obj/%.obj: os2/%.c $(HDRS)
	wcc386 $(CFLAGS) -fo=$@ $<

obj/%.obj: em/%.c $(HDRS)
	wcc386 $(CFLAGS) -fo=$@ $<

obj/%.obj: e1000/%.c $(HDRS)
	wcc386 $(FBFLAGS) -fo=$@ $<

clean:
	rm -rf obj E1000EM.OS2 E1000EM.map

.PHONY: clean
