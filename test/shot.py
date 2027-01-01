# Copyright The Phorepoc Authors
# SPDX-License-Identifier: AGPL-3.0-only
# shot.py out.txt rc prefix rot WxH seconds...: pictures of the 32-bit screen of a running Bochs as PNG files, turned back by rot degrees for reading
import os, re, struct, sys, time, zlib
out, rc, prefix, rot, size = sys.argv[1:6]
w, h = map(int, size.split("x")); t0 = time.time()
def png(path, w, h, rows):
    def ch(t, d): return struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d))
    raw = b"".join(b"\0" + r for r in rows)
    open(path, "wb").write(b"\x89PNG\r\n\x1a\n" + ch(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)) + ch(b"IDAT", zlib.compress(raw, 6)) + ch(b"IEND", b""))
for t in map(int, sys.argv[6:]):
    while time.time() - t0 < t: time.sleep(0.2)
    m = re.search(r"VGAMEM (0x[0-9a-f]+)", open(out, errors="replace").read())
    pid = []
    for p in os.listdir("/proc"):
        try:
            if p.isdigit() and os.path.basename(os.readlink("/proc/%s/exe" % p)) == "bochs": pid.append(p)
        except OSError: pass
    if not m or not pid: print("no Bochs at %d s" % t); continue
    with open("/proc/%s/mem" % pid[0], "rb") as f:
        f.seek(int(m.group(1), 16)); d = f.read(w * h * 4)
    px = bytearray(w * h * 3); px[0::3] = d[2::4]; px[1::3] = d[1::4]; px[2::3] = d[0::4]
    rows = [bytes(px[y * w * 3:(y + 1) * w * 3]) for y in range(h)]
    W, H = w, h
    if rot == "90":         # the viewer's right = down in memory, his down = left
        rows = [b"".join(rows[y][x * 3:x * 3 + 3] for y in range(h)) for x in range(w - 1, -1, -1)]; W, H = h, w
    png("%s-%d.png" % (prefix, t), W, H, rows)
    print("%s-%d.png" % (prefix, t))
