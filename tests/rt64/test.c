/* SPDX-License-Identifier: GPL-2.0-only */
/* The compiler's 64-bit helpers from src/os2/rt64.asm, against 32-bit schoolbook arithmetic. Built for Linux by run.sh. */
#include <stdio.h>
typedef unsigned __int64 u64; typedef __int64 s64; typedef unsigned long u32;
typedef union { u64 q; u32 w[2]; } U;
static u32 seed = 12345;
static u32 rnd(void) { seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5; return seed; }
static u64 val(void) { U v; v.w[0] = rnd(); v.w[1] = rnd(); if (rnd() & 1) v.w[1] = 0; else if (rnd() & 1) v.w[1] &= 0xFF; if ((rnd() & 15) == 0) { v.w[0] = ~0UL; v.w[1] = ~0UL; } return v.q; }
static u64 add(u64 a, u64 b) { return a + b; }
static u64 mul_ref(u64 a, u64 b) { U y; u64 r = 0; int i; y.q = b; for (i = 0; i < 64; i++) { if (y.w[i >> 5] & (1UL << (i & 31))) r = add(r, a); a = add(a, a); } return r; }
volatile u64 a, b; volatile s64 sa, sb; volatile int c;
int main(void)
{
   long i, bad = 0;
   for (i = 0; i < 300000L; i++) {
      U x, y; u64 q, r;
      a = val(); b = val(); c = (int)(rnd() & 63);
      if (a * b != mul_ref(a, b)) bad++;
      if (b != 0) { q = a / b; r = a % b; if (r >= b || add(mul_ref(q, b), r) != a) bad++; }
      sa = (s64)a; sb = (s64)b;
      if (sb != 0) { s64 sq = sa / sb, sr = sa % sb; u64 ar = sr < 0 ? 0 - (u64)sr : (u64)sr, ab = sb < 0 ? 0 - (u64)sb : (u64)sb;
         if (ar >= ab || add(mul_ref((u64)sq, (u64)sb), (u64)sr) != a || (sr != 0 && (sr < 0) != (sa < 0))) bad++; }
      x.q = a; y.q = a;
      { int k; for (k = 0; k < c; k++) { x.q = add(x.q, x.q); y.w[0] = (y.w[0] >> 1) | (y.w[1] << 31); y.w[1] >>= 1; } }
      if ((a << c) != x.q || (a >> c) != y.q) bad++;
   }
   printf(bad ? "rt64: %ld FAILED\n" : "rt64: 300000 random cases passed\n", bad);
   return bad != 0;
}
