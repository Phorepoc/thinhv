// Copyright The Phorepoc Authors
// SPDX-License-Identifier: AGPL-3.0-only
//
// The processor under itself: VMCS set-up and the exits.

#include "hv.h"

struct global G;

enum { L_EXC, L_CR, L_CR3, L_MSR, L_IO, L_HLT, L_CPUID, L_WATCH, L_HV, L_MISC };

// A report of a kind is written the first cfg.max times, then only counted. Nothing is written before the kernel runs, unless asked for.
static int may_log(u32 kind) {
	if (!G.phase && !G.cfg.early) return 0;
	u32 n = __sync_add_and_fetch(&G.nlog[kind], 1);
	if (n == G.cfg.max + 1) P("(more of this kind: only counted from here, max=%d in thinhv.cfg)", G.cfg.max);
	return n <= G.cfg.max;
}

static u32 adjust(u32 msr, u32 want) { u64 v = rdmsr(msr); return (want | (u32)v) & (u32)(v >> 32); }

const char *vmx_check(char *b, u32 size) {
	u32 a, x, c, d;
	cpuidex(1, 0, &a, &x, &c, &d);
	if (!(c & 0x20)) { S(b, size, "this processor (CPUID.1 ECX %x) does not offer VT-x", c); return b; }
	u64 f = rdmsr(0x3A);
	if ((f & 1) && !(f & 4)) {
		S(b, size, "VT-x is switched OFF and locked by the firmware: IA32_FEATURE_CONTROL = %lx (bit 0 lock = 1, bit 2 VMX = 0). Switch on 'Intel Virtualization Technology' in the firmware setup", f);
		return b;
	}
	cpuidex(0x80000001, 0, &a, &x, &c, &d);
	if (!(d >> 26 & 1)) { S(b, size, "no 1 GB pages"); return b; }
	if (!(rdmsr(0x482) >> 63)) { S(b, size, "no secondary VMX controls"); return b; }
	u64 p2 = rdmsr(0x48B) >> 32;
	if ((p2 & 0x82) != 0x82) { S(b, size, "no EPT or no unrestricted guest (secondary controls %lx)", p2); return b; }
	u64 e = rdmsr(0x48C);
	if ((e & 0x114040) != 0x114040 || !(e >> 26 & 1)) { S(b, size, "EPT without 4 levels, write-back, 2 MB pages or INVEPT (%lx)", e); return b; }
	if (!(rdmsr(0x481) >> 38 & 1)) { S(b, size, "no VMX preemption timer"); return b; }
	return 0;
}

static u64 seg_base(u64 gdtb, u16 sel) {
	if (!(sel & ~7)) return 0;
	u64 *e = (u64 *)(gdtb + (sel & ~7));
	u64 b = (e[0] >> 16 & 0xFFFFFF) | (e[0] >> 56) << 24;
	if (!(e[0] >> 44 & 1)) b |= e[1] << 32;
	return b;
}

static void bit(u8 *bm, u32 n, int on) { if (on) bm[n / 8] |= 1 << n % 8; else bm[n / 8] &= ~(1 << n % 8); }
static void io_trap(struct cpu *c, u32 port, u32 n, int on) { for (; n; n--, port++) bit(port < 0x8000 ? c->ioa : c->iob, port & 0x7FFF, on); }

static void set_timer(struct cpu *c) {
	u64 now = rdtsc(), left = c->next_hb > now ? (c->next_hb - now) >> G.timershift : 0;
	if (c->nmi && left > 1000) left = 1000;
	if (left > 0xFFFFFFFF) left = 0xFFFFFFFF;
	vmw(G_TIMER, left);
}

// Runs in the copy, on the processor's firmware stack, interrupts off. Comes back only when it failed.
u64 hv_launch(struct cpu *c, u64 rsp, u64 rip) {
	struct { u16 l; u64 b; } PACKED gd, id;
	u64 f = rdmsr(0x3A);
	if (!(f & 1)) wrmsr(0x3A, f | 5);			// open: switch VT-x on, as a firmware would, and lock
	u64 cr0 = rdcr0(), cr4 = rdcr4();
	u32 a, b, x, d;
	cpuidex(1, 0, &a, &b, &x, &d);
	c->apicid = b >> 24;
	c->r = 0;
	wrcr0((cr0 | rdmsr(0x486)) & rdmsr(0x487));
	wrcr4((cr4 | CR4_VMXE | rdmsr(0x488)) & rdmsr(0x489));
	u32 rev = rdmsr(0x480) & 0x7FFFFFFF;
	*(u32 *)c->vmxon = rev; *(u32 *)c->vmcs = rev;
	u64 pa = (u64)c->vmxon; u8 bad;
	__asm__ volatile("vmxon %1; setna %0" : "=q"(bad) : "m"(pa) : "cc", "memory");
	if (bad) { wrcr4(cr4); return 1; }
	pa = (u64)c->vmcs;
	__asm__ volatile("vmclear %1; setna %0" : "=q"(bad) : "m"(pa) : "cc", "memory");
	if (!bad) __asm__ volatile("vmptrld %1; setna %0" : "=q"(bad) : "m"(pa) : "cc", "memory");
	if (bad) { __asm__ volatile("vmxoff"); wrcr4(cr4); return 2; }

	int tr = rdmsr(0x480) >> 55 & 1;			// the "true" capability registers
	vmw(C_PIN, adjust(tr ? 0x48D : 0x481, 1u << 6));	// the preemption timer; interrupts and NMIs go straight to the guest
	vmw(C_PROC, adjust(tr ? 0x48E : 0x482, PROC_IOBM | PROC_MSRBM | PROC_SEC | (G.cfg.hlt ? PROC_HLT : 0) | (G.cfg.cr3 ? PROC_CR3L : 0)));
	vmw(C_PROC2, adjust(0x48B, 1u << 1 | 1u << 3 | 1u << 7 | 1u << 12 | 1u << 20 | 1u << 26));
	vmw(C_EXIT, adjust(tr ? 0x48F : 0x483, 1u << 2 | 1u << 9 | 1u << 18 | 1u << 19 | 1u << 20 | 1u << 21));
	vmw(C_ENTRY, adjust(tr ? 0x490 : 0x484, 1u << 2 | 1u << 9 | 1u << 14 | 1u << 15));
	vmw(C_EXC, G.cfg.exc);
	vmw(C_PFMASK, 0); vmw(C_PFMATCH, 0);
	vmw(C_CR3N, 0); vmw(C_XSTORE, 0); vmw(C_XLOAD, 0); vmw(C_ELOAD, 0); vmw(C_EINTR, 0); vmw(C_TSCOFF, 0); vmw(C_XSSBM, 0);

	// ports: resets, sleep, the keyboard controller's command port, and COM1 when its text is wanted
	memset(c->ioa, 0, 4096); memset(c->iob, 0, 4096); memset(c->msrbm, 0, 4096);
	io_trap(c, 0xCF9, 1, 1); io_trap(c, 0x64, 1, 1); io_trap(c, 0x92, 1, 1);
	if (G.resetport) io_trap(c, G.resetport, 1, 1);
	if (G.pm1a) io_trap(c, G.pm1a, 2, 1);
	if (G.pm1b) io_trap(c, G.pm1b, 2, 1);
	if (G.cfg.com1) io_trap(c, 0x3F8, G.virtcom ? 8 : 1, 1);
	vmw(C_IOA, (u64)c->ioa); vmw(C_IOB, (u64)c->iob);
	bit(c->msrbm + 0xC00, 0x80, 1);				// writes to EFER
	if (G.cfg.msrlog) {
		memset(c->msrbm + 0x800, 0xFF, 0x800);
		for (u32 m = 0x800; m < 0x900; m++) bit(c->msrbm + 0x800, m, 0);	// not the x2APIC: every interrupt writes there
	}
	vmw(C_MSRBM, (u64)c->msrbm);
	if (!ept_build(c)) { __asm__ volatile("vmxoff"); wrcr4(cr4); return 3; }
	vmw(C_EPTP, (u64)c->ept[0] | 6 | 3 << 3);

	// the guest = this processor as it is now
	__asm__ volatile("sgdt %0" : "=m"(gd)); __asm__ volatile("sidt %0" : "=m"(id));
	u16 sel[8];
	__asm__ volatile("mov %%es,%0; mov %%cs,%1; mov %%ss,%2; mov %%ds,%3" : "=r"(sel[0]), "=r"(sel[1]), "=r"(sel[2]), "=r"(sel[3]));
	__asm__ volatile("mov %%fs,%0; mov %%gs,%1; sldt %2; str %3" : "=r"(sel[4]), "=r"(sel[5]), "=r"(sel[6]), "=r"(sel[7]));
	for (u32 i = 0; i < 8; i++) {
		u32 ar = 0, lim = 0;
		if (sel[i] & ~7) { __asm__ volatile("lar %1,%0" : "+r"(ar) : "r"((u32)sel[i]) : "cc"); __asm__ volatile("lsl %1,%0" : "+r"(lim) : "r"((u32)sel[i]) : "cc"); }
		ar = ar ? ar >> 8 & 0xF0FF : 0x10000;
		u64 base = i == S_FS ? rdmsr(0xC0000100) : i == S_GS ? rdmsr(0xC0000101) : i >= S_LDTR ? seg_base(gd.b, sel[i]) : 0;
		if (i == S_TR && ar == 0x10000) { ar = 0x8B; lim = 0xFFFF; sel[i] = 0; }	// a VM entry needs a task register
		if (i == S_TR) ar |= 2;
		vmw(G_ES + 2 * i, sel[i]); vmw(G_LIM + 2 * i, lim); vmw(G_AR + 2 * i, ar); vmw(G_BASE + 2 * i, base);
	}
	G.fwgdt = gd.b;
	vmw(G_GDTB, gd.b); vmw(G_GDTL, gd.l); vmw(G_IDTB, id.b); vmw(G_IDTL, id.l);
	vmw(G_CR0, rdcr0()); vmw(G_CR3, rdcr3()); vmw(G_CR4, rdcr4());
	vmw(C_CR0M, CR0_PG | CR0_PE | CR0_NE | CR0_CD | CR0_NW); vmw(C_CR0S, cr0);
	vmw(C_CR4M, G.cfg.cr ? ~(u64)CR4_PGE : CR4_VMXE | CR4_PAE | rdmsr(0x488)); vmw(C_CR4S, cr4 & ~(u64)CR4_VMXE);
	vmw(G_DR7, 0x400); vmw(G_RSP, rsp); vmw(G_RIP, rip); vmw(G_RFL, 2);
	vmw(G_SECS, rdmsr(0x174)); vmw(G_SESP, rdmsr(0x175)); vmw(G_SEIP, rdmsr(0x176));
	vmw(G_DEBUGCTL, 0); vmw(G_PAT, rdmsr(0x277)); vmw(G_EFER, rdmsr(MSR_EFER));
	vmw(G_LINK, ~0ULL); vmw(G_INTRST, 0); vmw(G_ACT, 0); vmw(G_PDBG, 0);

	// the hypervisor: its own tables, all of them in the reserved block
	u64 tssb = (u64)c->tss;
	memset(c->tss, 0, sizeof c->tss);
	*(u64 *)((u8 *)c->tss + 0x24) = (u64)c->stack + 0x2000;		// IST1, for #DF and #MC
	c->tss[25] = 0x680000;
	c->gdt[0] = 0; c->gdt[1] = 0x00AF9B000000FFFFULL; c->gdt[2] = 0x00CF93000000FFFFULL;
	c->gdt[3] = 0x67 | (tssb & 0xFFFFFF) << 16 | 0x8BULL << 40 | (tssb >> 24 & 0xFF) << 56; c->gdt[4] = tssb >> 32;
	vmw(H_CS, 8); vmw(H_SS, 0x10); vmw(H_DS, 0x10); vmw(H_ES, 0x10); vmw(H_FS, 0); vmw(H_GS, 0); vmw(H_TR, 0x18);
	vmw(H_GDTB, (u64)c->gdt); vmw(H_IDTB, (u64)G.idt); vmw(H_TRB, tssb); vmw(H_FSB, 0); vmw(H_GSB, 0);
	vmw(H_CR0, rdcr0() & ~(u64)(CR0_CD | CR0_NW)); vmw(H_CR3, G.hpml4);
	vmw(H_CR4, (rdcr4() & ~(u64)(CR4_PCIDE | CR4_LA57 | 0x300000 | 1 << 23)) | (x >> 26 & 1 ? CR4_OSXSAVE : 0));	// no SMEP, SMAP, CET here
	vmw(H_EFER, rdmsr(MSR_EFER) | EFER_LMA | EFER_LME); vmw(H_PAT, 0x0007040100070406ULL);
	vmw(H_SECS, 0); vmw(H_SESP, 0); vmw(H_SEIP, 0);
	u64 top = (u64)c->stack + KSTACK - 16;
	*(u64 *)top = (u64)c;
	vmw(H_RSP, top); vmw(H_RIP, (u64)vmexit_stub);

	c->next_hb = rdtsc() + G.tschz * G.cfg.hb;
	set_timer(c);
	c->on = 1;
	u64 e = do_vmlaunch();
	u64 err = vmr(R_INSERR);
	c->on = 0;
	__asm__ volatile("vmxoff");
	wrcr4(cr4);
	return 0x100 | (e & 0xFF) << 16 | err << 32;
}

// ---- the end: fatal stops and resets ----
void nv_store(void) {		// the last 8 KB of the log into firmware variables; the firmware's code runs with our tables, one to one
	if (!G.cfg.nvram || !G.rt || !G.ring) return;
	typedef u64 (__attribute__((ms_abi)) *setvar_t)(const u16 *, const void *, u32, u64, const void *);
	setvar_t set = *(setvar_t *)((u8 *)G.rt + 88);
	static const struct { u32 a; u16 b, c; u8 d[8]; } guid = { 0x5e7c1c1a, 0x2f0b, 0x4c55, { 0x9d, 0x41, 0x74, 0x68, 0x69, 0x6e, 0x68, 0x76 } };
	static char part[1024];
	u64 h = G.ring->head, from = h > 8192 ? h - 8192 : 0, r = 0;
	for (u32 i = 0; i < 8 && from < h; i++) {
		u32 n = h - from > 1024 ? 1024 : h - from;
		for (u32 k = 0; k < n; k++) part[k] = G.ring->data[(from + k) % RINGDATA];
		u16 name[] = { 'T', 'h', 'i', 'n', 'H', 'v', (u16)('0' + i), 0 };
		r = set(name, &guid, 7, n, part);
		if (r) break;
		from += n;
	}
	P("end of the log stored in the firmware's variables: %s (%lx)", r ? "FAILED" : "yes", r);
}

void reset_now(void) {
	__asm__ volatile("wbinvd");
	outb(0xCF9, 2); for (int i = 0; i < 1000; i++) inb(0x80);
	outb(0xCF9, 6); for (int i = 0; i < 1000000; i++) inb(0x80);
	outb(0x64, 0xFE);
	for (;;) __asm__ volatile("cli; hlt");
}

// A kernel that had armed the chipset's watchdog no longer feeds it: stop it, or it resets the machine while the report is being read.
// Intel PCH datasheets (Sunrise Point: SMBus function 0:31.4, TCOBASE at 0x50, enable at 0x54 bit 8; TCO1_CNT bit 11 = halt).
static void tco_halt(void) {
	const u32 f = 0x80000000u | 31 << 11 | 4 << 8;
	outl(0xCF8, f); if ((inl(0xCFC) & 0xFFFF) != 0x8086) return;
	outl(0xCF8, f | 8); if (inl(0xCFC) >> 16 != 0x0C05) return;
	outl(0xCF8, f | 0x54); if (!(inl(0xCFC) >> 8 & 1)) return;
	outl(0xCF8, f | 0x50); u16 b = inl(0xCFC) & 0xFFE0;
	if (b) { outw(b + 8, inw(b + 8) | 0x800); P("the chipset's watchdog (TCO at %x) is halted: TCO1_CNT %x", b, inw(b + 8)); }
}

static __attribute__((noreturn)) void hold(struct cpu *c, int then_reset) {
	tco_halt();
	nv_store();
	u32 s = G.cfg.hold;
	if (s) P("!The machine %s in %d s (hold=%d in thinhv.cfg; hold=0 = never).", then_reset ? "resets" : "restarts", s, s);
	else P("!Stopped. Switch the machine off or reset it; the log stays in memory for the next start of thinhv after a warm reset.");
	u64 end = rdtsc() + (u64)s * G.tschz;
	while (!s || rdtsc() < end) pause_();
	(void)c;
	__asm__ volatile("vmxoff");
	reset_now();
	for (;;) ;
}

static void stop_here(struct cpu *c) {		// another processor hit a fatal stop
	c->stopped = 1;
	char t[60]; S(t, sizeof t, "stopped with the others");
	dump_guest(c, t);
	__asm__ volatile("vmxoff");		// in VMX operation a processor ignores INIT, and the firmware would wait for it after a reset
	c->stopped = 2;
	for (;;) pause_();
}

static __attribute__((noreturn)) void fatal(struct cpu *c, const char *why, int reset) {
	c->stopped = 1;
	if (__sync_lock_test_and_set(&G.stop, 1)) for (;;) pause_();
	log_lock(); panel_full(); log_unlock();
	if (G.klen) kernel_char('\n');
	dump_guest(c, why);
	u64 end = rdtsc() + 2 * G.tschz + G.tschz * G.cfg.hb;		// the others come by with their heartbeats
	while (rdtsc() < end) { u32 n = 1; for (u32 i = 0; i < G.ncpu; i++) if (G.cpus + i != c && (!G.cpus[i].on || G.cpus[i].stopped == 2)) n++; if (n >= G.ncpu) break; pause_(); }
	hold(c, reset);
}

struct hframe { struct regs r; u64 vec, err, rip, cs, rfl, rsp, ss; };
void host_fault(struct hframe *f) {
	struct cpu *c = 0;
	for (u32 i = 0; i < G.ncpu; i++) if (f->rsp >= (u64)G.cpus[i].stack && f->rsp <= (u64)G.cpus[i].stack + KSTACK) c = &G.cpus[i];
	if (f->vec == 2) { if (c) c->nmi = 1; return; }		// for the guest: handed on at the next entry
	if (c && c->fixup) { f->rip = c->fixup; c->fixup = 0; return; }
	P("!==== FAULT INSIDE THE HYPERVISOR: vector %d error %lx at image+%lx (RIP %lx) CR2 %lx RSP %lx ====", (u32)f->vec, f->err, f->rip - (u64)__image_start, f->rip, rdcr2(), f->rsp);
	P("RAX %lx RBX %lx RCX %lx RDX %lx RSI %lx RDI %lx", f->r.rax, f->r.rbx, f->r.rcx, f->r.rdx, f->r.rsi, f->r.rdi);
	for (;;) pause_();
}
void resume_failed(struct cpu *c) {
	P("!==== the processor refuses the guest: VMRESUME error %d ====", (u32)vmr(R_INSERR));
	dump_guest(c, "VMRESUME failed");
	for (;;) pause_();
}

extern int safe_rdmsr_raw(u32, u64 *), safe_wrmsr_raw(u32, u64), safe_xsetbv_raw(u32, u64);
#define SAFE(c, call) ({ (c)->fixup = (u64)safe_fault; __asm__ volatile("" ::: "memory"); int bad_ = call; (c)->fixup = 0; bad_; })

// ---- handing on ----
static void advance(void) { vmw(G_RIP, vmr(G_RIP) + vmr(R_LEN)); vmw(G_INTRST, vmr(G_INTRST) & ~3ULL); }
static void inject(u32 vec, int haserr, u32 err) {
	if (!(vmr(G_CR0) & CR0_PE)) haserr = 0;
	vmw(C_EINTR, vec | 3 << 8 | (haserr ? 1 << 11 : 0) | 1u << 31);
	if (haserr) vmw(C_EERR, err);
}
static u64 *reg(struct cpu *c, u32 n) { return &c->r->rax + n; }
static u64 getreg(struct cpu *c, u32 n) { return n == 4 ? vmr(G_RSP) : *reg(c, n); }

static u64 lin_rip(void) {
	int l64 = (vmr(G_EFER) & EFER_LMA) && (vmr(G_AR + 2 * S_CS) & 0x2000);
	return l64 ? vmr(G_RIP) : (vmr(G_RIP) + vmr(G_BASE + 2 * S_CS)) & 0xFFFFFFFF;
}
static int cpl(void) { return vmr(G_AR + 2 * S_SS) >> 5 & 3; }

static void code_text(char *t, u32 size, u32 want) {
	u8 b[16]; u32 n = guest_read(lin_rip(), b, want), k = 0;
	t[0] = 0;
	for (u32 i = 0; i < n; i++) k += S(t + k, size - k, "%02x ", b[i]);
}

static void load_pdptes(void) {		// 32-bit paging with PAE: with EPT the hypervisor loads the four top entries
	u64 cr0 = vmr(G_CR0), cr4 = vmr(G_CR4);
	if (!(cr0 & CR0_PG) || !(cr4 & CR4_PAE) || (vmr(G_EFER) & EFER_LMA)) return;
	u64 *p = (u64 *)(vmr(G_CR3) & 0xFFFFFFE0);
	if (!phys_ok((u64)p, 32)) return;
	for (u32 i = 0; i < 4; i++) vmw(G_PDPTE0 + 2 * i, p[i]);
}

static void set_lma(int on) {
	u64 e = vmr(G_EFER), t = vmr(C_ENTRY);
	if (on) { vmw(G_EFER, e | EFER_LMA); vmw(C_ENTRY, t | 1 << 9); vmw(G_AR + 2 * S_TR, vmr(G_AR + 2 * S_TR) | 0xB); }
	else { vmw(G_EFER, e & ~(u64)EFER_LMA); vmw(C_ENTRY, t & ~(1ULL << 9)); }
}

static int set_cr0(struct cpu *c, u64 v) {
	u64 old = (vmr(G_CR0) & ~vmr(C_CR0M)) | (vmr(C_CR0S) & vmr(C_CR0M));
	if (((v & CR0_PG) && !(v & CR0_PE)) || ((v & CR0_NW) && !(v & CR0_CD))) { inject(13, 1, 0); return 0; }
	if ((v & CR0_PG) && !(old & CR0_PG) && (vmr(G_EFER) & EFER_LME)) {
		if (!(vmr(G_CR4) & CR4_PAE)) { inject(13, 1, 0); return 0; }
		set_lma(1);
	}
	if (!(v & CR0_PG) && (old & CR0_PG) && (vmr(G_EFER) & EFER_LMA)) set_lma(0);
	vmw(G_CR0, ((v | (rdmsr(0x486) & ~(u64)(CR0_PE | CR0_PG))) & rdmsr(0x487) & ~(u64)(CR0_CD | CR0_NW)) | 0x10);
	vmw(C_CR0S, v | 0x10);
	if ((v ^ old) & CR0_CD) __asm__ volatile("wbinvd");
	load_pdptes();
	if (G.cfg.cr && ((v ^ old) & ~8ULL) && may_log(L_CR))
		P("cpu%d CR0 %lx -> %lx at %lx%s%s", c->id, old, v, vmr(G_RIP), (v & ~old) & CR0_PG ? "  paging on" : "", vmr(G_EFER) & EFER_LMA ? " (long mode)" : "");
	return 1;
}

static int set_cr4(struct cpu *c, u64 v) {
	u64 old = (vmr(G_CR4) & ~vmr(C_CR4M)) | (vmr(C_CR4S) & vmr(C_CR4M));
	if ((v & CR4_VMXE) || (v & ~(rdmsr(0x489) | CR4_VMXE)) || (!(v & CR4_PAE) && (vmr(G_EFER) & EFER_LMA))) {
		P("cpu%d CR4 = %lx refused with #GP at %lx (allowed %lx)", c->id, v, vmr(G_RIP), rdmsr(0x489) & ~(u64)CR4_VMXE);
		inject(13, 1, 0); return 0;
	}
	vmw(G_CR4, v | rdmsr(0x488) | CR4_VMXE); vmw(C_CR4S, v);
	if ((v ^ old) & (CR4_PAE | CR4_PSE | CR4_PGE)) load_pdptes();
	if (G.cfg.cr && v != old && may_log(L_CR)) P("cpu%d CR4 %lx -> %lx at %lx", c->id, old, v, vmr(G_RIP));
	return 1;
}

static void on_cr(struct cpu *c, u64 q) {
	u32 n = q & 15, type = q >> 4 & 3, rn = q >> 8 & 15;
	int ok = 1;
	if (type == 2) { vmw(G_CR0, vmr(G_CR0) & ~8ULL); vmw(C_CR0S, vmr(C_CR0S) & ~8ULL); }
	else if (type == 3) {			// LMSW: sets PE, never clears it
		u64 old = (vmr(G_CR0) & ~vmr(C_CR0M)) | (vmr(C_CR0S) & vmr(C_CR0M)), s = q >> 16 & 15;
		ok = set_cr0(c, (old & ~14ULL) | s);
	} else if (type == 0) {
		u64 v = getreg(c, rn);
		if (!(vmr(G_EFER) & EFER_LMA)) v &= 0xFFFFFFFF;
		if (n == 0) ok = set_cr0(c, v);
		else if (n == 4) ok = set_cr4(c, v);
		else if (n == 3) {
			v &= ~(1ULL << 63);
			if (v != vmr(G_CR3) && G.cfg.cr3 > 1 && may_log(L_CR3)) P("cpu%d CR3 %lx -> %lx at %lx", c->id, vmr(G_CR3), v, vmr(G_RIP));
			c->cr3s[c->ncr3++ & 7] = v;
			vmw(G_CR3, v);
			load_pdptes();
		}
	}
	if (ok) advance();
}

// ---- model specific registers ----
static int guest_wrmsr(struct cpu *c, u32 m, u64 v) {	// 0 = done, 1 = the processor refuses it
	switch (m) {
	case MSR_EFER: {
		u64 old = vmr(G_EFER);
		if ((v & ~0xD01ULL) || (((v ^ old) & EFER_LME) && (vmr(G_CR0) & CR0_PG))) return 1;
		vmw(G_EFER, (v & ~(u64)EFER_LMA) | (old & EFER_LMA));
		if (G.cfg.cr && v != old && may_log(L_CR)) P("cpu%d EFER %lx -> %lx at %lx", c->id, old, v, vmr(G_RIP));
		return 0;
	}
	case 0xC0000100: vmw(G_BASE + 2 * S_FS, v); return 0;
	case 0xC0000101: vmw(G_BASE + 2 * S_GS, v); return 0;
	case 0x174: vmw(G_SECS, v); return 0;
	case 0x175: vmw(G_SESP, v); return 0;
	case 0x176: vmw(G_SEIP, v); return 0;
	case 0x1D9: vmw(G_DEBUGCTL, v); return 0;
	case 0x277: vmw(G_PAT, v); return 0;
	}
	return SAFE(c, safe_wrmsr_raw(m, v));
}

static void on_msr(struct cpu *c, int write) {
	u32 m = c->r->rcx; u64 v = 0; int bad;
	c->nmsr++;
	if (write) {
		v = (u32)c->r->rax | c->r->rdx << 32;
		bad = guest_wrmsr(c, m, v);
		if (!bad && G.cfg.msrlog && m != MSR_EFER && may_log(L_MSR)) P("cpu%d WRMSR %x = %lx at %lx", c->id, m, v, vmr(G_RIP));
	} else {
		bad = SAFE(c, safe_rdmsr_raw(m, &v));
		c->r->rax = bad ? 0 : (u32)v; c->r->rdx = bad ? 0 : v >> 32;
	}
	if (bad) {
		if (may_log(L_MSR)) P("cpu%d %s of MSR %x at %lx: the processor has no such register or refuses the value %lx; %s", c->id, write ? "WRMSR" : "RDMSR", m, vmr(G_RIP), v,
			G.cfg.msrfix ? (write ? "ignored" : "answered 0") : "#GP handed on");
		if (!G.cfg.msrfix) { inject(13, 1, 0); return; }
	}
	advance();
}

// ---- exceptions ----
static const char excname[20][5] = { "#DE", "#DB", "NMI", "#BP", "#OF", "#BR", "#UD", "#NM", "#DF", "?9", "#TS", "#NP", "#SS", "#GP", "#PF", "?15", "#MF", "#AC", "#MC", "#XM" };

static int contributory(u32 v) { return v == 0 || (v >= 10 && v <= 13); }

static void on_exception(struct cpu *c) {
	u32 info = vmr(R_INTR), vec = info & 0xFF, err = info >> 11 & 1 ? vmr(R_INTRERR) : 0;
	u64 q = vmr(R_QUAL), rip = vmr(G_RIP);
	if (vec == 14) wrcr2(q);
	if (info >> 12 & 1) vmw(G_INTRST, vmr(G_INTRST) | 8);
	if (vec < 32) { c->exc[vec]++; c->vecrip[vec] = rip; }
	c->nexc++;

	// RDMSR or WRMSR of something that is not there: answer it
	u8 b[2];
	if (vec == 13 && !err && G.cfg.msrfix && !cpl() && guest_read(lin_rip(), b, 2) == 2 && b[0] == 0x0F && (b[1] == 0x32 || b[1] == 0x30)) {
		if (may_log(L_MSR)) P("cpu%d %s of MSR %x at %lx: the processor has no such register or refuses the value; %s", c->id, b[1] == 0x32 ? "RDMSR" : "WRMSR", (u32)c->r->rcx, rip,
			b[1] == 0x32 ? "answered 0" : "ignored");
		if (b[1] == 0x32) c->r->rax = c->r->rdx = 0;
		vmw(G_RIP, rip + 2);
		return;
	}
	int log = vec == 8 || (G.phase || G.cfg.early ? c->veclog[vec & 31]++ < G.cfg.max : 0);
	if (log) {
		char t[80]; code_text(t, sizeof t, 12);
		P("cpu%d %s at %04x:%lx error %x%s%lx  RSP %lx CR3 %lx interrupts %s  code %s", c->id, excname[vec < 20 ? vec : 15], (u32)vmr(G_CS), rip, err,
			vec == 14 ? (err & 16 ? " fetching " : err & 2 ? " writing " : " reading ") : " q ", q, vmr(G_RSP), vmr(G_CR3), vmr(G_RFL) & 0x200 ? "on" : "off", t);
	}
	if (rip == c->lastexcrip && vec == c->lastexcvec) {
		if (++c->exrep == 1000 && G.phase) dump_guest(c, "the same exception at the same place 1000 times in a row: the handler does not get on");
	} else { c->lastexcrip = rip; c->lastexcvec = vec; c->exrep = 0; }

	// an exception while another one was being delivered: what the processor would have made of it
	u32 iv = vmr(R_IDTV);
	if (iv >> 31 && (iv >> 8 & 7) == 3) {
		u32 first = iv & 0xFF;
		if (first == 8) fatal(c, "TRIPLE FAULT (an exception while #DF was delivered)", 1);
		if ((contributory(first) && contributory(vec)) || (first == 14 && (contributory(vec) || vec == 14))) {
			P("cpu%d %s while %s was delivered -> #DF", c->id, excname[vec], excname[first]);
			c->exc[8]++; c->vecrip[8] = rip;
			dump_guest(c, "DOUBLE FAULT");
			inject(8, 1, 0);
			return;
		}
	}
	if (vec == 8) dump_guest(c, "DOUBLE FAULT");
	u32 type = info >> 8 & 7;
	vmw(C_EINTR, vec | type << 8 | (info & 1 << 11) | 1u << 31);
	if (info >> 11 & 1) vmw(C_EERR, err);
	if (type == 6 || type == 5 || type == 4) vmw(C_ELEN, vmr(R_LEN));
}

// ---- ports ----
static void reset_attempt(struct cpu *c, const char *how, u32 port, u32 v) {
	char t[120]; S(t, sizeof t, "RESET ATTEMPT: %s (port %x <- %x)", how, port, v);
	fatal(c, t, 1);
}

static u32 uart_in(u32 r) {		// the stand-in for a COM1 that is not there: takes everything at once, never has input
	int dlab = G.uart[3] & 0x80;
	switch (r) {
	case 0: return dlab ? G.dll : 0;
	case 1: return dlab ? G.dlm : G.uart[1];
	case 2: return G.uart[2] & 1 ? 0xC1 : 1;
	case 5: return 0x60;
	case 6: return 0xB0;
	}
	return G.uart[r];
}
static void uart_out(struct cpu *c, u32 r, u8 v) {
	int dlab = G.uart[3] & 0x80;
	if (r == 0) { if (dlab) G.dll = v; else kernel_char(v); return; }
	if (r == 1 && dlab) { G.dlm = v; return; }
	if (r == 1 && (v & 2) && !(G.uart[1] & 2) && may_log(L_MISC)) P("cpu%d the guest wants serial transmit interrupts at %lx: the stand-in COM1 has none", c->id, vmr(G_RIP));
	G.uart[r] = v;
}

static void on_io(struct cpu *c, u64 q) {
	u32 port = q >> 16 & 0xFFFF, size = (q & 7) + 1, in = q >> 3 & 1;
	c->nio++;
	if ((q >> 4 & 1) && !in && size == 1 && port == 0x3F8 && G.cfg.com1 && !(vmr(G_RFL) & 0x400)) {	// (REP) OUTSB of text
		static u8 t[256]; static volatile u32 busy;
		u64 left = q >> 5 & 1 ? c->r->rcx : 1; u32 n = left > sizeof t ? sizeof t : left;
		while (__sync_lock_test_and_set(&busy, 1)) pause_();
		n = guest_read(vmr(R_GLA), t, n);
		for (u32 i = 0; i < n; i++) {
			kernel_char(t[i]);
			if (!G.virtcom) { for (u32 k = 0; k < 100000 && !(inb(0x3FD) & 0x20); k++) pause_(); outb(0x3F8, t[i]); }
		}
		__sync_lock_release(&busy);
		if (n || !left) {
			c->r->rsi += n;
			if (q >> 5 & 1) c->r->rcx = left - n;
			if (left == n) advance();
			return;
		}
	}
	if (q >> 4 & 1) {			// INS, OUTS: let the processor do it, one step with the port open
		io_trap(c, port, size, 0);
		c->step_io = port | size << 16; c->step = 2;
		vmw(C_PROC, vmr(C_PROC) | PROC_MTF);
		return;
	}
	u32 v = c->r->rax;
	if (size < 4) v &= (1u << size * 8) - 1;
	if (port >= 0x3F8 && port < 0x400 && G.cfg.com1 && size == 1) {
		if (G.virtcom) {
			if (in) c->r->rax = (c->r->rax & ~0xFFULL) | uart_in(port - 0x3F8); else uart_out(c, port - 0x3F8, v);
		} else if (in) c->r->rax = (c->r->rax & ~0xFFULL) | inb(port);
		else { if (port == 0x3F8 && !(inb(0x3FB) & 0x80)) kernel_char(v); outb(port, v); }
		advance();
		return;
	}
	if (!in && (G.phase || G.cfg.early)) {
		if (port <= 0xCF9 && port + size > 0xCF9 && !(port == 0xCF8 && size == 4)) {
			u8 b = v >> (0xCF9 - port) * 8;
			if (b & 4) reset_attempt(c, "PCI reset control register", port, v);
		}
		if (port == 0x64 && v == 0xFE) reset_attempt(c, "keyboard controller", port, v);
		if (port == 0x92 && (v & 1)) reset_attempt(c, "fast reset", port, v);
		if (G.resetport && port == G.resetport && port != 0xCF9 && v == G.resetval) reset_attempt(c, "ACPI reset register", port, v);
		if ((port == G.pm1a || port == G.pm1b) && size >= 2 && (v & 0x2000)) {
			P("!cpu%d ACPI sleep: PM1 control <- %x (type %d: the machine switches off or sleeps) at %lx", c->id, v, v >> 10 & 7, vmr(G_RIP));
			nv_store();
		}
	}
	if (in) {
		u64 *a = &c->r->rax;
		if (size == 1) *a = (*a & ~0xFFULL) | inb(port); else if (size == 2) *a = (*a & ~0xFFFFULL) | inw(port); else *a = inl(port);
	} else if (size == 1) outb(port, v); else if (size == 2) outw(port, v); else outl(port, v);
	advance();
}

// ---- the memory watch ----
static int watched(u64 gpa) { for (u32 i = 0; i < G.cfg.nwatch; i++) if (gpa >= G.cfg.watch[i] && gpa < G.cfg.watch[i] + G.cfg.wlen[i]) return 1; return 0; }

// The value a MOV moves: *isreg = it will be in register *r after a read
static int decode(struct cpu *c, const u8 *b, u32 n, u32 *size, u32 *r, u64 *v, int *hasv) {
	u32 i = 0, rex = 0, o16 = 0;
	for (; i < n; i++) { if (b[i] == 0x66) o16 = 1; else if (b[i] == 0xF2 || b[i] == 0xF3 || b[i] == 0x65 || b[i] == 0x64 || b[i] == 0x67) ; else break; }
	if ((vmr(G_AR + 2 * S_CS) & 0x2000) && (b[i] & 0xF0) == 0x40) rex = b[i++];
	u32 op = b[i++], full_ = rex & 8 ? 8 : o16 ? 2 : 4;
	*hasv = 0;
	if (op == 0x0F) {
		op = b[i++];
		if (op != 0xB6 && op != 0xB7 && op != 0xBE && op != 0xBF) return 0;
		*size = op & 1 ? 2 : 1; *r = (b[i] >> 3 & 7) | (rex & 4 ? 8 : 0);
		return 1;
	}
	if (op >= 0xA0 && op <= 0xA3) { *size = op & 1 ? full_ : 1; *r = 0; if (op >= 0xA2) { *v = c->r->rax; *hasv = 1; } return 1; }
	if (op != 0x88 && op != 0x89 && op != 0x8A && op != 0x8B && op != 0xC6 && op != 0xC7) return 0;
	*size = op & 1 ? full_ : 1;
	u32 m = b[i++]; *r = (m >> 3 & 7) | (rex & 4 ? 8 : 0);
	if (*size == 1 && !rex && *r >= 4 && op < 0xC0) return 0;		// AH, CH, DH, BH
	if (op == 0x88 || op == 0x89) { *v = getreg(c, *r); *hasv = 1; }
	if (op >= 0xC6) {
		u32 mod = m >> 6, rm = m & 7;
		if (rm == 4) { u32 sib = b[i++]; if (mod == 0 && (sib & 7) == 5) i += 4; }
		else if (mod == 0 && rm == 5) i += 4;
		if (mod == 1) i += 1; else if (mod == 2) i += 4;
		u32 k = *size > 4 ? 4 : *size; *v = 0;
		if (i + k > n) return 0;
		for (u32 j = 0; j < k; j++) *v |= (u64)b[i + j] << 8 * j;
		if (*size == 8) *v = (u64)(s64)(int)*v;
		*hasv = 1;
	}
	return 1;
}

static void on_ept(struct cpu *c, u64 q) {
	u64 gpa = vmr(R_GPA), page = gpa & ~0xFFFULL;
	const char *kind = q & 4 ? "fetch" : q & 2 ? "write" : "read";
	if (gpa >= G.base && gpa < G.base + HVSIZE) {
		if (may_log(L_HV)) P("cpu%d %s of the hypervisor's own memory %lx at %lx: sent to an empty page", c->id, kind, gpa, vmr(G_RIP));
		// the 2 MB piece becomes 512 views of one empty page
		u64 *pd = c->ept[c->nept < EPTPAGES ? c->nept++ : EPTPAGES - 1];
		for (u32 i = 0; i < 512; i++) pd[i] = G.dummy | 7 | 6 << 3;
		u64 *l3 = c->ept[1], *l2 = (u64 *)(l3[gpa >> 30 & 511] & 0xFFFFFFFFFF000ULL);
		l2[gpa >> 21 & 511] = (u64)pd | 7;
		ept_flush(c);
		return;
	}
	if (!watched(page) && !watched(gpa)) {
		int near = 0;
		for (u32 i = 0; i < G.cfg.nwatch; i++) if (page + 4096 > G.cfg.watch[i] && page < G.cfg.watch[i] + G.cfg.wlen[i]) near = 1;
		if (!near) {
			P("cpu%d %s of %lx (linear %lx): outside what this hypervisor maps", c->id, kind, gpa, vmr(R_GLA));
			fatal(c, "memory access outside the map", 0);
		}
	}
	u8 b[15]; u32 n = guest_read(lin_rip(), b, 15), size = 0, rn = 0; u64 v = 0; int hasv = 0, known = 0;
	memset(b + n, 0, 15 - n);
	if (n) known = decode(c, b, n, &size, &rn, &v, &hasv);
	c->step_reg = ~0u;
	if (watched(gpa) && may_log(L_WATCH)) {
		if (hasv) { if (size < 8) v &= (1ULL << size * 8) - 1; P("cpu%d watch %lx %s%d <- %lx  at %lx", c->id, gpa, kind, size * 8, v, vmr(G_RIP)); }
		else if (known && !(q & 2)) { c->step_reg = rn; c->step_size = size; }
		else { char t[80]; code_text(t, sizeof t, 12); P("cpu%d watch %lx %s (instruction %s) at %lx", c->id, gpa, kind, t, vmr(G_RIP)); }
	}
	c->step_page = page; c->step = 1;
	c->lowest = gpa;
	c->timerval = vmr(G_RIP);
	c->step_if = vmr(G_RFL) & 0x200;		// no interrupt between the opening and the access
	vmw(G_RFL, vmr(G_RFL) & ~0x200ULL);
	ept_set(c, page, page, 7, -1);
	ept_flush(c);
	vmw(C_PROC, vmr(C_PROC) | PROC_MTF);
}

static void on_step(struct cpu *c) {
	vmw(C_PROC, vmr(C_PROC) & ~(u64)PROC_MTF);
	if (c->step == 2) io_trap(c, c->step_io & 0xFFFF, c->step_io >> 16, 1);
	else if (c->step == 1) {
		if (c->step_reg != ~0u) {
			u64 v = getreg(c, c->step_reg);
			if (c->step_size < 8) v &= (1ULL << c->step_size * 8) - 1;
			P("cpu%d watch %lx read%d -> %lx  at %lx", c->id, c->lowest, c->step_size * 8, v, c->timerval);
		}
		vmw(G_RFL, vmr(G_RFL) | c->step_if);
		ept_set(c, c->step_page, c->step_page, 0, -1);
		ept_flush(c);
	}
	c->step = 0;
}

// settings that arrive while running: the strip and the watched pages, taken over by each processor by itself
static void apply(struct cpu *c) {
	c->gen = G.gen;
	for (u32 i = 0; i < G.cfg.nwatch; i++)
		for (u64 p = G.cfg.watch[i] & ~0xFFFULL; p < G.cfg.watch[i] + G.cfg.wlen[i]; p += 4096) ept_set(c, p, p, 0, -1);
	if (G.fb.base && !G.fb.rot) {		// upright text: whole rows, so that the guest can be kept off them
		u32 vrows = G.fb.h / 16, y = G.fb.pos ? (vrows - G.cfg.rows) * 16 : 0;
		u64 a = G.fb.base + (u64)y * G.fb.pitch * 4, e = a + (u64)G.cfg.rows * 16 * G.fb.pitch * 4;
		for (u64 p = (a + 4095) & ~0xFFFULL; p + 4096 <= e; p += 4096) ept_set(c, p, G.dummy, 7, 6);
	}
	ept_flush(c);
}

// ---- processors starting ----
static void on_init(struct cpu *c) {		// quick and silent: a SIPI that comes before the guest waits for it is lost
	u32 a, b, x, d;
	memset(c->r, 0, sizeof *c->r);
	cpuidex(1, 0, &a, &b, &x, &d);
	c->r->rdx = a;
	for (u32 i = 0; i < 8; i++) {
		vmw(G_ES + 2 * i, i == S_CS ? 0xF000 : 0); vmw(G_BASE + 2 * i, i == S_CS ? 0xFFFF0000 : 0); vmw(G_LIM + 2 * i, 0xFFFF);
		vmw(G_AR + 2 * i, i == S_CS ? 0x9B : i == S_LDTR ? 0x82 : i == S_TR ? 0x8B : 0x93);
	}
	vmw(G_GDTB, 0); vmw(G_GDTL, 0xFFFF); vmw(G_IDTB, 0); vmw(G_IDTL, 0xFFFF);
	vmw(G_RIP, 0xFFF0); vmw(G_RSP, 0); vmw(G_RFL, 2); vmw(G_DR7, 0x400); vmw(G_DEBUGCTL, 0);
	vmw(G_CR0, 0x10 | (rdmsr(0x486) & ~(u64)(CR0_PE | CR0_PG))); vmw(C_CR0S, 0x60000010);
	vmw(G_CR3, 0); vmw(G_CR4, rdmsr(0x488) | CR4_VMXE); vmw(C_CR4S, 0);
	wrcr2(0);
	vmw(G_EFER, 0); vmw(C_ENTRY, vmr(C_ENTRY) & ~(1ULL << 9));
	vmw(G_SECS, 0); vmw(G_SESP, 0); vmw(G_SEIP, 0);
	vmw(G_INTRST, 0); vmw(G_PDBG, 0); vmw(G_ACT, 3);
	c->step = 0; vmw(C_PROC, vmr(C_PROC) & ~(u64)PROC_MTF);
}
static void on_sipi(struct cpu *c, u64 q) {
	c->nsipi++;
	c->sipivec = q & 0xFF; c->pendsipi = 1;		// said later: the kernel waits for this processor
	if (G.cfg.ap == 2 && G.os) return;			// stays where it is, the kernel goes on without it
	vmw(G_CS, (q & 0xFF) << 8); vmw(G_BASE + 2 * S_CS, (q & 0xFF) << 12);
	vmw(G_RIP, 0); vmw(G_ACT, 0);
}

// ---- the heartbeat ----
static void heartbeat(struct cpu *c) {
	static const char act[4][9] = { "running", "HLT", "shutdown", "wait-SIPI" };
	u64 rip = vmr(G_RIP), rfl = vmr(G_RFL); u32 a = vmr(G_ACT) & 3, ir = vmr(G_INTRST), n, parked = c->id && vmr(G_GDTB) == G.fwgdt;
	c->next_hb = rdtsc() + G.tschz * G.cfg.hb;
	if (c->pendsipi) { c->pendsipi = 0; P("cpu%d started by SIPI, vector %x (code at %x)%s", c->id, c->sipivec, c->sipivec << 12, G.cfg.ap == 2 && vmr(G_ACT) == 3 ? ": REFUSED (ap=2)" : ""); }
	if (!G.phase && !G.cfg.early) { c->same = c->ifoff = 0; if (c->id == 0) { log_lock(); panel_hb(0, "waiting for the kernel"); log_unlock(); } return; }
	n = S(c->hbline, sizeof c->hbline, "cpu%d %s %04x:%lx CR3 %lx IF %d%s%s%s cpl %d exits %ld exc %ld pf %ld cr3w %ld", c->id, parked ? "parked by the firmware" : act[a], (u32)vmr(G_CS), rip, vmr(G_CR3),
		(u32)(rfl >> 9 & 1), ir & 1 ? " STI" : "", ir & 2 ? " MOVSS" : "", ir & 8 ? " NMIblk" : "", cpl(), c->exits, c->nexc, c->exc[14], c->ncr3);
	(void)n;
	log_lock(); panel_hb(c->id, c->hbline); log_unlock();
	if (G.cfg.hbser && c->hbn++ % G.cfg.hbser == 0) P("~HB %s", c->hbline);
	if (a == 3 || parked) return;
	// a hang: running at one place, or interrupts off all the time
	s64 d = (s64)(rip - c->lastrip);
	c->same = a == 0 && d > -128 && d < 128 ? c->same + 1 : 0;
	c->ifoff = rfl & 0x200 ? 0 : c->ifoff + 1;
	if (d <= -128 || d >= 128) c->hangsaid = 0;
	c->lastrip = rip;
	if (G.cfg.hang && !c->hangsaid && (c->same >= G.cfg.hang || c->ifoff >= G.cfg.hang)) {
		char t[100]; S(t, sizeof t, "HANG? %s for %d s", c->ifoff >= G.cfg.hang ? "interrupts off" : "at the same place", G.cfg.hang * G.cfg.hb);
		c->hangsaid = 1;
		if (G.cfg.hangstop) fatal(c, t, 1);
		dump_guest(c, t);
	}
}

static void on_hlt(struct cpu *c) {
	advance();
	vmw(G_ACT, 1);			// blocking by STI is gone (advance), as the entry checks want it
	if (!(vmr(G_RFL) & 0x200) && !c->hltsaid && may_log(L_HLT)) {
		c->hltsaid = 1;
		P("cpu%d HLT with interrupts off at %04x:%lx: only an NMI, INIT or a reset wakes this processor", c->id, (u32)vmr(G_CS), vmr(G_RIP) - 1);
	}
}

static void on_cpuid(struct cpu *c) {
	u32 l = c->r->rax, s = c->r->rcx, a, b, x, d;
	cpuidex(l, s, &a, &b, &x, &d);
	if (l == 1) { x &= ~0x20u; x = (x & ~(1u << 27)) | (vmr(G_CR4) & CR4_OSXSAVE ? 1u << 27 : 0); }
	c->r->rax = a; c->r->rbx = b; c->r->rcx = x; c->r->rdx = d;
	if (G.cfg.cpuid && may_log(L_CPUID)) P("cpu%d CPUID %x.%x = %x %x %x %x at %lx", c->id, l, s, a, b, x, d, vmr(G_RIP));
	advance();
}

static void on_vmcall(struct cpu *c) {
	struct regs *r = c->r;
	if (cpl() || (u32)r->rax != VMCALL_MAGIC) { inject(6, 0, 0); return; }
	switch (r->rcx) {
	case 0: r->rax = 0x10000 | G.ncpu; break;					// are you there
	case 1: kernel_char(r->rdx); break;						// a character
	case 2: if (G.cfg.nwatch < 8) { u32 n = G.cfg.nwatch; G.cfg.watch[n] = r->rdx; G.cfg.wlen[n] = r->r8 ? r->r8 : 4096; __sync_synchronize(); G.cfg.nwatch = n + 1; G.gen++; } break;
	case 3:										// the loader: the last frame buffer; b = w | h << 32, c = pitch
		G.fb.base = r->rdx; G.fb.w = r->r8; G.fb.h = r->r8 >> 32; G.fb.pitch = r->rbx;
		log_lock(); host_fb(); wrcr3(G.hpml4); panel_init(); panel_redraw(); log_unlock();
		break;
	case 4: dump_guest(c, "asked for by the kernel"); break;
	case 5:										// ExitBootServices: the kernel's time begins
		memset(G.nlog, 0, sizeof G.nlog);
		for (u32 i = 0; i < G.ncpu; i++) { struct cpu *o = G.cpus + i; memset(o->exc, 0, sizeof o->exc); memset(o->veclog, 0, sizeof o->veclog); o->nexc = o->ncr3 = 0; o->hltsaid = 0; }
		G.phase = 1; G.gen++;
		P("the boot loader has left the firmware (ExitBootServices): watching from here");
		break;
	}
	advance();
}

void vmexit_c(struct regs *r, struct cpu *c) {
	u32 reason = vmr(R_REASON);
	u64 q = vmr(R_QUAL);
	c->r = r; c->exits++;
	if (!G.os && G.phase && c->id == 0 && vmr(G_GDTB) != G.fwgdt) G.os = 1;
	if (reason >> 31) {
		char b[40]; P("!the processor refuses the guest's state: %s, qualification %lx", reason_name(reason, b), q);
		fatal(c, "VM ENTRY FAILED", 0);
	}
	if (G.stop && !c->stopped) stop_here(c);
	u32 iv = vmr(R_IDTV);
	if (iv >> 31 && reason != 0 && reason != 2 && reason != 9) {	// an event was on its way when this exit came: again
		vmw(C_EINTR, iv & ~(1u << 12));
		if (iv >> 11 & 1) vmw(C_EERR, vmr(R_IDTVERR));
		vmw(C_ELEN, vmr(R_LEN));
	}
	switch (reason & 0xFFFF) {
	case 0: on_exception(c); break;
	case 2: fatal(c, "TRIPLE FAULT", 1);
	case 3: on_init(c); break;
	case 4: on_sipi(c, q); break;
	case 10: on_cpuid(c); break;
	case 12: on_hlt(c); break;
	case 13: __asm__ volatile("wbinvd"); advance(); break;
	case 18: on_vmcall(c); break;
	case 28: on_cr(c, q); break;
	case 30: on_io(c, q); break;
	case 31: on_msr(c, 0); break;
	case 32: on_msr(c, 1); break;
	case 37: on_step(c); break;
	case 48: on_ept(c, q); break;
	case 52: heartbeat(c); break;
	case 54: __asm__ volatile("wbinvd"); advance(); break;
	case 55:
		if (cpl() || SAFE(c, safe_xsetbv_raw(r->rcx, (u32)r->rax | r->rdx << 32))) {
			P("cpu%d XSETBV %x = %x refused with #GP at %lx", c->id, (u32)r->rcx, (u32)r->rax, vmr(G_RIP));
			inject(13, 1, 0);
		} else advance();
		break;
	case 11: case 19: case 20: case 21: case 22: case 23: case 24: case 25: case 26: case 27: case 50: case 53: inject(6, 0, 0); break;
	default: { char b[40], t[80]; S(t, sizeof t, "exit this hypervisor does not know: %s", reason_name(reason, b)); fatal(c, t, 0); }
	}
	if (c->nmi && !(vmr(C_EINTR) >> 31) && !(vmr(G_INTRST) & 0xB) && vmr(G_ACT) != 3) { c->nmi = 0; vmw(G_ACT, 0); vmw(C_EINTR, 2 | 2 << 8 | 1u << 31); }
	if (vmr(C_EINTR) >> 31 && vmr(G_ACT) == 1) vmw(G_ACT, 0);
	if (c->gen != G.gen && !c->step) apply(c);
	set_timer(c);
}
