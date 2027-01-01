// Copyright The Phorepoc Authors
// SPDX-License-Identifier: AGPL-3.0-only
//
// thinhv: a thin pass-through hypervisor for looking at an operating system kernel from below (Intel VT-x with EPT).
// Provenance: written from the Intel 64 and IA-32 Architectures Software Developer's Manual, volume 3 (VMX, EPT, MTRR, APIC);
// the order of the VMCS set-up and the INIT/SIPI handling were checked against barevisor (MIT, Copyright (c) 2024 Satoshi Tanda).

#ifndef HV_H
#define HV_H

typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef unsigned long long u64;
typedef long long s64;
typedef unsigned long uptr;

#define PACKED __attribute__((packed))
#define INLINE static inline __attribute__((always_inline))
#define ARRAY(a) (sizeof(a) / sizeof((a)[0]))

#define MAXCPU 8
#define KSTACK 0x8000
#define EPTPAGES 64
#define RINGSIZE 0x100000		// with its header
#define HVSIZE 0x400000			// ring + image + processors
#define VMCALL_MAGIC 0x5448564DUL	// rax: "THVM"

// ---- settings (thinhv.cfg) ----
struct cfg {
	u32 exc;		// exceptions to report, a bit per vector
	u32 cr;			// report writes to CR0, CR4 and EFER
	u32 cr3;		// report writes to CR3
	u32 hlt;		// watch HLT with interrupts off
	u32 cpuid;		// report CPUID
	u32 msrfix;		// answer model specific registers that do not exist
	u32 msrlog;		// report every WRMSR
	u32 com1;		// 0 leave alone, 1 automatic, 2 always the stand-in
	u32 ap;			// 0 leave outside, 1 watch, 2 refuse (the guest goes on with one processor)
	u32 hb;			// seconds between two heartbeats
	u32 hbser;		// every n-th heartbeat also goes to the log
	u32 hang;		// heartbeats at one place until it is called a hang
	u32 hangstop;		// a hang ends the run like a triple fault: report, hold, reset
	u32 hold;		// seconds to keep the screen at a fatal stop or reset attempt, 0 = for ever
	u32 rot;		// 0, 90, 270; 1 = automatic
	u32 rows;		// rows of text of the strip
	u32 pos;		// 0 top, 1 bottom, 2 automatic
	u32 early;		// also report what the firmware and the boot loader do
	u32 nvram;		// also store the end of the log in firmware variables
	u32 max;		// reports of each kind before only counting
	u32 nwatch;
	u64 watch[8], wlen[8];
};

struct ring {
	char magic[8];
	u32 boot, size;
	u64 head;		// bytes ever written
	u64 check;		// magic ^ boot ^ size, so that a half scrambled header is not taken for a log
	char data[];
};
#define RINGDATA (RINGSIZE - 4096)

struct fb { u64 base; u32 w, h, pitch, rot, pos; };

struct regs { u64 rax, rcx, rdx, rbx, rsp, rbp, rsi, rdi, r8, r9, r10, r11, r12, r13, r14, r15; };

struct cpu {
	u8 stack[KSTACK] __attribute__((aligned(4096)));
	u8 vmxon[4096], vmcs[4096], ioa[4096], iob[4096], msrbm[4096];
	u64 ept[EPTPAGES][512];
	u32 nept, id, apicid, on;
	u64 gdt[8];
	u32 tss[28];
	struct regs *r;
	u64 exits, exc[32], nexc, nmsr, nio, ncr3, nsipi;
	u64 vecrip[32];
	u32 veclog[32];
	u64 fixup;		// where a fault of the hypervisor itself goes on
	u32 nmi, stopped, pendsipi, sipivec;
	u64 next_hb, hbn;
	u64 lastrip; u32 same, ifoff, hangsaid;
	u32 gen;
	u64 step_page; u32 step, step_if, step_reg, step_size, step_io;
	u64 cr3s[8];
	u64 lastexcrip; u32 lastexcvec, exrep;
	u64 timerval;
	u32 hltsaid;
	u64 lowest;
	char hbline[200];
};

struct global {
	struct cfg cfg;
	struct ring *ring;
	struct cpu *cpus;
	u32 ncpu, nready;
	u64 base;		// of the block
	u64 tsc0, tschz;
	u32 phase;		// 0 firmware and loader, 1 the kernel (after ExitBootServices)
	volatile u32 lock, lockcpu, stop;
	u32 serial;		// a real COM1 is there
	u32 virtcom;		// COM1 is ours
	u8 uart[8], dll, dlm;
	char kline[160]; u32 klen;
	struct fb fb;
	u32 gen;
	u32 cr0f0, cr0f1, cr4f0, cr4f1;
	u32 pin, proc, proc2, exit, entry;
	u32 has1g, timershift;
	u64 hpml4, hpdpt, hpd, dummy;	// pages of the host's own page tables, and the page writes to the strip go to
	struct { u64 b, e; } ram[64]; u32 nram;
	u64 mtrrdef; u32 nmtrr; u64 mtrrb[16], mtrre[16]; u8 mtrrt[16]; u64 mtrrfix[11];
	u16 resetport, pm1a, pm1b; u8 resetval;
	u64 idt[64];
	void *rt;		// EFI runtime services
	volatile u32 os;	// the first processor has left the firmware's descriptor table: from here on it is the kernel that starts processors
	u64 fwgdt;		// the firmware's descriptor table: a processor that still uses it is parked by the firmware
	u32 nlog[16];
};
extern struct global G;

// ---- processor ----
INLINE u64 rdmsr(u32 m) { u32 a, d; __asm__ volatile("rdmsr" : "=a"(a), "=d"(d) : "c"(m)); return a | (u64)d << 32; }
INLINE void wrmsr(u32 m, u64 v) { __asm__ volatile("wrmsr" :: "c"(m), "a"((u32)v), "d"((u32)(v >> 32))); }
INLINE void outb(u16 p, u8 v) { __asm__ volatile("outb %0,%1" :: "a"(v), "Nd"(p)); }
INLINE void outw(u16 p, u16 v) { __asm__ volatile("outw %0,%1" :: "a"(v), "Nd"(p)); }
INLINE void outl(u16 p, u32 v) { __asm__ volatile("outl %0,%1" :: "a"(v), "Nd"(p)); }
INLINE u8 inb(u16 p) { u8 v; __asm__ volatile("inb %1,%0" : "=a"(v) : "Nd"(p)); return v; }
INLINE u16 inw(u16 p) { u16 v; __asm__ volatile("inw %1,%0" : "=a"(v) : "Nd"(p)); return v; }
INLINE u32 inl(u16 p) { u32 v; __asm__ volatile("inl %1,%0" : "=a"(v) : "Nd"(p)); return v; }
INLINE u64 rdtsc(void) { u32 a, d; __asm__ volatile("rdtsc" : "=a"(a), "=d"(d)); return a | (u64)d << 32; }
INLINE void cpuidex(u32 l, u32 s, u32 *a, u32 *b, u32 *c, u32 *d) { __asm__ volatile("cpuid" : "=a"(*a), "=b"(*b), "=c"(*c), "=d"(*d) : "a"(l), "c"(s)); }
#define RDCR(n) INLINE u64 rdcr##n(void) { u64 v; __asm__ volatile("mov %%cr" #n ",%0" : "=r"(v)); return v; } \
	INLINE void wrcr##n(u64 v) { __asm__ volatile("mov %0,%%cr" #n :: "r"(v) : "memory"); }
RDCR(0) RDCR(2) RDCR(3) RDCR(4)
INLINE void pause_(void) { __asm__ volatile("pause"); }

INLINE u64 vmr(u64 f) { u64 v; __asm__ volatile("vmread %1,%0" : "=r"(v) : "r"(f) : "cc"); return v; }
INLINE void vmw(u64 f, u64 v) { __asm__ volatile("vmwrite %0,%1" :: "r"(v), "r"(f) : "cc"); }

// ---- VMCS fields (SDM volume 3, appendix B) ----
enum {
	G_ES = 0x800, G_CS = 0x802, G_SS = 0x804, G_DS = 0x806, G_FS = 0x808, G_GS = 0x80A, G_LDTR = 0x80C, G_TR = 0x80E,
	H_ES = 0xC00, H_CS = 0xC02, H_SS = 0xC04, H_DS = 0xC06, H_FS = 0xC08, H_GS = 0xC0A, H_TR = 0xC0C,
	C_IOA = 0x2000, C_IOB = 0x2002, C_MSRBM = 0x2004, C_TSCOFF = 0x2010, C_EPTP = 0x201A, C_XSSBM = 0x202C,
	R_GPA = 0x2400,
	G_LINK = 0x2800, G_DEBUGCTL = 0x2802, G_PAT = 0x2804, G_EFER = 0x2806, G_PDPTE0 = 0x280A,
	H_PAT = 0x2C00, H_EFER = 0x2C02,
	C_PIN = 0x4000, C_PROC = 0x4002, C_EXC = 0x4004, C_PFMASK = 0x4006, C_PFMATCH = 0x4008, C_CR3N = 0x400A, C_EXIT = 0x400C,
	C_XSTORE = 0x400E, C_XLOAD = 0x4010, C_ENTRY = 0x4012, C_ELOAD = 0x4014, C_EINTR = 0x4016, C_EERR = 0x4018, C_ELEN = 0x401A,
	C_PROC2 = 0x401E,
	R_INSERR = 0x4400, R_REASON = 0x4402, R_INTR = 0x4404, R_INTRERR = 0x4406, R_IDTV = 0x4408, R_IDTVERR = 0x440A, R_LEN = 0x440C,
	R_INSINFO = 0x440E,
	G_LIM = 0x4800, G_GDTL = 0x4810, G_IDTL = 0x4812, G_AR = 0x4814, G_INTRST = 0x4824, G_ACT = 0x4826, G_SECS = 0x482A,
	G_TIMER = 0x482E, H_SECS = 0x4C00,
	C_CR0M = 0x6000, C_CR4M = 0x6002, C_CR0S = 0x6004, C_CR4S = 0x6006,
	R_QUAL = 0x6400, R_GLA = 0x640A,
	G_CR0 = 0x6800, G_CR3 = 0x6802, G_CR4 = 0x6804, G_BASE = 0x6806, G_GDTB = 0x6816, G_IDTB = 0x6818, G_DR7 = 0x681A,
	G_RSP = 0x681C, G_RIP = 0x681E, G_RFL = 0x6820, G_PDBG = 0x6822, G_SESP = 0x6824, G_SEIP = 0x6826,
	H_CR0 = 0x6C00, H_CR3 = 0x6C02, H_CR4 = 0x6C04, H_FSB = 0x6C06, H_GSB = 0x6C08, H_TRB = 0x6C0A, H_GDTB = 0x6C0C, H_IDTB = 0x6C0E,
	H_SESP = 0x6C10, H_SEIP = 0x6C12, H_RSP = 0x6C14, H_RIP = 0x6C16,
};
// index into the segment groups of the fields above
enum { S_ES, S_CS, S_SS, S_DS, S_FS, S_GS, S_LDTR, S_TR };

#define CR0_PE 1u
#define CR0_NE 0x20u
#define CR0_WP 0x10000u
#define CR0_NW 0x20000000u
#define CR0_CD 0x40000000u
#define CR0_PG 0x80000000u
#define CR4_PSE 0x10u
#define CR4_PAE 0x20u
#define CR4_PGE 0x80u
#define CR4_LA57 0x1000u
#define CR4_VMXE 0x2000u
#define CR4_PCIDE 0x20000u
#define CR4_OSXSAVE 0x40000u
#define EFER_LME 0x100u
#define EFER_LMA 0x400u
#define MSR_EFER 0xC0000080u

#define PROC_HLT (1u << 7)
#define PROC_CR3L (1u << 15)
#define PROC_IOBM (1u << 25)
#define PROC_MTF (1u << 27)
#define PROC_MSRBM (1u << 28)
#define PROC_SEC (1u << 31)

// ---- log.c ----
void P(const char *fmt, ...);			// a line of the hypervisor
void Praw(const char *s, u32 n, int show);
int S(char *out, u32 size, const char *fmt, ...);
void serial_init(void);
void kernel_char(char ch);			// a character the guest sent to its serial port
void panel_init(void);
void panel_redraw(void);
void panel_full(void);
void panel_hb(u32 cpu, const char *line);
void log_lock(void);
void log_unlock(void);
u64 now_ms(void);

// ---- ept.c ----
void mtrr_read(void);
int ept_build(struct cpu *c);
void ept_set(struct cpu *c, u64 gpa, u64 hpa, u32 perm, int type);	// one 4 KB page; type -1 = from the MTRRs
void ept_flush(struct cpu *c);
void host_tables(void);
void host_fb(void);

// ---- dump.c ----
int guest_translate(u64 va, u64 *pa);
u32 guest_read(u64 va, void *to, u32 n);	// returns the bytes read
int phys_ok(u64 pa, u32 n);
void dump_guest(struct cpu *c, const char *why);
void lapic_dump(void);
const char *reason_name(u32 r, char *buf);

// ---- vmx.c ----
u64 hv_launch(struct cpu *c, u64 rsp, u64 rip);	// in the copy; returns only on failure
const char *vmx_check(char *buf, u32 size);		// 0 = usable
void reset_now(void);
void nv_store(void);

// ---- entry.S ----
u64 enter_hv(struct cpu *c, u64 (*launch)(struct cpu *, u64, u64));
u64 do_vmlaunch(void);
u64 hvcall(u64 func, u64 a, u64 b, u64 c);
extern char vmexit_stub[], idt_stubs[], safe_fault[];
int safe_rdmsr(u32 msr, u64 *v, struct cpu *c);
int safe_wrmsr(u32 msr, u64 v, struct cpu *c);
int safe_xsetbv(u32 i, u64 v, struct cpu *c);
extern char __image_start[], __image_end[];

void *memcpy(void *, const void *, unsigned long);
void *memset(void *, int, unsigned long);

#endif
