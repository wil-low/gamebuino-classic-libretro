/* GBUC — dev probe: who writes the Classic library's 504-byte Display buffer, and with
 * what values? (§F14, host only, not a gate, never shipped)
 *
 * MIT — Gamebuino Classic (GBUC) libretro core, Copyright (c) 2026 Andrii Ivushkin.
 *
 * Why: tests/golden/golden_trace.js --streambytes=1 matches the golden engine's frame-1 page
 * stream against its own SRAM byte-for-byte at 0x50D, so the page the golden panel shows IS a
 * 504-byte RAM block (the library's frame buffer). Its twin --frange=0x50d,0x700 names the
 * writers there: frames 0-1 store at PC 0x1EFC..0x1F2B and 0x6F7..0x735 with the bit-shifting
 * ramp a drawPixel makes (0>1>3>7>f>1f>3f>7f>ff) and frame 2 at 0x1C2B/0x1C2D writing zeros
 * (display.clear()). Our machine streams a page of zeros and 0 lit pixels (§F14 §1), so the
 * question is: are the same stores executed here, and with which values?
 *
 * Implementation: src/bus.h hooks cover only the I/O window 0x00..0xFF, so SRAM stores are not
 * observable from a hook. This probe therefore *samples* the watched range after every step and
 * attributes every change to the instruction that just ran (PC before the step, the same
 * convention as the golden twin). 504 cells x 266 666 steps is ~1.4e8 compares per frame, which
 * is why the range and the frame count are arguments: keep frames small (<= 5).
 *
 * Dev tool, NEVER linked into the library (plan.md §8). No engine symbol is added here.
 *
 * Usage: tests/probe_fbwatch <game.hex> [frames] [--lo=ADDR] [--hi=ADDR]
 *                            [--settings=defaults] [--top=N] [--first=N]
 * Dev only: LD_LIBRARY_PATH=build:build/src ./tests/probe_fbwatch …
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <inttypes.h>

#include "../src/board.h"
#include "../src/cpu.h"
#include "../src/ctx.h"
#include "../src/ihex.h"
#include "../src/input.h"
#include "../src/lcd.h"
#include "../src/settings.h"
#include "../src/timer.h"

static int g_settings_page;
static unsigned g_lo = 0x50du, g_hi = 0x700u;
static int g_top = 8, g_first = 24;

#define MAXPC 400
static struct { unsigned pc; unsigned long n; } g_pcs[MAXPC];
static unsigned g_npcs;
static unsigned long g_writes, g_valsum, g_zeros;
static char g_firsts[64][48];
static unsigned g_nfirst;

static void note(unsigned pc, unsigned addr, unsigned oldv, unsigned newv)
{
	unsigned i;

	for (i = 0u; i < g_npcs; i++) {
		if (g_pcs[i].pc == pc) {
			g_pcs[i].n++;
			break;
		}
	}
	if (i == g_npcs && g_npcs < MAXPC) {
		g_pcs[g_npcs].pc = pc;
		g_pcs[g_npcs].n = 1u;
		g_npcs++;
	}
	g_writes++;
	g_valsum += newv;
	if (newv == 0u)
		g_zeros++;
	if (g_nfirst < (unsigned)g_first && g_nfirst < 64u)
		snprintf(g_firsts[g_nfirst++], 48, "0x%x=%x>%x@pc=0x%x",
			 addr, oldv, newv, pc);
}

static int cmp_pc(const void *a, const void *b)
{
	const struct { unsigned pc; unsigned long n; } *x = a, *y = b;
	return (y->n > x->n) - (y->n < x->n);
}

static uint8_t *read_file(const char *path, size_t *len_out)
{
	FILE *f = fopen(path, "rb");
	uint8_t *p;
	long n;

	if (!f)
		return NULL;
	fseek(f, 0, SEEK_END);
	n = ftell(f);
	fseek(f, 0, SEEK_SET);
	p = malloc((size_t)n + 1u);
	if (!p) { fclose(f); return NULL; }
	if (fread(p, 1u, (size_t)n, f) != (size_t)n) {
		free(p);
		fclose(f);
		return NULL;
	}
	p[n] = 0u;
	fclose(f);
	*len_out = (size_t)n;
	return p;
}

int main(int argc, char **argv)
{
	static struct gbuc_board b;
	struct gbuc_keys keys;
	uint8_t *text, *image;
	size_t len = 0u;
	struct ihex_stats st;
	unsigned frames = 3u, f, i;
	int *snap;
	unsigned span;

	if (argc < 2) {
		fprintf(stderr, "usage: probe_fbwatch game.hex [frames] [--lo=ADDR] [--hi=ADDR] "
			"[--settings=defaults] [--top=N] [--first=N]\n");
		return 2;
	}
	if (argc > 2)
		frames = (unsigned)atoi(argv[2]);
	for (i = 3u; i < (unsigned)argc; i++) {
		if (!strncmp(argv[i], "--lo=", 5))
			g_lo = (unsigned)strtoul(argv[i] + 5, NULL, 0);
		else if (!strncmp(argv[i], "--hi=", 5))
			g_hi = (unsigned)strtoul(argv[i] + 5, NULL, 0);
		else if (!strncmp(argv[i], "--top=", 6))
			g_top = atoi(argv[i] + 6);
		else if (!strncmp(argv[i], "--first=", 8))
			g_first = atoi(argv[i] + 8);
		else if (!strncmp(argv[i], "--settings=", 11)) {
			if (!strcmp(argv[i] + 11, "defaults")) g_settings_page = 1;
			else if (!strcmp(argv[i] + 11, "erased")) g_settings_page = 0;
			else { fprintf(stderr, "bad --settings=%s\n", argv[i] + 11); return 2; }
		}
	}
	if (g_lo < GBUC_SRAM_BASE || g_hi >= GBUC_SRAM_BASE + GBUC_SRAM_SIZE || g_hi < g_lo) {
		fprintf(stderr, "bad range 0x%x..0x%x (SRAM is 0x%x..0x%x)\n", g_lo, g_hi,
			GBUC_SRAM_BASE, GBUC_SRAM_BASE + GBUC_SRAM_SIZE - 1u);
		return 2;
	}

	text = read_file(argv[1], &len);
	if (!text) { fprintf(stderr, "cannot read %s\n", argv[1]); return 2; }
	image = malloc(GBUC_FLASH_SIZE);
	if (ihex_load((const char *)text, len, image, GBUC_FLASH_SIZE, &st) != 0) {
		fprintf(stderr, "load failed: %s\n", st.error);
		return 2;
	}
	gbuc_board_init(&b);
	if (g_settings_page)
		gbuc_board_set_settings_page(&b, gbuc_settings_defaults);
	gbuc_board_load_flash(&b, image, GBUC_FLASH_SIZE);
	gbuc_keys_update(&keys, 0u, 0, 0);
	gbuc_board_set_keys(&b, &keys);

	span = g_hi - g_lo + 1u;
	snap = malloc(span * sizeof(*snap));
	for (i = 0u; i < span; i++)
		snap[i] = -1;   /* the first sample seeds the baseline and is not counted */

	printf("probe_fbwatch: %s frames=%u range=0x%x..0x%x (golden twin: "
	       "golden_trace.js --frange=0x%x,0x%x)\n", argv[1], frames, g_lo, g_hi, g_lo, g_hi);
	printf("f     writes  zeros  valsum    pcs  top PCs (count)              lit\n");

	for (f = 0u; f < frames; f++) {
		uint64_t budget = GBUC_CYCLES_PER_FRAME;
		unsigned pc;

		g_writes = 0u; g_valsum = 0u; g_zeros = 0u; g_npcs = 0u; g_nfirst = 0u;
		gbuc_keys_update(&keys, 0u, 0, 0);
		gbuc_board_set_keys(&b, &keys);

		while (budget > 0u && !b.ctx.halted) {
			uint64_t used;

			pc = b.ctx.pc & 0xFFFFu;
			used = gbuc_cpu_step(&b.ctx);
			budget = (used >= budget) ? 0u : (budget - used);

			for (i = 0u; i < span; i++) {
				int v = (int)b.ctx.sram[g_lo + i - GBUC_SRAM_BASE];
				if ((unsigned)v == (unsigned)snap[i])
					continue;
				if (snap[i] >= 0)
					note(pc, g_lo + i, (unsigned)snap[i], (unsigned)v);
				snap[i] = v;
			}
		}

			qsort(g_pcs, g_npcs, sizeof(g_pcs[0]), cmp_pc);
		printf("%-5u %-7lu %-6lu %-9lu %-4u", f, g_writes, g_zeros, g_valsum, g_npcs);
		for (i = 0u; i < (unsigned)g_top && i < g_npcs; i++)
			printf(" %x=%lu", g_pcs[i].pc, g_pcs[i].n);
		printf("  %u\n", (unsigned)gbuc_lcd_lit_pixels(&b.lcd));
		for (i = 0u; i < g_nfirst; i++)
			printf("   first: %s\n", g_firsts[i]);
	}
	free(snap);
	return 0;
}
