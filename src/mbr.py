# Copyright The Phorepoc Authors
# SPDX-License-Identifier: AGPL-3.0-only
# mbr.py image: an MBR with one active FAT32 (LBA) partition from 1 MB to the end
import os, struct, sys
n = os.path.getsize(sys.argv[1]) // 512
with open(sys.argv[1], "r+b") as f:
    f.seek(440); f.write(b"THHV\0\0")
    f.write(struct.pack("<B3sB3sII", 0x80, b"\xfe\xff\xff", 0x0C, b"\xfe\xff\xff", 2048, n - 2048) + bytes(48) + b"\x55\xaa")
