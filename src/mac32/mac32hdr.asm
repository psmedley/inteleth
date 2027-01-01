;**************************************************************************
; SPDX-FileCopyrightText: 2026 Michael Greene <mikeos2@gmail.com>
; SPDX-License-Identifier: 0BSD
;
; mac32hdr.asm - the 16-bit shell of a MAC32 MAC: device header, strategy
;                entry, registration with \DEV\MAC32$
;
; Purpose : The only 16-bit code a MAC32 MAC needs. A MAC assembles it
;           unchanged with its own mac32cfg.inc and links it first.
;           - INIT (ring 3): keeps the DevHlp entry and the DEVICE=
;             arguments, opens \DEV\MAC32$ and sends MAC32_IOC_REGISTER
;             with the flat address of the MAC's mac32_card. Without
;             MAC32$, or when it refuses, one line on the screen and a
;             quiet failure (8115h): the MAC is unloaded and the boot
;             goes on.
;           - INITCOMPLETE (ring 0): mac32_init(&mac32_card, args) on a
;             flat stack; a result other than 0 calls
;             mac32_card.svc->unregister.
;           - Every other request: mac32_strategy(&mac32_card, rp) with a
;             flat rp; its result is the packet's status. Until
;             mac32_init has returned 0 the template answers 810Ch itself.
;           A second DEVICE= line of the same driver is its second card:
;           MAC32$ registers it as NAME2$ (then NAME3$, to NAME9$) and
;           gives the name back; the device header and mac32_card have it
;           then. In the file the header's name is MAC32IN$ for every MAC;
;           no driver keeps it, so no load meets another one's. The second
;           card's PROTOCOL.INI section has DRIVERNAME = NAME2$. A PROTMAN
;           before 2026-12-29 refuses the second load.
; Exports : the device header (first in the 16-bit data object),
;           _end_of_code, _end_of_data
; Notes   : - mac32cfg.inc (the MAC's, on the include path) defines
;             MAC32_DEVNAME, the 8-character device name, e.g.
;               MAC32_DEVNAME equ <'RTL8125$'>
;             and may define MAC32_BANNER, a text (at most 60 characters)
;             that INIT shows after the name once MAC32$ took the card:
;               MAC32_BANNER equ <'RTL8125 1.0, 32-bit driver'>
;             and MAC32_FAILCALLS (equ 1): after a mac32_init that failed
;             requests still go to mac32_strategy, so that the MAC can say
;             why through its own device (m->svc is set, but only log and
;             ini_get may be used). SHUTDOWN then comes too.
;             MAC32_FIRMWARE (equ 1): after the registration INIT reads the
;             files that the MAC's fw_name names and gives them to MAC32$
;             (mac32.h, Firmware files). No error there makes INIT fail.
;             The link then needs two more imports: DOSREAD DOSCALLS.137,
;             DOSCHGFILEPTR DOSCALLS.58. Its code and its 16 KB buffer are
;             given back after INIT.
;           - The link needs: format os2 lx physdevice, option mixed1632,
;             and the imports KEE_40 KEE.40, KEE_41 KEE.41, DOSOPEN
;             DOSCALLS.70, DOSCLOSE DOSCALLS.59, DOSWRITE DOSCALLS.138,
;             DOSDEVIOCTL DOSCALLS.53, DosFlatDS DOSCALLS.370
;             (tests/mac32nul/mac32nul.lnk). No other 16-bit object: the
;             code and data ends are this file's.
;           - The thunk (call32 / c32_in) is VTNET's (src/vtnet/thunk.asm):
;             KernThunkStackTo32 adds the 16-bit stack's base to ESP and
;             EBP, so their high words are cleared first; it changes EAX
;             and EDX, so the result crosses KernThunkStackTo16 on the
;             stack.
;           - Strategy calls come on any CPU; the thunk uses only the
;             stack.
;
; ========================================================================
;
;   This file is part of the os2tcpip project, a rebuild of the OS/2
;   MPTN components with Open Watcom v2 (>29 Nov2026 snapshot),
;   JWasm and JWlink. MAC32 is the project's own interface;
;   this file and mac32.h are 0BSD so that a MAC under any licence
;   can use them.
;
; ========================================================================
;
; Written with AI assistance (Claude Opus 5.5 by Anthropic) under the
; direction and review of the maintainer. Built with Open Watcom 2.0 on
; Linux, Windows XP and ArcaOS 5.1. Corrections are welcome.
;
; ========================================================================
;
; Change log:
;
;   2026-12-21  MG  Initial version. Corrected in
;                   review: INIT reloads the packet pointer after the DOS
;                   calls; 810Ch without a card; the name's length is
;                   checked.
;   2026-12-21  MG  cardflat is a flat offset (dd offset FLAT:...): without
;                   "offset" JWasm made it a 16:16 alias pointer (LX fixup
;                   type 13h), and PROTMAN's MAC32$ trapped (000E, CR2
;                   2AD000B8) reading the card.
;   2026-12-24  MG  MAC32_BANNER (optional): a line on the screen at INIT
;                   (a tester missed VTNET32's). The card's address and
;                   IRQ are known only at INITCOMPLETE, too late for one.
;   2026-12-25  MG  MAC32_FAILCALLS (optional).
;   2026-12-25  MG  MAC32_FAILCALLS equ 0 is off, too.
;   2026-12-26  MG  MAC32_FIRMWARE (optional).
;   2026-12-29  MG  A second card of the same driver: the registration gives
;                   back the name the card got (NAME2$ for a second
;                   DEVICE= line), and the device header takes it; it is
;                   MAC32IN$ until then.
;**************************************************************************

        .386p

        INCLUDE mac32cfg.inc
IFNDEF MAC32_FAILCALLS
MAC32_FAILCALLS equ     0
ENDIF
IFNDEF MAC32_FIRMWARE
MAC32_FIRMWARE  equ     0
ENDIF
mac32_nlen SIZESTR MAC32_DEVNAME
IF mac32_nlen NE 10                     ; 8 characters and the quotes
        .ERR    <MAC32_DEVNAME must be 8 characters: pad it with blanks>
ENDIF

MAC32_IOC_CAT   equ     81h             ; mac32.h
MAC32_IOC_REGISTER equ  70h
MAC32_IOC_FWNAME equ    72h             ; the template's own from here on
MAC32_IOC_FWBEGIN equ   73h
MAC32_IOC_FWDATA equ    74h
MAC32_IOC_FWEND equ     75h
MAC32_IOC_REGNEXT equ   76h             ; mac32.h
FW_NAMELEN      equ     128             ; MAC32_FW_NAMELEN
FW_PATHLEN      equ     260             ; the longest path, with its NUL
FW_PIECE        equ     16384           ; one read
SVC_UNREGISTER  equ     48              ; offsetof( struct mac32_svc, unregister )
CARD_SVC        equ     52              ; offsetof( struct mac32, svc )

CMD_INIT        equ     00h
CMD_INITCOMPLETE equ    1Fh
ST_DONE         equ     0100h
ST_QUIETFAIL    equ     8115h           ; done, error, quiet init failure
ST_GENFAIL      equ     810Ch

_DATA   SEGMENT WORD PUBLIC USE16 'DATA'
_DATA   ENDS
CONST   SEGMENT WORD PUBLIC USE16 'DATA'
CONST   ENDS
CONST2  SEGMENT WORD PUBLIC USE16 'DATA'
CONST2  ENDS
_BSS    SEGMENT WORD PUBLIC USE16 'BSS'
_BSS    ENDS
DGROUP  GROUP   _DATA, CONST, CONST2, _BSS
MAINSEG SEGMENT WORD PUBLIC USE16 'CODE'
MAINSEG ENDS
CODE32  SEGMENT DWORD PUBLIC USE32 'CODE'
CODE32  ENDS

        ; FAR16: as plain FAR, outside the segments, JWasm makes the calls
        ; 16:32 (66h 9Ah) and DOSCALLS' 16-bit RETF leaves 2 bytes behind
        EXTRN   DOSOPEN:FAR16, DOSCLOSE:FAR16, DOSWRITE:FAR16, DOSDEVIOCTL:FAR16
IF MAC32_FIRMWARE
        EXTRN   DOSREAD:FAR16, DOSCHGFILEPTR:FAR16
ENDIF
        EXTRN   DosFlatDS:ABS
        EXTRN   _mac32_card:BYTE
        PUBLIC  _end_of_code, _end_of_data

_DATA   SEGMENT
devhdr  dd      -1                      ; the only header
        dw      89C0h                   ; char device, open/close, level 3,
                                        ; generic IOCtl
        dw      offset strategy_entry
        dw      0                       ; no IDC
devname db      'MAC32IN$'              ; until init knows the name: OS/2
                                        ; refuses a driver, before its INIT,
                                        ; whose name a loaded one has, so a
                                        ; second load never got to INIT
        dw      4 dup (0)
        dd      10h                     ; capabilities: InitComplete
devhlp  dd      0
rpsave  dd      0                       ; INIT's packet: the DOS calls may
                                        ; change ES and BX
initok  db      0                       ; 1 once mac32_init returned 0 (or
                                        ; failed, with MAC32_FAILCALLS)
cardflat dd     offset FLAT:_mac32_card ; the IOCtl's parameter (flat; without
                                        ; "offset" a 16:16 pointer)
hfile   dw      0
action  dw      0
nwritten dw     0
dname   db      '\DEV\MAC32$', 0
m_name  db      MAC32_DEVNAME, ': '
m_nomac db      'no \DEV\MAC32$ (PROTMAN.OS2 must load first): not installed', 13, 10
m_nomac_len equ $ - m_nomac
m_refused db    'MAC32$ refused the registration, rc '
m_refused_len equ $ - m_refused
m_rc    db      '0000', 13, 10
IFDEF MAC32_BANNER
m_banner db     MAC32_BANNER, 13, 10
m_banner_len equ $ - m_banner
ENDIF
argsbuf db      128 dup (0)             ; the DEVICE= arguments
_DATA   ENDS

_BSS    SEGMENT
_end_of_data LABEL BYTE
IF MAC32_FIRMWARE                       ; only during INIT
fw_card dd      ?                       ; struct pm32_fwparm: the card
fw_idx  dw      ?                       ;  the file
fw_len  dw      ?                       ;  bytes, or an error
fw_val  dd      ?                       ;  size, or offset
fw_hdev dw      ?                       ; MAC32$
fw_hfile dw     ?                       ; the file
fw_size dd      ?
fw_n    dw      ?                       ; bytes read
fw_dlen dw      ?                       ; the folder's length in fw_path
fw_name db      FW_NAMELEN dup (?)
fw_path db      FW_PATHLEN + FW_NAMELEN dup (?)
fw_buf  db      FW_PIECE dup (?)
ENDIF
_BSS    ENDS

MAINSEG SEGMENT
        ASSUME  CS:MAINSEG, DS:DGROUP

;**************************************************************************
; Function: strategy_entry
; Purpose : The strategy routine: ES:BX the request packet, DS ours.
;**************************************************************************
strategy_entry PROC FAR
        pushad
        push    ds
        push    es
        mov     al, es:[bx+2]
        cmp     al, CMD_INIT
        je      st_init
        cmp     al, CMD_INITCOMPLETE
        je      st_initc
        cmp     initok, 0               ; no card: the MAC is not asked
        je      st_gen
        mov     ax, es                  ; any other: flat rp
        movzx   esi, bx
        mov     dl, 5Bh                 ; DevHlp VirtToLin
        push    es
        push    bx
        call    dword ptr [devhlp]
        pop     bx
        pop     es
        jc      st_gen
        push    eax
        push    word ptr 2              ; mac32_strategy
        call    call32
        add     sp, 6
        mov     es:[bx+3], ax
        jmp     st_out
st_gen: mov     word ptr es:[bx+3], ST_GENFAIL
        jmp     st_out
st_initc:
        mov     ax, ds                  ; flat args
        xor     esi, esi
        mov     si, offset argsbuf
        mov     dl, 5Bh
        push    es
        push    bx
        call    dword ptr [devhlp]
        pop     bx
        pop     es
        jc      st_ic1
        push    eax
        push    word ptr 1              ; mac32_init
        call    call32
        add     sp, 6
IF MAC32_FAILCALLS EQ 0
        or      eax, eax
        jnz     st_ic1
ENDIF
        mov     initok, 1
st_ic1: mov     word ptr es:[bx+3], ST_DONE
        jmp     st_out
st_init:
        call    init
st_out: pop     es
        pop     ds
        popad
        ret
strategy_entry ENDP

;**************************************************************************
; Function: call32
; Purpose : 16-bit side of the thunk: (WORD fn, DWORD a1) on the stack;
;           fn 1 = mac32_init( &mac32_card, a1 ), 2 = mac32_strategy(
;           &mac32_card, a1 ).
; Returns : EAX - the function's result.
;**************************************************************************
call32  PROC NEAR
        push    bp
        mov     bp, sp
        push    ds
        push    es
        push    esi
        push    edi
        push    ebx
        push    dword ptr [bp+6]        ; a1
        movzx   eax, word ptr [bp+4]    ; fn
        push    eax
        jmp     far ptr c32_in          ; JWasm: 66h EA, a 16:32 pointer
c16_back::
        add     sp, 8
        pop     ebx
        pop     edi
        pop     esi
        pop     es
        pop     ds
        pop     bp
        ret
call32  ENDP

;**************************************************************************
; Function: init
; Purpose : INIT at ring 3 (ES:BX the packet): DevHlp, the arguments,
;           the registration.
;**************************************************************************
init    PROC NEAR
        mov     word ptr rpsave, bx
        mov     word ptr rpsave+2, es
        mov     eax, es:[bx+14]         ; the DevHlp entry
        mov     devhlp, eax
IF MAC32_FIRMWARE
        call    fw_folder
ENDIF
        push    es
        push    bx
        mov     si, es:[bx+18]          ; the DEVICE= line
        mov     ax, es:[bx+20]
        mov     di, offset argsbuf
        or      ax, ax
        jz      in_cpend
        mov     es, ax
in_skipn:                               ; the file name
        mov     al, es:[si]
        or      al, al
        jz      in_cpend
        cmp     al, ' '
        je      in_skips
        cmp     al, 9
        je      in_skips
        inc     si
        jmp     in_skipn
in_skips:                               ; the blanks after it
        inc     si
        mov     al, es:[si]
        cmp     al, ' '
        je      in_skips
        cmp     al, 9
        je      in_skips
        mov     cx, 127
in_copy:
        mov     al, es:[si]
        or      al, al
        jz      in_cpend
        cmp     al, 13
        je      in_cpend
        cmp     al, 10
        je      in_cpend
        mov     [di], al
        inc     si
        inc     di
        loop    in_copy
in_cpend:
        mov     byte ptr [di], 0
        pop     bx
        pop     es

        push    ds                      ; DosOpen( name, &h, &action, 0,
        push    offset dname            ;   0, 1, 40h, 0 )
        push    ds
        push    offset hfile
        push    ds
        push    offset action
        push    word ptr 0
        push    word ptr 0
        push    word ptr 0
        push    word ptr 1              ; open if it exists
        push    word ptr 40h            ; deny none, read
        push    word ptr 0
        push    word ptr 0
        call    DOSOPEN
        or      ax, ax
        jz      in_open
        mov     si, offset m_nomac
        mov     cx, m_nomac_len
        jmp     in_fail

in_open:
        push    ds                      ; DosDevIOCtl( m_name, &cardflat,
        push    offset m_name           ;   76h, 81h, h )
        push    ds
        push    offset cardflat
        push    word ptr MAC32_IOC_REGNEXT
        push    word ptr MAC32_IOC_CAT
        push    hfile
        call    DOSDEVIOCTL
        cmp     al, 3                   ; a PROTMAN that does not know it
        je      in_reg70                ;   (8103h: FF03h or 22)
        cmp     al, 22
        jne     in_reg
in_reg70:
        push    word ptr 0              ; the same with 70h, no data
        push    word ptr 0
        push    ds
        push    offset cardflat
        push    word ptr MAC32_IOC_REGISTER
        push    word ptr MAC32_IOC_CAT
        push    hfile
        call    DOSDEVIOCTL
in_reg:
        mov     ebx, dword ptr m_name   ; the name MAC32$ gave the card
        mov     dword ptr devname, ebx
        mov     ebx, dword ptr m_name + 4
        mov     dword ptr devname + 4, ebx
IF MAC32_FIRMWARE
        or      ax, ax
        jnz     in_nofw                 ; refused: no files
        call    fw_load
        xor     ax, ax                  ; whatever came of them
in_nofw:
ENDIF
        push    ax
        push    hfile
        call    DOSCLOSE
        pop     ax
        or      ax, ax
        jz      in_ok
        mov     di, offset m_rc + 4     ; rc in hex
        mov     cx, 4
in_hex: dec     di
        mov     dl, al
        and     dl, 0Fh
        add     dl, '0'
        cmp     dl, '9'
        jbe     in_hex1
        add     dl, 'A' - '9' - 1
in_hex1:
        mov     [di], dl
        shr     ax, 4
        loop    in_hex
        mov     si, offset m_refused
        mov     cx, m_refused_len + 6   ; with m_rc after it
        jmp     in_fail

in_ok:
IFDEF MAC32_BANNER
        mov     si, offset m_banner
        mov     cx, m_banner_len
        call    say
ENDIF
        les     bx, rpsave
        mov     word ptr es:[bx+14], offset _end_of_code
        mov     word ptr es:[bx+16], offset DGROUP:_end_of_data
        mov     word ptr es:[bx+3], ST_DONE
        ret

in_fail:                                ; SI, CX: the text after the name
        call    say
        les     bx, rpsave
        mov     word ptr es:[bx+14], 0
        mov     word ptr es:[bx+16], 0
        mov     word ptr es:[bx+3], ST_QUIETFAIL
        ret
init    ENDP

;**************************************************************************
; Function: say
; Purpose : One line on the screen at INIT: the device name and a text.
; Parameters: SI, CX - the text (DS) and its length.
; Notes   : The DOS calls may change ES and BX.
;**************************************************************************
say     PROC NEAR
        push    si
        push    cx
        push    word ptr 1              ; DosWrite( 1, name, 10, &n )
        push    ds
        push    offset m_name
        push    word ptr 10
        push    ds
        push    offset nwritten
        call    DOSWRITE
        pop     cx
        pop     si
        push    word ptr 1              ; DosWrite( 1, text, len, &n )
        push    ds
        push    si
        push    cx
        push    ds
        push    offset nwritten
        call    DOSWRITE
        ret
say     ENDP

_end_of_code LABEL BYTE
IF MAC32_FIRMWARE                       ; only during INIT

;**************************************************************************
; Function: fw_folder
; Purpose : The folder of the driver's own file, from the DEVICE= line,
;           into fw_path, with its last \ (or : without a folder).
; Parameters: ES:BX - INIT's packet. All registers but AX kept.
;**************************************************************************
fw_folder PROC NEAR
        push    es
        push    bx
        push    si
        push    di
        push    cx
        mov     fw_dlen, 0
        mov     si, es:[bx+18]
        mov     ax, es:[bx+20]
        or      ax, ax
        jz      ff_out
        mov     es, ax
        mov     di, offset fw_path
        mov     cx, FW_PATHLEN - 1
ff_next:
        mov     al, es:[si]
        cmp     al, ' '                 ; the end: NUL, blank, tab
        jbe     ff_out
        mov     [di], al
        inc     si
        inc     di
        cmp     al, '\'
        je      ff_mark
        cmp     al, '/'
        je      ff_mark
        cmp     al, ':'
        jne     ff_loop
ff_mark:
        mov     ax, di
        sub     ax, offset fw_path
        mov     fw_dlen, ax
ff_loop:
        loop    ff_next
ff_out: pop     cx
        pop     di
        pop     si
        pop     bx
        pop     es
        ret
fw_folder ENDP

;**************************************************************************
; Function: fw_ioctl
; Purpose : One IOCtl of MAC32$ with the parameter fw_card.
; Parameters: CX - the function; SI - the data's offset, 0: none.
; Returns : AX - 0 or the error, flags set.
;**************************************************************************
fw_ioctl PROC NEAR
        xor     ax, ax
        or      si, si
        jz      fi_nodat
        mov     ax, ds
fi_nodat:
        push    ax                      ; DosDevIOCtl( data, &fw_card,
        push    si                      ;   function, 81h, h )
        push    ds
        push    offset fw_card
        push    cx
        push    word ptr MAC32_IOC_CAT
        push    fw_hdev
        call    DOSDEVIOCTL
        or      ax, ax
        ret
fw_ioctl ENDP

;**************************************************************************
; Function: fw_seek
; Purpose : DosChgFilePtr( fw_hfile, 0, CX, &fw_size ).
; Parameters: CX - 0 from the start, 2 from the end.
; Returns : AX - 0 or the error, flags set.
;**************************************************************************
fw_seek PROC NEAR
        push    fw_hfile
        push    word ptr 0
        push    word ptr 0
        push    cx
        push    ds
        push    offset fw_size
        call    DOSCHGFILEPTR
        or      ax, ax
        ret
fw_seek ENDP

;**************************************************************************
; Function: fw_load
; Purpose : Asks MAC32$ for the MAC's file names, one after the other, reads
;           each file and hands it over. MAC32$ writes the log.
; Notes   : A PROTMAN before MAC32 1.2 refuses the first call: no files.
;**************************************************************************
fw_load PROC NEAR
        mov     eax, cardflat
        mov     fw_card, eax
        mov     ax, hfile
        mov     fw_hdev, ax
        mov     fw_idx, 0
fl_next:
        mov     fw_len, 0
        mov     fw_val, 0
        mov     cx, MAC32_IOC_FWNAME
        mov     si, offset fw_name
        call    fw_ioctl
        jnz     fl_done                 ; no more
        cmp     fw_name, 0
        je      fl_skip
        mov     di, offset fw_path      ; folder + name
        add     di, fw_dlen
        mov     si, offset fw_name
        mov     cx, FW_NAMELEN
fl_copy:
        mov     al, [si]
        mov     [di], al
        inc     si
        inc     di
        loop    fl_copy

        push    ds                      ; DosOpen( path, &h, &action, 0,
        push    offset fw_path          ;   0, 1, 20A0h, 0 )
        push    ds
        push    offset fw_hfile
        push    ds
        push    offset action
        push    word ptr 0
        push    word ptr 0
        push    word ptr 0
        push    word ptr 1              ; open if it exists
        push    word ptr 20A0h          ; read, deny write, not inherited,
        push    word ptr 0              ;  errors to us, no pop-up
        push    word ptr 0
        call    DOSOPEN
        or      ax, ax
        jnz     fl_end                  ; AX the error
        mov     cx, 2                   ; its size
        call    fw_seek
        jnz     fl_close
        mov     eax, fw_size
        mov     fw_val, eax
        xor     cx, cx
        call    fw_seek
        jnz     fl_close
        mov     cx, MAC32_IOC_FWBEGIN
        xor     si, si
        call    fw_ioctl
        jnz     fl_close                ; refused; the end is refused, too
        mov     fw_val, 0
fl_read:
        push    fw_hfile                ; DosRead( h, buf, n, &n )
        push    ds
        push    offset fw_buf
        push    word ptr FW_PIECE
        push    ds
        push    offset fw_n
        call    DOSREAD
        or      ax, ax
        jnz     fl_close
        mov     ax, fw_n
        or      ax, ax
        jz      fl_close                ; the end, AX 0
        mov     fw_len, ax
        mov     cx, MAC32_IOC_FWDATA
        mov     si, offset fw_buf
        call    fw_ioctl
        jnz     fl_close
        movzx   eax, fw_n
        add     fw_val, eax
        jmp     fl_read
fl_close:
        push    ax
        push    fw_hfile
        call    DOSCLOSE
        pop     ax
fl_end: mov     fw_len, ax              ; 0 or the error
        mov     cx, MAC32_IOC_FWEND
        xor     si, si
        call    fw_ioctl
fl_skip:
        inc     fw_idx
        jmp     fl_next
fl_done:
        ret
fw_load ENDP
ENDIF
MAINSEG ENDS

CODE32  SEGMENT
        ASSUME  CS:CODE32, DS:NOTHING, ES:NOTHING
        EXTRN   KEE_40:NEAR, KEE_41:NEAR
        EXTRN   _mac32_init:NEAR, _mac32_strategy:NEAR

;**************************************************************************
; c32_in: the 32-bit side of call32. On entry the 16:16 stack holds fn
; and a1 (upwards).
;**************************************************************************
c32_in::
        movzx   esp, sp
        movzx   ebp, bp
        mov     ax, DosFlatDS
        mov     ds, ax
        mov     es, ax
        call    KEE_41                  ; SS:ESP flat
        cld
        mov     eax, [esp]              ; fn
        mov     ecx, [esp+4]            ; a1
        mov     edx, offset FLAT:_mac32_card
        push    ecx
        push    edx
        cmp     eax, 1
        je      ci_init
        call    _mac32_strategy
        add     esp, 8
        jmp     ci_back
ci_init:
        call    _mac32_init
        add     esp, 8
        test    eax, eax
        jz      ci_back
        mov     edx, offset FLAT:_mac32_card
        mov     ecx, [edx+CARD_SVC]
        jecxz   ci_back
        push    eax
        push    edx
        call    dword ptr [ecx+SVC_UNREGISTER]
        add     esp, 4
        pop     eax
ci_back:
        push    eax
        call    KEE_40                  ; back to the 16:16 stack
        pop     eax
        jmp     far ptr c16_back

CODE32  ENDS

        END
