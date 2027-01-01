# Copyright The Phorepoc Authors
# SPDX-License-Identifier: AGPL-3.0-only
# The test kernel's start: multiboot2, 32-bit -> long mode, exception stubs, the second processor's real mode code
	.intel_syntax noprefix
	.section .mb, "a"
	.p2align 3
mb:	.long	0xE85250D6, 0, mbend - mb, -(0xE85250D6 + (mbend - mb))
	.p2align 3
	.short	5, 1
	.long	20, 0, 0, 32
	.p2align 3
	.short	0, 0
	.long	8
mbend:
	.text
	.code32
	.globl start
start:
	cli
	mov	esp, offset stack_top
	mov	edi, ebx
	mov	eax, offset pdpt + 3
	mov	[pml4], eax
	mov	ecx, 0
1:	mov	eax, ecx
	shl	eax, 12
	add	eax, offset pd + 3
	mov	[pdpt + ecx * 8], eax
	inc	ecx
	cmp	ecx, 4
	jne	1b
	xor	ecx, ecx
2:	mov	eax, ecx
	shl	eax, 21
	or	eax, 0x83
	mov	[pd + ecx * 8], eax
	inc	ecx
	cmp	ecx, 2048
	jne	2b
	mov	eax, offset pml4
	mov	cr3, eax
	mov	eax, cr4
	or	eax, 0x620
	mov	cr4, eax
	mov	ecx, 0xC0000080
	rdmsr
	or	eax, 0x100
	wrmsr
	mov	eax, cr0
	or	eax, 0x80010001
	mov	cr0, eax
	lgdt	[gdtr]
	.byte	0xEA
	.long	long_start
	.short	8
	.code64
long_start:
	mov	eax, 0x10
	mov	ds, eax
	mov	es, eax
	mov	ss, eax
	mov	edi, edi
	call	kmain
3:	hlt
	jmp	3b

	.globl stubs
	.p2align 4
stubs:
	.set	i, 0
	.rept	32
	.p2align 4
	.if	(i == 8) || (i == 10) || (i == 11) || (i == 12) || (i == 13) || (i == 14) || (i == 17)
	.else
	push	0
	.endif
	.byte	0x6A, i
	jmp	common
	.set	i, i + 1
	.endr
common:
	push	rax
	push	rcx
	push	rdx
	push	rsi
	push	rdi
	push	r8
	push	r9
	push	r10
	push	r11
	lea	rdi, [rsp + 72]
	call	trap
	pop	r11
	pop	r10
	pop	r9
	pop	r8
	pop	rdi
	pop	rsi
	pop	rdx
	pop	rcx
	pop	rax
	add	rsp, 16
	iretq

	.globl ap16, ap16_end
	.code16
ap16:
	cli
	xor	ax, ax
	mov	ds, ax
	mov	word ptr [0x9000], 0xBEEF
4:	hlt
	jmp	4b
ap16_end:
	.code64
	.data
	.p2align 3
gdt:	.quad	0, 0x00AF9B000000FFFF, 0x00CF93000000FFFF
gdtr:	.short	23
	.quad	gdt
	.bss
	.p2align 12
pml4:	.skip	4096
pdpt:	.skip	4096
pd:	.skip	16384
	.skip	16384
stack_top:
	.section .note.GNU-stack,"",@progbits
