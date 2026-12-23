; SPDX-License-Identifier: GPL-2.0-only
;
; rt64.asm - the 64-bit arithmetic helpers Open Watcom generates calls to (no C runtime library is linked).
; Calling convention: first operand EDX:EAX, second ECX:EBX (shift count in EBX), result EDX:EAX. Quotients also return the
; remainder in ECX:EBX. EBP, ESI and EDI are preserved.

        .586p

        include segments.inc

CODE32 segment
        assume cs:FLAT, ds:FLAT, es:FLAT

        align 4
        public __U8M
        public __I8M
__U8M:
__I8M   proc near
        push    esi
        push    edi
        mov     esi, eax                ; a.lo
        mov     edi, edx                ; a.hi
        imul    edi, ebx                ; a.hi * b.lo
        imul    ecx, eax                ; a.lo * b.hi
        add     ecx, edi
        mov     eax, esi
        mul     ebx                     ; a.lo * b.lo
        add     edx, ecx
        pop     edi
        pop     esi
        ret
__I8M   endp

        align 4
        public __U8LS
        public __I8LS
__U8LS:
__I8LS  proc near
        mov     ecx, ebx
        and     ecx, 63
        cmp     ecx, 32
        jae     short @@ls_big
        shld    edx, eax, cl
        shl     eax, cl
        ret
@@ls_big:
        mov     edx, eax
        xor     eax, eax
        shl     edx, cl                 ; the CPU uses cl mod 32
        ret
__I8LS  endp

        align 4
        public __U8RS
__U8RS  proc near
        mov     ecx, ebx
        and     ecx, 63
        cmp     ecx, 32
        jae     short @@rs_big
        shrd    eax, edx, cl
        shr     edx, cl
        ret
@@rs_big:
        mov     eax, edx
        xor     edx, edx
        shr     eax, cl
        ret
__U8RS  endp

; EDX:EAX / ECX:EBX, unsigned: 64 steps of shift and subtract. A zero divisor gives all ones, not a trap.
        align 4
        public __U8D
__U8D   proc near
        push    ebp
        push    esi
        push    edi
        xor     esi, esi                ; remainder EDI:ESI
        xor     edi, edi
        mov     ebp, 64
@@d_next:
        add     eax, eax
        adc     edx, edx
        adc     esi, esi
        adc     edi, edi
        jc      short @@d_sub           ; the remainder has 65 bits: larger than any divisor
        cmp     edi, ecx
        jb      short @@d_skip
        ja      short @@d_sub
        cmp     esi, ebx
        jb      short @@d_skip
@@d_sub:
        sub     esi, ebx
        sbb     edi, ecx
        inc     eax                     ; bit 0 is free after the shift
@@d_skip:
        dec     ebp
        jnz     short @@d_next
        mov     ebx, esi
        mov     ecx, edi
        pop     edi
        pop     esi
        pop     ebp
        ret
__U8D   endp

        align 4
        public __I8D
__I8D   proc near
        push    esi
        mov     esi, edx                ; sign of the dividend and of the remainder
        push    esi
        xor     esi, ecx                ; sign of the quotient
        test    edx, edx
        jns     short @@s_a
        neg     edx
        neg     eax
        sbb     edx, 0
@@s_a:
        test    ecx, ecx
        jns     short @@s_b
        neg     ecx
        neg     ebx
        sbb     ecx, 0
@@s_b:
        call    __U8D
        test    esi, esi
        jns     short @@s_q
        neg     edx
        neg     eax
        sbb     edx, 0
@@s_q:
        pop     esi
        test    esi, esi
        jns     short @@s_r
        neg     ecx
        neg     ebx
        sbb     ecx, 0
@@s_r:
        pop     esi
        ret
__I8D   endp

CODE32 ends

        end
