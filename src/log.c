// Copyright The Phorepoc Authors
// SPDX-License-Identifier: AGPL-3.0-only
//
// Where the reports go: COM1 when there is one, the ring in memory, and the strip of the screen.

#include "hv.h"
#include "font.h"
#include <stdarg.h>

#define COM1 0x3F8

INLINE u32 self(void) { u32 a, b, c, d; cpuidex(1, 0, &a, &b, &c, &d); return b >> 24; }

void log_lock(void) {
	u32 me = self() + 1, spins = 0;
	if (G.lock && G.lockcpu == me) return;		// a fault while writing: go on, the text matters more
	while (__sync_lock_test_and_set(&G.lock, 1)) { pause_(); if (++spins > 200000000) break; }
	G.lockcpu = me;
}
void log_unlock(void) { G.lockcpu = 0; __sync_lock_release(&G.lock); }

u64 now_ms(void) { return G.tschz ? (rdtsc() - G.tsc0) / (G.tschz / 1000) : 0; }

void serial_init(void) {
	outb(COM1 + 7, 0x5A); u8 a = inb(COM1 + 7);
	outb(COM1 + 7, 0xA5); u8 b = inb(COM1 + 7);
	G.serial = a == 0x5A && b == 0xA5;
	if (!G.serial) return;
	outb(COM1 + 1, 0); outb(COM1 + 3, 0x80); outb(COM1, 1); outb(COM1 + 1, 0); outb(COM1 + 3, 3); outb(COM1 + 2, 7); outb(COM1 + 4, 3);
}

static void serial_char(char ch) {
	if (!G.serial) return;
	for (u32 i = 0; i < 100000 && !(inb(COM1 + 5) & 0x20); i++) pause_();
	// the guest may have left the divisor latch open: do not write into it
	u8 lcr = inb(COM1 + 3);
	if (lcr & 0x80) outb(COM1 + 3, lcr & 0x7F);
	outb(COM1, ch);
	if (lcr & 0x80) outb(COM1 + 3, lcr);
}

static void ring_char(char ch) {
	struct ring *r = G.ring;
	if (!r) return;
	r->data[r->head % RINGDATA] = ch;
	r->head++;
}

// ---- the strip ----
#define MAXROWS 90
#define MAXCOLS 200
static char cell[MAXROWS][MAXCOLS];
static u32 cols, rows, vrows, cur, hbrows, full;

static void pixel_row(volatile u32 *fb, u32 vx, u32 vy, u8 bits, u32 fg, u32 bg) {
	struct fb *f = &G.fb;
	s64 step; volatile u32 *p;
	if (f->rot == 90) { p = fb + (u64)vx * f->pitch + (f->w - 1 - vy); step = f->pitch; }
	else if (f->rot == 270) { p = fb + (u64)(f->h - 1 - vx) * f->pitch + vy; step = -(s64)f->pitch; }
	else { p = fb + (u64)vy * f->pitch + vx; step = 1; }
	for (int i = 0; i < 8; i++, p += step, bits <<= 1) *p = bits & 0x80 ? fg : bg;
}

static void draw_row(u32 row) {
	if (!G.fb.base || row >= rows) return;
	u32 y0 = (full || !G.fb.pos ? row : vrows - rows + row) * 16;
	u32 bg = row < hbrows && !full ? 0x00303060 : 0x00000028, fg = 0x00E8E8E8;
	if (cell[row][0] == '!') bg = 0x00500050;
	if (cell[row][0] == 'K') fg = 0x0080E080;
	volatile u32 *fb = (volatile u32 *)G.fb.base;
	int end = 0;
	for (u32 c = 0; c < cols; c++) {
		char ch = end ? 0 : cell[row][c];
		if (!ch) { end = 1; ch = ' '; }
		if (ch < 32 || ch > 126) ch = '.';
		for (u32 y = 0; y < 16; y++) pixel_row(fb, c * 8, y0 + y, font8x16[ch - 32][y], fg, bg);
	}
}

void panel_init(void) {
	struct fb *f = &G.fb;
	if (!f->base) return;
	f->rot = G.cfg.rot == 1 ? (f->h > f->w ? 90 : 0) : G.cfg.rot;
	f->pos = G.cfg.pos == 2 ? (f->rot ? 0 : 1) : G.cfg.pos;
	u32 vw = f->rot ? f->h : f->w, vh = f->rot ? f->w : f->h;
	cols = vw / 8; if (cols > MAXCOLS - 1) cols = MAXCOLS - 1;
	vrows = vh / 16;
	rows = G.cfg.rows; if (rows > vrows) rows = vrows;
	if (rows > MAXROWS) rows = MAXROWS;
	hbrows = 1 + (G.ncpu < 4 ? G.ncpu : 4);
	if (rows < hbrows + 2) rows = hbrows + 2;
	if (cur < hbrows) cur = hbrows;
	full = 0;
}
void panel_redraw(void) { for (u32 i = 0; i < rows; i++) draw_row(i); }

void panel_full(void) {		// a fatal stop: the whole screen
	if (!G.fb.base || full) return;
	full = 1; rows = vrows < MAXROWS ? vrows : MAXROWS; hbrows = 0; cur = 0;
	memset(cell, 0, sizeof cell);
	panel_redraw();
}

static void put_row(u32 row, const char *s, u32 n) {
	if (n > cols) n = cols;
	memset(cell[row], 0, MAXCOLS);
	memcpy(cell[row], s, n);
	draw_row(row);
}
static void panel_line(const char *s, u32 n) {
	if (!G.fb.base || !rows) return;
	do {
		u32 k = n > cols ? cols : n;
		put_row(cur, s, k);
		s += k; n -= k;
		if (++cur >= rows) cur = hbrows;
		put_row(cur, "--", 2);		// the oldest line follows
	} while (n);
}
void panel_hb(u32 cpu, const char *line) {	// under the lock
	u32 n = 0; while (line[n]) n++;
	if (!G.fb.base || full || cpu + 1 >= hbrows) return;
	put_row(cpu + 1, line, n);
	if (cpu == 0) {
		char t[160];
		S(t, sizeof t, "thinhv  %d s  processors %d  %s  (time is since the hypervisor started)", (u32)(now_ms() / 1000), G.nready,
			G.phase ? "kernel running" : "firmware / boot loader");
		n = 0; while (t[n]) n++;
		put_row(0, t, n);
		for (u32 i = hbrows; i < rows; i++) draw_row(i);	// the guest may have drawn over the strip
	}
}

// ---- text ----
static int fmt(char *o, u32 size, const char *f, va_list ap) {
	u32 n = 0;
#define PUT(ch) do { if (n + 1 < size) o[n++] = (ch); } while (0)
	for (; *f; f++) {
		if (*f != '%') { PUT(*f); continue; }
		f++;
		u32 zero = 0, width = 0, lng = 0;
		if (*f == '0') { zero = 1; f++; }
		while (*f >= '0' && *f <= '9') width = width * 10 + *f++ - '0';
		while (*f == 'l') { lng = 1; f++; }
		if (*f == 's') {
			const char *s = va_arg(ap, const char *); u32 k = 0;
			while (*s) { PUT(*s); s++; k++; }
			while (k++ < width) PUT(' ');
		} else if (*f == 'c') { char ch = (char)va_arg(ap, int); PUT(ch); }
		else if (*f == 'x' || *f == 'd') {
			u64 v = lng ? va_arg(ap, u64) : va_arg(ap, u32);
			u32 b = *f == 'x' ? 16 : 10; char t[24]; u32 k = 0;
			do { t[k++] = "0123456789abcdef"[v % b]; v /= b; } while (v);
			for (u32 i = k; i < width; i++) PUT(zero ? '0' : ' ');
			while (k) { k--; PUT(t[k]); }
		} else PUT(*f);
	}
	o[n] = 0;
	return n;
}

int S(char *out, u32 size, const char *f, ...) { va_list ap; va_start(ap, f); int n = fmt(out, size, f, ap); va_end(ap); return n; }

void Praw(const char *s, u32 n, int show) {	// a line, under the lock
	for (u32 i = 0; i < n; i++) { serial_char(s[i]); ring_char(s[i]); }
	serial_char('\r'); serial_char('\n'); ring_char('\n');
	if (show) panel_line(s, n);
}

void P(const char *f, ...) {
	char b[400];
	u64 t = now_ms();
	va_list ap; va_start(ap, f);
	u32 n = 0;
	int quiet = *f == '~';			// not to the strip
	if (quiet) f++;
	if (*f == '!') { b[n++] = '!'; f++; }
	n += S(b + n, sizeof b - n, "[hv %d.%03d] ", (u32)(t / 1000), (u32)(t % 1000));
	n += fmt(b + n, sizeof b - n, f, ap);
	va_end(ap);
	log_lock(); Praw(b, n, !quiet); log_unlock();
}

void kernel_char(char ch) {		// not under the lock; the bytes went to the real port already, if there is one
	log_lock();
	if (ch == '\n' || G.klen >= 150) {
		char b[176];
		u32 n = S(b, sizeof b, "K| ");
		memcpy(b + n, G.kline, G.klen); n += G.klen;
		for (u32 i = 0; i < n; i++) ring_char(b[i]);
		ring_char('\n');
		panel_line(b, n);
		G.klen = 0;
	}
	if (ch >= 32 && ch < 127) G.kline[G.klen++] = ch;
	log_unlock();
}
