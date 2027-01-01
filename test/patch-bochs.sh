#!/bin/bash
# Copyright The Phorepoc Authors
# SPDX-License-Identifier: AGPL-3.0-only
# For the pictures: Bochs says where its video memory is (its own VNC display shows 8-bit modes only); test/shot.py reads it there.
set -e
cd /b/Bochs/bochs
for F in iodev/display/vgacore.cc iodev/display/vga.cc; do grep -q VGAMEM $F || sed -i 's/^\( *\)\(BX_VGA_THIS s.memory = new Bit8u\[.*\];\)/\1\2 fprintf(stderr, "VGAMEM %p\\n", (void *)BX_VGA_THIS s.memory);/' $F; done
grep -n "VGAMEM\|s.memory = new" iodev/display/*.cc
make -j4 > /w/log/patch-bochs.txt 2>&1
make install >> /w/log/patch-bochs.txt 2>&1
ls -la /b/inst/bin/bochs
