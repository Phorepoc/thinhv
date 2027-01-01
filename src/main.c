// Copyright The Phorepoc Authors
// SPDX-License-Identifier: AGPL-3.0-only
//
// The UEFI program: reads thinhv.cfg, saves the log of the last run, puts the hypervisor into reserved memory, puts every processor
// under it, and starts the next program (the boot loader), which then runs as the guest like everything after it.
// Interfaces: UEFI specification 2.10, PI specification 1.8 (MP services), ACPI 6.5 (FADT).

#include "hv.h"

#define EFI __attribute__((ms_abi))
typedef u64 st;
typedef struct { u32 a; u16 b, c; u8 d[8]; } guid;

typedef struct outp { void *reset; EFI st (*out)(struct outp *, const u16 *); } outp;
typedef struct inp { void *reset; EFI st (*key)(struct inp *, u16 *); } inp;
typedef struct { u8 hdr[24]; void *vendor; u64 rev; void *inh; inp *in; void *outh; outp *out; void *errh; void *err; void *rt; struct bs *bs; u64 ntab; struct { guid g; void *p; } *tab; } systab;
typedef struct bs {
	u8 hdr[24]; void *raisetpl, *restoretpl;
	EFI st (*allocpages)(u32, u32, u64, u64 *); void *freepages;
	EFI st (*memmap)(u64 *, void *, u64 *, u64 *, u32 *); EFI st (*allocpool)(u32, u64, void **); void *freepool;
	EFI st (*createevent)(u32, u64, void *, void *, void **); void *settimer, *waitforevent, *signal, *closeevent, *checkevent;
	void *instprot, *reinst, *uninst; EFI st (*handleprot)(void *, const guid *, void **); void *resv, *regnotify, *lochandle, *locdp, *insttab;
	EFI st (*loadimage)(u8, void *, void *, void *, u64, void **); EFI st (*startimage)(void *, u64 *, u16 **); void *exit, *unload, *exitbs;
	void *monotonic; EFI st (*stall)(u64); EFI st (*watchdog)(u64, u64, u64, u16 *); void *conn, *disconn, *openprot, *closeprot, *openinfo;
	void *perhandle, *lochb; EFI st (*locprot)(const guid *, void *, void **);
} bs;
typedef struct { u32 rev; void *parent; systab *st; void *dev; void *path; void *r; u32 optsize; void *opts; void *base; u64 size; } loadedimage;
typedef struct { u32 max, mode; struct { u32 ver, w, h, fmt, mask[4], pitch; } *info; u64 infosize, base, size; } gopmode;
typedef struct { void *query, *set, *blt; gopmode *mode; } gop;
typedef struct file { u64 rev; EFI st (*open)(struct file *, struct file **, const u16 *, u64, u64); EFI st (*close)(struct file *); EFI st (*del)(struct file *);
	EFI st (*read)(struct file *, u64 *, void *); EFI st (*write)(struct file *, u64 *, const void *); void *getpos, *setpos, *getinfo, *setinfo; EFI st (*flush)(struct file *); } file;
typedef struct sfs { u64 rev; EFI st (*vol)(struct sfs *, file **); } sfs;
typedef struct mp { EFI st (*num)(struct mp *, u64 *, u64 *); void *info; EFI st (*all)(struct mp *, void *, u8, void *, u64, void *, void **); } mp;
typedef struct { u32 type, pad; u64 pa, va, n, attr; } memdesc;

static const guid g_li = { 0x5B1B31A1, 0x9562, 0x11d2, { 0x8E, 0x3F, 0x00, 0xA0, 0xC9, 0x69, 0x72, 0x3B } };
static const guid g_dp = { 0x09576e91, 0x6d3f, 0x11d2, { 0x8e, 0x39, 0x00, 0xa0, 0xc9, 0x69, 0x72, 0x3b } };
static const guid g_fs = { 0x0964e5b22, 0x6459, 0x11d2, { 0x8e, 0x39, 0x00, 0xa0, 0xc9, 0x69, 0x72, 0x3b } };
static const guid g_gop = { 0x9042a9de, 0x23dc, 0x4a38, { 0x96, 0xfb, 0x7a, 0xde, 0xd0, 0x80, 0x51, 0x6a } };
static const guid g_mp = { 0x3fdda605, 0xa76e, 0x4f46, { 0xad, 0x29, 0x12, 0xf4, 0x53, 0x1b, 0x3d, 0x08 } };
static const guid g_acpi = { 0x8868e871, 0xe4f1, 0x11d3, { 0xbc, 0x22, 0x00, 0x80, 0xc7, 0x3c, 0x88, 0x81 } };
static const guid g_nv = { 0x5e7c1c1a, 0x2f0b, 0x4c55, { 0x9d, 0x41, 0x74, 0x68, 0x69, 0x6e, 0x68, 0x76 } };

#define LOADER_ONLY __attribute__((section(".lbss,\"aw\",@nobits#")))		// not copied into the hypervisor's block

static systab *ST; static bs *BS;
static file *root;
static gop *GOP;
static u64 delta;			// copy - this image
static volatile u32 apnext, apok, apfail; static volatile u64 aperr;
static u16 nextpath[128];
static u32 waits = 3;
static char oldlog[RINGDATA + 1] LOADER_ONLY; static u64 oldlen; static u32 oldboot;

static void con(const char *s) {
	u16 b[260]; u32 n = 0;
	for (; *s && n < 256; s++) { if (*s == '\n') b[n++] = '\r'; b[n++] = *s; }
	b[n] = 0;
	ST->out->out(ST->out, b);
}
#define CON(...) do { char t_[250]; S(t_, sizeof t_, __VA_ARGS__); con(t_); } while (0)

static int eq(const char *a, const char *b, u32 n) { while (n--) if (*a++ != *b++) return 0; return 1; }

// ---- settings ----
static u64 number(const char **p) {
	u64 v = 0; const char *s = *p;
	if (s[0] == '0' && (s[1] | 32) == 'x') {
		for (s += 2; ; s++) { char c = *s | 32; if (*s >= '0' && *s <= '9') v = v * 16 + *s - '0'; else if (c >= 'a' && c <= 'f') v = v * 16 + c - 'a' + 10; else break; }
	} else for (; *s >= '0' && *s <= '9'; s++) v = v * 10 + *s - '0';
	*p = s;
	return v;
}
static void setting(const char *l) {
	struct cfg *c = &G.cfg;
	static const struct { char n[12]; u16 off; } k[] = {
#define F(x) { #x, __builtin_offsetof(struct cfg, x) }
		F(exc), F(cr), F(cr3), F(hlt), F(cpuid), F(msrfix), F(msrlog), F(com1), F(ap), F(hb), F(hbser), F(hang), F(hangstop), F(hold), F(rot), F(rows), F(pos), F(early), F(nvram), F(max) };
	u32 n = 0; while (l[n] && l[n] != '=') n++;
	if (l[0] == '#' || !l[n]) return;
	const char *v = l + n + 1;
	if (n == 5 && eq(l, "watch", 5)) {
		if (c->nwatch < 8) { c->watch[c->nwatch] = number(&v); c->wlen[c->nwatch] = 4; if (*v == ',') { v++; c->wlen[c->nwatch] = number(&v); } c->nwatch++; }
		return;
	}
	if (n == 4 && eq(l, "next", 4)) { u32 i = 0; for (; v[i] && i < 126; i++) nextpath[i] = v[i]; nextpath[i] = 0; return; }
	if (n == 4 && eq(l, "wait", 4)) { waits = number(&v); return; }
	for (u32 i = 0; i < ARRAY(k); i++) if (n < 12 && !k[i].n[n] && eq(l, k[i].n, n)) { *(u32 *)((u8 *)c + k[i].off) = number(&v); return; }
	CON("thinhv.cfg: '%s' is not known\n", l);
}
static void read_cfg(void) {
	static const u16 name[] = u"\\thinhv.cfg";
	static char b[8192]; u64 n = sizeof b - 1; file *f;
	if (!root || root->open(root, &f, name, 1, 0)) { con("no \\thinhv.cfg: default settings\n"); return; }
	if (f->read(f, &n, b)) n = 0;
	f->close(f);
	b[n] = 0;
	for (char *p = b; *p;) {
		char *l = p; while (*p && *p != '\n') p++;
		if (*p) *p++ = 0;
		u32 k = 0; while (l[k]) k++;
		while (k && (l[k - 1] == '\r' || l[k - 1] == ' ')) l[--k] = 0;
		if (k) setting(l);
	}
}

static int save(const u16 *name, const char *d, u64 n) {
	file *f;
	if (!root) return 0;
	if (!root->open(root, &f, name, 0x8000000000000003ULL, 0)) f->del(f);
	if (root->open(root, &f, name, 0x8000000000000003ULL, 0)) return 0;
	u64 k = n; int ok = !f->write(f, &k, d) && k == n;
	f->flush(f); f->close(f);
	return ok;
}

// ---- memory ----
static u8 mapbuf[65536] LOADER_ONLY;
static u64 mapsize, descsize;
static void read_map(void) {
	u64 key; u32 ver;
	mapsize = sizeof mapbuf;
	if (BS->memmap(&mapsize, mapbuf, &key, &descsize, &ver)) mapsize = 0;
	G.nram = 0;
	for (u64 o = 0; o < mapsize; o += descsize) {
		memdesc *d = (memdesc *)(mapbuf + o);
		if (d->type == 0 || d->type == 8 || d->type > 10) continue;		// reserved, unusable, devices
		u64 b = d->pa, e = b + d->n * 4096; u32 i = 0;
		for (; i < G.nram; i++) { if (G.ram[i].e == b) { G.ram[i].e = e; break; } if (G.ram[i].b == e) { G.ram[i].b = b; break; } }
		if (i == G.nram && G.nram < 64) { G.ram[G.nram].b = b; G.ram[G.nram++].e = e; }
	}
}

static void find_old_log(void) {	// a log that lived through a warm reset
	struct ring *best = 0;
	for (u64 o = 0; o < mapsize; o += descsize) {
		memdesc *d = (memdesc *)(mapbuf + o);
		if (d->type != 7) continue;
		for (u64 p = (d->pa + 0xFFFFF) & ~0xFFFFFULL; p + RINGSIZE <= d->pa + d->n * 4096 && p < 0xFFF00000; p += 0x100000) {
			struct ring *r = (struct ring *)p;
			if (!p || !eq(r->magic, "THINHV1", 8) || r->size != RINGDATA || r->check != (*(u64 *)r->magic ^ r->boot ^ (u64)r->size << 32)) continue;
			if (!best || r->boot > best->boot) best = r;
		}
	}
	if (!best) return;
	oldboot = best->boot;
	u64 h = best->head, from = h > RINGDATA ? h - RINGDATA : 0;
	for (u64 i = from; i < h; i++) oldlog[oldlen++] = best->data[i % RINGDATA];
	best->magic[0] = 0;
}

static int reserve(void) {
	for (int tries = 0; tries < 8; tries++) {
		u64 best = 0, below = tries ? G.base : 0xFFFFFFFF;
		for (u64 o = 0; o < mapsize; o += descsize) {
			memdesc *d = (memdesc *)(mapbuf + o);
			u64 e = d->pa + d->n * 4096;
			if (e > 0xFFFFFFFF) e = 0xFFFFFFFF;
			if (d->type != 7 || e < d->pa + 4 * HVSIZE) continue;
			u64 b = (e - HVSIZE) & ~0x1FFFFFULL;
			if (b >= d->pa && b > best && b < below) best = b;
		}
		if (!best) return 0;
		G.base = best;
		if (!BS->allocpages(2, 0, HVSIZE / 4096, &best)) return 1;		// EfiReservedMemoryType: no kernel uses it
	}
	return 0;
}

// ---- the machine ----
static void read_acpi(void) {
	for (u64 i = 0; i < ST->ntab; i++) {
		if (!eq((char *)&ST->tab[i].g, (char *)&g_acpi, 16)) continue;
		u8 *x = *(u8 **)((u8 *)ST->tab[i].p + 24);
		u32 n = (*(u32 *)(x + 4) - 36) / 8;
		for (u32 k = 0; k < n; k++) {
			u64 a; memcpy(&a, x + 36 + 8 * k, 8);
			u8 *t = (u8 *)a;
			if (!eq((char *)t, "FACP", 4)) continue;
			G.pm1a = *(u32 *)(t + 64); G.pm1b = *(u32 *)(t + 68);
			if ((*(u32 *)(t + 112) >> 10 & 1) && t[116] == 1) { u64 r; memcpy(&r, t + 120, 8); G.resetport = r; G.resetval = t[128]; }
		}
	}
}
static void read_gop(void) {
	if (!GOP) return;
	gopmode *m = GOP->mode;
	G.fb.base = m->info->fmt < 3 ? m->base : 0; G.fb.w = m->info->w; G.fb.h = m->info->h; G.fb.pitch = m->info->pitch;
}

static u64 launch_one(struct cpu *c) { return enter_hv(c, (u64 (*)(struct cpu *, u64, u64))((u64)hv_launch + delta)); }

static EFI void ap_main(void *arg) {
	(void)arg;
	u32 i = __sync_add_and_fetch(&apnext, 1);
	if (i >= G.ncpu) return;
	u64 e = launch_one(&G.cpus[i]);
	if (e) { aperr = e; __sync_add_and_fetch(&apfail, 1); } else __sync_add_and_fetch(&apok, 1);
}

static EFI void on_exit_bs(void *ev, void *ctx) {	// as the guest: the last screen mode, then the kernel's time begins
	(void)ev; (void)ctx;
	read_gop();
	hvcall(3, G.fb.base, G.fb.w | (u64)G.fb.h << 32, G.fb.pitch);
	hvcall(5, 0, 0, 0);
}

static u16 key(void) { u16 k[2] = { 0, 0 }; if (ST->in && !ST->in->key(ST->in, k)) return k[1] ? k[1] : k[0] | 0x8000; return 0; }

static st start_next(void *self, loadedimage *li) {
	static u8 dp[1024]; u8 *p; u32 n = 0;
	if (BS->handleprot(li->dev, &g_dp, (void **)&p)) return 1;
	while (p[0] != 0x7F && n < 512) { u32 l = p[2] | p[3] << 8; memcpy(dp + n, p, l); n += l; p += l; }
	u32 c = 0; while (nextpath[c]) c++;
	u32 l = 4 + (c + 1) * 2;
	dp[n] = 4; dp[n + 1] = 4; dp[n + 2] = l; dp[n + 3] = l >> 8;
	memcpy(dp + n + 4, nextpath, (c + 1) * 2); n += l;
	dp[n] = 0x7F; dp[n + 1] = 0xFF; dp[n + 2] = 4; dp[n + 3] = 0;
	void *h; st s = BS->loadimage(0, self, dp, 0, 0, &h);
	if (s) return s;
	return BS->startimage(h, 0, 0);
}

static int install(void) {
	static char why[300];
	u32 a, b, c, d;
	const char *no = vmx_check(why, sizeof why);
	cpuidex(1, 0, &a, &b, &c, &d);
	if (c & 0x20) CON("IA32_FEATURE_CONTROL %lx, VMX basic %lx, EPT %lx, secondary controls %lx\n", rdmsr(0x3A), rdmsr(0x480), rdmsr(0x48C), rdmsr(0x48B));
	if (no) { CON("\n*** thinhv cannot run here: %s ***\n", no); return 0; }
	cpuidex(1, 0, &a, &b, &c, &d);
	if (!reserve()) { con("no free 4 MB below 4 GB\n"); return 0; }
	memset((void *)G.base, 0, HVSIZE);
	G.ring = (struct ring *)G.base;
	memcpy(G.ring->magic, "THINHV1", 8); G.ring->boot = oldboot + 1; G.ring->size = RINGDATA;
	G.ring->check = *(u64 *)G.ring->magic ^ G.ring->boot ^ (u64)G.ring->size << 32;

	u64 img = G.base + RINGSIZE, len = __image_end - __image_start, p = (img + len + 4095) & ~4095ULL;
	delta = img - (u64)__image_start;
	G.hpml4 = p; G.hpdpt = p + 4096; G.hpd = p + 8192; G.dummy = p + 12288;
	G.cpus = (struct cpu *)(p + 16384);

	mp *m = 0; u64 n = 1, on = 1;
	if (G.cfg.ap && !BS->locprot(&g_mp, 0, (void **)&m) && m) m->num(m, &n, &on);
	G.ncpu = on > MAXCPU ? MAXCPU : on;
	if ((u64)(G.cpus + G.ncpu) > G.base + HVSIZE) { con("the hypervisor does not fit\n"); return 0; }
	G.nready = G.ncpu;
	G.timershift = rdmsr(0x485) & 31;
	G.has1g = rdmsr(0x48C) >> 17 & 1;
	G.virtcom = G.cfg.com1 == 2 || (G.cfg.com1 == 1 && !G.serial);
	G.uart[3] = 3; G.dll = 1;
	mtrr_read(); read_acpi(); read_gop();
	u64 t = rdtsc(); BS->stall(100000); G.tschz = (rdtsc() - t) * 10; G.tsc0 = rdtsc();
	host_tables();
	for (u32 i = 0; i < 32; i++) {
		u64 h = (u64)idt_stubs + delta + 16 * i;
		G.idt[2 * i] = (h & 0xFFFF) | 8ULL << 16 | (i == 8 || i == 18 ? 1ULL : 0) << 32 | 0x8EULL << 40 | (h >> 16 & 0xFFFF) << 48;
		G.idt[2 * i + 1] = h >> 32;
	}
	for (u32 i = 0; i < G.ncpu; i++) G.cpus[i].id = i;
	P("thinhv: memory %lx, %d processor(s), TSC %ld MHz, timer shift %d, COM1 %s, reset port %x, PM1 %x %x", G.base, G.ncpu, G.tschz / 1000000, G.timershift,
		G.serial ? "real" : G.virtcom ? "stand-in (its text goes to the screen)" : "none", G.resetport, G.pm1a, G.pm1b);
	P("screen %dx%d at %lx, pitch %d; settings: exc=%x ap=%d hb=%d hang=%d hold=%d watches %d", G.fb.w, G.fb.h, G.fb.base, G.fb.pitch, G.cfg.exc, G.cfg.ap, G.cfg.hb, G.cfg.hang,
		G.cfg.hold, G.cfg.nwatch);
	P("IA32_FEATURE_CONTROL %lx  EPT capabilities %lx  MTRR default %lx, %d ranges", rdmsr(0x3A), rdmsr(0x48C), G.mtrrdef, G.nmtrr);
	for (u32 i = 0; i < G.nmtrr; i++) P("  MTRR %lx-%lx type %d", G.mtrrb[i], G.mtrre[i], G.mtrrt[i]);
	panel_init();
	memcpy((void *)img, __image_start, len);

	u64 e = launch_one(&G.cpus[0]);
	if (e) { CON("\n*** VMLAUNCH failed: step/flags %x, VM instruction error %d ***\n", (u32)e, (u32)(e >> 32)); return 0; }
	CON("processor 0 runs under thinhv\n");
	if (G.ncpu > 1) {
		st s = m->all(m, ap_main, 0, 0, 5000000, 0, 0);
		CON("other processors: %d under thinhv, %d failed (%lx), firmware status %lx\n", apok, apfail, aperr, s);
	}
	void *ev;
	if (BS->createevent(0x201, 8, on_exit_bs, 0, &ev)) con("no ExitBootServices event: set early=1\n");
	return 1;
}

EFI st efi_main(void *self, systab *s) {
	ST = s; BS = s->bs;
	loadedimage *li = 0; sfs *fs = 0;
	G.cfg = (struct cfg){ .exc = 0x7D40, .cr = 1, .cr3 = 1, .hlt = 1, .msrfix = 1, .com1 = 1, .ap = 1, .hb = 1, .hbser = 5, .hang = 10, .hold = 0, .rot = 1, .rows = 12, .pos = 2, .max = 24 };
	memcpy(nextpath, u"\\EFI\\thinhv\\next.efi", 42);
	con("\nthinhv: thin pass-through hypervisor for debugging\n");
	BS->watchdog(0, 0, 0, 0);
	if (!BS->handleprot(self, &g_li, (void **)&li) && !BS->handleprot(li->dev, &g_fs, (void **)&fs) && fs->vol(fs, &root)) root = 0;
	read_cfg();
	if (G.cfg.max == 0) G.cfg.max = 1;
	if (G.cfg.hb == 0) G.cfg.hb = 1;
	G.rt = s->rt;
	if (BS->locprot(&g_gop, 0, (void **)&GOP)) GOP = 0;
	serial_init();
	read_map();
	find_old_log();
	if (oldlen) CON("the log of the last run is still in memory: %ld bytes, %s\n", oldlen, save(u"\\thinhv-last.txt", oldlog, oldlen) ? "saved as thinhv-last.txt" : "NOT saved (no writable volume)");
	// ... and what was put into the firmware's variables
	typedef EFI st (*getvar_t)(const u16 *, const guid *, u32 *, u64 *, void *);
	getvar_t get = *(getvar_t *)((u8 *)s->rt + 72);
	u64 nv = 0;
	for (u32 i = 0; i < 8; i++) {
		u16 name[] = { 'T', 'h', 'i', 'n', 'H', 'v', (u16)('0' + i), 0 }; u32 at; u64 n = 1024;
		if (get(name, &g_nv, &at, &n, oldlog + nv)) break;
		nv += n;
	}
	if (nv) CON("log in the firmware's variables: %ld bytes, %s\n", nv, save(u"\\thinhv-nv.txt", oldlog, nv) ? "saved as thinhv-nv.txt" : "NOT saved");
	u16 k = 0;
	if (waits) {
		CON("Esc = start without the hypervisor, any other key = go on now (%d s)\n", waits);
		for (u32 i = 0; i < waits * 20 && !k; i++) { k = key(); BS->stall(50000); }
	}
	int esc = k == (0x17 | 0x8000) || k == 27;
	if (esc) con("starting without the hypervisor\n");
	else if (!install()) { con("Going on WITHOUT the hypervisor in 15 s.\n"); BS->stall(15000000); }
	st r = start_next(self, li);
	CON("the next program ended or could not be started: %lx\n", r);
	BS->stall(10000000);
	return r;
}
