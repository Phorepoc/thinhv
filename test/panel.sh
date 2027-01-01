#!/bin/bash
# Copyright The Phorepoc Authors
# SPDX-License-Identifier: AGPL-3.0-only
set -e
cd /tmp
gcc -O1 -fshort-wchar -fno-builtin -w -o panel /w/test/panel.c
./panel r1.raw 1; ./panel r0.raw 0
python3 -I - r1.raw 90 r0.raw 0 < /w/test/rawpng.py
