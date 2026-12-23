# SPDX-License-Identifier: GPL-2.0-only
# E1KEM32.OS2, the MAC32 driver: Open Watcom 2.0 (wcc386, wlink) and JWasm (the MAC32 template needs its FAR16).
# Cross build on Linux (binl64 and jwasm on PATH, WATCOM set):  make
# Native build on OS/2 / ArcaOS:  build.cmd
JWASM ?= jwasm
CFLAGS = -bt=os2v2 -5r -omlinear -s -wx -ze -zl -zq -zdp -zff -zgf -mf -zp1 -j -nd=D32 -nt=CODE32 \
         -i=em -i=os2 -i=e1000 -i=mac32 -i=$(WATCOM)/h
# FreeBSD's files are kept unmodified: W302 (register reads for their side effect) and W303 (unused parameters) are expected
FBFLAGS = $(CFLAGS) -wcd=302 -wcd=303 -wcd=202

ASM    = begin32 rt64 end32
OS2C   = mac32 shell dbg time
EMC    = em_main em_osdep em_ids
FBC    = e1000_api e1000_mac e1000_nvm e1000_phy e1000_manage e1000_82540 e1000_82541 e1000_82542 e1000_82543 \
         e1000_82571 e1000_80003es2lan e1000_ich8lan
HDRS   = $(wildcard os2/*.h em/*.h e1000/*.h mac32/*.h)

OBJS   = $(addprefix obj/,$(addsuffix .obj,mac32hdr $(ASM) $(OS2C) $(EMC) $(FBC)))

E1KEM32.OS2: $(OBJS) e1kem32.lnk
	wlink @e1kem32.lnk

$(OBJS): | obj

obj:
	mkdir -p obj

obj/mac32hdr.obj: mac32/mac32hdr.asm os2/mac32cfg.inc
	$(JWASM) -q -Cp -Ios2 -Fo$@ $<

obj/%.obj: os2/%.asm
	$(JWASM) -q -Cp -Fo$@ $<

obj/%.obj: os2/%.c $(HDRS)
	wcc386 $(CFLAGS) -fo=$@ $<

obj/%.obj: em/%.c $(HDRS)
	wcc386 $(CFLAGS) -fo=$@ $<

obj/%.obj: e1000/%.c $(HDRS)
	wcc386 $(FBFLAGS) -fo=$@ $<

clean:
	rm -rf obj E1KEM32.OS2 E1KEM32.map

.PHONY: clean
