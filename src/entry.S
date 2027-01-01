# Copyright The Phorepoc Authors
# SPDX-License-Identifier: AGPL-3.0-only
	.intel_syntax noprefix
	.text

# u64 enter_hv(cpu, launch): the caller goes on as the guest. 0 = under the hypervisor now, else the error of launch.
	.globl enter_hv
enter_hv:
	push	rbp
	push	rbx
	push	r12
	push	r13
	push	r14
	push	r15
	pushfq
	cli
	mov	rax, rsi
	mov	rsi, rsp
	lea	rdx, [rip + 1f]
	call	rax
	jmp	2f
1:	xor	eax, eax
2:	popfq
	pop	r15
	pop	r14
	pop	r13
	pop	r12
	pop	rbx
	pop	rbp
	ret

	.globl do_vmlaunch
do_vmlaunch:
	vmlaunch
	pushfq
	pop	rax
	bts	rax, 32
	ret

# u64 hvcall(func, a, b, c)
	.globl hvcall
hvcall:
	push	rbx
	mov	r8, rdx
	mov	rbx, rcx
	mov	rcx, rdi
	mov	rdx, rsi
	mov	eax, 0x5448564D
	vmcall
	pop	rbx
	ret

# The exit: the host stack pointer is at the processor's pointer, 16-aligned
	.globl vmexit_stub
	.p2align 4
vmexit_stub:
	push	r15
	push	r14
	push	r13
	push	r12
	push	r11
	push	r10
	push	r9
	push	r8
	push	rdi
	push	rsi
	push	rbp
	push	rsp
	push	rbx
	push	rdx
	push	rcx
	push	rax
	mov	rdi, rsp
	mov	rsi, [rsp + 128]
	cld
	call	vmexit_c
	pop	rax
	pop	rcx
	pop	rdx
	pop	rbx
	add	rsp, 8
	pop	rbp
	pop	rsi
	pop	rdi
	pop	r8
	pop	r9
	pop	r10
	pop	r11
	pop	r12
	pop	r13
	pop	r14
	pop	r15
	vmresume
	mov	rdi, [rsp]
	call	resume_failed
3:	hlt
	jmp	3b

# The hypervisor's own exceptions: 32 stubs of 16 bytes
	.globl idt_stubs
	.p2align 4
idt_stubs:
	.set	i, 0
	.rept	32
	.p2align 4
	.if	(i == 8) || (i == 10) || (i == 11) || (i == 12) || (i == 13) || (i == 14) || (i == 17) || (i == 21)
	.else
	push	0
	.endif
	.byte	0x6A, i
	jmp	idt_common
	.set	i, i + 1
	.endr

idt_common:
	push	r15
	push	r14
	push	r13
	push	r12
	push	r11
	push	r10
	push	r9
	push	r8
	push	rdi
	push	rsi
	push	rbp
	push	rsp
	push	rbx
	push	rdx
	push	rcx
	push	rax
	mov	rdi, rsp
	mov	rbx, rsp
	and	rsp, -16
	cld
	call	host_fault
	mov	rsp, rbx
	pop	rax
	pop	rcx
	pop	rdx
	pop	rbx
	add	rsp, 8
	pop	rbp
	pop	rsi
	pop	rdi
	pop	r8
	pop	r9
	pop	r10
	pop	r11
	pop	r12
	pop	r13
	pop	r14
	pop	r15
	add	rsp, 16
	iretq

# These three return 1 when the instruction faulted; cpu->fixup holds the address to go on at. The caller sets it to safe_fault.
	.globl safe_rdmsr_raw
safe_rdmsr_raw:			# (msr, u64 *v)
	mov	ecx, edi
	rdmsr
	mov	[rsi], eax
	mov	[rsi + 4], edx
	xor	eax, eax
	ret
	.globl safe_wrmsr_raw
safe_wrmsr_raw:			# (msr, v)
	mov	ecx, edi
	mov	eax, esi
	mov	rdx, rsi
	shr	rdx, 32
	wrmsr
	xor	eax, eax
	ret
	.globl safe_xsetbv_raw
safe_xsetbv_raw:
	mov	ecx, edi
	mov	eax, esi
	mov	rdx, rsi
	shr	rdx, 32
	xsetbv
	xor	eax, eax
	ret
	.globl safe_fault
safe_fault:
	mov	eax, 1
	ret

	.globl memcpy
memcpy:
	mov	rax, rdi
	mov	rcx, rdx
	rep movsb
	ret
	.globl memset
memset:
	mov	r8, rdi
	mov	eax, esi
	mov	rcx, rdx
	rep stosb
	mov	rax, r8
	ret
	.section .note.GNU-stack,"",@progbits
