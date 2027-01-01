# Copyright The Phorepoc Authors
# SPDX-License-Identifier: AGPL-3.0-only
# mkfont.py font.bdf out.h: the characters 32..126 of an 8x16 BDF font as a C table
import sys
want = {}
code = None; rows = None
for line in open(sys.argv[1], encoding="utf-8"):
    w = line.split()
    if not w: continue
    if w[0] == "ENCODING": code = int(w[1])
    elif w[0] == "BITMAP": rows = []
    elif w[0] == "ENDCHAR":
        if 32 <= code <= 126: want[code] = rows
        rows = None
    elif rows is not None: rows.append(int(w[0], 16))
with open(sys.argv[2], "w", newline="\n") as f:
    f.write("// Spleen 8x16, Copyright (c) 2018-2026, Frederic Cambus, BSD-2-Clause (LICENSES/BSD-2-Clause-spleen.txt). Made by mkfont.py.\n")
    f.write("static const unsigned char font8x16[95][16] = {\n")
    for c in range(32, 127):
        r = want[c]; assert len(r) == 16
        f.write("\t{ " + ", ".join("0x%02X" % x for x in r) + " },\n")
    f.write("};\n")
