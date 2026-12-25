; SPDX-License-Identifier: GPL-2.0-only
;
; rt32.asm - 32-bit SMP-safe 16<->32 thunks, DevHlp trampoline & wrappers, and low-level
; 32-bit runtime/SMP/port/memory primitives (Open Watcom WASM, LX PHYSDEVICE).
;
; CRITICAL SMP INVARIANT:
;   Unlike uniaud32's non-reentrant DevThunkStackTo32 macro, THUNK_TO_32 and THUNK_TO_16
;   never touch any global stackbase/stacksel variables. All saves are stack-local, and
;   EAX, ECX, EDX and EFLAGS are preserved across KernThunkStackTo32 / KernThunkStackTo16
;   (working around the known OS/2 kernel EFLAGS clobber bug).

        .586p

        include segments.inc

; -------------------------------------------------------------------------------------------
; SMP-safe stack thunk macros (preserve EAX, ECX, EDX, EFLAGS)
; -------------------------------------------------------------------------------------------
THUNK_TO_32 macro
        push    eax
        push    ecx
        push    edx
        pushfd
        call    KernThunkStackTo32
        popfd
        pop     edx
        pop     ecx
        pop     eax
endm

THUNK_TO_16 macro
        push    eax
        push    ecx
        push    edx
        pushfd
        call    KernThunkStackTo16
        popfd
        pop     edx
        pop     ecx
        pop     eax
endm

LOAD_FLAT_DS macro
        push    eax
        mov     eax, DOS32FLATDS
        mov     ds, eax
        mov     es, eax
        pop     eax
endm

; -------------------------------------------------------------------------------------------
; External imports and symbols
; -------------------------------------------------------------------------------------------
DATA16 segment
        extrn DOS32FLATDS             : abs
        extrn init16_gdt_sels         : word
        extrn psd_name                : byte
        extrn psd_att                 : word
        extrn rm_name                 : byte
        extrn rm_att                  : word
        extrn rm_blk                  : byte
DATA16 ends

CODE16 segment
        extrn thunk3216_devhelp       : far
        extrn irq_entry_16            : far
        extrn ctxhook_entry_16        : far
        extrn timer_entry_16          : far
        extrn psd_idc_16              : far
        extrn rm_idc_16               : far
        extrn ndis16_tramp_rxchain    : far
        extrn ndis16_tramp_indcomplete: far
CODE16 ends

; -------------------------------------------------------------------------------------------
; Start markers for KernVMLock (FIRSTCODE32 and BSS32)
; -------------------------------------------------------------------------------------------
FIRSTCODE32 segment
        public __OffBeginCS32
__OffBeginCS32  label byte
FIRSTCODE32 ends

FIRSTDATA32 segment
        public __OffBeginDS32
__OffBeginDS32  label byte
FIRSTDATA32 ends

; -------------------------------------------------------------------------------------------
; 16:32 far call descriptors in DATA32 for upward 32->16 NDIS protocol calls
; -------------------------------------------------------------------------------------------
DATA32 segment
ndis16_rxchain_1632     dd offset CODE16:ndis16_tramp_rxchain
                        dw seg    CODE16:ndis16_tramp_rxchain
                        dw 0
rm16_blk_far            dw offset DATA16:rm_blk         ; 16:16 pointer to DATA16:rm_blk (offset, selector)
                        dw seg    DATA16:rm_blk
rm_ret_save             dd 0
rm_ebp_save             dd 0
ndis16_indcomp_1632     dd offset CODE16:ndis16_tramp_indcomplete
                        dw seg    CODE16:ndis16_tramp_indcomplete
                        dw 0
DATA32 ends

; -------------------------------------------------------------------------------------------
; CODE32 (Object 3)
; -------------------------------------------------------------------------------------------
CODE32 segment
        assume cs:FLAT, ds:FLAT, es:FLAT

        extrn KernThunkStackTo16 : near
        extrn KernThunkStackTo32 : near

        ; 32-bit C __cdecl entry points
        extrn _rt_init32         : near
        extrn _ndis_pi_feed      : near
        extrn _rt_init32_done    : near
        extrn _rt_strategy32     : near
        extrn _dd_irq_c          : near
        extrn _dd_hook_c         : near
        extrn _dd_timer_c        : near
        extrn _ndis_c_sysreq     : near
        extrn _ndis_c_genreq     : near
        extrn _ndis_c_transmit   : near
        extrn _ndis_c_transfer   : near
        extrn _ndis_c_release    : near
        extrn _ndis_c_indon      : near
        extrn _ndis_c_indoff     : near

; ===========================================================================================
; 16 -> 32 Entry Thunks (entered via 16:32 "call far ptr FLAT:..." from CODE16)
; ===========================================================================================

; INIT32_: EAX = init_rp_fp16, DX = DATA16 sel, CX = off init16_base, SI = off ndis16_base
        align 4
        public INIT32_
INIT32_ proc far
        push    ds
        push    es
        push    fs
        push    gs
        push    ebx
        LOAD_FLAT_DS
        movzx   edx, dx
        movzx   ecx, cx
        movzx   esi, si
        THUNK_TO_32
        push    esi
        push    ecx
        push    edx
        push    eax
        call    _rt_init32
        add     esp, 16
        THUNK_TO_16
        pop     ebx
        pop     gs
        pop     fs
        pop     es
        pop     ds
        retf
INIT32_ endp

; PI_FEED32_: called from E1KHLP$ CMD_GENIOCTL func 1 during INIT
        align 4
        public PI_FEED32_
PI_FEED32_ proc far
        push    ds
        push    es
        push    fs
        push    gs
        LOAD_FLAT_DS
        THUNK_TO_32
        call    _ndis_pi_feed
        THUNK_TO_16
        pop     gs
        pop     fs
        pop     es
        pop     ds
        retf
PI_FEED32_ endp

; INIT32_DONE_: called from E1KHLP$ CMD_CLOSE at end of INIT
        align 4
        public INIT32_DONE_
INIT32_DONE_ proc far
        push    ds
        push    es
        push    fs
        push    gs
        LOAD_FLAT_DS
        THUNK_TO_32
        call    _rt_init32_done
        THUNK_TO_16
        pop     gs
        pop     fs
        pop     es
        pop     ds
        retf
INIT32_DONE_ endp

; STRATEGY32_: EAX = 16:16 request packet pointer; returns status WORD in EAX
        align 4
        public STRATEGY32_
STRATEGY32_ proc far
        push    ds
        push    es
        push    fs
        push    gs
        LOAD_FLAT_DS
        THUNK_TO_32
        push    eax
        call    _rt_strategy32
        add     esp, 4
        THUNK_TO_16
        pop     gs
        pop     fs
        pop     es
        pop     ds
        retf
STRATEGY32_ endp

; IRQ32_: called from CODE16:irq_entry_16; returns CF=0 (ours) or CF=1 (not ours)
        align 4
        public IRQ32_
IRQ32_ proc far
        pushad
        push    ds
        push    es
        push    fs
        push    gs
        LOAD_FLAT_DS
        pushfd
        cld
        THUNK_TO_32
        call    _dd_irq_c
        mov     ebx, eax                ; preserve 0/1 result across THUNK_TO_16
        THUNK_TO_16
        test    ebx, ebx
        jz      short @@irq_notours
        pop     ebx                     ; ours, EOI sent: return with interrupts off (see dd_irq_c)
        and     ebx, NOT 200h
        push    ebx
        popfd
        pop     gs
        pop     fs
        pop     es
        pop     ds
        popad
        clc
        retf
@@irq_notours:
        popfd                           ; not ours: the next handler gets the flags we got
        pop     gs
        pop     fs
        pop     es
        pop     ds
        popad
        stc
        retf
IRQ32_ endp

; TIMER32_: called from CODE16:timer_entry_16 (DevHlp_SetTimer tick)
        align 4
        public TIMER32_
TIMER32_ proc far
        push    ds
        push    es
        push    fs
        push    gs
        LOAD_FLAT_DS
        THUNK_TO_32
        call    _dd_timer_c
        THUNK_TO_16
        pop     gs
        pop     fs
        pop     es
        pop     ds
        retf
TIMER32_ endp

; CTXHOOK32_: called from CODE16:ctxhook_entry_16 (16-bit serialized DevHlp context hook)
        align 4
        public CTXHOOK32_
CTXHOOK32_ proc far
        push    ds
        push    es
        push    fs
        push    gs
        LOAD_FLAT_DS
        THUNK_TO_32
        call    _dd_hook_c
        THUNK_TO_16
        pop     gs
        pop     fs
        pop     es
        pop     ds
        retf
CTXHOOK32_ endp

; ---- NDIS 16 -> 32 thunks ----------------------------------------------------------------

; EAX=param1, EDX=param2, ECX=param3, ESI=opcode
        align 4
        public NDIS_SYSREQ32_
NDIS_SYSREQ32_ proc far
        push    ds
        push    es
        push    fs
        push    gs
        LOAD_FLAT_DS
        THUNK_TO_32
        push    esi                     ; opcode
        push    ecx                     ; param3
        push    edx                     ; param2
        push    eax                     ; param1
        call    _ndis_c_sysreq
        add     esp, 16
        THUNK_TO_16
        pop     gs
        pop     fs
        pop     es
        pop     ds
        retf
NDIS_SYSREQ32_ endp

; EAX=protID, EDX=reqHandle, ECX=param1, ESI=param2, EDI=opcode
        align 4
        public NDIS_GENREQ32_
NDIS_GENREQ32_ proc far
        push    ds
        push    es
        push    fs
        push    gs
        LOAD_FLAT_DS
        THUNK_TO_32
        push    edi                     ; opcode
        push    esi                     ; param2
        push    ecx                     ; param1
        push    edx                     ; reqHandle
        push    eax                     ; protID
        call    _ndis_c_genreq
        add     esp, 20
        THUNK_TO_16
        pop     gs
        pop     fs
        pop     es
        pop     ds
        retf
NDIS_GENREQ32_ endp

; EAX=protID, EDX=reqHandle, ECX=pTCBufferD (16:16)
        align 4
        public NDIS_TRANSMIT32_
NDIS_TRANSMIT32_ proc far
        push    ds
        push    es
        push    fs
        push    gs
        LOAD_FLAT_DS
        THUNK_TO_32
        push    ecx                     ; pTCBufferD
        push    edx                     ; reqHandle
        push    eax                     ; protID
        call    _ndis_c_transmit
        add     esp, 12
        THUNK_TO_16
        pop     gs
        pop     fs
        pop     es
        pop     ds
        retf
NDIS_TRANSMIT32_ endp

; EAX=pBytesCopied (16:16), EDX=frameOffset, ECX=pTDBufferD (16:16)
        align 4
        public NDIS_TRANSFER32_
NDIS_TRANSFER32_ proc far
        push    ds
        push    es
        push    fs
        push    gs
        LOAD_FLAT_DS
        THUNK_TO_32
        push    ecx                     ; pTDBufferD
        push    edx                     ; frameOffset
        push    eax                     ; pBytesCopied
        call    _ndis_c_transfer
        add     esp, 12
        THUNK_TO_16
        pop     gs
        pop     fs
        pop     es
        pop     ds
        retf
NDIS_TRANSFER32_ endp

; EAX=reqHandle
        align 4
        public NDIS_RELEASE32_
NDIS_RELEASE32_ proc far
        push    ds
        push    es
        push    fs
        push    gs
        LOAD_FLAT_DS
        THUNK_TO_32
        push    eax                     ; reqHandle
        call    _ndis_c_release
        add     esp, 4
        THUNK_TO_16
        pop     gs
        pop     fs
        pop     es
        pop     ds
        retf
NDIS_RELEASE32_ endp

        align 4
        public NDIS_INDON32_
NDIS_INDON32_ proc far
        push    ds
        push    es
        push    fs
        push    gs
        LOAD_FLAT_DS
        THUNK_TO_32
        call    _ndis_c_indon
        THUNK_TO_16
        pop     gs
        pop     fs
        pop     es
        pop     ds
        retf
NDIS_INDON32_ endp

        align 4
        public NDIS_INDOFF32_
NDIS_INDOFF32_ proc far
        push    ds
        push    es
        push    fs
        push    gs
        LOAD_FLAT_DS
        THUNK_TO_32
        call    _ndis_c_indoff
        THUNK_TO_16
        pop     gs
        pop     fs
        pop     es
        pop     ds
        retf
NDIS_INDOFF32_ endp

; ===========================================================================================
; Upward 32 -> 16 NDIS protocol call wrappers (__cdecl)
; ===========================================================================================

; USHORT __cdecl ndis16_call_rxchain(FARPTR16 pfn16, USHORT macID, USHORT frameSize,
;                                    USHORT reqHandle, FARPTR16 rcb16, FARPTR16 pInd16, USHORT protDS)
        align 4
        public _ndis16_call_rxchain
_ndis16_call_rxchain proc near
        push    ebp
        mov     ebp, esp
        push    ebx
        push    esi
        push    edi
        push    ds
        push    es
        mov     edi, ebp                ; flat pointer to 32-bit stack frame stays valid via DS
        THUNK_TO_16
        ; Push arguments onto 16-bit stack in reverse order to match ndis16_tramp_rxchain [bp+10..28]
        push    word ptr  [edi + 32]    ; protDS      -> [bp+28]
        push    dword ptr [edi + 28]    ; pInd16      -> [bp+24]
        push    dword ptr [edi + 24]    ; rcb16       -> [bp+20]
        push    word ptr  [edi + 20]    ; reqHandle   -> [bp+18]
        push    word ptr  [edi + 16]    ; frameSize   -> [bp+16]
        push    word ptr  [edi + 12]    ; macID       -> [bp+14]
        push    dword ptr [edi + 8]     ; pfn16       -> [bp+10]
        call    fword ptr ndis16_rxchain_1632
        add     sp, 20
        THUNK_TO_32
        pop     es
        pop     ds
        pop     edi
        pop     esi
        pop     ebx
        pop     ebp
        ret
_ndis16_call_rxchain endp

; USHORT __cdecl ndis16_call_indcomplete(FARPTR16 pfn16, USHORT macID, USHORT protDS)
        align 4
        public _ndis16_call_indcomplete
_ndis16_call_indcomplete proc near
        push    ebp
        mov     ebp, esp
        push    ebx
        push    esi
        push    edi
        push    ds
        push    es
        mov     edi, ebp
        THUNK_TO_16
        push    word ptr  [edi + 16]    ; protDS      -> [bp+16]
        push    word ptr  [edi + 12]    ; macID       -> [bp+14]
        push    dword ptr [edi + 8]     ; pfn16       -> [bp+10]
        call    fword ptr ndis16_indcomp_1632
        add     sp, 8
        THUNK_TO_32
        pop     es
        pop     ds
        pop     edi
        pop     esi
        pop     ebx
        pop     ebp
        ret
_ndis16_call_indcomplete endp

; ===========================================================================================
; 32 -> 16 DevHlp Trampoline & Minimal Wrappers
; ===========================================================================================
        align 4
DevHlp proc near
        THUNK_TO_16
        jmp     far ptr CODE16:thunk3216_devhelp
        align 4
        public thunk1632_devhelp
thunk1632_devhelp:
        THUNK_TO_32
        ret
DevHlp endp

; ---- ACPI.PSD (ACPICA$) interface: used to allocate an MSI vector -------------------------------

; ULONG __cdecl dd_psd_call(void): IDC call into ACPICA$; returns the PSD function-table pointer, or 0
        align 4
        public _dd_psd_call
_dd_psd_call proc near
        push    ebp
        mov     ebp, esp
        push    ebx
        push    esi
        push    edi
        call    PsdCall
        pop     edi
        pop     esi
        pop     ebx
        pop     ebp
        ret
_dd_psd_call endp

        align 4
PsdCall proc near
        THUNK_TO_16
        jmp     far ptr CODE16:psd_idc_16
        align 4
        public thunk1632_psd
thunk1632_psd:
        THUNK_TO_32
        ret
PsdCall endp

; ---- Resource Manager (RESMGR$) ----------------------------------------------------------------------------

; ULONG __cdecl dd_rm16_far(void): 16:16 pointer to the DATA16 scratch block (offset in the low word)
        align 4
        public _dd_rm16_far
_dd_rm16_far proc near
        mov     eax, dword ptr [rm16_blk_far]
        ret
_dd_rm16_far endp

; ULONG __cdecl dd_rm_call(ULONG fn, const void *args, ULONG nbytes)
; Copies 'nbytes' (multiple of 2) of C-ordered argument bytes onto the stack and calls the RM IDC entry with function 'fn'.
        align 4
        public _dd_rm_call
_dd_rm_call proc near
        push    ebp
        mov     ebp, esp
        push    ebx
        push    esi
        push    edi
        mov     dword ptr [rm_ebp_save], ebp
        mov     ecx, dword ptr [ebp + 16]
        add     ecx, 3
        and     ecx, 0FFFFFFFCh
        sub     esp, ecx
        mov     edi, esp
        mov     esi, dword ptr [ebp + 12]
        mov     ecx, dword ptr [ebp + 16]
        add     ecx, 3
        shr     ecx, 2
        cld
        rep     movsd
        push    dword ptr [ebp + 8]
        call    RmCallT
        mov     ebp, dword ptr [rm_ebp_save]
        lea     esp, [ebp - 12]
        pop     edi
        pop     esi
        pop     ebx
        pop     ebp
        ret
_dd_rm_call endp

        align 4
RmCallT proc near
        pop     dword ptr [rm_ret_save]
        THUNK_TO_16
        pop     eax
        jmp     far ptr CODE16:rm_idc_16
        align 4
        public thunk1632_rm
thunk1632_rm:
        THUNK_TO_32
        mov     ecx, DOS32FLATDS
        mov     ds, ecx
        mov     es, ecx
        jmp     dword ptr [rm_ret_save]
RmCallT endp

; USHORT __cdecl dd_irq_offset(void): 16-bit offset of CODE16:irq_entry_16 for DevHlp_SetIRQ
; MUST use 16-bit "mov ax, offset" (LX 16-bit offset fixup src=0x05); a 32-bit "mov eax, offset"
; generates a 32-bit flat linear fixup (src=0x07) whose low 16 bits include the object base!
        align 4
        public _dd_irq_offset
_dd_irq_offset proc near
        xor     eax, eax
        mov     ax, offset CODE16:irq_entry_16
        ret
_dd_irq_offset endp

; USHORT __cdecl dd_timer_offset(void): 16-bit offset of CODE16:timer_entry_16 (src=0x05)
        align 4
        public _dd_timer_offset
_dd_timer_offset proc near
        xor     eax, eax
        mov     ax, offset CODE16:timer_entry_16
        ret
_dd_timer_offset endp

; USHORT __cdecl dd_dh_settimer(USHORT handler)                           DevHlp 1Dh
        align 4
        public _dd_dh_settimer
_dd_dh_settimer proc near
        push    ebp
        mov     ebp, esp
        push    ebx
        push    esi
        push    edi
        movzx   eax, word ptr [ebp + 8]
        mov     edx, 1Dh
        call    DevHlp
        jc      short @@st_bad
        xor     eax, eax
        jmp     short @@st_out
@@st_bad:
        mov     eax, 1
@@st_out:
        pop     edi
        pop     esi
        pop     ebx
        pop     ebp
        ret
_dd_dh_settimer endp

; void __cdecl dd_dh_resettimer(USHORT handler)                           DevHlp 1Eh
        align 4
        public _dd_dh_resettimer
_dd_dh_resettimer proc near
        push    ebp
        mov     ebp, esp
        push    ebx
        push    esi
        push    edi
        movzx   eax, word ptr [ebp + 8]
        mov     edx, 1Eh
        call    DevHlp
        pop     edi
        pop     esi
        pop     ebx
        pop     ebp
        ret
_dd_dh_resettimer endp

; USHORT __cdecl dd_ctxhook_offset(void): 16-bit offset of CODE16:ctxhook_entry_16 (src=0x05)
        align 4
        public _dd_ctxhook_offset
_dd_ctxhook_offset proc near
        xor     eax, eax
        mov     ax, offset CODE16:ctxhook_entry_16
        ret
_dd_ctxhook_offset endp

; USHORT __cdecl dd_dh_alloc_ctxhook(USHORT handler, ULONG *handle)       DevHlp 63h
        align 4
        public _dd_dh_alloc_ctxhook
_dd_dh_alloc_ctxhook proc near
        push    ebp
        mov     ebp, esp
        push    ebx
        push    esi
        push    edi
        movzx   eax, word ptr [ebp + 8]
        mov     ebx, 0FFFFFFFFh
        mov     edx, 63h
        call    DevHlp
        jc      short @@ac_bad
        mov     edi, dword ptr [ebp + 12]
        mov     dword ptr [edi], eax
        xor     eax, eax
        jmp     short @@ac_out
@@ac_bad:
        mov     eax, 1
@@ac_out:
        pop     edi
        pop     esi
        pop     ebx
        pop     ebp
        ret
_dd_dh_alloc_ctxhook endp

; USHORT __cdecl dd_dh_arm_ctxhook(ULONG data, ULONG handle)              DevHlp 65h
        align 4
        public _dd_dh_arm_ctxhook
_dd_dh_arm_ctxhook proc near
        push    ebp
        mov     ebp, esp
        push    ebx
        push    esi
        push    edi
        mov     eax, dword ptr [ebp + 8]
        mov     ebx, dword ptr [ebp + 12]
        mov     ecx, 0FFFFFFFFh
        mov     edx, 65h
        call    DevHlp
        jc      short @@ar_bad
        xor     eax, eax
        jmp     short @@ar_out
@@ar_bad:
        mov     eax, 1
@@ar_out:
        pop     edi
        pop     esi
        pop     ebx
        pop     ebp
        ret
_dd_dh_arm_ctxhook endp

; USHORT __cdecl dd_dh_setirq(USHORT handler, USHORT irq, USHORT shared)  DevHlp 1Bh
        align 4
        public _dd_dh_setirq
_dd_dh_setirq proc near
        push    ebp
        mov     ebp, esp
        push    ebx
        push    esi
        push    edi
        movzx   eax, word ptr [ebp + 8]
        movzx   ebx, word ptr [ebp + 12]
        xor     edx, edx
        mov     dh, byte ptr [ebp + 16]
        mov     dl, 1Bh
        call    DevHlp
        jc      short @@si_bad
        xor     eax, eax
        jmp     short @@si_out
@@si_bad:
        mov     eax, 1
@@si_out:
        pop     edi
        pop     esi
        pop     ebx
        pop     ebp
        ret
_dd_dh_setirq endp

; void __cdecl dd_dh_unsetirq(USHORT irq)                                 DevHlp 1Ch
        align 4
        public _dd_dh_unsetirq
_dd_dh_unsetirq proc near
        push    ebp
        mov     ebp, esp
        push    ebx
        push    esi
        push    edi
        movzx   ebx, word ptr [ebp + 8]
        mov     edx, 1Ch
        call    DevHlp
        pop     edi
        pop     esi
        pop     ebx
        pop     ebp
        ret
_dd_dh_unsetirq endp

; void __cdecl dd_dh_eoi(USHORT irq)                                      DevHlp 31h
        align 4
        public _dd_dh_eoi
_dd_dh_eoi proc near
        push    ebp
        mov     ebp, esp
        push    ebx
        push    esi
        push    edi
        movzx   eax, word ptr [ebp + 8]
        mov     edx, 31h
        call    DevHlp
        pop     edi
        pop     esi
        pop     ebx
        pop     ebp
        ret
_dd_dh_eoi endp

; USHORT __cdecl rt_dh_alloc_gdt16(USHORT count)                          DevHlp 2Dh
; Allocates 'count' (<= 16) GDT selectors into DATA16:init16_gdt_sels. Returns 0 = ok.
; MUST use 16-bit "mov di, offset" (LX 16-bit offset fixup src=0x05), never 32-bit "mov edi, offset".
        align 4
        public _rt_dh_alloc_gdt16
_rt_dh_alloc_gdt16 proc near
        push    ebp
        mov     ebp, esp
        push    ebx
        push    esi
        push    edi
        xor     edi, edi
        mov     di, offset DATA16:init16_gdt_sels
        movzx   ecx, word ptr [ebp + 8]
        mov     edx, 2Dh
        call    DevHlp
        jc      short @@ag_bad
        xor     eax, eax
        jmp     short @@ag_out
@@ag_bad:
        movzx   eax, ax
        test    eax, eax
        jnz     short @@ag_out
        mov     eax, 1
@@ag_out:
        pop     edi
        pop     esi
        pop     ebx
        pop     ebp
        ret
_rt_dh_alloc_gdt16 endp

; USHORT __cdecl rt_dh_phys_to_gdt(ULONG phys, USHORT len, USHORT sel)    DevHlp 2Eh
        align 4
        public _rt_dh_phys_to_gdt
_rt_dh_phys_to_gdt proc near
        push    ebp
        mov     ebp, esp
        push    ebx
        push    esi
        push    edi
        mov     eax, dword ptr [ebp + 8]
        movzx   ebx, ax
        shr     eax, 16                 ; AX:BX = phys (high:low)
        movzx   ecx, word ptr [ebp + 12]; length
        movzx   esi, word ptr [ebp + 16]; selector
        mov     edx, 2Eh                ; DH = 0 (read/write), DL = 2Eh
        call    DevHlp
        jc      short @@pg_bad
        xor     eax, eax
        jmp     short @@pg_out
@@pg_bad:
        movzx   eax, ax
        test    eax, eax
        jnz     short @@pg_out
        mov     eax, 1
@@pg_out:
        pop     edi
        pop     esi
        pop     ebx
        pop     ebp
        ret
_rt_dh_phys_to_gdt endp

; void * __cdecl rt_virt16_to_lin(FARPTR16 fp16)                          DevHlp 5Bh
; Converts ANY valid 16:16 GDT or LDT selector:offset to a 0:32 flat linear address.
; Returns NULL (0) on failure. Valid at Init, Task, and Interrupt time.
        align 4
        public _rt_virt16_to_lin
_rt_virt16_to_lin proc near
        push    ebp
        mov     ebp, esp
        push    ebx
        push    esi
        push    edi
        mov     eax, dword ptr [ebp + 8]
        movzx   esi, ax                 ; ESI = 16-bit offset (zero-extended to 32-bit)
        shr     eax, 16                 ; AX  = 16-bit selector
        mov     edx, 5Bh
        call    DevHlp
        jc      short @@vl_bad
        jmp     short @@vl_out
@@vl_bad:
        xor     eax, eax
@@vl_out:
        pop     edi
        pop     esi
        pop     ebx
        pop     ebp
        ret
_rt_virt16_to_lin endp

; USHORT __cdecl rt_dh_lin_to_gdt(USHORT sel, ULONG lin, ULONG size)      DevHlp 5Ch
        align 4
        public _rt_dh_lin_to_gdt
_rt_dh_lin_to_gdt proc near
        push    ebp
        mov     ebp, esp
        push    ebx
        push    esi
        push    edi
        movzx   eax, word ptr [ebp + 8]
        mov     ebx, dword ptr [ebp + 12]
        mov     ecx, dword ptr [ebp + 16]
        mov     edx, 5Ch
        call    DevHlp
        jc      short @@lg_bad
        xor     eax, eax
        jmp     short @@lg_out
@@lg_bad:
        movzx   eax, ax
        test    eax, eax
        jnz     short @@lg_out
        mov     eax, 1
@@lg_out:
        pop     edi
        pop     esi
        pop     ebx
        pop     ebp
        ret
_rt_dh_lin_to_gdt endp

; ===========================================================================================
; Interrupt-safe 16:16 selector copy helpers & flat memory primitives (__cdecl)
; ===========================================================================================

; void __cdecl copy_from_sel16(void *dst, USHORT sel, USHORT off, USHORT len)
        align 4
        public _copy_from_sel16
_copy_from_sel16 proc near
        push    ebp
        mov     ebp, esp
        push    esi
        push    edi
        push    fs
        mov     edi, dword ptr [ebp + 8]
        mov     fs, word ptr [ebp + 12]
        movzx   esi, word ptr [ebp + 16]
        movzx   ecx, word ptr [ebp + 20]
        cld
        mov     edx, ecx
        shr     ecx, 2
        rep     movs dword ptr es:[edi], dword ptr fs:[esi]
        mov     ecx, edx
        and     ecx, 3
        rep     movs byte ptr es:[edi], byte ptr fs:[esi]
        pop     fs
        pop     edi
        pop     esi
        pop     ebp
        ret
_copy_from_sel16 endp

; void __cdecl copy_to_sel16(USHORT sel, USHORT off, const void *src, USHORT len)
        align 4
        public _copy_to_sel16
_copy_to_sel16 proc near
        push    ebp
        mov     ebp, esp
        push    esi
        push    edi
        push    es
        mov     es, word ptr [ebp + 8]
        movzx   edi, word ptr [ebp + 12]
        mov     esi, dword ptr [ebp + 16]
        movzx   ecx, word ptr [ebp + 20]
        cld
        rep     movsb
        pop     es
        pop     edi
        pop     esi
        pop     ebp
        ret
_copy_to_sel16 endp

; void __cdecl rt_setmem(void *p, UCHAR c, USHORT n)
        align 4
        public _rt_setmem
_rt_setmem proc near
        push    ebp
        mov     ebp, esp
        push    edi
        mov     edi, dword ptr [ebp + 8]
        mov     al, byte ptr [ebp + 12]
        movzx   ecx, word ptr [ebp + 16]
        cld
        rep     stosb
        pop     edi
        pop     ebp
        ret
_rt_setmem endp

; void __cdecl rt_movmem(void *dst, const void *src, USHORT n): overlap-safe
        align 4
        public _rt_movmem
_rt_movmem proc near
        push    ebp
        mov     ebp, esp
        push    esi
        push    edi
        mov     edi, dword ptr [ebp + 8]
        mov     esi, dword ptr [ebp + 12]
        movzx   ecx, word ptr [ebp + 16]
        cld
        cmp     esi, edi
        jae     short @@mv_fwd
        std
        add     esi, ecx
        dec     esi
        add     edi, ecx
        dec     edi
        rep     movsb
        cld
        jmp     short @@mv_done
@@mv_fwd:
        mov     edx, ecx
        shr     ecx, 2
        rep     movsd
        mov     ecx, edx
        and     ecx, 3
        rep     movsb
@@mv_done:
        pop     edi
        pop     esi
        pop     ebp
        ret
_rt_movmem endp

; ===========================================================================================
; SMP / Atomic / Interrupt / Port I/O / Debug primitives (__cdecl)
; ===========================================================================================

; UCHAR __cdecl rt_tas(UCHAR *p)
        align 4
        public _rt_tas
_rt_tas proc near
        mov     edx, dword ptr [esp + 4]
        mov     al, 1
        xchg    al, byte ptr [edx]
        movzx   eax, al
        ret
_rt_tas endp

; void __cdecl rt_atomic_inc(USHORT *p)
        align 4
        public _rt_atomic_inc
_rt_atomic_inc proc near
        mov     edx, dword ptr [esp + 4]
        lock inc word ptr [edx]
        ret
_rt_atomic_inc endp

; void __cdecl rt_atomic_dec(USHORT *p)
        align 4
        public _rt_atomic_dec
_rt_atomic_dec proc near
        mov     edx, dword ptr [esp + 4]
        lock dec word ptr [edx]
        ret
_rt_atomic_dec endp

; USHORT __cdecl rt_atomic_dec_nz(USHORT *p)
        align 4
        public _rt_atomic_dec_nz
_rt_atomic_dec_nz proc near
        mov     ecx, dword ptr [esp + 4]
@@dnz_retry:
        mov     ax, word ptr [ecx]
        test    ax, ax
        jz      short @@dnz_zero
        mov     dx, ax
        dec     dx
        lock cmpxchg word ptr [ecx], dx
        jnz     short @@dnz_retry
        mov     eax, 1
        ret
@@dnz_zero:
        xor     eax, eax
        ret
_rt_atomic_dec_nz endp

        align 4
        public _rt_cli
_rt_cli proc near
        cli
        ret
_rt_cli endp

        align 4
        public _rt_sti
_rt_sti proc near
        sti
        ret
_rt_sti endp

; USHORT __cdecl rt_getif(void)
        align 4
        public _rt_getif
_rt_getif proc near
        pushfd
        pop     eax
        shr     eax, 9
        and     eax, 1
        ret
_rt_getif endp

; USHORT __cdecl rt_irq_save(void) (returns low 16 bits of EFLAGS, disables interrupts)
        align 4
        public _rt_irq_save
_rt_irq_save proc near
        pushfd
        pop     eax
        cli
        and     eax, 0FFFFh
        ret
_rt_irq_save endp

; void __cdecl rt_irq_restore(USHORT flags) (restores IF without touching upper EFLAGS/IOPL)
        align 4
        public _rt_irq_restore
_rt_irq_restore proc near
        test    word ptr [esp + 4], 0200h
        jz      short @@ir_keep_cli
        sti
        ret
@@ir_keep_cli:
        cli
        ret
_rt_irq_restore endp

; USHORT __cdecl rt_cpu_id(void): initial local APIC ID (CPUID leaf 1 EBX[31:24])
        align 4
        public _rt_cpu_id
_rt_cpu_id proc near
        push    ebx
        mov     eax, 1
        cpuid
        shr     ebx, 24
        movzx   eax, bl
        pop     ebx
        ret
_rt_cpu_id endp

; USHORT __cdecl rt_lock_try(USHORT *p, USHORT id): 0 = taken, 1 = held
        align 4
        public _rt_lock_try
_rt_lock_try proc near
        mov     ecx, dword ptr [esp + 4]
        mov     dx, word ptr [esp + 8]
        xor     ax, ax
        lock cmpxchg word ptr [ecx], dx
        jz      short @@lt_got
        mov     eax, 1
        ret
@@lt_got:
        xor     eax, eax
        ret
_rt_lock_try endp

; USHORT __cdecl rt_lock_acquire(USHORT *p, USHORT id): 0 = taken, 1 = re-entered by self
        align 4
        public _rt_lock_acquire
_rt_lock_acquire proc near
        mov     ecx, dword ptr [esp + 4]
        mov     dx, word ptr [esp + 8]
@@la_try:
        xor     ax, ax
        lock cmpxchg word ptr [ecx], dx
        jz      short @@la_got
        cmp     ax, dx
        je      short @@la_self
        db      0F3h, 090h              ; pause
        jmp     short @@la_try
@@la_got:
        xor     eax, eax
        ret
@@la_self:
        mov     eax, 1
        ret
_rt_lock_acquire endp

; void __cdecl rt_lock_release(USHORT *p)
        align 4
        public _rt_lock_release
_rt_lock_release proc near
        mov     ecx, dword ptr [esp + 4]
        xor     ax, ax
        xchg    ax, word ptr [ecx]
        ret
_rt_lock_release endp

; USHORT __cdecl rt_wait_zero(USHORT *p, USHORT rounds)
        align 4
        public _rt_wait_zero
_rt_wait_zero proc near
        mov     eax, dword ptr [esp + 4]
        movzx   edx, word ptr [esp + 8]
@@wz_outer:
        mov     ecx, 65536
@@wz_inner:
        cmp     word ptr [eax], 0
        je      short @@wz_zero
        db      0F3h, 090h              ; pause
        dec     ecx
        jnz     short @@wz_inner
        dec     edx
        jnz     short @@wz_outer
        mov     eax, 1
        ret
@@wz_zero:
        xor     eax, eax
        ret
_rt_wait_zero endp

; void __cdecl tcom_always(char c)
        align 4
        public _tcom_always
_tcom_always proc near
        mov     ecx, 0FFFFh
        mov     dx, 03FDh
@@tc_wait:
        in      al, dx
        test    al, 20h
        jnz     short @@tc_send
        dec     ecx
        jnz     short @@tc_wait
@@tc_send:
        mov     dx, 03F8h
        mov     al, byte ptr [esp + 4]
        out     dx, al
        ret
_tcom_always endp

; ULONG __cdecl dd_inpd(USHORT port)
        align 4
        public _dd_inpd
_dd_inpd proc near
        mov     dx, word ptr [esp + 4]
        in      eax, dx
        ret
_dd_inpd endp

; void __cdecl dd_outpd(USHORT port, ULONG v)
        align 4
        public _dd_outpd
_dd_outpd proc near
        mov     dx, word ptr [esp + 4]
        mov     eax, dword ptr [esp + 8]
        out     dx, eax
        ret
_dd_outpd endp

; ULONG __cdecl dd_tsc(void): low half of the time stamp counter
        align 4
        public _dd_tsc
_dd_tsc proc near
        rdtsc
        ret
_dd_tsc endp

; void __cdecl dd_iodelay(USHORT us)
        align 4
        public _dd_iodelay
_dd_iodelay proc near
        movzx   ecx, word ptr [esp + 4]
        test    ecx, ecx
        jz      short @@id_done
@@id_loop:
        out     80h, al
        dec     ecx
        jnz     short @@id_loop
@@id_done:
        ret
_dd_iodelay endp

; void __cdecl dd_speaker(USHORT on)
        align 4
        public _dd_speaker
_dd_speaker proc near
        cmp     word ptr [esp + 4], 0
        je      short @@sp_off
        mov     al, 0B6h
        out     43h, al
        mov     al, 0A9h
        out     42h, al
        mov     al, 04h
        out     42h, al
        in      al, 61h
        or      al, 03h
        out     61h, al
        ret
@@sp_off:
        in      al, 61h
        and     al, 0FCh
        out     61h, al
        ret
_dd_speaker endp

CODE32 ends

        end
