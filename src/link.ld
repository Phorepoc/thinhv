/* Copyright The Phorepoc Authors
   SPDX-License-Identifier: AGPL-3.0-only */
/* The image starts at 0x1000, the place of the one section in the PE file. */
ENTRY(efi_main)
SECTIONS
{
	. = 0x1000;
	__image_start = .;
	.text : { *(.text .text.*) }
	.rodata : { *(.rodata .rodata.*) }
	.data : ALIGN(16) { *(.data .data.*) *(.got .got.*) }
	.bss : ALIGN(16) { __bss_start = .; *(.bss .bss.* COMMON) . = ALIGN(16); }
	__image_end = .;
	.lbss : ALIGN(16) { *(.lbss) . = ALIGN(16); }
	__file_end = .;
	/DISCARD/ : { *(.comment) *(.note*) *(.eh_frame*) }
}
