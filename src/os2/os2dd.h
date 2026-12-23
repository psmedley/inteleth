/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * os2dd.h - types, request packets and small inline helpers (wcc386, flat 32-bit code only).
 */
#ifndef RT_OS2DD_H
#define RT_OS2DD_H

#include "kee.h"

typedef unsigned char   UCHAR;
typedef unsigned short  USHORT;
typedef unsigned long   ULONG;
#ifndef NULL
#define NULL            0
#endif

#pragma pack(push, 1)
/* Request packet header, and READ (04h) / WRITE (08h): Xfer is a locked physical address */
typedef struct {
   UCHAR  Len;
   UCHAR  Unit;
   UCHAR  Cmd;
   USHORT Status;
   ULONG  Reserved;
   ULONG  Link;
} RPH;

typedef struct {
   RPH    rph;
   UCHAR  Media;
   ULONG  Xfer;
   USHORT Count;
   ULONG  StartSector;
   USHORT sfn;
} RP_RW;

typedef struct {                                /* OPEN (0Dh) / CLOSE (0Eh) */
   RPH    rph;
   USHORT sfn;
} RP_OPENCLOSE;
#pragma pack(pop)

typedef char chk_rph[(sizeof(RPH) == 13) ? 1 : -1];
typedef char chk_rw[(sizeof(RP_RW) == 26) ? 1 : -1];

#define CMD_READ          0x04
#define CMD_WRITE         0x08
#define CMD_FLUSH         0x0B
#define CMD_OPEN          0x0D
#define CMD_CLOSE         0x0E
#define CMD_SHUTDOWN      0x1C
#define STDON             0x0100
#define STBADCMD          0x8103

/* ---- memory ------------------------------------------------------------------------------------- */
extern void rt_movmem(void *dst, const void *src, ULONG n);
#pragma aux rt_movmem = "cld" "mov edx,ecx" "shr ecx,2" "rep movsd" "mov ecx,edx" "and ecx,3" "rep movsb" \
   parm [edi] [esi] [ecx] modify exact [edi esi ecx edx];
extern void rt_setmem(void *p, UCHAR c, ULONG n);
#pragma aux rt_setmem = "cld" "rep stosb" parm [edi] [al] [ecx] modify exact [edi ecx];

/* ---- interrupts, ports, clock ------------------------------------------------------------------- */
extern ULONG rt_cli_save(void);
#pragma aux rt_cli_save = "pushfd" "pop eax" "cli" value [eax] modify exact [eax];
extern void rt_flags_restore(ULONG f);
#pragma aux rt_flags_restore = "push eax" "popfd" parm [eax] modify exact [];
extern UCHAR rt_tas(volatile UCHAR *p);
#pragma aux rt_tas = "mov al,1" "xchg al,[edx]" parm [edx] value [al] modify exact [al];
extern void dd_outpd(USHORT port, ULONG v);
#pragma aux dd_outpd = "out dx,eax" parm [dx] [eax] modify exact [];
extern void dd_outpb(USHORT port, UCHAR v);
#pragma aux dd_outpb = "out dx,al" parm [dx] [al] modify exact [];
extern UCHAR dd_inpb(USHORT port);
#pragma aux dd_inpb = "in al,dx" parm [dx] value [al] modify exact [al];
extern ULONG dd_tsc(void);
#pragma aux dd_tsc = "rdtsc" value [eax] modify exact [eax edx];
extern void dd_iodelay1(ULONG n);
#pragma aux dd_iodelay1 = "L1: out 80h,al" "dec ecx" "jnz L1" parm [ecx] modify exact [ecx];
#define dd_iodelay(n)  do { if (n) dd_iodelay1(n); } while (0)      /* about 1 us per port write */

void os_memset(void *d, int c, unsigned long n);
void os_memcpy(void *d, const void *s, unsigned long n);

#endif
