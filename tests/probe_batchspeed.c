/* GBUC — dev probe: the step batch's speed/fidelity curve on the BOARD path (host only,
 * not a gate, not shipped)
 *
 * MIT — Gamebuino Classic (GBUC) libretro core, Copyright (c) 2026 Andrii Ivushkin.
 *
 * Why this probe exists (plan.md §12 OD-9 (b), plan2-port §2 D30). The batch is a §6.10
 * core option with FOUR menu values (1/8/32/64, src/options.c's `batch_n[]` table maps the
 * menu strings, so any other value is REJECTED and the machine falls back to the default 1 —
 * measured 2026-11-28: --opts gbuc_step_batch=2|4|16|128 through tests/hostview all report
 * `batches=0`, i.e. they measure the n = 1 machine). Two questions the existing instruments
 * cannot answer:
 *   1. is the menu's top value at the ceiling, i.e. is a 96/128/256 worth adding? and
 *   2. where is the knee, i.e. which value buys the speed with the least timing cost?
 * Both need a batch value the menu cannot carry, so the only path is the engine API
 * gbuc_cpu_set_step_batch() on a board machine, driven exactly the way src/libretro.c drives
 * it (run_frame + compose + audio_frame per frame, GBUC_SLICE_CYCLES slices inside).
 *
 * Instruments used: tests/hostview measures the libretro path but only the four menu values;
 * tests/probe_restart steps with gbuc_cpu_step() per instruction and never enters
 * gbuc_cpu_run()'s batched path (batches=0 at every --batch=), so it is the batch's STATE A/B,
 * never its speed. This probe is the speed/A/V A/B at ANY value 1..256.
 *
 * Census: build the engine with -DGBUC_EXEC_CENSUS=1 to get the batch/ends columns
 * (make BUILDDIR=build/census EXTRA_CFLAGS=-DGBUC_EXEC_CENSUS=1, then link this probe
 * against build/census/obj). The shipped build prints 0s for those columns.
 *
 * Usage: tests/probe_batchspeed <game.hex> [frames] [n]
 *          [--sweep=1,8,16,32,64,128,256]  multiple values in one process
 *          [--repeats=N]                    runs per value, median reported (default 3)
 *                                        (single host runs are noisy: plan.md §13's
 *                                        single-run table is NON-MONOTONE in n)
 *          [--panelhash]                    FNV-1a of the composed 84x48 framebuffer per
 *                                        frame, summed — the panel's content, lit pixels
 *                                        alone are too coarse to see a divergence
 *                                        (measured: mean lit is identical at every n on
 *                                        the gate titles while hostview's per-frame PPM
 *                                        md5 moves on a2k/101STARS).
 *
 * Reading the line: `M cycles/s` = the AVR cycles the machine ran per wall second (§10.2's
 * gate is 16 M = real time); `ms/frame` is the core's CPU cost per frame, the axis the owner's
 * question is about; `checks/1000 instr` is the amortization the batch buys (1000 = one
 * timer+interrupt service per instruction, the n = 1 shape); `mean instr/batch` says what the
 * early ends actually allow, which is why the curve flattens long before n = 256.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "../src/audio.h"
#include "../src/board.h"
#include "../src/cpu.h"
#include "../src/ihex.h"
#include "../src/lcd.h"
#include "../src/options.h"
#include "../src/settings.h"

#define MAXN 16

struct run {
	double mcs;          /* AVR cycles per wall second */
	double ms_frame;
	double rms;          /* mean of the engine's per-frame RMS */
	double lit;          /* mean lit pixels per frame */
	unsigned long long hash;
	double checks_k;     /* interrupt services per 1000 instructions */
	double mean_batch;
	unsigned long long ends[5];   /* GBUC_BATCH_END_* rows */
};

static int cmp_d(const void *a, const void *b)
{
	double x = *(const double *)a, y = *(const double *)b;

	return (x < y) ? -1 : (x > y) ? 1 : 0;
}

static double median(double *v, int n)
{
	qsort(v, (size_t)n, sizeof(v[0]), cmp_d);
	return v[n / 2];
}

/* One frame the way src/libretro.c does it: the §5 slice loop, the 1-bit compose, the
 * 735-sample audio fill. Audio's window is the frame BUDGET from the frame's own start
 * (the same g_frame_cycle the glue takes before run_frame). */
static void one_frame(struct gbuc_board *b, uint16_t *fb, int16_t *audio,
                      unsigned long long *hash, int panelhash)
{
	uint64_t fc = b->ctx.cycles;
	unsigned i;

	gbuc_board_run_frame(b);
	gbuc_board_compose(b, fb, gbuc_options_white_level());
	if (panelhash) {
		unsigned long long h = 1469598103934665603ULL;   /* FNV-1a 64 */

		for (i = 0u; i < 84u * 48u; i++) {
			h ^= fb[i];
			h *= 1099511628211ULL;
		}
		*hash += h;
	}
	gbuc_audio_frame(gbuc_board_audio(b), fc, GBUC_CYCLES_PER_FRAME, audio,
	                 GBUC_AUDIO_SAMPLES_PER_FRAME, 1, 100);
}

static int run_one(const char *rom, unsigned frames, int n, int repeats, int panelhash,
                   struct run *out)
{
	uint8_t image[GBUC_FLASH_SIZE];
	static uint16_t fb[84u * 48u];
	static int16_t audio[GBUC_AUDIO_SAMPLES_PER_FRAME];
	struct gbuc_board b;
	struct ihex_stats st;
	double mcs[16], msf[16], rms[16], lit[16], chk[16], mb[16];
	const unsigned row[5] = { GBUC_BATCH_END_VECTOR, GBUC_BATCH_END_HALT, GBUC_BATCH_END_SLEEP,
		                          GBUC_BATCH_END_SYNC, GBUC_BATCH_END_BUDGET };
	unsigned long long hash = 0ull;
	uint8_t *txt;
	FILE *f;
	long len;
	size_t i;

	f = fopen(rom, "rb");
	if (!f) {
		fprintf(stderr, "probe_batchspeed: cannot open %s\n", rom);
		return 1;
	}
	fseek(f, 0, SEEK_END);
	len = ftell(f);
	fseek(f, 0, SEEK_SET);
	txt = malloc((size_t)len + 1u);
	if (!txt || fread(txt, 1u, (size_t)len, f) != (size_t)len) {
		fclose(f);
		free(txt);
		fprintf(stderr, "probe_batchspeed: short read of %s\n", rom);
		return 1;
	}
	fclose(f);

	memset(image, 0xFF, sizeof(image));
	if (ihex_load((const char *)txt, (size_t)len, image, GBUC_FLASH_SIZE, &st) != 0) {
		free(txt);
		fprintf(stderr, "probe_batchspeed: ihex_load failed on %s\n", rom);
		return 1;
	}
	free(txt);

	/* The device machine (plan.md §12 OD-12: the settings page is applied at load, like
	 * retro_load_game() does it). */
	gbuc_board_init(&b);
	gbuc_board_set_settings_page(&b, gbuc_settings_defaults);
	gbuc_board_load_flash(&b, image, GBUC_FLASH_SIZE);
	gbuc_board_hooks_attach(&b);
	gbuc_board_loader_shim(&b);   /* OD-10/OD-11: our own `ret` at word 0x3FFE */
	gbuc_cpu_set_step_batch(gbuc_board_ctx(&b), n);

	for (int r = 0; r < repeats; r++) {
		struct timespec t0, t1;
		uint64_t c0, c1;
		double rms_sum = 0.0, lit_sum = 0.0, wall;

		gbuc_board_reset(&b);
		gbuc_cpu_set_step_batch(gbuc_board_ctx(&b), n);
		gbuc_cpu_batch_census_reset();
		hash = 0ull;

		clock_gettime(CLOCK_MONOTONIC, &t0);
		c0 = gbuc_board_cycles_ran(&b);
		for (i = 0u; i < frames; i++) {
			one_frame(&b, fb, audio, &hash, panelhash);
			rms_sum += (double)b.audio.rms_frame;
			lit_sum += (double)gbuc_lcd_lit_pixels(gbuc_board_lcd(&b));
		}
		c1 = gbuc_board_cycles_ran(&b);
		clock_gettime(CLOCK_MONOTONIC, &t1);

		wall = (double)(t1.tv_sec - t0.tv_sec) + (double)(t1.tv_nsec - t0.tv_nsec) / 1e9;
		if (wall <= 0.0)
			wall = 1e-9;
		mcs[r] = (double)(c1 - c0) / (wall * 1e6);
		msf[r] = wall * 1000.0 / (double)frames;
		rms[r] = frames ? rms_sum / (double)frames : 0.0;
		lit[r] = frames ? lit_sum / (double)frames : 0.0;
		chk[r] = gbuc_cpu_batch_instructions()
		       ? 1000.0 * (double)gbuc_cpu_irq_checks() / (double)gbuc_cpu_batch_instructions()
		       : 0.0;
		mb[r] = gbuc_cpu_batches()
		      ? (double)gbuc_cpu_batch_instructions() / (double)gbuc_cpu_batches()
		      : 0.0;
	}

	out->mcs = median(mcs, repeats);
	out->ms_frame = median(msf, repeats);
	out->rms = median(rms, repeats);
	out->lit = median(lit, repeats);
	out->checks_k = median(chk, repeats);
	out->mean_batch = median(mb, repeats);
	for (i = 0u; i < 5u; i++)
		out->ends[i] = gbuc_cpu_batch_end(row[i]);
	out->hash = hash;
	return 0;
}

int main(int argc, char **argv)
{
	const char *rom = "tests/games/blocks.hex";
	unsigned frames = 120u;
	int vals[MAXN];
	int nvals = 0, repeats = 3, panelhash = 0;
	int n1 = 1;
	struct run r;
	int i;

	for (i = 1; i < argc; i++) {
		if (strncmp(argv[i], "--sweep=", 8) == 0) {
			const char *p = argv[i] + 8;

			while (*p && nvals < MAXN) {
				vals[nvals++] = atoi(p);
				p = strchr(p, ',');
				if (!p)
					break;
				p++;
			}
		} else if (strncmp(argv[i], "--repeats=", 10) == 0) {
			repeats = atoi(argv[i] + 10);
			if (repeats < 1)
				repeats = 1;
			if (repeats > 16)
				repeats = 16;
		} else if (strcmp(argv[i], "--panelhash") == 0) {
			panelhash = 1;
		} else if (argv[i][0] == '-') {
			/* unknown flag: name it, never ignore it silently */
			fprintf(stderr, "probe_batchspeed: unknown flag %s\n", argv[i]);
			return 2;
		} else if (i == 1) {
			rom = argv[i];
		} else if (i == 2) {
			frames = (unsigned)atoi(argv[i]);
		} else {
			n1 = atoi(argv[i]);
		}
	}
	if (nvals == 0)
		vals[nvals++] = n1;

	printf("probe_batchspeed: rom=%s frames=%u repeats=%d panelhash=%d "
	       "(board path: run_frame+compose+audio_frame, GBUC_SLICE_CYCLES slices; "
	       "census columns are 0 unless the engine is -DGBUC_EXEC_CENSUS=1)\n",
	       rom, frames, repeats, panelhash);
	printf("%-5s %12s %10s %12s %9s %16s %14s %8s %s\n", "n", "M cycles/s", "ms/frame",
	       "mean RMS", "meanLit", "panelhash", "checks/1k instr", "meanB",
	       "ends vec/halt/sleep/sync/budget");

	for (i = 0; i < nvals; i++) {
		if (run_one(rom, frames, vals[i], repeats, panelhash, &r) != 0)
			return 1;
		printf("%-5d %12.1f %10.3f %12.1f %9.0f %16llu %14.1f %8.2f  %llu/%llu/%llu/%llu/%llu\n",
		       vals[i], r.mcs, r.ms_frame, r.rms, r.lit, r.hash, r.checks_k, r.mean_batch,
		       r.ends[0], r.ends[1], r.ends[2], r.ends[3], r.ends[4]);
	}
	return 0;
}
