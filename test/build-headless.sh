#!/bin/bash
# Copyright The Phorepoc Authors
# SPDX-License-Identifier: AGPL-3.0-only
# The headless x64 image (TIER=kernel) from the public repositories at the pinned commits, in the volume thinhv-bochs (/b/hl).
set -e
mkdir -p /b/hl; cd /b/hl
git config --global --add safe.directory '*'
[ -d adaptation-headless ] || git clone -q https://github.com/Phorepoc/adaptation-headless
bash adaptation-headless/recipes/sources.sh x64
export TIER=kernel MMP_JOBS=4
bash adaptation-headless/recipes/headless.sh x64 build
I=$(find /b/hl -name "phorepoc-headless-x64-kernel.iso" | head -1)
mkdir -p /w/out; cp "$I" /w/out/
E=$(find /b/hl -name ekern.elf | head -1); cp "$E" /w/out/headless-ekern.elf
ls -la /w/out
