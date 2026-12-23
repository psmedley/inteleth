#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""The other end of the wire for tests/sim: raw Ethernet frames in UDP datagrams (QEMU -netdev socket,udp=...)."""
import json, socket, struct, sys, time
rx_port, tx_port, qmp_port = map(int, sys.argv[1:4])
s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
s.setsockopt(socket.SOL_SOCKET, 33, 64 << 20)
s.bind(('127.0.0.1', rx_port))
ME = bytes([2, 0, 0, 0, 0, 1])
def frame(dst, typ, seq, n):
    body = bytes((seq * 7 + i) & 255 for i in range(21, n))
    return (dst + ME + b'\x88\xb5' + typ + struct.pack('<IH', seq, n) + body).ljust(60, b'\0')
def send(f): s.sendto(f, ('127.0.0.1', tx_port))
def qmp(*cmds):
    q = socket.create_connection(('127.0.0.1', qmp_port)); f = q.makefile('rw')
    f.readline()
    for c in ('{"execute":"qmp_capabilities"}',) + cmds:
        f.write(c + '\n'); f.flush(); f.readline()
    q.close()
link = lambda up: '{"execute":"set_link","arguments":{"name":"n0","up":%s}}' % ('true' if up else 'false')
n = bad = order = expect = acks = 0
while True:
    p = s.recv(4096)
    if p[12:14] != b'\x88\xb5': continue
    src, t = p[6:12], p[14:15]
    seq, ln = struct.unpack_from('<IH', p, 15)
    if t == b'E': send(src + ME + p[12:14] + b'e' + p[15:])
    elif t == b'B':
        for i in range(seq):
            send(frame(src, b'D', i, 64 + (i * 53) % 1450 if i % 3 else 64))
            if i % 32 == 31: time.sleep(0.004)
    elif t == b'M': send(frame(p[21:27], b'x', 1, 64))
    elif t == b'U': send(frame(bytes([2, 9, 9, 9, 9, 9]), b'x', 1, 64))
    elif t == b'b': send(frame(b'\xff' * 6, b'x', 1, 64))
    elif t == b'Z': n = bad = order = expect = 0
    elif t == b'F':
        n += 1
        if p[21:ln] != bytes((seq * 7 + i) & 255 for i in range(21, ln)) or len(p) != max(ln, 60): bad += 1
        if seq != expect: order += 1
        expect = seq + 1
    elif t == b'A': acks += 1
    elif t in (b'S', b'a'):
        f = bytearray(frame(src, b'S', 0, 64)); struct.pack_into('<3I', f, 21, n if t == b'S' else acks, bad, order); send(bytes(f)); acks = 0
    elif t == b'L': qmp(link(False)); time.sleep(3); qmp(link(True))
