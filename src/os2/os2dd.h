/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * os2dd.h - OS/2 mixed 16/32-bit physical device driver definitions (wcc386 flat model).
 *
 * In 32-bit flat mode:
 *   - FAR expands to empty (all driver pointers are flat 0:32 pointers).
 *   - 16:16 selector:offset pointers inside OS/2 request packets and NDIS 2.0.1 wire
 *     structures are typed explicitly as FARPTR16 (ULONG) so the compiler prevents
 *     accidental direct dereferencing without KernSelToFlat() or copy_from_sel16().
 */
#ifndef RT_OS2DD_H
#define RT_OS2DD_H

#include "kee.h"

typedef unsigned char   UCHAR;
typedef unsigned short  USHORT;
typedef unsigned long   ULONG;
typedef char            CHAR;
typedef short           SHORT;
typedef long            LONG;

/* 32-bit flat model: FAR is empty for internal pointers; FARPTR16 marks 16:16 wire pointers */
#define FAR
#define NULL            0

typedef ULONG           FARPTR16;
typedef void           *PVOID;
typedef PVOID          *PPVOID;
typedef char           *PSZ;
typedef UCHAR          *PUCHAR;
typedef USHORT         *PUSHORT;
typedef ULONG          *PULONG;

/* 16:16 pointer helpers (operate on FARPTR16 values, never flat pointers) */
#define FP16_SEL(p)     ((USHORT)(((ULONG)(p)) >> 16))
#define FP16_OFF(p)     ((USHORT)(((ULONG)(p)) & 0xFFFFUL))
#define MAKE_FP16(s, o) ((((ULONG)(USHORT)(s)) << 16) | (USHORT)(o))
#define FP16_VALID(p)   ((((ULONG)(p)) & 0xFFFCFFFFUL) != 0UL)

#pragma pack(push, 1)

/* Request packet header, 13 bytes (PDD "Request Packets"). */
typedef struct {
   UCHAR  Len;
   UCHAR  Unit;
   UCHAR  Cmd;
   USHORT Status;
   ULONG  Reserved;
   ULONG  Link;
} RPH;

/* INIT (command 00h): PDD "INIT - 0h". */
typedef struct {
   RPH      rph;
   UCHAR    Data1;
   union {
      FARPTR16 DevHlp;
      struct {
         USHORT CodeEnd;
         USHORT DataEnd;
      } End;
   } p1;
   FARPTR16 Args;               /* 16:16 far pointer to DEVICE= arguments               */
   UCHAR    Data2;
} RP_INIT;

/* READ (04h) / WRITE (08h), character device: Xfer is a locked 32-bit physical address. */
typedef struct {
   RPH    rph;
   UCHAR  Media;
   ULONG  Xfer;
   USHORT Count;
   ULONG  StartSector;
   USHORT sfn;
} RP_RW;

/* OPEN (0Dh) / CLOSE (0Eh). */
typedef struct {
   RPH    rph;
   USHORT sfn;
} RP_OPENCLOSE;

/* Shared DATA16 INIT block (MUST match init16_base layout in startup16.asm byte-for-byte!) */
#define INIT16_GDT_MAX  16
#define INIT16_PBUF_SZ  256
#define INIT16_MBUF_SZ  1024
typedef struct {
   USHORT init_rc;
   USHORT init_stop;
   USHORT ndis_reg_rc;
   USHORT proto_len;
   USHORT msg_len;
   USHORT gdt_sels[INIT16_GDT_MAX];
   char   proto_buf[INIT16_PBUF_SZ];
   char   msg_buf[INIT16_MBUF_SZ];
} INIT16_SHARED;

#pragma pack(pop)

/* Strategy command codes */
#define CMD_INIT          0x00
#define CMD_READ          0x04
#define CMD_WRITE         0x08
#define CMD_OPEN          0x0D
#define CMD_CLOSE         0x0E
#define CMD_GENIOCTL      0x10
#define CMD_SHUTDOWN      0x1C
#define CMD_INITCOMPLETE  0x1F

/* Status word bits */
#define STDON             0x0100
#define STERR             0x8000
#define ERROR_I24_BAD_COMMAND  0x0003
#define ERROR_I24_GEN_FAILURE  0x000C

/* ---- rt32.asm / end16.asm boundary markers for KernVMLock --------------------------- */
extern UCHAR _OffBeginCS32[];
extern UCHAR _OffFinalCS32[];
extern UCHAR _OffBeginDS32[];
extern UCHAR _OffFinalDS32[];
#pragma aux _OffBeginCS32 "__OffBeginCS32"
#pragma aux _OffFinalCS32 "__OffFinalCS32"
#pragma aux _OffBeginDS32 "__OffBeginDS32"
#pragma aux _OffFinalDS32 "__OffFinalDS32"

/* ---- rt32.asm: 32-bit runtime, SMP, port I/O, and minimal DevHlp wrappers ----------- */
extern void   __cdecl rt_setmem(void *p, UCHAR c, USHORT n);
extern void   __cdecl rt_movmem(void *dst, const void *src, USHORT n);
extern void   __cdecl copy_from_sel16(void *dst, USHORT sel, USHORT off, USHORT len);
extern void   __cdecl copy_to_sel16(USHORT sel, USHORT off, const void *src, USHORT len);
extern UCHAR  __cdecl rt_tas(UCHAR *p);
extern void   __cdecl rt_atomic_inc(USHORT *p);
extern void   __cdecl rt_atomic_dec(USHORT *p);
extern USHORT __cdecl rt_atomic_dec_nz(USHORT *p);
extern void   __cdecl tcom_always(char c);
extern void   __cdecl rt_cli(void);
extern void   __cdecl rt_sti(void);
extern USHORT __cdecl rt_getif(void);
extern USHORT __cdecl rt_cpu_id(void);
extern USHORT __cdecl rt_irq_save(void);
extern void   __cdecl rt_irq_restore(USHORT flags);
extern USHORT __cdecl rt_lock_try(USHORT *p, USHORT id);
extern USHORT __cdecl rt_lock_acquire(USHORT *p, USHORT id);
extern void   __cdecl rt_lock_release(USHORT *p);
extern USHORT __cdecl rt_wait_zero(USHORT *p, USHORT rounds);

extern ULONG  __cdecl dd_inpd(USHORT port);
extern void   __cdecl dd_outpd(USHORT port, ULONG v);
extern ULONG  __cdecl dd_tsc(void);
extern void   __cdecl dd_iodelay(USHORT us);
extern void   __cdecl dd_speaker(USHORT on);

extern USHORT __cdecl dd_irq_offset(void);
extern USHORT __cdecl dd_timer_offset(void);
extern USHORT __cdecl dd_dh_settimer(USHORT handler);
extern ULONG  __cdecl dd_psd_call(void);
extern ULONG  __cdecl dd_rm16_far(void);
extern ULONG  __cdecl dd_rm_call(ULONG fn, const void *args, ULONG nbytes);
extern void   __cdecl dd_dh_resettimer(USHORT handler);
extern USHORT __cdecl dd_ctxhook_offset(void);
extern USHORT __cdecl dd_dh_alloc_ctxhook(USHORT handler, ULONG *handle);
extern USHORT __cdecl dd_dh_arm_ctxhook(ULONG data, ULONG handle);
extern USHORT __cdecl dd_dh_setirq(USHORT handler, USHORT irq, USHORT shared);
extern void   __cdecl dd_dh_unsetirq(USHORT irq);
extern void   __cdecl dd_dh_eoi(USHORT irq);
extern void  *__cdecl rt_virt16_to_lin(FARPTR16 fp16);
extern USHORT __cdecl rt_dh_alloc_gdt16(USHORT count);
extern USHORT __cdecl rt_dh_phys_to_gdt(ULONG phys, USHORT len, USHORT sel);
extern USHORT __cdecl rt_dh_lin_to_gdt(USHORT sel, ULONG lin, ULONG size);

void os_memset(void *d, int c, unsigned long n);
void os_memcpy(void *d, const void *s, unsigned long n);

/* Native 32-bit arithmetic compatibility helper (was 16-bit asm) */
#define rt_imul16(a, b) ((long)((short)(a)) * (long)((short)(b)))

/* Shared DATA16 INIT block pointer (flat, initialized in rt_init32) */
extern INIT16_SHARED *g_init16;
extern USHORT         g_data16_sel;

#endif
