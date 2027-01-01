// Copyright The Phorepoc Authors
// SPDX-License-Identifier: AGPL-3.0-only
// The test kernel: does on purpose what thinhv is there to show. The last step comes from the command line (end=...).

typedef unsigned char u8; typedef unsigned short u16; typedef unsigned int u32; typedef unsigned long u64;
extern char stubs[], ap16[], ap16_end[];
static u64 idt[64];
static volatile u32 traps, skip;

static void outb(u16 p, u8 v) { __asm__ volatile("outb %0,%1" :: "a"(v), "Nd"(p)); }
static u8 inb(u16 p) { u8 v; __asm__ volatile("inb %1,%0" : "=a"(v) : "Nd"(p)); return v; }
static void pc(char c) { while (!(inb(0x3FD) & 0x20)) ; outb(0x3F8, c); }
static void ps(const char *s) { for (; *s; s++) { if (*s == '\n') pc('\r'); pc(*s); } }
static void px(u64 v) { for (int i = 60, on = 0; i >= 0; i -= 4) { int d = v >> i & 15; if (d || on || !i) { on = 1; pc("0123456789abcdef"[d]); } } }

void trap(u64 *f) {		// vector, error, rip, cs, rflags, rsp, ss
	traps++;
	ps("TK trap "); px(f[0]); ps(" error "); px(f[1]); ps(" at "); px(f[2]); ps("\n");
	if (skip) f[2] += skip; else for (;;) __asm__ volatile("cli; hlt");
}
static u64 call(u64 fn, u64 a, u64 b) { u64 r; register u64 r8 __asm__("r8") = b; __asm__ volatile("vmcall" : "=a"(r) : "a"(0x5448564DUL), "c"(fn), "d"(a), "r"(r8) : "memory"); return r; }
static void spin(u64 n) { while (n--) __asm__ volatile("pause"); }

void kmain(u8 *mbi) {
	const char *cmd = "";
	for (u8 *t = mbi + 8; *(u32 *)t; t += (*(u32 *)(t + 4) + 7) & ~7u) if (*(u32 *)t == 1) cmd = (char *)t + 8;
	outb(0x3FB, 3); outb(0x3F9, 0);
	ps("TK started, command line: "); ps(cmd); ps("\n");
	for (u32 i = 0; i < 32; i++) {
		u64 h = (u64)stubs + 16 * i;
		idt[2 * i] = (h & 0xFFFF) | 8UL << 16 | 0x8EUL << 40 | (h >> 16 & 0xFFFF) << 48; idt[2 * i + 1] = h >> 32;
	}
	struct { u16 l; u64 b; } __attribute__((packed)) id = { sizeof idt - 1, (u64)idt };
	__asm__ volatile("lidt %0" :: "m"(id));

	u32 a = 1, b, c = 0, d;
	const char *e = cmd; while (*e && !(e[0] == 'e' && e[1] == 'n' && e[2] == 'd' && e[3] == '=')) e++;
	if (*e) e += 4;
	if (e[0] == 'c' && e[3] == '-') goto end;			// end=cf9-plain: nothing that needs thinhv
	__asm__ volatile("cpuid" : "+a"(a), "=b"(b), "+c"(c), "=d"(d));
	ps("TK CPUID VMX bit "); px(c >> 5 & 1); ps(" (0 = hidden)\n");
	ps("TK hypervisor answers "); px(call(0, 0, 0)); ps("\n");
	a = d = 1;
	__asm__ volatile("rdmsr" : "=a"(a), "=d"(d) : "c"(0x1234));
	ps("TK RDMSR 1234 = "); px(a); ps(", still alive\n");
	__asm__ volatile("wrmsr" :: "a"(1), "d"(0), "c"(0x1234));
	__asm__ volatile("rdmsr" : "=a"(a), "=d"(d) : "c"(0x40000123));
	ps("TK RDMSR 40000123 = "); px(a); ps(", still alive\n");
	skip = 2; __asm__ volatile("ud2");
	skip = 2; __asm__ volatile("movb (%0),%%al" :: "r"(0x123456789000UL) : "rax");
	ps("TK traps taken: "); px(traps); ps("\n");
	skip = 0;

	// the memory watch on the local APIC, whose registers a driver would use
	call(2, 0xFEE00000, 0x1000);
	volatile u32 *ap = (volatile u32 *)0xFEE00000UL;
	u32 ver = ap[0x30 / 4];
	ap[0x80 / 4] = 0x20; u32 tpr = ap[0x80 / 4]; ap[0x80 / 4] = 0;
	ps("TK local APIC version "); px(ver); ps(" TPR "); px(tpr); ps("\n");

	// the second processor
	for (u32 i = 0; i < (u32)(ap16_end - ap16); i++) ((volatile u8 *)0x8000)[i] = ap16[i];
	*(volatile u16 *)0x9000UL = 0;
	ap[0x300 / 4] = 0x000C4500; spin(200000);
	ap[0x300 / 4] = 0x000C4608; spin(200000);
	if (*(volatile u16 *)0x9000UL != 0xBEEF) { ap[0x300 / 4] = 0x000C4608; spin(3000000); }
	ps(*(volatile u16 *)0x9000UL == 0xBEEF ? "TK second processor runs\n" : "TK second processor does not answer\n");

end:
	ps("TK last step: "); ps(e); ps("\n");
	if (e[0] == 't') {						// triple fault: no table for exceptions
		id.l = 0; __asm__ volatile("lidt %0; ud2" :: "m"(id));
	} else if (e[0] == 'd') {					// double fault: a bad stack and a page fault, #DF has no stack of its own either
		__asm__ volatile("mov %0,%%rsp; push %%rax" :: "r"(0x123456789000UL));
	} else if (e[0] == 'c') { outb(0xCF9, 2); outb(0xCF9, 6); }
	else if (e[0] == 'k') outb(0x64, 0xFE);
	else if (e[0] == 'h') __asm__ volatile("cli; hlt");
	else if (e[0] == 'l') __asm__ volatile("cli; 1: jmp 1b");
	for (;;) __asm__ volatile("hlt");
}
