#!/usr/bin/env bash
# Copyright The Phorepoc Authors
# SPDX-License-Identifier: AGPL-3.0-only
# build.sh [out folder]: thinhv.efi, with GCC, binutils and Python 3 on Linux
set -eu
cd "$(dirname "$0")"
O="${1:-build}"; mkdir -p "$O"
F="-std=gnu11 -O2 -Wall -Wextra -Wno-address-of-packed-member -ffreestanding -fpie -fno-plt -fvisibility=hidden -include src/hidden.h -mno-red-zone -mgeneral-regs-only
   -fno-stack-protector -fcf-protection=none -fno-asynchronous-unwind-tables -fno-strict-aliasing -fno-tree-loop-distribute-patterns -fshort-wchar"
for f in main log ept dump vmx; do gcc $F -c "src/$f.c" -o "$O/$f.o"; done
gcc -c src/entry.S -o "$O/entry.o"
ld -pie --no-dynamic-linker -z noexecstack -z max-page-size=4096 --no-warn-rwx-segments -T src/link.ld -o "$O/thinhv.elf" "$O"/{entry,main,log,ept,dump,vmx}.o
objcopy -O binary -j .text -j .rodata -j .data "$O/thinhv.elf" "$O/thinhv.bin"
python3 src/mkpe.py "$O/thinhv.elf" "$O/thinhv.bin" "$O/thinhv.efi"
