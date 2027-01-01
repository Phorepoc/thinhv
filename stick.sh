#!/usr/bin/env bash
# Copyright The Phorepoc Authors
# SPDX-License-Identifier: AGPL-3.0-only
#
# stick.sh OUT.img SOURCE [settings file] [command line]: a USB stick image that starts SOURCE under thinhv.
#
# SOURCE is a folder with the files of a bootable UEFI stick (its \EFI\BOOT\BOOTX64.EFI becomes thinhv's guest), a bootable ISO with /boot/grub/grub.cfg (its /boot is copied and its own GRUB menu is used), or a multiboot2 kernel.
# The stick: one FAT32 partition.
#   \EFI\BOOT\BOOTX64.EFI     thinhv, what the firmware starts
#   \EFI\thinhv\next.efi      GRUB, started by thinhv as its guest
#   \thinhv.cfg               the settings
#   \thinhv-last.txt          written by thinhv: the log of the run before, when it was still in memory
set -eu
HERE="$(cd "$(dirname "$0")" && pwd)"
OUT="$1"; SRC="$2"; CFG="${3:-$HERE/thinhv.cfg}"; CMD="${4:-}"
EFI="${THINHV_EFI:-$HERE/build/thinhv.efi}"
T="$(mktemp -d)"; trap 'rm -rf "$T"' EXIT
mkdir -p "$T/s/boot/grub" "$T/s/EFI/BOOT" "$T/s/EFI/thinhv"
if [ -d "$SRC" ]; then
  cp -r "$SRC/." "$T/s/"; rmdir "$T/s/boot/grub" "$T/s/boot" 2>/dev/null || true
  mv "$T/s/EFI/BOOT/BOOTX64.EFI" "$T/s/EFI/thinhv/next.efi"
elif grub-file --is-x86-multiboot2 "$SRC"; then
  cp "$SRC" "$T/s/boot/kernel.elf"
  printf 'set timeout=0\ninsmod all_video\ninsmod gfxterm\nset gfxpayload=keep\nmenuentry kernel {\n  multiboot2 /boot/kernel.elf %s\n  boot\n}\n' "$CMD" > "$T/s/boot/grub/grub.cfg"
else
  xorriso -osirrox on -indev "$SRC" -extract /boot "$T/iso" >/dev/null 2>&1
  chmod -R u+w "$T/iso"
  rm -rf "$T/iso/grub/i386-pc" "$T/iso/grub/x86_64-efi" "$T/iso/grub/fonts" "$T/iso/grub/roms" "$T/iso/grub/locale"
  cp -r "$T/iso/." "$T/s/boot/"
fi
[ -d "$SRC" ] || {
echo 'search --no-floppy --set=root --file /thinhv.cfg
configfile ($root)/boot/grub/grub.cfg' > "$T/early.cfg"
grub-mkstandalone -O x86_64-efi -o "$T/s/EFI/thinhv/next.efi" --locales= --fonts= --themes= \
  --modules="part_gpt part_msdos fat search search_fs_file normal multiboot2 efi_gop all_video gfxterm video configfile" "boot/grub/grub.cfg=$T/early.cfg" 2>/dev/null
}
cp "$EFI" "$T/s/EFI/BOOT/BOOTX64.EFI"; [ -z "${PLAIN:-}" ] || cp "$T/s/EFI/thinhv/next.efi" "$T/s/EFI/BOOT/BOOTX64.EFI"	# PLAIN=1: without thinhv, to compare
 cp "$CFG" "$T/s/thinhv.cfg"
KB=$(du -sk "$T/s" | cut -f1); MB=$(( KB / 1024 + 16 )); [ $MB -ge 64 ] || MB=64
rm -f "$OUT"; truncate -s $(( MB + 1 ))M "$OUT"
python3 -I "$HERE/src/mbr.py" "$OUT"
mformat -i "$OUT@@1M" -F -T $(( MB * 2048 )) -h 255 -s 63 -H 2048 -v THINHV ::
mcopy -i "$OUT@@1M" -s "$T/s"/* ::
echo "$OUT: $(( MB + 1 )) MB"
