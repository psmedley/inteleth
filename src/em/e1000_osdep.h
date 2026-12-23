/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * e1000_osdep.h - the OS layer FreeBSD's e1000 shared code (src/e1000, unmodified) is compiled against on OS/2.
 *
 * Replaces FreeBSD's sys/dev/e1000/e1000_osdep.h: fixed-size types, register access through the flat 32-bit BAR0
 * mapping made by os2/pci.c, port access for the few parts that must be reset through I/O space, and delays.
 */
#ifndef E1000_OSDEP_H
#define E1000_OSDEP_H

#include "os2dd.h"

typedef unsigned char      u8;
typedef unsigned short     u16;
typedef unsigned int       u32;
typedef unsigned __int64   u64;
typedef signed char        s8;
typedef short              s16;
typedef int                s32;
typedef __int64            s64;
typedef u8   uint8_t;
typedef u16  uint16_t;
typedef u32  uint32_t;
typedef u64  uint64_t;
typedef s32  int32_t;
typedef unsigned int size_t_os;

#define __le16  u16
#define __le32  u32
#define __le64  u64

/* int, not char: the shared code assigns masked register values to bool and a char would cut them off. */
typedef int bool;
#define true   1
#define false  0

#define STATIC static
#define ETHER_ADDR_LEN 6
#define CMD_MEM_WRT_INVALIDATE  0x0010
#define PCI_COMMAND_REGISTER    0x04

#ifndef min
#define min(a, b) ((a) < (b) ? (a) : (b))
#endif
#ifndef max
#define max(a, b) ((a) > (b) ? (a) : (b))
#endif

/* No C runtime library is linked into a PHYSDEVICE. */
void   os_memset(void *d, int c, unsigned long n);
void   os_memcpy(void *d, const void *s, unsigned long n);
#define memset(d, c, n)  os_memset((d), (c), (n))
#define memcpy(d, s, n)  os_memcpy((d), (s), (n))

/* ---- delays (os2/time.c) --------------------------------------------------------------------------------------------
 * usec_delay always spins. msec_delay sleeps while g_can_sleep is set (bring-up, on a thread of its own at task time)
 * and spins otherwise (context hook). */
void   os_udelay(ULONG us);
void   os_mdelay(ULONG ms);
#define usec_delay(x)      os_udelay(x)
#define usec_delay_irq(x)  os_udelay(x)
#define msec_delay(x)      os_mdelay(x)
#define msec_delay_irq(x)  os_mdelay(x)

#define DEBUGOUT(...)      ((void)0)
#define DEBUGOUT1(...)     ((void)0)
#define DEBUGOUT2(...)     ((void)0)
#define DEBUGOUT3(...)     ((void)0)
#define DEBUGOUT7(...)     ((void)0)
#define DEBUGFUNC(f)       ((void)0)
#define ASSERT_CTX_LOCK_HELD(hw)  ((void)0)
#define ASSERT_NO_LOCKS()         ((void)0)

/* ---- register access ----------------------------------------------------------------------------------------------- */
struct e1000_osdep {
   volatile UCHAR *mem;          /* BAR0, flat                                                      */
   volatile UCHAR *flash;        /* flash registers: BAR1 (ICH8..PCH-LPT) or BAR0 + 0xE000 (SPT on) */
   USHORT          io;           /* I/O BAR (82544..82547), 0 = none                                */
   USHORT          pcim2pci_wa;  /* 82579 with a Management Engine: serialise CSR writes against it  */
};

void e1000_pcim2pci_write(struct e1000_osdep *os, u32 reg, u32 v);

#define OSDEP(hw)   ((struct e1000_osdep *)((hw)->back))

#define os_rd32(os, reg)     (*(volatile u32 *)((os)->mem + (reg)))
#define os_wr32raw(os, reg, v)  (*(volatile u32 *)((os)->mem + (reg)) = (v))

static void e1000_wr32(struct e1000_osdep *os, u32 reg, u32 v);
#pragma inline_depth 2
static __inline void e1000_wr32(struct e1000_osdep *os, u32 reg, u32 v)
{
   if (os->pcim2pci_wa)
      e1000_pcim2pci_write(os, reg, v);
   else
      os_wr32raw(os, reg, v);
}

#define E1000_REGISTER(hw, reg) (((hw)->mac.type >= e1000_82543) ? (u32)(reg) : e1000_translate_register_82542(reg))

#define E1000_READ_REG(hw, reg)                 os_rd32(OSDEP(hw), E1000_REGISTER(hw, reg))
#define E1000_WRITE_REG(hw, reg, v)             e1000_wr32(OSDEP(hw), E1000_REGISTER(hw, reg), (v))
#define E1000_WRITE_FLUSH(hw)                   ((void)E1000_READ_REG(hw, E1000_STATUS))
#define E1000_READ_REG_ARRAY(hw, reg, i)        os_rd32(OSDEP(hw), E1000_REGISTER(hw, reg) + ((u32)(i) << 2))
#define E1000_WRITE_REG_ARRAY(hw, reg, i, v)    e1000_wr32(OSDEP(hw), E1000_REGISTER(hw, reg) + ((u32)(i) << 2), (v))
#define E1000_READ_REG_ARRAY_DWORD              E1000_READ_REG_ARRAY
#define E1000_WRITE_REG_ARRAY_DWORD             E1000_WRITE_REG_ARRAY
#define E1000_READ_OFFSET(hw, off)              os_rd32(OSDEP(hw), (off))
#define E1000_WRITE_OFFSET(hw, off, v)          e1000_wr32(OSDEP(hw), (off), (v))

#define E1000_WRITE_REG_IO(hw, reg, v) do {             \
      dd_outpd((USHORT)(OSDEP(hw)->io), (reg));         \
      dd_outpd((USHORT)(OSDEP(hw)->io + 4), (v));       \
   } while (0)

#define E1000_READ_FLASH_REG(hw, reg)           (*(volatile u32 *)(OSDEP(hw)->flash + (reg)))
#define E1000_READ_FLASH_REG16(hw, reg)         (*(volatile u16 *)(OSDEP(hw)->flash + (reg)))
#define E1000_WRITE_FLASH_REG(hw, reg, v)       (*(volatile u32 *)(OSDEP(hw)->flash + (reg)) = (v))
#define E1000_WRITE_FLASH_REG16(hw, reg, v)     (*(volatile u16 *)(OSDEP(hw)->flash + (reg)) = (u16)(v))

#endif
