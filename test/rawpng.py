# Copyright The Phorepoc Authors
# SPDX-License-Identifier: AGPL-3.0-only
# the raw 720x1280 pictures of panel.c as PNG, turned the way the viewer holds the machine
import struct, sys, zlib
w, h = 720, 1280
def ch(t, d): return struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d))
a = sys.argv[1:]
for f, rot in zip(a[::2], a[1::2]):
    d = open(f, "rb").read(); px = bytearray(w * h * 3); px[0::3] = d[2::4]; px[1::3] = d[1::4]; px[2::3] = d[0::4]
    rows = [bytes(px[y * w * 3:(y + 1) * w * 3]) for y in range(h)]; W, H = w, h
    if rot == "90": rows = [b"".join(rows[y][x * 3:x * 3 + 3] for y in range(h)) for x in range(w - 1, -1, -1)]; W, H = h, w
    out = "/w/log/panel-rot%s.png" % rot
    open(out, "wb").write(b"\x89PNG\r\n\x1a\n" + ch(b"IHDR", struct.pack(">IIBBBBB", W, H, 8, 2, 0, 0, 0)) + ch(b"IDAT", zlib.compress(b"".join(b"\0" + r for r in rows))) + ch(b"IEND", b""))
    print(out)
