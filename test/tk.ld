/* Copyright The Phorepoc Authors
   SPDX-License-Identifier: AGPL-3.0-only */
ENTRY(start)
SECTIONS
{
	. = 0x200000;
	.text : { *(.mb) *(.text*) }
	.rodata : { *(.rodata*) }
	.data : { *(.data*) }
	.bss : { *(.bss*) *(COMMON) }
	/DISCARD/ : { *(.comment) *(.note*) *(.eh_frame*) }
}
