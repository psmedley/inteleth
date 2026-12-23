; SPDX-License-Identifier: GPL-2.0-only
; low.asm - boot, descriptor plumbing and 16<->32 glue of the test harness (nasm, elf32)
bits 32
FLATCS equ 08h
FLATDS equ 10h
STKSEL equ 18h
SIMCS  equ 20h
SIMDS  equ 28h
%define S16(x) (x - sim16_start)

section .multiboot align=4
        dd 1BADB002h, 3, -(1BADB002h + 3)

section .bss align=65536
global simstack
simstack: resb 65536
section .text
global _start
extern main, isr_c, devhlp_c, dos_c, gdtr
_start: mov esp, simstack + 65536 - 16
        push ebx
        call main
        cli
        hlt

global load_gdt
load_gdt:
        lgdt [gdtr]
        jmp FLATCS:.1
.1:     mov ax, FLATDS
        mov ds, ax
        mov es, ax
        mov ss, ax
        mov fs, ax
        mov gs, ax
        ret

; ---- KEE.40 KernThunkStackTo16 / KEE.41 KernThunkStackTo32: EAX ECX EDX and flags are trashed on purpose
global kee_to16, kee_to32
kee_to16:
        pop edx
        mov eax, esp
        sub eax, simstack
        sub ebp, simstack
        mov cx, STKSEL
        mov ss, cx
        mov esp, eax
        push edx
        mov eax, 0DEAD0016h
        mov ecx, eax
        mov edx, eax
        cmp eax, 0
        ret
kee_to32:
        pop edx
        movzx eax, sp
        movzx ebp, bp
        add eax, simstack
        add ebp, simstack
        mov cx, FLATDS
        mov ss, cx
        mov esp, eax
        push edx
        mov eax, 0DEAD0032h
        mov ecx, eax
        mov edx, eax
        cmp eax, 0
        ret

; ---- unsigned call16(u32 fp16, const u16 *args, int n, struct {u16 bx, es, ds;} *r): AX | CF << 16
global call16
call16: push ebp
        mov ebp, esp
        pushad
        push ds
        push es
        push fs
        push gs
        mov ebx, [ebp+8]
        mov esi, [ebp+12]
        mov ecx, [ebp+16]
        mov edi, [ebp+20]
        mov eax, esp
        sub eax, simstack
        mov dx, STKSEL
        mov ss, dx
        mov esp, eax
        mov ebp, 0BAD00000h             ; garbage in the upper half, as 16-bit callers have
.arg:   jecxz .go
        push word [esi]
        add esi, 2
        dec ecx
        jmp .arg
.go:    push word SIMCS
        push word S16(ret16)
        push ebx                        ; target off, seg
        mov bx, [edi]
        mov ax, [edi+2]
        mov dx, [edi+4]
        mov es, ax
        mov ds, dx
        mov eax, 0A5A50000h
        mov ecx, 0C1C1C1C1h
        mov edx, 0D2D2D2D2h
        o16 retf
back32: ; stack is where it was after "mov esp, eax"
        mov cx, FLATDS
        mov ds, cx
        mov es, cx
        movzx edx, sp
        lea edx, [edx + simstack]
        mov ss, cx
        mov esp, edx
        movzx eax, ax
        jnc .nc                         ; mov/lea/movzx keep the flags
        or eax, 10000h
.nc:    pop gs
        pop fs
        pop es
        pop ds
        mov [esp+28], eax
        popad
        pop ebp
        ret

; ---- DevHlp: reached from devhlp16 by a far jump, 16-bit stack, 16:16 return address
devhlp32:
        pushfd
        pushad
        push ds
        push es
        mov ax, FLATDS
        mov ds, ax
        mov es, ax
        movzx ebx, sp
        mov ss, ax
        lea esp, [ebx + simstack]
        push esp
        call devhlp_c                   ; may change the saved registers and flags
        mov ax, STKSEL
        mov ss, ax
        mov esp, ebx
        pop es
        pop ds
        popad
        popfd
        o16 retf

; ---- 16-bit API and protocol entry points. Stack: word index, ip, cs, pascal arguments
dos32:  sub esp, 4                      ; room for the far pointer to the 16-bit tail (retf N)
        pushad
        push ds
        push es
        mov ax, FLATDS
        mov ds, ax
        mov es, ax
        movzx ebx, sp
        mov ss, ax
        lea esp, [ebx + simstack]
        movzx eax, word [esp + 44]      ; index
        shl eax, 5
        lea eax, [eax + dos_entries + 16]
        sub eax, sim16_start
        or eax, SIMCS << 16
        mov [esp + 40], eax
        lea eax, [esp + 44]
        push eax
        call dos_c
        add esp, 4
        mov [esp + 8 + 28], eax         ; the saved EAX
        mov cx, STKSEL
        mov ss, cx
        mov esp, ebx
        pop es
        pop ds
        popad
        o16 retf

; ---- interrupts
section .text
%macro ISR 1
isr_v%1: push dword %1
        jmp isr_common
%endmacro
%macro ISRE 1
isr_v%1: push dword %1 + 100h
        jmp isr_common
%endmacro
global isr_table
align 8
isr_table:
%assign i 0
%rep 48
  %if i = 8 || (i >= 10 && i <= 14)
        ISRE %[i]
  %else
        ISR %[i]
  %endif
  %assign i i+1
%endrep
global isr_ptrs
section .rodata
isr_ptrs:
%assign i 0
%rep 48
 dd isr_v%[i]
 %assign i i+1
%endrep
section .text
isr_common:
        pushad
        push ds
        push es
        push fs
        push gs
        mov ax, FLATDS
        mov ds, ax
        mov es, ax
        movzx ebx, sp
        mov si, ss
        cmp si, STKSEL
        jne .flat
        mov ss, ax
        lea esp, [ebx + simstack]
.flat:  push esi
        mov edi, esp
        lea eax, [esp + 4]
        push eax
        call isr_c
        mov esp, edi
        pop esi
        cmp si, STKSEL
        jne .out
        mov ss, si
        mov esp, ebx
.out:   pop gs
        pop fs
        pop es
        pop ds
        popad
        add esp, 4
        iretd

; ===== 16-bit segment (selector SIMCS, and SIMDS for data) =====
section .sim16 progbits alloc exec write align=32
global sim16_start, sim16_end, dos_entries, off_devhlp
sim16_start:
bits 16
ret16:  jmp dword FLATCS:back32
devhlp16: jmp dword FLATCS:devhlp32
%macro DOSE 2                           ; index, bytes of arguments
        align 32
        push word %1
        jmp dword FLATCS:dos32
        align 16
        add sp, 2
        retf %2
%endmacro
align 32
dos_entries:
        DOSE 0, 26                      ; DosOpen
        DOSE 1, 2                       ; DosClose
        DOSE 2, 12                      ; DosRead
        DOSE 3, 12                      ; DosWrite
        DOSE 4, 14                      ; DosDevIOCtl
        DOSE 5, 16                      ; ReceiveChain
        DOSE 6, 4                       ; IndicationComplete
        DOSE 7, 0                       ; anything else
align 16
global sim16_data
sim16_data: times 24576 db 0
sim16_end:
bits 32
section .rodata
off_devhlp dd S16(devhlp16)
