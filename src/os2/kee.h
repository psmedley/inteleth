/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * kee.h - Self-contained OS/2 Kernel Execution Environment (KEE32) declarations.
 *
 * No IBM DDK headers or implib are required: all KEE ordinals are imported directly
 * in e1kem32.lnk, and __syscall (__System) produces undecorated symbol names matching
 * those imports under Open Watcom wcc386.
 */
#ifndef E1KEM_KEE_H
#define E1KEM_KEE_H

typedef unsigned long APIRET;

/* KernBlock flags */
#define KEE_BLOCK_NOSIGNALS     0x00000001UL
#define KEE_BLOCK_SPINLOCK      0x00000002UL
#define KEE_BLOCK_EXMUTEXLOCK   0x00000004UL
#define KEE_BLOCK_SHMUTEXLOCK   0x00000008UL
#define KEE_BLOCK_NOACQUIRE     0x00000010UL

/* KernWakeup flags */
#define KEE_WAKE_SINGLE         0x00000001UL
#define KEE_WAKE_PRIOINCR       0x00000004UL
#define KEE_WAKE_RETDATA        0x00000008UL

/* KernVMLock flags (identical to DevHlp_VMLock VMDHL_*) */
#define KEE_VML_NOTBLOCK        0x00000001UL
#define KEE_VML_CONTIG          0x00000002UL
#define KEE_VML_16M             0x00000004UL
#define KEE_VML_WRITEABLE       0x00000008UL
#define KEE_VML_LONGLOCK        0x00000010UL
#define KEE_VML_VERIFYONLY      0x00000020UL

/* KernVMAlloc flag (identical to DevHlp_VMAlloc VMDHA_PHYS) */
#define KEE_VMA_PHYS            0x00000010UL

#pragma pack(push, 1)
typedef struct {
   unsigned char lock[12];
} KEEVMLock;

typedef struct {
   unsigned long addr;
   unsigned long size;
} KEEVMPageList;
#pragma pack(pop)

/* KEE ordinals imported via e1kem32.lnk */
extern APIRET __syscall KernBlock(unsigned long id, unsigned long timeout, unsigned long flags,
                                  void *ptr, unsigned long *retdata);
extern APIRET __syscall KernWakeup(unsigned long id, unsigned long flags, unsigned long *ptr,
                                   unsigned long retdata);
typedef struct { char lock[4]; } KEESpinLock;
extern void   __syscall KernAllocSpinLock(KEESpinLock *l);
extern void   __syscall KernAcquireSpinLock(KEESpinLock *l);
extern void   __syscall KernReleaseSpinLock(KEESpinLock *l);
extern APIRET __syscall KernVMAlloc(unsigned long size, unsigned long flags, void **linaddr,
                                    void **physaddr, short *sel);
extern APIRET __syscall KernVMFree(void *linaddr);
extern APIRET __syscall KernVMLock(unsigned long flags, void *linaddr, unsigned long size,
                                   KEEVMLock *lock, KEEVMPageList *pglist, unsigned long *pgcnt);

/* KEE ordinal 90: Global Info Segment itself (SIS_MsCount is ULONG at byte offset +4) */
extern unsigned char _KernSISData[];
#pragma aux _KernSISData "_KernSISData"

#endif
