#!/bin/bash
# Copyright The Phorepoc Authors
# SPDX-License-Identifier: AGPL-3.0-only
# run.sh NAME SOURCE SECONDS [cpus] [command line] [extra settings, ;-separated] : one start in Bochs, /w/log/run-NAME.txt = COM1
# Inside the toolchain container; /b = the volume with Bochs. SHOTS="20 40": pictures of the screen at these seconds.
set -e
N=$1; SRC=$2; SECS=$3; CPUS=${4:-2}; CMD=$5; EXTRA=$6
D=/tmp/t; mkdir -p $D /w/log
bash /w/build.sh $D/build > /dev/null
cp /w/thinhv.cfg $D/cfg; echo "wait=1" >> $D/cfg; echo "$EXTRA" | tr ';' '\n' >> $D/cfg
if [ "$SRC" = tk ]; then
  gcc -m64 -O1 -ffreestanding -mno-red-zone -mgeneral-regs-only -fno-pie -fno-stack-protector -fcf-protection=none -fno-asynchronous-unwind-tables -c /w/test/tk.c -o $D/tk.o
  gcc -c -m64 /w/test/tk.S -o $D/tks.o
  ld -m elf_x86_64 -z max-page-size=4096 --no-warn-rwx-segments -T /w/test/tk.ld -o $D/tk.elf $D/tks.o $D/tk.o
  SRC=$D/tk.elf
fi
if [ "${SRC%.img}" != "$SRC" ]; then cp "$SRC" $D/stick.img; else THINHV_EFI=$D/build/thinhv.efi bash /w/stick.sh $D/stick.img $SRC $D/cfg "$CMD"; fi	# an .img = that very stick
SH=/b/inst/share/bochs
cat /usr/share/OVMF/OVMF_CODE_4M.fd > $D/code.fd
printf '%s\n' "plugin_ctrl: unmapped=true, biosdev=true, speaker=false, extfpuirq=true, parallel=false, serial=true" \
 "display_library: nogui" "memory: guest=1024, host=1024" "romimage: file=/usr/share/ovmf/OVMF.fd, address=0x0, options=none" "vgaromimage: file=$SH/VGABIOS-lgpl-latest.bin" "fw_cfg: enabled=${FWCFG:-1}" \
 "boot: disk" "ata0: enabled=true, ioaddr1=0x1f0, ioaddr2=0x3f0, irq=14" "ata0-master: type=disk, path=$D/stick.img, mode=flat" \
 "pci: enabled=1, chipset=${CHIPSET:-i440fx}, slot1=${VGAPCI:-pcivga}" "vga: extension=vbe, update_freq=2, realtime=0" \
 "cpu: count=$CPUS, ips=${IPS:-50000000}, model=${MODEL:-corei7_skylake_x}, reset_on_triple_fault=0, ignore_bad_msrs=0" \
 "clock: sync=none, time0=local" "com1: enabled=${COM1:-true}, mode=file, dev=$D/com1.txt" "log: $D/bochs.log" "panic: action=report" "error: action=report" "info: action=report" "debug: action=ignore" \
 "port_e9_hack: enabled=0" "magic_break: enabled=0" > $D/rc
rm -f $D/com1.txt $D/*.lock
cd $D
( timeout $SECS /b/inst/bin/bochs -q -f $D/rc > $D/out.txt 2>&1 || true ) &
P=$!
[ -z "${SHOTS:-}" ] || timeout $SECS python3 -I /w/test/shot.py $D/out.txt $D/rc /w/log/shot-$N ${ROT:-0} ${SIZE:-1280x800} $SHOTS || true
wait $P || true
touch $D/com1.txt; tr -d '\r' < $D/com1.txt | sed 's/\x1b\[[0-9;?]*[A-Za-z]//g' > /w/log/run-$N.txt || true
tail -c 6000 $D/bochs.log > /w/log/bochs-$N.log; tail -5 $D/out.txt
mdir -i $D/stick.img@@1M :: | grep -i thinhv || true
for f in thinhv-last.txt thinhv-nv.txt; do mcopy -n -o -i $D/stick.img@@1M ::$f /w/log/run-$N-$f 2>/dev/null || true; done
wc /w/log/run-$N.txt
