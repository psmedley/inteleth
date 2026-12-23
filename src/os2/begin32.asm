; SPDX-License-Identifier: GPL-2.0-only
; begin32.asm - start markers of the 32-bit code and data objects, for KernVMLock. Linked right after mac32hdr.
        .386p
CODE32    SEGMENT DWORD PUBLIC USE32 'CODE'
        PUBLIC  _seg_code_begin
_seg_code_begin LABEL BYTE
CODE32    ENDS
D32CONST  SEGMENT DWORD PUBLIC USE32 'FAR_DATA'
        PUBLIC  _seg_data_begin
_seg_data_begin DD 0
D32CONST  ENDS
D32_GROUP GROUP D32CONST
        END
