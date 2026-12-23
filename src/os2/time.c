/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * time.c - the millisecond clock, blocking sleep and calibrated spin delays.
 *
 * The e1000 shared code depends on delays (PHY and EEPROM bit-banging, reset recovery), so they are measured with the
 * time stamp counter, calibrated against the kernel's millisecond counter. One write to port 80h per two microseconds
 * keeps a floor under the delay on CPUs whose time stamp counter changes speed (SpeedStep).
 */
#include "drv.h"

#define EVT_SLEEP 0x45314B45UL                  /* never woken: KernBlock always times out */

USHORT g_can_sleep;
ULONG  g_tsc_mhz;

ULONG dd_ms(void)
{
   volatile ULONG *sis = (volatile ULONG *)_KernSISData;
   return sis[1];                               /* SIS_MsCount */
}

void dd_msleep(USHORT ms)
{
   KernBlock(EVT_SLEEP, (ULONG)ms, KEE_BLOCK_NOSIGNALS, NULL, NULL);
}

/* Clock edge to clock edge, about 100 ms. */
void time_calibrate(void)
{
   ULONG t0, t1, c0, c1, guard;

   if (g_tsc_mhz)
      return;
   t0 = dd_ms();
   for (guard = 0; guard < 5000000UL && dd_ms() == t0; guard++)
      dd_iodelay(1);
   t0 = dd_ms();
   c0 = dd_tsc();
   for (guard = 0; guard < 5000000UL && dd_ms() - t0 < 100UL; guard++)
      dd_iodelay(1);
   t1 = dd_ms();
   c1 = dd_tsc();
   if (t1 - t0 >= 100UL && t1 - t0 < 1000UL)
      g_tsc_mhz = (c1 - c0) / ((t1 - t0) * 1000UL);
}

void os_udelay(ULONG us)
{
   while (us) {
      ULONG n = us > 1000UL ? 1000UL : us, c0, want, k;

      us -= n;
      if (!g_tsc_mhz) {                         /* not calibrated: port writes only, on the long side */
         dd_iodelay((USHORT)(n * 2));
         continue;
      }
      c0   = dd_tsc();
      want = n * (g_tsc_mhz + 1);
      for (k = 0; k < n / 2 || dd_tsc() - c0 < want; k++)
         dd_iodelay(1);
   }
}

void os_mdelay(ULONG ms)
{
   /* The clock moves in steps of up to 32 ms, so sleeping turns the shared code's many 10 ms polls into 32 to 64 ms: spin those */
   if (g_can_sleep && ms >= (g_tsc_mhz ? 30UL : 2UL)) {
      ULONG t0 = dd_ms();

      while (dd_ms() - t0 <= ms)
         dd_msleep((USHORT)(ms > 1000UL ? 1000UL : ms + 1UL));
      return;
   }
   while (ms--)
      os_udelay(1000UL);
}

/* Called by the shared code instead of memset and memcpy. */
void os_memset(void *d, int c, unsigned long n)
{
   UCHAR *p = (UCHAR *)d;

   while (n) {
      USHORT k = (USHORT)(n > 0x8000UL ? 0x8000UL : n);

      rt_setmem(p, (UCHAR)c, k);
      p += k;
      n -= k;
   }
}

void os_memcpy(void *d, const void *s, unsigned long n)
{
   UCHAR       *p = (UCHAR *)d;
   const UCHAR *q = (const UCHAR *)s;

   while (n) {
      USHORT k = (USHORT)(n > 0x8000UL ? 0x8000UL : n);

      rt_movmem(p, q, k);
      p += k;
      q += k;
      n -= k;
   }
}
