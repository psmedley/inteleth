; SPDX-License-Identifier: GPL-2.0-only
;
; startup16.asm - 16-bit device driver headers, Ring-3 INIT helper bounce, strategy stubs,
; IRQ entry stub and DevHlp 32->16 trampoline (Open Watcom WASM, LX PHYSDEVICE).
;
; Architecture (modeled on uniaud32 and OS/2 MultiMac drivers):
;   DATA16 offset 0 holds two chained PDD headers:
;     1. E1KHLP$  - internal helper used only during CONFIG.SYS CMD_INIT to bounce from
;                   Ring 3 (IOPL) to Ring 0 (CPL 0) so 32-bit CODE32 can be entered and
;                   locked with KernVMLock.
;     2. E1KEM$   - the NDIS MAC driver; reading \DEV\E1KEM$ returns the status text.
;   Must be linked FIRST so help_header starts at DATA16:0000.

        .386p

        include segments.inc

; Device header attributes and capabilities
; Note: bit 14 (0x4000) is DEV_IDC (IDC entry point), NOT IOCTL; keep it clear since IDC = 0.
ATTR_CHAR         equ 08000h
ATTR_OPENCLOSE    equ 00800h
ATTR_LEVEL3       equ 00180h
ATTR_DRV          equ ATTR_CHAR + ATTR_OPENCLOSE + ATTR_LEVEL3

CAP_IOCTL2        equ 00001h
CAP_16MB          equ 00002h
CAP_INITCOMPLETE  equ 00010h
CAP_DRV_LO        equ CAP_IOCTL2 + CAP_16MB + CAP_INITCOMPLETE

; Request packet status bits
STDON             equ 00100h
STERR             equ 08000h
ERR_BAD_CMD       equ 00003h
ERR_GEN_FAIL      equ 0000Ch

; Strategy commands
CMD_INIT          equ 00h
CMD_OPEN          equ 0Dh
CMD_CLOSE         equ 0Eh
CMD_GENIOCTL      equ 10h

; Request packet field offsets (packed 1-byte layout)
RP_CMD            equ 2
RP_STATUS         equ 3
RP_IOCTL_FUNC     equ 14
RP_INIT_DEVHLP    equ 14
RP_INIT_CODEEND   equ 14
RP_INIT_DATAEND   equ 16

; DosOpen flags (16-bit Ring-3 INIT API)
OPEN_EXISTS       equ 00001h
OPEN_MODE_RO      equ 00040h    ; OPEN_SHARE_DENYNONE | OPEN_ACCESS_READONLY

; External 32-bit entry points in CODE32 (declared inside CODE32 so WASM knows use32)
CODE32 segment
        extrn INIT32_             : far
        extrn PI_FEED32_          : far
        extrn INIT32_DONE_        : far
        extrn STRATEGY32_         : far
        extrn IRQ32_              : far
        extrn CTXHOOK32_          : far
        extrn TIMER32_            : far
        extrn thunk1632_devhelp   : far
        extrn thunk1632_psd       : far
        extrn thunk1632_rm        : far
CODE32 ends

; External 16-bit helpers in ndis16.asm and end16.asm
DATA16 segment
        extrn __OffFinalDS16      : byte
        extrn ndis16_base         : byte
DATA16 ends

CODE16 segment
        extrn __OffFinalCS16      : byte
        extrn ndis16_register_protman : near
        extrn DOSOPEN             : far
        extrn DOSCLOSE            : far
        extrn DOSREAD             : far
        extrn DOSWRITE            : far
        extrn DOSDEVIOCTL         : far
CODE16 ends

; ===========================================================================================
; DATA16 (Object 1)
; ===========================================================================================
DATA16 segment

; Header 1: E1KHLP$ (MUST be at DATA16:0000)
        public help_header
help_header:
        dw offset DATA16:em_header
        dw seg    DATA16:em_header
        dw ATTR_DRV
        dw offset CODE16:help_stub_strategy
        dw 0                            ; no IDC entry
        db 'E1KHLP$ '                   ; 8-byte helper device name
        db 8 dup (0)                    ; reserved
        dw CAP_DRV_LO
        dw 0

; Header 2: E1KEM$ (NDIS MAC device)
        public em_header
em_header:
        dd -1                           ; end of header chain
        dw ATTR_DRV
        dw offset CODE16:em_stub_strategy
        dw 0                            ; no IDC entry
        db 'E1KEM$  '                   ; 8-byte device name (DriverName in PROTOCOL.INI and the NIF)
        db 8 dup (0)                    ; reserved
        dw CAP_DRV_LO
        dw 0

        public DevHelpInit
DevHelpInit     dd 0                    ; 16:16 DevHlp entry point captured at INIT

InitPktSeg      dw 0
InitPktOff      dw 0
fOpen           dw 0

; Shared INIT data block (layout MUST match INIT16_SHARED in os2dd.h byte-for-byte!)
        public init16_base
init16_base:
init16_rc           dw 0                ; out from INIT32_: 0 = ok, else status word
init16_stop         dw 0                ; out from INIT32_: non-zero if /S1..S4 stopped early
init16_ndis_rc      dw 0                ; in to INIT32_DONE_: PROTMAN$ register rc (0 = ok)
init16_plen         dw 0                ; bytes in init16_pbuf for PI_FEED32_
init16_mlen         dw 0                ; bytes accumulated in init16_mbuf for DosWrite
        public init16_gdt_sels
init16_gdt_sels     dw 16 dup (0)       ; 16:16 scratch array for AllocGDTSelector
init16_pbuf         db 256 dup (0)      ; PROTOCOL.INI read chunk
init16_mbuf         db 1024 dup (0)     ; /V boot banner output buffer

; ACPI.PSD IDC (ACPICA$): attach record filled by DevHlp AttachDD (ofs/cs real, ofs/cs prot, ds real, ds prot),
; and the fixed request packet that returns the PSD function-table pointer at offset 13h.
        public psd_name
psd_name        db 'ACPICA$', 0
        public psd_pkt
psd_pkt         db 1Dh, 0, 10h, 0, 0, 0, 0, 0
                db 0, 0, 0, 0, 0, 88h, 9Fh, 0
                db 0, 0, 0
psd_res         db 10 dup (0)
; Resource Manager (RESMGR$) IDC record and a scratch block for the RM structures (all RM pointers are 16:16 into DATA16)
        public rm_name
rm_name         db 'RESMGR$', 0
        public rm_sv_ds
rm_sv_ds        dw 0
        public rm_sv_es
rm_sv_es        dw 0
        public rm_blk
rm_blk          db 384 dup (0)             ; RM structures (flat-accessible from the 32-bit code, 16:16 pointers for the RM)
        public rm_att
rm_att          dw 6 dup (0)               ; rm_blk + 384: RESMGR$ IDC record (filled by the driver-chain walk in pci.c)
        public psd_att
psd_att         dw 6 dup (0)               ; rm_blk + 396: ACPICA$ IDC record
szHelpName      db 'E1KHLP$', 0
szProtoIni      db '\IBMCOM\PROTOCOL.INI', 0

DATA16 ends

; ===========================================================================================
; CODE16 (Object 2)
; ===========================================================================================
CODE16 segment
        assume cs:CODE16, ds:DATA16

; ---- Helper device (E1KHLP$) strategy routine --------------------------------------------
; Used ONLY during CONFIG.SYS INIT to execute 32-bit Ring-0 code (INIT32_, PI_FEED32_,
; INIT32_DONE_).
        align 2
help_stub_strategy proc far
        enter   0, 0
        and     sp, 0FFFCh
        pushad
        push    ds
        push    es
        push    fs
        push    gs

        mov     ax, DATA16
        mov     ds, ax
        movzx   ebp, bp

        movzx   eax, byte ptr es:[bx + RP_CMD]
        cmp     eax, CMD_INIT
        je      short @@h_init
        cmp     eax, CMD_OPEN
        je      short @@h_open
        cmp     eax, CMD_GENIOCTL
        je      short @@h_ioctl
        cmp     eax, CMD_CLOSE
        je      short @@h_close

        mov     ax, STDON + STERR + ERR_BAD_CMD
        jmp     short @@h_ret

@@h_init:
        mov     eax, dword ptr es:[bx + RP_INIT_DEVHLP]
        mov     dword ptr DevHelpInit, eax
        mov     word ptr es:[bx + RP_INIT_CODEEND], offset CODE16:__OffFinalCS16
        mov     word ptr es:[bx + RP_INIT_DATAEND], offset DATA16:__OffFinalDS16
        mov     ax, STDON
        jmp     short @@h_ret

@@h_open:
        cmp     word ptr fOpen, 0
        je      short @@h_ok
        mov     word ptr fOpen, 0
        ; Pass InitPktSeg:InitPktOff in EAX (16:16), DATA16 selector in DX,
        ; offset init16_base in CX, offset ndis16_base in SI
        mov     ax, word ptr InitPktSeg
        shl     eax, 16
        mov     ax, word ptr InitPktOff
        mov     dx, DATA16
        mov     cx, offset DATA16:init16_base
        mov     si, offset DATA16:ndis16_base
        call    far ptr FLAT:INIT32_
        ; Always succeed DosOpen so device_init gets hHelp to finish INIT and close cleanly
        jmp     short @@h_ok

@@h_ioctl:
        ; func 1: PROTOCOL.INI chunk already sitting in DATA16:init16_pbuf
        call    far ptr FLAT:PI_FEED32_
        jmp     short @@h_ok
@@h_close:
        ; Ring-0 finalization of INIT (PROTOCOL.INI flush + /V banner formatting)
        call    far ptr FLAT:INIT32_DONE_

@@h_ok:
        mov     ax, STDON
@@h_ret:
        mov     word ptr es:[bx + RP_STATUS], ax
        pop     gs
        pop     fs
        pop     es
        pop     ds
        popad
        leave
        retf
help_stub_strategy endp

; ---- Main device (E1KEM$) strategy routine ----------------------------------------------
        align 2
em_stub_strategy proc far
        enter   0, 0
        and     sp, 0FFFCh
        pushad
        push    ds
        push    es
        push    fs
        push    gs

        mov     ax, DATA16
        mov     ds, ax
        movzx   ebp, bp

        movzx   eax, byte ptr es:[bx + RP_CMD]
        cmp     eax, CMD_INIT
        je      short @@w_init

        ; All post-INIT strategy commands run at Ring 0: pass 16:16 RP pointer in EAX
        mov     ax, es
        shl     eax, 16
        mov     ax, bx
        call    far ptr FLAT:STRATEGY32_
        mov     word ptr es:[bx + RP_STATUS], ax
        jmp     short @@w_done

@@w_init:
        mov     word ptr InitPktSeg, es
        mov     word ptr InitPktOff, bx
        mov     word ptr fOpen, 1
        call    device_init
        mov     word ptr es:[bx + RP_STATUS], ax
        mov     word ptr es:[bx + RP_INIT_CODEEND], offset CODE16:__OffFinalCS16
        mov     word ptr es:[bx + RP_INIT_DATAEND], offset DATA16:__OffFinalDS16

@@w_done:
        pop     gs
        pop     fs
        pop     es
        pop     ds
        popad
        leave
        retf
em_stub_strategy endp

; ---- Ring-3 INIT helper (runs inside E1KEM$ CMD_INIT at CPL 3) --------------------------
; Local frame:
;   [bp-2]  hHelp
;   [bp-4]  usAction
;   [bp-6]  hIni
;   [bp-8]  cbRead / cbWritten
        align 2
device_init proc near
        enter   8, 0
        push    es
        push    bx
        push    si
        push    di

        ; 1. Open E1KHLP$ -> Ring-0 INIT32_ (KernVMLock, args, mem_init, pci_find)
        push    seg DATA16
        push    offset DATA16:szHelpName
        push    ss
        lea     ax, [bp - 2]
        push    ax
        push    ss
        lea     ax, [bp - 4]
        push    ax
        push    dword ptr 0
        push    word ptr 0
        push    word ptr OPEN_EXISTS
        push    word ptr OPEN_MODE_RO
        push    dword ptr 0
        call    DOSOPEN
        cmp     ax, 0
        jne     @@open_fail

        ; If INIT32_ failed or hit /S1../S4 early-stop, skip PROTMAN$ and PROTOCOL.INI
        cmp     word ptr init16_rc, 0
        jne     @@close_help
        cmp     word ptr init16_stop, 0
        jne     @@close_help

        ; 2. Register NDIS 2.0.1 MAC with \DEV\PROTMAN$ (Ring 3)
        call    ndis16_register_protman
        mov     word ptr init16_ndis_rc, ax

        ; 3. Read \IBMCOM\PROTOCOL.INI in 256-byte chunks -> feed to Ring-0 via E1KHLP$ IOCtl
        push    seg DATA16
        push    offset DATA16:szProtoIni
        push    ss
        lea     ax, [bp - 6]
        push    ax
        push    ss
        lea     ax, [bp - 4]
        push    ax
        push    dword ptr 0
        push    word ptr 0
        push    word ptr OPEN_EXISTS
        push    word ptr OPEN_MODE_RO
        push    dword ptr 0
        call    DOSOPEN
        cmp     ax, 0
        jne     @@close_help

@@ini_loop:
        push    word ptr [bp - 6]               ; hIni
        push    seg DATA16
        push    offset DATA16:init16_pbuf
        push    word ptr 256
        push    ss
        lea     ax, [bp - 8]
        push    ax
        call    DOSREAD
        cmp     ax, 0
        jne     @@ini_close
        mov     ax, word ptr [bp - 8]
        or      ax, ax
        jz      @@ini_close
        mov     word ptr init16_plen, ax

        ; Bounce chunk to Ring-0 PI_FEED32_
        push    dword ptr 0                     ; pData = NULL
        push    dword ptr 0                     ; pParm = NULL
        push    word ptr 0001h                  ; func = 01h (PI_FEED)
        push    word ptr 0099h                  ; cat  = 99h
        push    word ptr [bp - 2]               ; hHelp
        call    DOSDEVIOCTL
        jmp     short @@ini_loop

@@ini_close:
        push    word ptr [bp - 6]
        call    DOSCLOSE

@@close_help:
        ; 4. Close E1KHLP$ -> triggers Ring-0 INIT32_DONE_ (flushes PROTOCOL.INI + builds /V banner)
        push    word ptr [bp - 2]
        call    DOSCLOSE

        ; 5. Print any boot messages accumulated in init16_mbuf to stdout (handle 1)
        mov     ax, word ptr init16_mlen
        or      ax, ax
        jz      @@ret_status
        push    word ptr 0001h                  ; stdout
        push    seg DATA16
        push    offset DATA16:init16_mbuf
        push    ax
        push    ss
        lea     ax, [bp - 8]
        push    ax
        call    DOSWRITE

@@ret_status:
        mov     ax, word ptr init16_rc
        or      ax, ax
        jnz     short @@out
        mov     ax, STDON
        jmp     short @@out

@@open_fail:
        mov     ax, STDON + STERR + ERR_GEN_FAIL
@@out:
        pop     di
        pop     si
        pop     bx
        pop     es
        leave
        ret
device_init endp

; ---- 16-bit IRQ handler stub (registered with DevHlp_SetIRQ) -----------------------------
; Aligns 16-bit SP to 4 bytes and clears EBP[31:16] for KernThunkStackTo32, while
; preserving Carry Flag (CF=0 ours, CF=1 not ours) across pop/leave/retf.
        align 2
        public irq_entry_16
irq_entry_16 proc far
        enter   0, 0
        and     sp, 0FFFCh
        push    ebp
        movzx   ebp, bp
        call    far ptr FLAT:IRQ32_
        pop     ebp
        leave
        retf
irq_entry_16 endp

; ---- 16-bit Context Hook stub (registered with DevHlp_AllocateCtxHook 63h) ---------------
; Runs as a serialized 16-bit PDD context hook (matching original 16-bit driver SMP model
; with OS/2 TCPIP/SOCKETS.SYS). Preserves all registers and returns via 16-bit RETF.
        align 2
        public ctxhook_entry_16
ctxhook_entry_16 proc far
        enter   0, 0
        and     sp, 0FFFCh
        pushad
        push    ds
        push    es
        push    fs
        push    gs
        mov     ax, DATA16
        mov     ds, ax
        movzx   ebp, bp
        cld
        call    far ptr FLAT:CTXHOOK32_
        pop     gs
        pop     fs
        pop     es
        pop     ds
        popad
        leave
        retf
ctxhook_entry_16 endp

; ---- 16-bit timer tick stub (registered with DevHlp_SetTimer 1Dh) -----------------------
; Fallback for machines where the device's interrupt line never reaches the driver: every tick
; the 32-bit side checks CSR_INT like the IRQ handler does. Preserves all registers; RETF.
        align 2
        public timer_entry_16
timer_entry_16 proc far
        enter   0, 0
        and     sp, 0FFFCh
        pushad
        push    ds
        push    es
        push    fs
        push    gs
        mov     ax, DATA16
        mov     ds, ax
        movzx   ebp, bp
        cld
        call    far ptr FLAT:TIMER32_
        pop     gs
        pop     fs
        pop     es
        pop     ds
        popad
        leave
        retf
timer_entry_16 endp

; ---- ACPI.PSD IDC call (entered via far jmp from CODE32:PsdCall, stack already thunked to 16-bit) ----
; Returns EAX = function-table pointer written by the PSD at psd_pkt+13h (0 = no PSD / failure).
        align 2
        public psd_idc_16
psd_idc_16 proc far
        push    ds
        push    es
        pushad
        mov     ax, DATA16
        mov     ds, ax
        mov     es, ax
        xor     eax, eax
        mov     dword ptr psd_res, eax
        cmp     dword ptr psd_att + 4, eax
        je      short @@pi_done
        push    dword ptr psd_att + 4        ; PSD IDC entry (off:cs)
        mov     bp, sp
        mov     ax, word ptr psd_att + 0Ah   ; PSD data selector
        push    es
        mov     bx, offset DATA16:psd_pkt
        push    bx
        mov     ds, ax
        call    dword ptr ss:[bp]
        add     sp, 8
        mov     ax, DATA16
        mov     ds, ax
        mov     es, ax
@@pi_done:
        mov     eax, dword ptr psd_res
        mov     bp, sp
        mov     dword ptr ss:[bp + 28], eax  ; into the saved EAX slot of PUSHAD
        popad
        pop     es
        pop     ds
        jmp     far ptr FLAT:thunk1632_psd
psd_idc_16 endp

; ---- Resource Manager IDC call (entered via far jmp from CODE32:RmCallT) ---------------------------------------
; AX = RM function number; SP points at the C-style argument block. Reproduces the call frame the OS/2 RM entry expects
; (the same sequence Drv32's CallRM uses). Returns EAX = RM return code (AX zero-extended).
        align 2
        public rm_idc_16
rm_idc_16 proc far
        mov     bx, es                          ; keep the caller's (flat) DS/ES: the stack thunk back needs them
        mov     cx, DATA16
        mov     es, cx
        mov     es:rm_sv_es, bx
        mov     bx, ds
        mov     es:rm_sv_ds, bx
        mov     ds, cx
        push    cs
        push    offset CODE16:@@rm_ret
        enter   0, 0
        sub     sp, 4
        enter   0, 0
        push    ax
        call    dword ptr rm_att + 4
@@rm_ret:
        mov     cx, DATA16
        mov     ds, cx
        mov     bx, rm_sv_es
        mov     cx, rm_sv_ds
        mov     es, bx
        mov     ds, cx
        movzx   eax, ax
        jmp     far ptr FLAT:thunk1632_rm
rm_idc_16 endp

; ---- DevHlp 32->16 trampoline ------------------------------------------------------------
; Entered via far jmp from CODE32:DevHlp with stack already thunked to 16-bit.
; Loads both DS and ES with DATA16 so 16-bit OS2KRNL DevHlp never sees flat 32-bit ES (0160).
; Preserves all DevHlp input/output registers and Carry Flag.
        align 2
        public thunk3216_devhelp
thunk3216_devhelp:
        push    ds
        push    es
        push    DATA16
        pop     ds
        push    DATA16
        pop     es
        call    dword ptr DevHelpInit
        pop     es
        pop     ds
        jmp     far ptr FLAT:thunk1632_devhelp

CODE16 ends

        end
