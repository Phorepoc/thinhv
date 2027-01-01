#!/bin/bash
# Copyright The Phorepoc Authors
# SPDX-License-Identifier: AGPL-3.0-only
# Bochs from upstream, with VMX + SMP + UEFI (fw_cfg), no window: nogui and rfb (VNC) only.
# Runs in the toolchain container, the volume thinhv-bochs is /b.
set -e
cd /b
[ -d Bochs ] || git clone -q --depth 1 https://github.com/bochs-emu/Bochs Bochs
cd Bochs/bochs
git log -1 --format='bochs %H %cd'
make dist-clean >/dev/null 2>&1 || true
 ./configure --prefix=/b/inst \
  --enable-cpu-level=6 --enable-x86-64 --enable-smp --enable-vmx=2 --enable-pci \
  --enable-avx --enable-evex --enable-long-phy-address --enable-repeat-speedups --enable-fast-function-calls \
  --enable-cdrom --disable-plugins --disable-docbook --disable-debugger --disable-debugger-gui \
  --with-nogui --with-rfb
make -j4
make install
ls -la /b/inst/bin
/b/inst/bin/bochs --help cpu
