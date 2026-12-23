; SPDX-License-Identifier: GPL-2.0-only
; end32.asm - end markers of the 32-bit code and data objects, for KernVMLock. Linked last.
        .386p
CODE32    SEGMENT DWORD PUBLIC USE32 'CODE'
        PUBLIC  _seg_code_end
_seg_code_end DB 90h
CODE32    ENDS
D32_BSS   SEGMENT DWORD PUBLIC USE32 'FAR_DATA'
        PUBLIC  _seg_data_end
_seg_data_end DB ?
D32_BSS   ENDS
D32_GROUP GROUP D32_BSS
        END
