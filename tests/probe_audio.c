/* GBUC — dev probe: the Timer2/OCR2B sound path of a title (host only, not a
 * gate, not shipped) — plan.md §6.5, plan2-port §4 P3 "measure, then design".
 *
 * MIT — Gamebuino Classic (GBUC) libretro core, Copyright (c) 2026 Andrii Ivushkin.
 *
 * Why: plan.md §6.5 wants the audio model built from the OCR2B write stream
 * ("on every OCR2B write, reconstruct duty ... emit samples between successive
 * writes using cycle deltas from the CPU clock"), and the golden reference
 * (Simbuino4Web's AudioPlayer.js:39-44,49-66, read-only, never copied) subscribes
 * to EXACTLY one register: AtmelContext.RAM[AtmelIO.OCR2B]. Nothing in src/ has
 * watched those five registers, so every number that decides the model was
 * unmeasured:
 *   - does any title write OCR2B at all, how often (writes/frame, cycles between
 *     writes) → the sample cadence the model must resolve (735 samples per frame
 *     is 362.8 cycles apart, so a write every 2 000 cycles = 5.5 samples);
 *   - the VALUE distribution: the golden mapping is (v-128)/512, so the split
 *     below/above 128 says how much of a title's sound that mapping inverts, and
 *     whether 128 (its zero) is reachable at all;
 *   - TCCR2A/TCCR2B as the guest actually sets them (mode + prescaler + COM2B1):
 *     the library's begin() is analogWrite(3,1) then TCCR2B = (TCCR2B & ~7) | 1
 *     (Sound.cpp:61-62), so plan.md §6.5's carrier derivation (16e6/256 = 62.5 kHz,
 *     "the library comment says 30 kHz") is checkable against registers;
 *   - TCNT2/OCR2A touches: if the corpus never writes them, P3 unit 1 may
 *     subscribe to OCR2B alone, which is what AudioPlayer.js does.
 *
 * It is a census, not a model: it never vetoes a write and never clears a bit, so
 * the run below is the shipped machine's run with counters attached — and since
 * plan2-port §4 P3 unit 1 it ALSO runs the shipped model (src/audio.c) on every
 * frame, on the same run: samples per frame, the sample range, the energy, the DC
 * census, the lost-write count and the loudest frame. That is P3's corpus A/B.
 *
 * Usage: tests/probe_audio <game.hex> [frames] [frame=pressbits...]
 *   pressbits = joypad bit id (B=0 A=8 UP=4 DOWN=5 LEFT=6 RIGHT=7 X=9, §6.9);
 *   no masks = the house script (A at frame 30, released at 42).
 * Flags: --first=N (print N Timer2 writes with PC, default 6)
 *        --hist (print the 256-bin OCR2B value histogram)
 *        --frames=N (print the per-frame write count of every frame)
 *        --vol=N   (the model's volume, default 100 = GBUC_AUDIO_VOLUME, plan.md §12 OD-15)
 *        --audio=0 (do NOT fill the stream: the machine-side A/B of the model)
 *        --stream=N (print the first 120 samples of frame N)
 *        --scope=N (ASCII scope of frame N, 60 rows between min and max)
 *        --perframe (one `AF` line per frame: the frame's emitted sample stream as

 *                   first/last/min/max/mean/rms/peak/chg/ac/tone + the transition list,
 *                   the exact columns tests/golden/golden_trace.js --audio prints from
 *                   the golden engine's own AudioPlayer, so tools/audio-compare.sh
 *                   joins the two engines FRAME by FRAME — plan2-port §4 P3 unit 3.
 *                   ac= and tone= are the audible axis unit 5 added: ac =
 *                   sqrt(rms^2-mean^2) (a flat frame's rms is its DC term, which the
 *                   piezo does not pass), tone = 44100*chg/(2n) in Hz, derived)
 *        --wav=FILE (append every frame's emitted samples to a 44 100 Hz mono PCM
 *                   file: the PITCH question. tone= counts transitions, so a 261 Hz
 *                   and a 1050 Hz note both read tone=60 Hz at chg=1; the pitch is
 *                   only measurable off the samples, which is what F11 needed)
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../src/audio.h"
#include "../src/board.h"
#include "../src/bus.h"
#include "../src/cpu.h"
#include "../src/ctx.h"
#include "../src/diag.h"
#include "../src/eeprom.h"
#include "../src/ihex.h"
#include "../src/input.h"
#include "../src/lcd.h"
#include "../src/timer.h"
#include "../src/settings.h"   /* --setpage/--setvol: the settings-page axis (plan.md §12 OD-12) */

#define TIMER2_N 5
static const uint16_t t2addr[TIMER2_N] = { 0xB0, 0xB1, 0xB2, 0xB3, 0xB4 };
static const char *t2name[TIMER2_N] = { "TCCR2A", "TCCR2B", "TCNT2", "OCR2A", "OCR2B" };

#define PC_WATCH_MAX 24u
#define FIRST_MAX 200u
#define PRESS_MAX  64u
#define FRAME_LOG 1200u

struct first_rec {
	uint64_t cycle;
	uint64_t frame;
	uint16_t pc;        /* word address of the writing instruction */
	uint16_t op;        /* that flash word */
	uint8_t  reg;       /* which of the five */
	uint8_t  val;       /* the byte written */
	uint8_t  tccr2a, tccr2b, tcnt2;
};

static struct first_rec first[FIRST_MAX];
static unsigned first_n, first_want = 6u;
static unsigned hist_want, perframe_want;

static unsigned frame_now;
static uint64_t w_reg[TIMER2_N];
static uint64_t ocr2b_writes;
static uint64_t ocr2b_sum;
static unsigned ocr2b_min = 255u, ocr2b_max;
static uint64_t ocr2b_hist[256];
static uint64_t ocr2b_below128, ocr2b_eq128, ocr2b_above128;
static uint64_t delta_sum, n_delta;
static uint64_t delta_min = ~0ull, delta_max;
static uint64_t bucket[7];        /* <100,100..999,1000..1999,2000..3999,4000..9999,10k..50k,>=50k */
static uint64_t last_write_cycle;
static int have_last;
static unsigned wf_max, wf_this;
static uint64_t wf_sum;
static unsigned wf_frames_nonzero;
static unsigned wf_hist[FRAME_LOG];
static uint16_t pc_seen[PC_WATCH_MAX];
static unsigned pc_seen_n;
static uint64_t pc_distinct;
static uint64_t pc_events;        /* writes whose PC was seen (cluster size) */

/* The stream the shipped model produces on this run (plan2-port §4 P3 unit 1). */
#define STREAM_LOG 120u
static int16_t sbuf[GBUC_AUDIO_SAMPLES_PER_FRAME];
static int16_t slog[STREAM_LOG];
static unsigned slog_frame, slog_n;
static uint64_t s_n, s_nonzero, s_clip, s_frames;
static int64_t s_sum, s_sq;
static int32_t s_min, s_max;
static unsigned s_loud_frame;
static int32_t s_loud_peak;
static int audio_fill = 1;
static unsigned vol = 100u, stream_want, scope_want;
static unsigned perframe_want;

/* --wav=FILE: every frame's emitted 735 samples, appended to one 44 100 Hz mono
 * PCM file. The buzz question (doc/simulation-flaws.md F11) is a PITCH question,
 * and the AF columns (chg, tone = 44100*chg/2n) describe the transition COUNT, not
 * the period between transitions: 261 Hz and 1050 Hz both read tone=60 Hz at
 * chg=1. So the pitch has to be measured off the samples themselves, which means
 * holding them all (406 frames x 735 = 298 410 samples = 597 KB, malloc'd).
 * Probe-side only, never linked into the library. */
static const char *wav_path;
static int16_t *wav_buf;
static size_t wav_n, wav_cap;

static void wav_push(const int16_t *s, unsigned n)
{
	if (wav_n + n > wav_cap) {
		size_t want = wav_cap ? wav_cap * 2u : 65536u;
		void *p;

		while (wav_n + n > want)
			want *= 2u;
		p = realloc(wav_buf, want * sizeof(*wav_buf));
		if (!p) { fprintf(stderr, "wav: out of memory\n"); exit(2); }
		wav_buf = p;
		wav_cap = want;
	}
	memcpy(wav_buf + wav_n, s, n * sizeof(*wav_buf));
	wav_n += n;
}

static void wav_write(void)
{
	/* RIFF is little-endian on every host this probe runs on (x86-64, aarch64), so the
	 * 2-byte fields are the low half of their uint32_t declarations. */
	uint32_t data = (uint32_t)wav_n * 2u, rate = 44100u, byte_rate = rate * 2u;
	uint32_t total = 36u + data;
	uint32_t pcm = 1u, ch = 1u, bits = 16u, align = 2u, fmt = 16u, riff = 0x46464952u, wave = 0x45564157u;
	uint32_t datatag = 0x61746164u;   /* bytes spell "data" on a little-endian host */
	uint32_t fmttag  = 0x20746d66u;   /* bytes spell "fmt " */
	FILE *fp = fopen(wav_path, "wb");

	if (!fp) { fprintf(stderr, "wav: cannot open %s\n", wav_path); return; }
	fwrite(&riff, 4, 1, fp); fwrite(&total, 4, 1, fp); fwrite(&wave, 4, 1, fp);
	/* fmt payload is exactly 16 bytes: format, channels, rate, byte_rate, align, bits. */
	fwrite(&fmttag, 4, 1, fp); fwrite(&fmt, 4, 1, fp);
	fwrite(&pcm, 2, 1, fp); fwrite(&ch, 2, 1, fp); fwrite(&rate, 4, 1, fp);
	fwrite(&byte_rate, 4, 1, fp);
	fwrite(&align, 2, 1, fp); fwrite(&bits, 2, 1, fp);
	fwrite(&datatag, 4, 1, fp); fwrite(&data, 4, 1, fp);
	fwrite(wav_buf, 2, wav_n, fp);
	fclose(fp);
	fprintf(stderr, "wav: %s %zu samples = %.2f s at 44100 Hz mono\n",
		wav_path, wav_n, (double)wav_n / 44100.0);
}

static void note_first(void *user, struct gbuc_ctx *ctx, unsigned addr,
	uint8_t oldv, uint8_t newv, int reg)
{
	uint16_t pc = (uint16_t)(ctx->pc % GBUC_FLASH_WORDS);
	unsigned i;

	(void)user;
	(void)addr;
	(void)oldv;

	w_reg[reg]++;
	if (first_n < first_want && first_want <= FIRST_MAX) {
		struct first_rec *r = &first[first_n++];

		r->cycle = ctx->cycles;
		r->frame = frame_now;
		r->pc = pc;
		r->op = ctx->flash[pc];
		r->reg = (uint8_t)reg;
		r->val = newv;
		r->tccr2a = ctx->io[0xB0];
		r->tccr2b = ctx->io[0xB1];
		r->tcnt2 = ctx->io[0xB2];
	}

	if (reg != 4)
		return;

	/* OCR2B: the audio axis. */
	ocr2b_writes++;
	ocr2b_sum += newv;
	if (newv < ocr2b_min) ocr2b_min = newv;
	if (newv > ocr2b_max) ocr2b_max = newv;
	ocr2b_hist[newv]++;
	if (newv < 128u) ocr2b_below128++;
	else if (newv == 128u) ocr2b_eq128++;
	else ocr2b_above128++;
	wf_this++;

	for (i = 0u; i < pc_seen_n; i++) {
		if (pc_seen[i] == pc) {
			pc_events++;
			break;
		}
	}
	if (i == pc_seen_n) {
		pc_events++;
		if (pc_seen_n < PC_WATCH_MAX)
			pc_seen[pc_seen_n++] = pc;
		pc_distinct++;
	}

	if (have_last) {
		uint64_t d = ctx->cycles - last_write_cycle;

		delta_sum += d;
		n_delta++;
		if (d < delta_min) delta_min = d;
		if (d > delta_max) delta_max = d;
		if (d < 100u) bucket[0]++;
		else if (d < 1000u) bucket[1]++;
		else if (d < 2000u) bucket[2]++;
		else if (d < 4000u) bucket[3]++;
		else if (d < 10000u) bucket[4]++;
		else if (d < 50000u) bucket[5]++;
		else bucket[6]++;
	}
	last_write_cycle = ctx->cycles;
	have_last = 1;
}

#define HOOK(idx) \
	static void hook_##idx(void *u, struct gbuc_ctx *c, unsigned a, uint8_t o, uint8_t n) \
	{ note_first(u, c, a, o, n, idx); }

HOOK(0) HOOK(1) HOOK(2) HOOK(3) HOOK(4)

static char *read_file(const char *path, size_t *out_len)
{
	FILE *f = fopen(path, "rb");
	char *buf;
	size_t n;

	if (!f)
		return NULL;
	fseek(f, 0, SEEK_END);
	n = (size_t)ftell(f);
	fseek(f, 0, SEEK_SET);
	buf = malloc(n + 1u);
	if (!buf) { fclose(f); return NULL; }
	if (fread(buf, 1u, n, f) != n) { fclose(f); free(buf); return NULL; }
	fclose(f);
	buf[n] = 0;
	*out_len = n;
	return buf;
}

struct press { unsigned frame; uint64_t bits; };
static struct press presses[PRESS_MAX];
static unsigned n_presses;

static void add_press(unsigned frame, uint64_t bits)
{
	if (n_presses < PRESS_MAX) {
		presses[n_presses].frame = frame;
		presses[n_presses].bits = bits;
		n_presses++;
	}
}

static uint64_t pad_at(unsigned f)
{
	uint64_t v = 0u;
	unsigned i;

	for (i = 0u; i < n_presses; i++)
		if (f >= presses[i].frame)
			v = presses[i].bits;
	return v;
}

int main(int argc, char **argv)
{
	static struct gbuc_board b;
	struct gbuc_keys keys;
	char *text;
	uint8_t *image;
	size_t len = 0;
	struct ihex_stats st;
	unsigned frames = (argc > 2) ? (unsigned)atoi(argv[2]) : 120u;
	unsigned f, i;
	const char *sd_img = NULL;   /* --sdimg=PATH: the read-only card image (plan2-port §4 P4b) */
	int sd_on = -1;              /* --sd=on|off: gbuc_sd_enabled, -1 = leave the shipped default */
	int set_page = 0;            /* --setpage=on: apply the defaults page the shipped machine applies */
	int set_vol = -1;            /* --setvol=N: override BOTH volume bytes of that page (the axis A/B) */

	if (argc < 2) { fprintf(stderr, "usage: probe_audio game.hex [frames] [frame=bits...]\n"); return 2; }
	for (i = 3u; i < (unsigned)argc; i++) {
		char *eq = strchr(argv[i], '=');

		if (!strncmp(argv[i], "--first=", 8)) { first_want = (unsigned)atoi(argv[i] + 8); continue; }
		if (!strncmp(argv[i], "--hist", 6)) { hist_want = 1; continue; }
		if (!strncmp(argv[i], "--frames", 8)) { perframe_want = 1; continue; }
		if (!strncmp(argv[i], "--vol=", 6)) { vol = (unsigned)atoi(argv[i] + 6); continue; }
		if (!strncmp(argv[i], "--audio=", 8)) { audio_fill = atoi(argv[i] + 8) ? 1 : 0; continue; }
		if (!strncmp(argv[i], "--stream=", 9)) { stream_want = (unsigned)atoi(argv[i] + 9); continue; }
			if (!strncmp(argv[i], "--scope=", 8)) { scope_want = (unsigned)atoi(argv[i] + 8); continue; }
		if (!strcmp(argv[i], "--perframe")) { perframe_want = 1; continue; }
	if (!strncmp(argv[i], "--wav=", 6)) { wav_path = argv[i] + 6; continue; }
		/* plan.md §12 OD-26 (2026-12-06): the card slot, same flags and the same meaning as
		 * tests/probe_restart. COMMUNIT.HEX is the measurement that asked for it: with no card its boot
		 * stops in the SD init and the audio census is 3 writes in 300 frames; with SOUND.DAT + DATA.DAT
		 * in the slot it reaches loadSong()/playTrack() and the OCR2B stream is 9 writes/frame. Without
		 * these two flags the audio model can only ever measure the no-card half of that. */
		if (!strncmp(argv[i], "--sdimg=", 8)) { sd_img = argv[i] + 8; continue; }
		if (!strncmp(argv[i], "--sd=", 5)) { sd_on = (strcmp(argv[i] + 5, "off") == 0) ? 0 : 1; continue; }
		if (!strncmp(argv[i], "--setpage=", 10)) { set_page = (strcmp(argv[i] + 10, "off") == 0) ? 0 : 1; continue; }
		if (!strncmp(argv[i], "--setvol=", 9)) { set_vol = atoi(argv[i] + 9); continue; }
		if (!eq) { fprintf(stderr, "bad mask %s (want frame=bits)\n", argv[i]); return 2; }
		add_press((unsigned)atoi(argv[i]), (uint64_t)strtoul(eq + 1, NULL, 0));
	}
	if (n_presses == 0u) {   /* the house script, same as tests/probe_restart */
		add_press(30u, 1u << GBUC_PAD_A);
		add_press(42u, 0u);
	}

	text = read_file(argv[1], &len);
	if (!text) { fprintf(stderr, "cannot read %s\n", argv[1]); return 2; }
	image = malloc(GBUC_FLASH_SIZE);
	if (!image) { fprintf(stderr, "out of memory\n"); return 2; }
	if (ihex_load(text, len, image, GBUC_FLASH_SIZE, &st) != 0) {
		fprintf(stderr, "load failed: %s\n", st.error);
		return 2;
	}

	gbuc_board_init(&b);
	gbuc_board_load_flash(&b, image, GBUC_FLASH_SIZE);

	/* --setpage=on: the page the shipped machine applies (the glue calls gbuc_board_set_settings_page
	 * before the pack; the probe applies it after, which lands in the same flash). --setvol=N overrides
	 * BOTH volume bytes. The axis this measures: the library's output stage ends in
	 * `(outputVolume * chanVolumes * stepVolume) << globalVolume) / 128` (Gamebuino-Classic/utility/
	 * Sound.cpp:437) - the page's volume is a SHIFT index, so 1 is 1/64 of 7, not 1 %.
	 * Measured 2026-12-06 on COMMUNIT with its own SOUND.DAT: page volume 1 -> OCR2B 0..2, -54 dBFS
	 * (the device's silent signature, log GBUC-2026-12-06-communit-2.txt, vals 0..2, -48..-54);
	 * volume 7 -> 0..252, -12 dBFS; erased page (what the probe saw before this flag) -> 0..252. */
	if (set_page || set_vol >= 0) {
		uint8_t page[GBUC_SETTINGS_SIZE];
		struct gbuc_settings_census sc;

		memcpy(page, gbuc_settings_defaults, sizeof(page));
		if (set_vol >= 0) {
			page[GBUC_SET_OFF_VOL_MAX] = (uint8_t)set_vol;
			page[GBUC_SET_OFF_VOL_DEF] = (uint8_t)set_vol;
		}
		gbuc_settings_apply(&b.ctx, page, &sc);
		printf("  settings: %u page bytes placed (app kept %u), token 0x%04X, volume %u/%u\n",
		       sc.placed, sc.kept_app, (unsigned)gbuc_settings_token(&b.ctx),
		       (unsigned)gbuc_settings_byte(&b.ctx, GBUC_SET_OFF_VOL_MAX),
		       (unsigned)gbuc_settings_byte(&b.ctx, GBUC_SET_OFF_VOL_DEF));
	}
	gbuc_bus_attach_write(&b.ctx, 0xB0, hook_0, NULL);
	gbuc_bus_attach_write(&b.ctx, 0xB1, hook_1, NULL);
	gbuc_bus_attach_write(&b.ctx, 0xB2, hook_2, NULL);
	gbuc_bus_attach_write(&b.ctx, 0xB3, hook_3, NULL);
	gbuc_bus_attach_write(&b.ctx, 0xB4, hook_4, NULL);
	/* The card slot, before frame 0. set_path() ends in gbuc_sd_reset(), which re-seeds `enabled`
	 * from GBUC_SD_ENABLED, so the path goes first and the --sd= switch second: the order probe_restart
	 * measured on 2026-12-05 (a --sd=off that ran after the path was silently re-enabled). */
	{
		int sd_r = gbuc_sd_set_path(gbuc_board_sd(&b), sd_img);

		if (sd_on >= 0)
			gbuc_sd_set_enabled(gbuc_board_sd(&b), sd_on);
		printf("card: %s (enabled=%d, blocks=%u)\n",
			sd_r == 1 ? "in the slot" : (sd_r == 0 ? "no --sdimg= (no card)" : "refused"),
			gbuc_sd_enabled(gbuc_board_sd(&b)), (unsigned)gbuc_sd_blocks(gbuc_board_sd(&b)));
	}
	printf("loaded %s: %u records, %u bytes 0x%04X..0x%04X, crc=%08X\n", argv[1],
	       st.data_records, st.bytes_written, st.min_addr, st.max_addr, (unsigned)st.crc32);

	for (f = 0u; f < frames; f++) {
		uint64_t c0 = b.ctx.cycles;   /* the plan.md §5 window start of this frame */

		frame_now = f;
		wf_this = 0u;
		gbuc_keys_update(&keys, pad_at(f), 0, 0);
		gbuc_board_set_keys(&b, &keys);
		(void)gbuc_board_run_frame(&b);
		if (wf_this > wf_max) wf_max = wf_this;
		wf_sum += wf_this;
		if (wf_this) wf_frames_nonzero++;
		if (f < FRAME_LOG) wf_hist[f] = wf_this;

		if (audio_fill) {
			struct gbuc_audio *a = gbuc_board_audio(&b);
			int32_t frame_peak = 0;
			unsigned k;

			gbuc_audio_frame(a, c0, GBUC_CYCLES_PER_FRAME, sbuf,
				GBUC_AUDIO_SAMPLES_PER_FRAME, 1, vol);
			s_frames++;
			for (k = 0u; k < GBUC_AUDIO_SAMPLES_PER_FRAME; k++) {
				int32_t v = (int32_t)sbuf[k];

				s_n++;
				s_sum += v;
				s_sq += (int64_t)v * (int64_t)v;
				if (v) s_nonzero++;
				if (v > s_max) s_max = v;
				if (v < s_min) s_min = v;
				if (v >= 32767 || v <= -32768) s_clip++;
				if (v < 0) v = -v;
				if (v > frame_peak) frame_peak = v;
			}
			if (frame_peak > s_loud_peak) {
				s_loud_peak = frame_peak;
				s_loud_frame = f;
			}
			if (wav_path)
				wav_push(sbuf, GBUC_AUDIO_SAMPLES_PER_FRAME);
			if (perframe_want) {
				/* Same columns as the golden side's AF line (see the header). Only the
				 * columns both sides can compute from their own emitted stream: the
				 * golden side's filled/pad describe ITS 4096-sample window. */
				int64_t fsum = 0;
				int64_t fsq = 0;
				int32_t fmin = 0, fmax = 0;
				unsigned chg = 0u, trn = 0u, k2;
				char tr[200];

				tr[0] = 0;
				for (k = 0u; k < GBUC_AUDIO_SAMPLES_PER_FRAME; k++) {
					int32_t v = (int32_t)sbuf[k];

					fsum += v;
					fsq += (int64_t)v * (int64_t)v;
					if (!k) {
						fmin = v;
						fmax = v;
					}
					if (v < fmin)
						fmin = v;
					if (v > fmax)
						fmax = v;
					if (k && v != (int32_t)sbuf[k - 1u]) {
						chg++;
						if (trn < 24u)
							trn += (unsigned)snprintf(tr + trn, sizeof(tr) - trn, "%s%u:%d",
								trn ? " " : "", k, (int)v);
					}
				}
				(void)k2;
				{
					/* The audible axis, same definition both sides
					 * (plan2-port §4 P3 unit 5): ac = sqrt(rms^2 - mean^2) is the frame's
					 * energy with its DC term removed (the piezo passes no steady current,
					 * plan.md §2), and tone is the baseband the transition count describes,
					 * 44100*chg/(2n), derived, never from a table. */
					const double rms = sqrt((double)fsq / (double)GBUC_AUDIO_SAMPLES_PER_FRAME);
					const double mean = (double)fsum / (double)GBUC_AUDIO_SAMPLES_PER_FRAME;
					double ac = rms * rms - mean * mean;
					unsigned tone;

					ac = ac > 0.0 ? sqrt(ac) : 0.0;
					tone = (unsigned)((50.0 * 44100.0 * (double)chg)
						/ (double)GBUC_AUDIO_SAMPLES_PER_FRAME);
					printf("AF f=%u n=%u first=%d last=%d min=%d max=%d mean=%.1f rms=%.1f "
						"peak=%d chg=%u ac=%.1f tone=%u.%02u tr=%s\n", f,
						GBUC_AUDIO_SAMPLES_PER_FRAME,
						(int)sbuf[0], (int)sbuf[GBUC_AUDIO_SAMPLES_PER_FRAME - 1u],
						(int)fmin, (int)fmax, mean, rms,
						(int)frame_peak, chg, ac, tone / 100u, tone % 100u, tr);
				}
			}
			if ((stream_want && f == stream_want)
				|| (scope_want && f == scope_want)) {
				for (k = 0u; k < STREAM_LOG; k++)
					slog[k] = sbuf[k];
				slog_n = GBUC_AUDIO_SAMPLES_PER_FRAME;
				slog_frame = f;
			}
		}
		if (b.ctx.halted)
			break;
	}

	printf("\ntimer2 census %s %u frames, %llu cycles, halted=%d\n", argv[1],
	       (unsigned)b.frames_ran, (unsigned long long)gbuc_board_cycles_ran(&b), b.ctx.halted);
	for (i = 0u; i < TIMER2_N; i++)
		printf("  %-6s w=%-6llu io=0x%02X  ", t2name[i],
		       (unsigned long long)w_reg[i], (unsigned)b.ctx.io[t2addr[i]]);
	printf("\n");
	printf("  OCR2B writes=%llu  frames-with-a-write=%u/%u  writes/frame mean=%.2f max=%u\n",
	       (unsigned long long)ocr2b_writes, wf_frames_nonzero, (unsigned)b.frames_ran,
	       b.frames_ran ? (double)wf_sum / (double)b.frames_ran : 0.0, wf_max);
	if (ocr2b_writes) {
		unsigned distinct = 0u;

		for (i = 0u; i < 256u; i++)
			if (ocr2b_hist[i])
				distinct++;
		printf("  value min=%u max=%u mean=%.2f  <128=%llu  ==128=%llu  >128=%llu  distinct=%u\n",
		       ocr2b_min, ocr2b_max, (double)ocr2b_sum / (double)ocr2b_writes,
		       (unsigned long long)ocr2b_below128, (unsigned long long)ocr2b_eq128,
		       (unsigned long long)ocr2b_above128, distinct);
		if (distinct <= 32u) {
			printf("  values:");
			for (i = 0u; i < 256u; i++)
				if (ocr2b_hist[i])
					printf(" %u*%llu", i, (unsigned long long)ocr2b_hist[i]);
			printf("\n");
		}
	}
	if (n_delta) {
		printf("  cycles between writes: min=%llu mean=%.1f max=%llu\n",
		       (unsigned long long)delta_min, (double)delta_sum / (double)n_delta,
		       (unsigned long long)delta_max);
		printf("  gap buckets: <100=%llu 100..999=%llu 1000..1999=%llu 2000..3999=%llu "
		       "4000..9999=%llu 10k..50k=%llu >=50k=%llu\n",
		       (unsigned long long)bucket[0], (unsigned long long)bucket[1],
		       (unsigned long long)bucket[2], (unsigned long long)bucket[3],
		       (unsigned long long)bucket[4], (unsigned long long)bucket[5],
		       (unsigned long long)bucket[6]);
		printf("  at 735 samples/frame (362.8 cycles/sample): samples per write = %.2f\n",
		       (double)b.frames_ran * 735.0 / (double)ocr2b_writes);
	}
	printf("  writing PCs: %u listed (all writes came from listed PCs: %llu/%llu), "
	       "distinct seen = %llu\n", pc_seen_n, (unsigned long long)pc_events,
	       (unsigned long long)ocr2b_writes, (unsigned long long)pc_distinct);
	for (i = 0u; i < pc_seen_n; i++)
		printf("    PC=0x%04X %s\n", pc_seen[i], gbuc_cpu_table_mnemonic(b.ctx.flash[pc_seen[i]]));

	if (first_want) {
		printf("  first %u Timer2 writes (cycle / frame / PC / opcode / reg = value, "
		       "TCCR2A TCCR2B TCNT2 at the write):\n", first_want);
		for (i = 0u; i < first_n; i++) {
			const struct first_rec *r = &first[i];

			printf("    c=%-10llu f=%-4llu PC=0x%04X %04X %-9s %s=0x%02X  "
			       "A=0x%02X B=0x%02X T=0x%02X\n",
			       (unsigned long long)r->cycle, (unsigned long long)r->frame, r->pc, r->op,
			       gbuc_cpu_table_mnemonic(r->op), t2name[r->reg], (unsigned)r->val,
			       (unsigned)r->tccr2a, (unsigned)r->tccr2b, (unsigned)r->tcnt2);
		}
	}
	if (hist_want && ocr2b_writes) {
		printf("  OCR2B value histogram:\n");
		for (i = 0u; i < 256u; i++)
			if (ocr2b_hist[i])
				printf("    %3u = %llu\n", i, (unsigned long long)ocr2b_hist[i]);
	}
	if (perframe_want) {
		printf("  writes per frame:");
		for (f = 0u; f < (unsigned)b.frames_ran && f < 120u; f++)
			printf(" %u", wf_hist[f]);
		printf("\n");
	}

	if (audio_fill) {
		struct gbuc_audio *a = gbuc_board_audio(&b);
		double rms = s_n ? (double)sqrt((double)s_sq / (double)s_n) : 0.0;

		printf("\nmodel stream (src/audio.c, GBUC_AUDIO_GOLDEN=%d GBUC_AUDIO_DCBLOCK=%d, "
		       "GBUC_AUDIO_MODE=%d GBUC_AUDIO_RC=%d, vol=%u):\n  frames=%u samples=%llu (%.0f/frame) range=%d..%d "
		       "nonzero=%llu%% mean=%.1f rms=%.1f peak=%d (frame %u) clip=%llu\n",
		       GBUC_AUDIO_GOLDEN, GBUC_AUDIO_DCBLOCK, GBUC_AUDIO_MODE, GBUC_AUDIO_RC, vol,
		       (unsigned)s_frames, (unsigned long long)s_n,
		       s_frames ? (double)s_n / (double)s_frames : 0.0,
		       (int)s_min, (int)s_max, s_n ? (s_nonzero * 100u) / (unsigned long long)s_n : 0u,
		       s_n ? (double)s_sum / (double)s_n : 0.0, rms,
		       (int)s_loud_peak, s_loud_frame, (unsigned long long)s_clip);
		printf("  model census: w=%llu lost=%llu clock_back=%llu muted=%llu dc=%d (dc_n=%llu) "
		       "samples=%llu peak=%d valrange=%u..%u | mode=%u d=%u..%u f=%u.%02u kHz dw=%llu frz=%llu "
		       "top0=%llu w_wave=%llu | chg_max=%u gaps=%llu/%llu/%llu cycles\n",
		       (unsigned long long)a->w, (unsigned long long)a->events_lost,
		       (unsigned long long)a->clock_back,
		       (unsigned long long)a->muted, (int)a->dc,
		       (unsigned long long)a->dc_n, (unsigned long long)a->samples,
		       (int)a->peak, (unsigned)a->val_min, (unsigned)a->val_max,
		       (unsigned)a->mode_cur, (unsigned)(a->d16_min >> 8), (unsigned)(a->d16_max >> 8),
		       (unsigned)(a->hz100_max / 100u), (unsigned)(a->hz100_max % 100u),
		       (unsigned long long)a->wave_changed, (unsigned long long)a->wave_frozen,
		       (unsigned long long)a->wave_top0, (unsigned long long)a->w_wave,
		       (unsigned)a->chg_max,
		       (unsigned long long)(a->gap_n ? a->gap_min : 0u),
		       (unsigned long long)(a->gap_n ? a->gap_sum / a->gap_n : 0u),
		       (unsigned long long)(a->gap_n ? a->gap_max : 0u));
		/* plan.md §12 OD-26 (2026-12-06): the loudness row and the machine census the silent-audio
		 * question needs. `db=` is this frame's peak in dB below full scale (6 dB/bit, the same helper the
		 * core's `key:` line prints, so host and device read ONE definition); the sd/spm/boot columns say
		 * whether the title reached its sound path at all — for COMMUNIT that is the whole difference
		 * between the no-card run (w=3 in 300 frames, spm exec=0) and the card run. */
		{
			struct gbuc_sd *sd = gbuc_board_sd(&b);

			printf("  loudness: peak=%d db=%d | OCR2B w=%llu values=%u..%u\n",
				(int)(a->peak_frame ? a->peak_frame : a->peak), gbuc_audio_peak_db(a),
				(unsigned long long)a->w, (unsigned)a->val_min, (unsigned)a->val_max);
			{
			/* The song buffer COMMUNIT self-programmed (plan2-port P4b/P5 question): program byte
			 * 0x7380 = the patched library's SOUNDBUFFER_OFFSET = flash word 0x39C0, and the SAME
			 * eight words the core's `key:` line carries on device. 0xFFFF... = the card answered the
			 * song read with erased bytes -> playTrack() stops at once -> silence. Measured 2026-12-06:
			 * 0xFF-filled SOUND.DAT = -54 dB/7 writes (the device's signature), real SOUND.DAT and
			 * all-zero SOUND.DAT = -12 dB, ~8k rms. */
			char song[8 * 5 + 1];
			size_t at = 0;

			song[0] = '\0';
			for (unsigned k = 0u; k < 8u; k++)
				at += (size_t)snprintf(song + at, sizeof(song) - at, "%s%04X",
				                       k ? " " : "", (unsigned)b.ctx.flash[0x39C0u + k]);
			printf("  song@0x7380: %s\n", song);
		}
		printf("  machine: sd cmd17=%llu bytes=%llu zero=%llu oob=%llu card=%s | "
				"spm exec=%llu load=%llu erase=%llu page=%llu refuse=%llu/%llu/%llu win=%llu | boot=%llu\n",
				(unsigned long long)sd->cmd[GBUC_SD_CMD17],
				(unsigned long long)sd->bytes_sent, (unsigned long long)sd->zeros,
				(unsigned long long)sd->out_of_range, sd->present ? "yes" : "no",
				(unsigned long long)b.ctx.spm_writes, (unsigned long long)b.ctx.spm_loads,
				(unsigned long long)b.ctx.spm_erases, (unsigned long long)b.ctx.spm_pages,
				(unsigned long long)b.ctx.spm_priv_fail, (unsigned long long)b.ctx.spm_ee_block,
				(unsigned long long)b.ctx.spm_noenable,
				(unsigned long long)b.ctx.spm_window_expired,
				(unsigned long long)b.ctx.boot_exec);
		}
		if (stream_want && slog_n) {
			printf("  frame %u samples:", slog_frame);
			for (i = 0u; i < STREAM_LOG; i++)
				printf(" %d", (int)slog[i]);
			printf("\n");
		}
		if (scope_want && slog_n) {
			/* 118 columns x 60 rows: each column is the min..max band of 6
			 * samples of the logged frame, '*' inside the band. */
			int lo = (int)s_min, hi = (int)s_max;
			unsigned row, cols = 118u, blk = GBUC_AUDIO_SAMPLES_PER_FRAME / cols;
			char line[128];

			printf("  frame %u scope (%d..%d, %u samples/column):\n",
				     slog_frame, lo, hi, blk);
			for (row = 0u; row < 60u; row++) {
				int h = hi - (hi - lo) * (int)row / 59;
				int l = hi - (hi - lo) * (int)(row + 1u) / 59;

				for (i = 0u; i < cols; i++) {
					int cmin = 32767, cmax = -32768;
					unsigned k;

					for (k = i * blk; k < (i + 1u) * blk && k < STREAM_LOG; k++) {
						int v = (int)slog[k];
						if (v < cmin) cmin = v;
						if (v > cmax) cmax = v;
					}
					line[i] = (cmax >= l && cmin <= h) ? '*' : (h <= 0 && l >= 0 ? '-' : ' ');
				}
				line[cols] = 0;
				printf("  %6d |%s\n", h, line);
			}
		}
	}
	if (wav_path && wav_n)
		wav_write();
	{
		char sum[GBUC_DIAG_SUMMARY_LEN];

		gbuc_diag_summary(&b.diag, sum, sizeof(sum));
		printf("diag: %s\n", sum);
	}
	printf("\ndisassemble: avr-objcopy -I ihex -O binary <hex> flash.bin && avr-objdump "
	       "-b binary -m avr5 -D --start-address=0x<2*PCword> flash.bin\n");
	return 0;
}
