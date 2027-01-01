#!/bin/bash
# Copyright The Phorepoc Authors
# SPDX-License-Identifier: AGPL-3.0-only
# The stick on a machine without VT-x (QEMU's own processor): thinhv has to say so and start the kernel anyway. Log: /w/log/run-novtx.txt
set -e
D=/tmp/q; mkdir -p $D /w/log
cp /w/out/thinhv-headless-stick.img $D/s.img
timeout ${1:-75} qemu-system-x86_64 -machine q35 -cpu max -smp 2 -m 1024 -bios /usr/share/ovmf/OVMF.fd -drive file=$D/s.img,format=raw,if=none,id=d -device qemu-xhci -device usb-storage,drive=d \
  -display none -serial file:$D/com1.txt -no-reboot || true
tr -d '\r' < $D/com1.txt | sed 's/\x1b\[[0-9;?=]*[A-Za-z]//g' > /w/log/run-novtx.txt
