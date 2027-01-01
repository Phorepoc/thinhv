# Copyright The Phorepoc Authors
# SPDX-License-Identifier: AGPL-3.0-only
# sym.py kernel.elf log.txt: the log with the function names behind the addresses of the kernel. Needs nm (binutils).
import bisect, re, subprocess, sys
s = []
for l in subprocess.check_output(["nm", "-nC", sys.argv[1]], text=True, errors="replace").splitlines():
    p = l.split(None, 2)
    if len(p) == 3 and p[1] in "tTwW": s.append((int(p[0], 16), p[2]))
a = [x[0] for x in s]
def name(m):
    v = int(m.group(0), 16); i = bisect.bisect_right(a, v) - 1
    if i < 0 or v > a[-1] + 0x1000 or v < 0x1000 or v - a[i] > 0x4000: return m.group(0)
    return "%s <%s+%x>" % (m.group(0), s[i][1].split("(")[0], v - a[i])
for l in open(sys.argv[2], encoding="utf-8", errors="replace"):
    print(re.sub(r"(?<=[ :\[])[0-9a-f]{6,16}\b", name, l.rstrip("\n")) if "[hv" in l else l.rstrip("\n"))
