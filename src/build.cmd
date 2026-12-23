@echo off
rem SPDX-License-Identifier: GPL-2.0-only
rem Build E1KEM32.OS2 on OS/2 / ArcaOS with Open Watcom 2.0 (wcc386, wlink) and JWasm on the PATH. Run it in src.
if "%WATCOM%"=="" set WATCOM=u:\WATCOM
set PATH=%WATCOM%\binp;%PATH%
set beginlibpath=%WATCOM%\binp\dll
set INCLUDE=
set CF=-bt=os2v2 -5r -omlinear -s -wx -ze -zl -zq -zdp -zff -zgf -mf -zp1 -j -nd=D32 -nt=CODE32 -i=em -i=os2 -i=e1000 -i=mac32 -i=%WATCOM%\h
if not exist obj mkdir obj
jwasm -q -Cp -Ios2 -Foobj\mac32hdr.obj mac32\mac32hdr.asm
for %%f in (begin32 rt64 end32) do jwasm -q -Cp -Foobj\%%f.obj os2\%%f.asm
for %%f in (mac32 shell dbg time) do wcc386 %CF% -fo=obj\%%f.obj os2\%%f.c
for %%f in (em_main em_osdep em_ids) do wcc386 %CF% -fo=obj\%%f.obj em\%%f.c
for %%f in (api mac nvm phy manage 82540 82541 82542 82543 82571 80003es2lan ich8lan) do wcc386 %CF% -wcd=302 -wcd=303 -wcd=202 -fo=obj\e1000_%%f.obj e1000\e1000_%%f.c
wlink @e1kem32.lnk
