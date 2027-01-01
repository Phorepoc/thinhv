// Copyright The Phorepoc Authors
// SPDX-License-Identifier: AGPL-3.0-only
//
// Reading the guest without disturbing it, and the full report of a processor.

#include "hv.h"

int phys_ok(u64 pa, u32 n) {		// only memory: reading a device register could change the device
	for (u32 i = 0; i < G.nram; i++) if (pa >= G.ram[i].b && pa + n <= G.ram[i].e) return 1;
	return 0;
}

int guest_translate(u64 va, u64 *pa) {
	u64 cr0 = vmr(G_CR0), cr3 = vmr(G_CR3), cr4 = vmr(G_CR4), efer = vmr(G_EFER);
	if (!(cr0 & CR0_PG)) { *pa = va & 0xFFFFFFFF; return 1; }
	if (!(cr4 & CR4_PAE)) {
		u64 t = (cr3 & 0xFFFFF000) + ((va >> 22) & 1023) * 4;
		if (!phys_ok(t, 4)) return 0;
		u32 e = *(u32 *)t;
		if (!(e & 1)) return 0;
		if ((e & 0x80) && (cr4 & CR4_PSE)) { *pa = (e & 0xFFC00000) | (va & 0x3FFFFF); return 1; }
		t = (e & 0xFFFFF000) + ((va >> 12) & 1023) * 4;
		if (!phys_ok(t, 4)) return 0;
		e = *(u32 *)t;
		if (!(e & 1)) return 0;
		*pa = (e & 0xFFFFF000) | (va & 0xFFF);
		return 1;
	}
	int lvl = 3; u64 t = cr3 & 0xFFFFFFFFFF000ULL;
	if (efer & EFER_LMA) { if (cr4 & CR4_LA57) lvl = 4; }
	else { lvl = 2; t = cr3 & 0xFFFFFFE0; va &= 0xFFFFFFFF; }
	for (; lvl >= 0; lvl--) {
		u32 shift = 12 + 9 * lvl;
		u64 ea = t + ((va >> shift) & 511) * 8;
		if (!phys_ok(ea, 8)) return 0;
		u64 e = *(u64 *)ea;
		if (!(e & 1)) return 0;
		if (lvl == 0 || (lvl <= 2 && (e & 0x80))) {
			u64 m = (1ULL << shift) - 1;
			*pa = (e & 0xFFFFFFFFFF000ULL & ~m) | (va & m);
			return 1;
		}
		t = e & 0xFFFFFFFFFF000ULL;
	}
	return 0;
}

u32 guest_read(u64 va, void *to, u32 n) {
	u8 *o = to; u32 done = 0;
	while (done < n) {
		u64 pa; u32 k = 4096 - (va & 4095);
		if (k > n - done) k = n - done;
		if (!guest_translate(va, &pa) || !phys_ok(pa, k)) break;
		memcpy(o + done, (void *)pa, k);
		done += k; va += k;
	}
	return done;
}

const char *reason_name(u32 r, char *b) {
	static const char n[64][16] = {
		"exception/NMI", "interrupt", "TRIPLE FAULT", "INIT", "SIPI", "I/O SMI", "SMI", "intr window", "NMI window", "task switch", "CPUID", "GETSEC",
		"HLT", "INVD", "INVLPG", "RDPMC", "RDTSC", "RSM", "VMCALL", "VMCLEAR", "VMLAUNCH", "VMPTRLD", "VMPTRST", "VMREAD", "VMRESUME", "VMWRITE",
		"VMXOFF", "VMXON", "CR access", "DR access", "I/O", "RDMSR", "WRMSR", "bad guest state", "bad MSR load", "?", "MWAIT", "MTF", "?", "MONITOR",
		"PAUSE", "machine check", "?", "TPR", "APIC access", "EOI", "GDTR/IDTR", "LDTR/TR", "EPT violation", "EPT misconfig", "INVEPT", "RDTSCP",
		"timer", "INVVPID", "WBINVD", "XSETBV", "APIC write", "RDRAND", "INVPCID", "VMFUNC", "ENCLS", "RDSEED", "PML full", "XSAVES" };
	if ((r & 0xFFFF) < 64) S(b, 40, "%s", n[r & 0xFFFF]); else S(b, 40, "exit %d", r & 0xFFFF);
	return b;
}

static const char vecname[20][5] = { "#DE", "#DB", "NMI", "#BP", "#OF", "#BR", "#UD", "#NM", "#DF", "?9", "#TS", "#NP", "#SS", "#GP", "#PF", "?15", "#MF", "#AC", "#MC", "#XM" };

void lapic_dump(void) {
	u64 b = rdmsr(0x1B);
	int x2 = (b & 0xC00) == 0xC00;
	volatile u32 *m = (volatile u32 *)(b & 0xFFFFFF000ULL);
	if (!(b & 0x800)) { P("local APIC: off (IA32_APIC_BASE %lx)", b); return; }
#define AP(r) (x2 ? (u32)rdmsr(0x800 + ((r) >> 4)) : m[(r) / 4])
	char t[200]; u32 n = S(t, sizeof t, "in service:");
	for (u32 i = 0; i < 8; i++) { u32 v = AP(0x100 + i * 16); for (u32 k = 0; k < 32; k++) if (v >> k & 1) n += S(t + n, sizeof t - n, " %02x", i * 32 + k); }
	n += S(t + n, sizeof t - n, "  requested:");
	for (u32 i = 0; i < 8; i++) { u32 v = AP(0x200 + i * 16); for (u32 k = 0; k < 32; k++) if (v >> k & 1 && n < 180) n += S(t + n, sizeof t - n, " %02x", i * 32 + k); }
	P("local APIC%s: id %x TPR %x SVR %x LVT timer %x (initial %x, now %x) LINT0 %x LINT1 %x", x2 ? " x2" : "", x2 ? AP(0x20) : AP(0x20) >> 24, AP(0x80), AP(0xF0), AP(0x320), AP(0x380), AP(0x390), AP(0x350), AP(0x360));
	P("  interrupt vectors %s", t);
}

static void segs(void) {
	static const char n[8][5] = { "ES", "CS", "SS", "DS", "FS", "GS", "LDTR", "TR" };
	for (u32 i = 0; i < 8; i += 2) {
		char t[200]; u32 k = 0;
		for (u32 j = i; j < i + 2; j++)
			k += S(t + k, sizeof t - k, "%s %04x base %lx limit %x ar %x   ", n[j], (u32)vmr(G_ES + 2 * j), vmr(G_BASE + 2 * j), (u32)vmr(G_LIM + 2 * j), (u32)vmr(G_AR + 2 * j));
		P("  %s", t);
	}
	P("  GDT %lx limit %x   IDT %lx limit %x", vmr(G_GDTB), (u32)vmr(G_GDTL), vmr(G_IDTB), (u32)vmr(G_IDTL));
}

static void dump(struct cpu *c, const char *why) {
	struct regs *r = c->r;
	u64 rip = vmr(G_RIP), rsp = vmr(G_RSP), rfl = vmr(G_RFL);
	char b[40];
	P("!==== %s: processor %d (APIC id %x) ====", why, c->id, c->apicid);
	P("RIP %04x:%lx  RSP %lx  RFLAGS %lx (interrupts %s)  last exit: %s, qualification %lx", (u32)vmr(G_CS), rip, rsp, rfl, rfl & 0x200 ? "on" : "OFF",
		reason_name((u32)vmr(R_REASON), b), vmr(R_QUAL));
	P("RAX %016lx RBX %016lx RCX %016lx RDX %016lx", r->rax, r->rbx, r->rcx, r->rdx);
	P("RSI %016lx RDI %016lx RBP %016lx R8  %016lx", r->rsi, r->rdi, r->rbp, r->r8);
	P("R9  %016lx R10 %016lx R11 %016lx R12 %016lx", r->r9, r->r10, r->r11, r->r12);
	P("R13 %016lx R14 %016lx R15 %016lx", r->r13, r->r14, r->r15);
	P("CR0 %lx CR2 %lx CR3 %lx CR4 %lx EFER %lx  activity %d blocking %x", vmr(C_CR0S) | (vmr(G_CR0) & 0x8000001F), rdcr2(), vmr(G_CR3), vmr(C_CR4S), vmr(G_EFER),
		(u32)vmr(G_ACT), (u32)vmr(G_INTRST));
	segs();
	// where the CPU is
	u64 lin = rip + ((vmr(G_EFER) & EFER_LMA) && (vmr(G_AR + 2 * S_CS) & 0x2000) ? 0 : vmr(G_BASE + 2 * S_CS));
	u8 code[32]; u32 n = guest_read(lin - 8, code, 32), k = 0; char t[200];
	if (n < 9) P("code at %lx: not readable", lin);
	else {
		for (u32 i = 0; i < n; i++) k += S(t + k, sizeof t - k, i == 8 ? "[%02x] " : "%02x ", code[i]);
		P("code (the bracket = RIP): %s", t);
	}
	// the stack: first the top as it is, then what looks like return addresses
	u64 w[8]; static u64 st[256];
	n = guest_read(rsp, w, 64) / 8;
	for (u32 i = 0; i < n; i += 4) P("stack %lx: %016lx %016lx %016lx %016lx", rsp + i * 8, w[i], i + 1 < n ? w[i + 1] : 0, i + 2 < n ? w[i + 2] : 0, i + 3 < n ? w[i + 3] : 0);
	if (!n) P("stack at %lx: not readable", rsp);
	n = guest_read(rsp, st, sizeof st) / 8; k = 0;
	u32 found = 0;
	for (u32 i = 0; i < n && found < 24; i++) {
		s64 d = (s64)(st[i] - rip);
		if (d < -0x800000 || d > 0x800000 || st[i] < 0x1000) continue;
		if (!found) P("words on the stack that point near the code (possible callers, newest first):");
		k += S(t + k, sizeof t - k, "%lx ", st[i]); found++;
		if (found % 6 == 0) { P("  %s", t); k = 0; }
	}
	if (k) P("  %s", t);
	// history
	k = 0;
	for (u32 i = 0; i < 20; i++) if (c->exc[i]) k += S(t + k, sizeof t - k, "%s %ld (last at %lx)  ", vecname[i], c->exc[i], c->vecrip[i]);
	if (k) P("exceptions since the kernel started: %s", t);
	if (c->ncr3) {
		k = 0;
		for (u32 i = 0; i < 8 && i < c->ncr3; i++) k += S(t + k, sizeof t - k, "%lx ", c->cr3s[(c->ncr3 - 1 - i) & 7]);
		P("last values of CR3, newest first: %s(%ld writes)", t, c->ncr3);
	}
	P("exits %ld", c->exits);
	lapic_dump();
}

void dump_guest(struct cpu *c, const char *why) {	// one processor at a time
	static volatile u32 turn;
	u32 spins = 0;
	while (__sync_lock_test_and_set(&turn, 1) && ++spins < 400000000) pause_();
	dump(c, why);
	__sync_lock_release(&turn);
}
