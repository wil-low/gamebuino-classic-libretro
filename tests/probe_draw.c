/* GBUC — dev probe: trace the guest's drawing calls (host only, not a gate, not
 * shipped)
 *
 * MIT — Gamebuino Classic (GBUC) libretro core, Copyright (c) 2026 Andrii Ivushkin.
 *
 * Why: the braverats freeze is NOT a register busy-wait (progress.txt 2026-11-21:
 * halted=0 stalls=0, eeprom r=0, sd inactive) - the PC sits in the library's
 * drawing code. avr-objdump of the pinned corpus ROM names the hot words:
 *
 *   byte 0x1220 (word 0x0910)  drawPixel(screenptr, x=r20, y=r22, color)
 *                              bounds check + the GRAY/INVERT mask shift loops
 *   byte 0x13A4 (word 0x09D2)  a line/fill routine:
 *        13b0 movw r16,r24 ; 13b2 mov r15,r22 ; 13b4 mov r29,r20 ; 13b6 mov r14,r18
 *        13b8 ldi r28,0 ; 13ba cp r28,r14 ; 13bc brge +16
 *        13be mov r22,r15 ; 13c0 add r22,r28 ; 13c2 mov r20,r29 ; 13c4 movw r24,r16
 *        13c6 call 0x1220 ; 13ca subi r28,0xFF(=inc) ; 13cc rjmp 0x13ba
 *   byte 0x12A8 (word 0x0954)  a second drawing routine with its own outer loop
 *
 * So the freeze window is a loop that calls drawPixel N times, with N taken from
 * a guest register (r14:r15 at the loop check). This probe answers the one
 * question probe_stall cannot: is N a sane drawing count (<= 84/48, i.e. a real
 * full-line draw) or a garbage bound from a corrupted variable - and what are the
 * arguments, per frame, around the freeze?
 *
 * Deterministic: input is the per-frame key mask (plan.md §6.9), the frame budget
 * is exact (plan.md §5), so a run is a pure function of the mask sequence. The
 * device reproduces with the same signature (frozen panel bytes, lit stuck, PC in
 * 0x93A..0x9E5), so a host run is the reproduction (progress.txt).
 *
 * Usage: tests/probe_draw <game.hex> [frames] [pressmask...]
 *   pressmask = hex joypad bitmask applied at that frame index, e.g.
 *   tests/probe_draw tests/games/braverats.ino.hex 900 60=8 72=0 90=10
 *   (bit ids: B=0 A=8 UP=4 DOWN=5 LEFT=6 RIGHT=7 X=9, plan.md §6.9)
 *
 *   --pixel=<word>  drawing routine entry to trace (default 0x910 = byte 0x1220)
 *   --line=<word>   loop routine entry  (default 0x9D2 = byte 0x13A4)
 *   --chk=<word>    loop check word     (default 0x9DE = byte 0x13BC, cp r28,r14)
 *   --from=N        start reporting at frame N (default 0)
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../src/board.h"
#include "../src/cpu.h"
#include "../src/ctx.h"
#include "../src/diag.h"
#include "../src/ihex.h"
#include "../src/input.h"
#include "../src/lcd.h"
#include "../src/timer.h"

#define RING 64

struct call {
	uint32_t frame;
	uint16_t r25, r24, r23, r22, r21, r20, r19, r18;
	uint16_t sp;
};

static struct call ring[RING];
static unsigned ring_i, ring_n;

/* Per-frame counters, reset at each frame boundary. */
struct fr {
	uint64_t pixel_calls, line_calls, iters;
	uint16_t max_bound;
	int bound_over;   /* a loop bound above the panel height (garbage candidate) */
};

static uint8_t *read_file(const char *path, size_t *len_out)
{
	FILE *f = fopen(path, "rb");
	long len;
	uint8_t *buf;

	if (!f) return NULL;
	fseek(f, 0, SEEK_END);
	len = ftell(f);
	fseek(f, 0, SEEK_SET);
	buf = malloc((size_t)len + 1u);
	if (!buf) { fclose(f); return NULL; }
	*len_out = fread(buf, 1, (size_t)len, f);
	buf[*len_out] = '\0';
	fclose(f);
	return buf;
}

/* Scripted presses (mirrors tests/hostview's keypad script when no masks given). */
static uint32_t scripted_pad(unsigned frame, const uint32_t *masks, unsigned nm)
{
	static const uint32_t slots[10] = {
		1u << GBUC_PAD_A, 0u,
		1u << GBUC_PAD_UP, 1u << GBUC_PAD_DOWN,
		1u << GBUC_PAD_LEFT, 1u << GBUC_PAD_RIGHT,
		1u << GBUC_PAD_A, 1u << GBUC_PAD_B,
		1u << GBUC_PAD_X, 0u
	};
	const unsigned dwell = 12u;
	uint32_t sticky = 0u;
	int seen = 0, i;

	/* Masks given = a scripted session: a mask holds until the next mask, which is
	 * what a player's pad state is on a device (press, release, keep released).
	 * Exact-match-only semantics would fall back to the demo script the moment the
	 * last release frame passed, so a freeze that needs "no more input" never shows. */
	for (i = 0; i < (int)nm; i++) {
		if ((masks[i] >> 16) <= frame) {
			sticky = masks[i] & 0xFFFFu;
			seen = 1;
		}
	}
	if (seen)
		return sticky;
	return slots[(frame / dwell) % 10u];
}

int main(int argc, char **argv)
{
	static struct gbuc_board b;
	struct gbuc_keys keys;
	uint8_t *text, *image;
	size_t len = 0;
	struct ihex_stats st;
	unsigned frames = 600u, from = 0u;
	unsigned pixel_w = 0x910u, line_w = 0x9D2u, chk_w = 0x9DEu;
	unsigned peek[640];
	unsigned npeek = 0u;
	int sramdiff = 0;
	int sramdump = -1;   /* --sramdump=N: the WHOLE 2 KB SRAM as one hex line at the end of
				* frame N. The twin of golden_trace.js --sramdump=N, so a byte-level engine
				* comparison is one `diff` of two lines (§F14's pointer bisect needs the whole
				* image, not the 8 words --peek= can carry). */
	int fbhash = 0;   /* --fbhash: per-frame fingerprint of the 84x48 panel; the twin of
				* golden_trace.js --fbhash, so "which screen at which frame" is
				* comparable between the two engines. */
	unsigned fbdump[6];
	unsigned nfbdump = 0u;   /* --fbdump=N[,N…]: ASCII-print the panel at those frames. */
	unsigned fbnz[2] = { 0x50du, 0x700u };
	int do_fbnz = 0;   /* --fbnz=LO,HI: non-zero census of an SRAM range at every frame END —
			* §F14's content axis: the app's frame buffer must be WRITTEN (draw),
			* CONSUMED (update() streams it) and CLEARED. The count at the frame end
			* says which of the three happened; golden's own number for 101STARS frame 1
			* is 324 non-zero, frames 2+ 0 (streamed and cleared). */
	static uint16_t fb_px[GBUC_LCD_W * GBUC_LCD_H];
	static uint8_t sram_prev[GBUC_SRAM_SIZE];
	uint32_t masks[64];
	unsigned nm = 0u;
	uint64_t last_sent = 0;
	unsigned frozen = 0u, first_freeze = 0u;
	unsigned f, i;
	int argi;

	for (argi = 2; argi < argc; argi++) {
		if (!strncmp(argv[argi], "--pixel=", 8)) pixel_w = (unsigned)strtoul(argv[argi] + 8, NULL, 0);
		else if (!strncmp(argv[argi], "--line=", 7)) line_w = (unsigned)strtoul(argv[argi] + 7, NULL, 0);
		else if (!strncmp(argv[argi], "--chk=", 6)) chk_w = (unsigned)strtoul(argv[argi] + 6, NULL, 0);
		else if (!strncmp(argv[argi], "--from=", 7)) from = (unsigned)atoi(argv[argi] + 7);
		else if (!strncmp(argv[argi], "--peek=", 7)) {
			/* A guest SRAM word, printed per frame: the twin of golden_trace.js --peek=.
			 * Comma-separated SRAM addresses; each prints the 32-bit little-endian value,
			 * so a game timer (the library's millis counter at 0x18A) can be compared
			 * frame by frame with the golden engine. */
			const char *p = argv[argi] + 7;

			while (*p && npeek < 640u) {
				peek[npeek++] = (unsigned)strtoul(p, (char **)&p, 0);
				if (*p == ',') p++;
			}
		}
		else if (!strcmp(argv[argi], "--sramdiff")) sramdiff = 1;
		else if (!strncmp(argv[argi], "--sramdump=", 11)) sramdump = atoi(argv[argi] + 11);
		else if (!strncmp(argv[argi], "--fbnz=", 7)) {
			const char *p = argv[argi] + 7;

			fbnz[0] = (unsigned)strtoul(p, (char **)&p, 0);
			if (*p == ',') fbnz[1] = (unsigned)strtoul(p + 1, NULL, 0);
			do_fbnz = 1;
		}
		else if (!strcmp(argv[argi], "--fbhash")) fbhash = 1;
		else if (!strncmp(argv[argi], "--fbdump=", 9)) {
			const char *p = argv[argi] + 9;

			while (*p && nfbdump < 6u) {
				fbdump[nfbdump++] = (unsigned)strtoul(p, (char **)&p, 0);
				if (*p == ',') p++;
			}
		}
		else if (strchr(argv[argi], '=')) { /* a pressmask, not the frame count */ }
		else frames = (unsigned)atoi(argv[argi]);
	}
	for (argi = 2; argi < argc; argi++) {
		char *eq = strchr(argv[argi], '=');
		if (eq && argv[argi][0] >= '0' && argv[argi][0] <= '9') {
			unsigned idx = (unsigned)atoi(argv[argi]);
			uint32_t m = (uint32_t)strtoul(eq + 1, NULL, 0); /* base 0 = probe_restart's rule: */
			if (nm < 64u) masks[nm++] = ((uint32_t)idx << 16) | m;
		}
	}
	if (argc < 2) { fprintf(stderr, "usage: probe_draw game.hex [frames] [pressmask...]\n"); return 2; }

	text = read_file(argv[1], &len);
	if (!text) { fprintf(stderr, "cannot read %s\n", argv[1]); return 2; }
	image = malloc(GBUC_FLASH_SIZE);
	if (ihex_load((const char *)text, len, image, GBUC_FLASH_SIZE, &st) != 0) {
		fprintf(stderr, "load failed: %s\n", st.error);
		return 2;
	}
	gbuc_board_init(&b);
	gbuc_board_load_flash(&b, image, GBUC_FLASH_SIZE);
	printf("loaded %s: %u records, %u bytes, crc=%08X  (pixel=0x%04X line=0x%04X chk=0x%04X)\n",
	       argv[1], st.data_records, st.bytes_written, (unsigned)st.crc32,
	       pixel_w, line_w, chk_w);

	for (f = 0u; f < frames; f++) {
		struct fr c;
		const uint64_t cyc0 = b.ctx.cycles;

		memset(&c, 0, sizeof(c));
		gbuc_keys_update(&keys, scripted_pad(f, masks, nm), 0, 0);
		gbuc_board_set_keys(&b, &keys);

		while ((b.ctx.cycles - cyc0) < GBUC_CYCLES_PER_FRAME && !b.ctx.halted) {
			uint64_t used;
			uint32_t pc = b.ctx.pc;

			if (pc == pixel_w) {
				c.pixel_calls++;
			} else if (pc == line_w) {
				struct call *e = &ring[ring_i];

				ring_i = (ring_i + 1u) % RING;
				if (ring_n < RING) ring_n++;
				e->frame = f;
				e->r24 = b.ctx.io[24];  e->r25 = b.ctx.io[25];
				e->r22 = b.ctx.io[22];  e->r23 = b.ctx.io[23];
				e->r20 = b.ctx.io[20];  e->r21 = b.ctx.io[21];
				e->r18 = b.ctx.io[18];  e->r19 = b.ctx.io[19];
				e->sp = (uint16_t)(b.ctx.sp & 0xFFFu);
				c.line_calls++;
			} else if (pc == chk_w) {
				uint16_t bound = (uint16_t)((b.ctx.io[15] << 8) | b.ctx.io[14]);
				uint16_t i28 = b.ctx.io[28];

				c.iters++;
				if (bound > c.max_bound) c.max_bound = bound;
				if (bound > 84u) c.bound_over++;
				(void)i28;
			}
			used = gbuc_cpu_step(&b.ctx);
			(void)used;
			/* Frame length = plan.md §5's budget on the MACHINE CLOCK, exactly like
			 * gbuc_board_run_frame(): a step that services an interrupt charges its
			 * 4-cycle latency inside step() and returns 0, so the returned count is
			 * not the account. Subtracting it made this probe run 270 598 cycles per
			 * frame (T16's bug, src/board.c), i.e. 1.4 % more machine time per frame
			 * than the core runs, which puts its frame numbers out of phase with a
			 * device log. */
			if (used == 0u && b.ctx.halted)
				break;
		}
		b.frames_ran++;

			if (sramdump >= 0 && (unsigned)sramdump == f) {
				unsigned s;

				printf("sramdump f=%u", f);
				for (s = 0u; s < GBUC_SRAM_SIZE; s++)
					printf(" %02X", b.ctx.sram[s]);
				printf("\n");
			}

			if (do_fbnz) {
				unsigned nz = 0u, first = 0u, last = 0u, sum = 0u, a;

				for (a = fbnz[0]; a <= fbnz[1]; a++) {
					const uint8_t v = (a >= GBUC_SRAM_BASE && a < GBUC_SRAM_BASE + GBUC_SRAM_SIZE)
							? b.ctx.sram[a - GBUC_SRAM_BASE] : 0u;

					if (v) { nz++; sum += v; if (!first) first = a; last = a; }
				}
				printf("fbnz f=%u 0x%X..0x%X nz=%u sum=%u first=0x%X last=0x%X\n",
					   f, fbnz[0], fbnz[1], nz, sum, first, last);
			}

			if (f >= from) {
				char pk[12 * 640 + 16];
				unsigned q;

			pk[0] = '\0';
			for (q = 0u; q < npeek; q++) {
				const uint32_t a = peek[q];
				uint32_t v = 0;

				if (a >= GBUC_SRAM_BASE && a + 3u < GBUC_SRAM_BASE + GBUC_SRAM_SIZE) {
					const uint8_t *s = &b.ctx.sram[a - GBUC_SRAM_BASE];

					v = ((uint32_t)s[3] << 24) | ((uint32_t)s[2] << 16)
					  | ((uint32_t)s[1] << 8) | s[0];
				}
				snprintf(pk + strlen(pk), sizeof(pk) - strlen(pk), " peek0x%X=0x%08X",
					(unsigned)a, (unsigned)v);
			}
			printf("frame %4u cyc=%-7llu pc=0x%-5X sent=%-7lld lit=%-4u w=%-6llu px=%-6llu line=%-4llu iters=%-6llu maxbound=%-3u over=%-3d%s%s\n",
			       f, (unsigned long long)(b.ctx.cycles - cyc0), (unsigned)b.ctx.pc,
			       (long long)b.lcd.bytes_data, (unsigned)gbuc_lcd_lit_pixels(&b.lcd),
			       (unsigned long long)b.audio.w,
			       (unsigned long long)c.pixel_calls, (unsigned long long)c.line_calls,
			       (unsigned long long)c.iters, (unsigned)c.max_bound,
				c.bound_over, pk, b.ctx.halted ? " HALTED" : "");

			if (fbhash) {				uint32_t h = 2166136261u;
				unsigned z;

				gbuc_lcd_compose(&b.lcd, fb_px, 31); /* bright background: dark pixels = ink */
				for (z = 0u; z < GBUC_LCD_W * GBUC_LCD_H; z++) {
					h = (h ^ (uint32_t)(fb_px[z] == 0u)) * 16777619u; /* fb is RGB565, not 0/1: dark = ink */
				}
				printf("   fbhash f=%u 0x%08X\n", f, (unsigned)h);
			}

			/* The screen itself: which of the game's screens (title / menu / board /
			 * card) a given frame is, read by eye instead of guessed from lit. */
			{
				unsigned d;

				for (d = 0u; d < nfbdump; d++) {
					unsigned r, cix;

					if (fbdump[d] != f) continue;
					gbuc_lcd_compose(&b.lcd, fb_px, 31); /* bright background: dark pixels = ink */
					printf("   --- panel at frame %u (84x48, '#' = lit) ---\n", f);
					for (r = 0u; r < GBUC_LCD_H; r++) {
						fputs("  ", stdout);
						for (cix = 0u; cix < GBUC_LCD_W; cix++) {
							putchar(fb_px[r * GBUC_LCD_W + cix] == 0u ? '#' : '.'); /* dark = ink */
						}
						putchar('\n');
					}
				}
			}

			/* --sramdiff: every SRAM byte this frame boundary sees move, with its old and
			 * new value. The twin of golden_trace.js --sramdiff; it is how a game state
			 * byte (a mode, a button state, a counter) is found without knowing the
			 * compiler's layout. */
			if (sramdiff) {
				for (q = 0u; q < GBUC_SRAM_SIZE; q++) {
					if (sram_prev[q] != b.ctx.sram[q]) {
						printf("   sram f=%u 0x%03X %02X->%02X\n", f,
							(unsigned)(GBUC_SRAM_BASE + q), sram_prev[q], b.ctx.sram[q]);
						sram_prev[q] = b.ctx.sram[q];
					}
				}
			}
		}

		if ((f % 30u) == 29u) {
			const uint64_t sent = b.lcd.bytes_data;

			frozen = (sent == last_sent) ? frozen + 1u : 0u;
			if (frozen == 2u && first_freeze == 0u) first_freeze = f;
			last_sent = sent;
		}
	}

	printf("\n-- last %u calls of 0x%04X (word), frame order --\n", ring_n, line_w);
	for (i = 0u; i < ring_n; i++) {
		const struct call *e = &ring[(ring_i - ring_n + i + RING) % RING];

		printf("   frame %4u  r25:r24=%02X%02X r23:r22=%02X%02X r21:r20=%02X%02X r19:r18=%02X%02X sp=%03X\n",
		       e->frame, e->r25, e->r24, e->r23, e->r22, e->r21, e->r20, e->r19, e->r18, e->sp);
	}
	if (first_freeze) printf("\npanel first frozen (no new bytes for 2 watches) at frame %u\n", first_freeze);
	printf("halted=%d illegal=%d lit=%u panel_bytes=%llu\n", b.ctx.halted, b.ctx.illegal_count,
	       (unsigned)gbuc_lcd_lit_pixels(&b.lcd), (unsigned long long)b.lcd.bytes_data);
	return 0;
}
