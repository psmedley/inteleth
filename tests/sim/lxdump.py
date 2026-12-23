#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""List objects, fixup kinds and imports of an LX module (sanity check of the linked driver)."""
import struct, sys, collections
d = open(sys.argv[1], 'rb').read()
lx = struct.unpack_from('<I', d, 0x3c)[0]
u32 = lambda o: struct.unpack_from('<I', d, lx + o)[0]
npages, entry_obj, pgsz, pgshift = u32(0x14), u32(0x18), u32(0x28), u32(0x2c)
ot, no, pt, fpt, frt, imt, cnt = u32(0x40), u32(0x44), u32(0x48), u32(0x68), u32(0x6c), u32(0x70), u32(0x74)
print('modflags %08x pages %d shift %d' % (u32(0x10), npages, pgshift))
p = lx + imt; mods = []
for i in range(cnt):
    n = d[p]; mods.append(d[p+1:p+1+n].decode()); p += 1 + n
objs = [struct.unpack_from('<6I', d, lx + ot + 24*i) for i in range(no)]
for i, o in enumerate(objs): print('obj %d size %05x base %08x flags %04x page %d n %d' % (i+1, *o[:5]))
kinds = collections.Counter()
for pg in range(npages):
    a, b = struct.unpack_from('<2I', d, lx + fpt + 4*pg)
    p, e = lx + frt + a, lx + frt + b
    while p < e:
        s, f = d[p], d[p+1]; p += 2
        n = 1
        if s & 0x20: n = d[p]; p += 1
        else: p += 2
        obj = struct.unpack_from('<H', d, p)[0] if f & 0x40 else d[p]; p += 2 if f & 0x40 else 1
        t = f & 3
        if t == 0:
            tgt = 'obj%d' % obj
            if s & 0xf != 2: p += 4 if f & 0x10 else 2
        elif t == 1:
            if f & 0x80: o = d[p]; p += 1
            elif f & 0x10: o = struct.unpack_from('<I', d, p)[0]; p += 4
            else: o = struct.unpack_from('<H', d, p)[0]; p += 2
            tgt = '%s.%d' % (mods[obj-1], o)
        else: raise SystemExit('fixup type %d' % t)
        if f & 4: p += 4 if f & 0x20 else 2
        if s & 0x20: p += 2 * n
        own = [i+1 for i, o in enumerate(objs) if o[3]-1 <= pg < o[3]-1+o[4]][0]
        kinds[(own, '%02x%s' % (s & 0xf, ' alias' if s & 0x10 else ''), tgt)] += n
for k, v in sorted(kinds.items()): print('in obj%d  src %-9s -> %-14s x%d' % (*k, v))
