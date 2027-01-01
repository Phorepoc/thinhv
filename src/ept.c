// Copyright The Phorepoc Authors
// SPDX-License-Identifier: AGPL-3.0-only
//
// The guest's memory = the machine's memory, one to one, with the memory types the MTRRs name (with EPT in use the processor
// takes them from the EPT entries and no longer from the MTRRs). Every processor has tables of its own, so that a watched page
// opened for one instruction on one processor stays closed on the others.

#include "hv.h"

#define G1 0x40000000ULL
#define M2 0x200000ULL
#define TOP (512 * G1)			// 39 address bits: all of a client processor of these generations

void mtrr_read(void) {
	u64 cap = rdmsr(0xFE);
	u32 a, b, c, d, bits = 36;
	cpuidex(0x80000000, 0, &a, &b, &c, &d);
	if (a >= 0x80000008) { cpuidex(0x80000008, 0, &a, &b, &c, &d); bits = a & 0xFF; }
	u64 all = (1ULL << bits) - 1;
	G.mtrrdef = rdmsr(0x2FF);
	G.nmtrr = 0;
	for (u32 i = 0; i < (cap & 0xFF) && i < 16; i++) {
		u64 base = rdmsr(0x200 + 2 * i), mask = rdmsr(0x201 + 2 * i);
		if (!(mask & 0x800)) continue;
		mask &= all & ~0xFFFULL;
		if (!mask) continue;
		u32 n = G.nmtrr++;
		G.mtrrb[n] = base & all & ~0xFFFULL;
		G.mtrre[n] = G.mtrrb[n] + (mask & -mask);	// masks are contiguous in practice
		if (mask != (all & ~((mask & -mask) - 1))) P("MTRR %d has a mask with holes (%lx): its memory type is a guess", i, mask);
		G.mtrrt[n] = base & 0xFF;
	}
	if (cap & 0x100) {
		static const u16 fix[11] = { 0x250, 0x258, 0x259, 0x268, 0x269, 0x26A, 0x26B, 0x26C, 0x26D, 0x26E, 0x26F };
		for (u32 i = 0; i < 11; i++) G.mtrrfix[i] = rdmsr(fix[i]);
	}
}

static int mtrr_at(u64 p) {
	if (!(G.mtrrdef & 0x800)) return 0;
	if (p < 0x100000 && (G.mtrrdef & 0x400)) {
		if (p < 0x80000) return G.mtrrfix[0] >> (p >> 16) * 8 & 0xFF;
		if (p < 0xC0000) return G.mtrrfix[1 + ((p - 0x80000) >> 17)] >> ((p >> 14) & 7) * 8 & 0xFF;
		return G.mtrrfix[3 + ((p - 0xC0000) >> 15)] >> ((p >> 12) & 7) * 8 & 0xFF;
	}
	int t = -1;
	for (u32 i = 0; i < G.nmtrr; i++) {
		if (p < G.mtrrb[i] || p >= G.mtrre[i]) continue;
		int n = G.mtrrt[i];
		if (n == 0) return 0;			// uncached wins
		if (t < 0) t = n;
		else if (t != n) t = 4;			// write-through wins over write-back; other mixes are undefined
	}
	return t < 0 ? (int)(G.mtrrdef & 0xFF) : t;
}

static int mtrr_range(u64 b, u64 size) {	// -1 = not the same type everywhere
	u64 e = b + size;
	if (b < 0x100000 && size > 0x1000) return -1;
	for (u32 i = 0; i < G.nmtrr; i++)
		if (G.mtrrb[i] < e && G.mtrre[i] > b && (G.mtrrb[i] > b || G.mtrre[i] < e)) return -1;
	return mtrr_at(b);
}

static u64 *newpage(struct cpu *c) {
	if (c->nept >= EPTPAGES) return 0;
	u64 *p = c->ept[c->nept++];
	memset(p, 0, 4096);
	return p;
}

// the entry for gpa at the wanted level (0 = 4 KB, 1 = 2 MB), splitting larger pages on the way
static u64 *walk(struct cpu *c, u64 gpa, int want) {
	u64 *t = c->ept[1];				// the PDPT for the first 512 GB
	if (gpa >= TOP) return 0;
	for (int lvl = 2; ; lvl--) {
		u32 shift = 12 + 9 * lvl;
		u64 *e = &t[(gpa >> shift) & 511];
		if (lvl == want) return e;
		if (!*e) return 0;
		if (*e & 0x80) {			// a large page: the same thing in smaller ones, with the MTRR types
			u64 *n = newpage(c);
			if (!n) return 0;
			u64 base = *e & ~((1ULL << shift) - 1) & 0xFFFFFFFFFF000ULL, step = 1ULL << (shift - 9);
			for (u32 i = 0; i < 512; i++) {
				int ty = lvl == 1 ? mtrr_at(base + i * step) : mtrr_range(base + i * step, step);
				n[i] = (base + i * step) | (*e & 7) | (u64)(ty < 0 ? 0 : ty) << 3 | (lvl > 1 ? 0x80 : 0);
			}
			*e = (u64)n | 7;
		}
		t = (u64 *)(*e & 0xFFFFFFFFFF000ULL);
	}
}

int ept_build(struct cpu *c) {
	c->nept = 0;
	u64 *pml4 = newpage(c), *pdpt = newpage(c);
	pml4[0] = (u64)pdpt | 7;
	for (u64 g = 0; g < 512; g++) {
		int t = mtrr_range(g * G1, G1);
		if (t >= 0 && G.has1g) { pdpt[g] = g * G1 | 0x87 | (u64)t << 3; continue; }
		if (!G.has1g && g >= 16) break;		// without 1 GB pages the first 16 GB have to do
		u64 *pd = newpage(c);
		if (!pd) return 0;
		pdpt[g] = (u64)pd | 7;
		for (u64 m = 0; m < 512; m++) {
			u64 b = g * G1 + m * M2;
			t = mtrr_range(b, M2);
			if (t >= 0) { pd[m] = b | 0x87 | (u64)t << 3; continue; }
			u64 *pt = newpage(c);
			if (!pt) return 0;
			pd[m] = (u64)pt | 7;
			for (u64 k = 0; k < 512; k++) pt[k] = (b + k * 4096) | 7 | (u64)mtrr_at(b + k * 4096) << 3;
		}
	}
	for (u64 p = G.base; p < G.base + HVSIZE; p += M2) *walk(c, p, 1) = 0;	// the hypervisor itself: nothing there for the guest
	return 1;
}

void ept_set(struct cpu *c, u64 gpa, u64 hpa, u32 perm, int type) {
	u64 *e = walk(c, gpa, 0);
	if (!e) return;
	*e = (hpa & ~0xFFFULL) | perm | (u64)(type < 0 ? mtrr_at(gpa) : type) << 3;
}

void ept_flush(struct cpu *c) {
	struct { u64 eptp, zero; } d = { vmr(C_EPTP), 0 };
	(void)c;
	__asm__ volatile("invept %0,%1" :: "m"(d), "r"(2UL) : "cc", "memory");	// all contexts of this processor
}

// ---- the hypervisor's own page tables: one to one; the frame buffer write-combining, which makes the text fast ----
void host_tables(void) {
	u64 *l4 = (u64 *)G.hpml4, *l3 = (u64 *)G.hpdpt;
	memset(l4, 0, 4096);
	l4[0] = G.hpdpt | 3;
	for (u64 g = 0; g < 512; g++) l3[g] = g * G1 | 0x83;
	host_fb();
}
void host_fb(void) {
	u64 *l3 = (u64 *)G.hpdpt, *l2 = (u64 *)G.hpd;
	for (u64 g = 0; g < 512; g++) l3[g] = g * G1 | 0x83;
	if (!G.fb.base) return;
	u64 g = G.fb.base / G1, e = G.fb.base + (u64)G.fb.pitch * 4 * G.fb.h;
	for (u64 m = 0; m < 512; m++) {
		u64 b = g * G1 + m * M2;
		l2[m] = b | 0x83 | (b + M2 > G.fb.base && b < e ? 0x1000 : 0);	// PAT entry 4 = write-combining (H_PAT)
	}
	l3[g] = G.hpd | 3;
}
