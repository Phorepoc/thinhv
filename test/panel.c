// Copyright The Phorepoc Authors
// SPDX-License-Identifier: AGPL-3.0-only
// panel.c: the strip's drawing code (src/log.c, unchanged) on a pretended 720x1280 portrait panel; writes the frame buffer to a file
#include "../src/log.c"
extern void *malloc(unsigned long); extern int creat(const char *, int); extern long write(int, const void *, unsigned long); extern int atoi(const char *);
struct global G;
void *memcpy(void *d, const void *s, unsigned long n) { u8 *a = d; const u8 *b = s; while (n--) *a++ = *b++; return d; }
void *memset(void *d, int v, unsigned long n) { u8 *a = d; while (n--) *a++ = v; return d; }
int main(int c, char **v) {
	(void)c;
	u32 *fb = malloc(720 * 1280 * 4);
	for (int i = 0; i < 720 * 1280; i++) fb[i] = 0x00406040;	// what the kernel drew
	G.fb = (struct fb){ (u64)fb, 720, 1280, 720, 0, 0 };
	G.cfg.rot = atoi(v[2]); G.cfg.rows = 12; G.cfg.pos = 2; G.ncpu = G.nready = 4; G.phase = 1; G.tschz = 1600000000; G.tsc0 = rdtsc() - 90 * G.tschz;
	panel_init(); panel_redraw();
	for (u32 i = 0; i < 4; i++) panel_hb(i, "cpu running 0008:180084f80 CR3 8ba000 IF 1 cpl 0 exits 20160 exc 0 pf 0 cr3w 12");
	P("cpu0 CR0 10033 -> 80010033 at 104a56  paging on (long mode)");
	const char *k = "[ekern] -> KernelMain()\n[irq] IOAPIC: 24 pins\n"; for (; *k; k++) kernel_char(*k);
	P("!==== TRIPLE FAULT: processor 0 (APIC id 0) ====");
	int f = creat(v[1], 0644);
	for (u64 o = 0; o < 720 * 1280 * 4; o += 4096) write(f, (char *)fb + o, 4096);
	return 0;
}
