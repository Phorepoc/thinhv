# Copyright The Phorepoc Authors
# SPDX-License-Identifier: AGPL-3.0-only
# mkpe.py thinhv.elf thinhv.bin out.efi: wraps the position independent image into a PE32+ file for UEFI (one section, no relocations)
import struct, subprocess, sys
elf, raw, out = sys.argv[1:4]
sym = {}
for l in subprocess.check_output(["nm", elf], text=True).splitlines():
    p = l.split()
    if len(p) == 3: sym[p[2]] = int(p[0], 16)
rel = subprocess.check_output(["readelf", "-rW", elf], text=True)
if "R_X86_64" in rel: sys.exit("mkpe.py: the image has relocations, it must have none:\n" + rel)
data = open(raw, "rb").read()
data += bytes(-len(data) % 512)
vsize = sym["__file_end"] - 0x1000
rva2 = (0x1000 + vsize + 0xFFF) & ~0xFFF
reloc = struct.pack("<IIHH", 0, 12, 0, 0).ljust(512, b"\0")
size = rva2 + 0x1000
hdr = b"MZ".ljust(60, b"\0") + struct.pack("<I", 64)
hdr += b"PE\0\0" + struct.pack("<HHIIIHH", 0x8664, 2, 0, 0, 0, 240, 0x0022)
hdr += struct.pack("<HBBIIIIIQIIHHHHHHIIIIHHQQQQII", 0x20B, 1, 0, len(data), 512, 0, sym["efi_main"], 0x1000, 0, 0x1000, 512,
                   0, 0, 0, 0, 0, 0, 0, size, 512, 0, 10, 0, 0x100000, 0x1000, 0x100000, 0x1000, 0, 16)
dirs = [(0, 0)] * 16
dirs[5] = (rva2, 12)
for a, b in dirs: hdr += struct.pack("<II", a, b)
hdr += b".text\0\0\0" + struct.pack("<IIIIIIHHI", vsize, 0x1000, len(data), 512, 0, 0, 0, 0, 0xE0000060)
hdr += b".reloc\0\0" + struct.pack("<IIIIIIHHI", 12, rva2, 512, 512 + len(data), 0, 0, 0, 0, 0x42000040)
assert len(hdr) <= 512
open(out, "wb").write(hdr.ljust(512, b"\0") + data + reloc)
print("%s: %d bytes, image %d KB" % (out, 1024 + len(data), vsize // 1024))
