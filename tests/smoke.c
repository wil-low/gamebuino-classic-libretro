/* GBUC — headless frame-hash harness (plan.md §10.1), the harness plan2-port §4 P3
 * owed (progress.txt 2026-11-25: "the frame-hash stage's SKIP ends with tests/smoke
 * + tools/freeze-golden.sh").
 *
 * MIT — Gamebuino Classic (GBUC) libretro core, Copyright (c) 2026 Andrii Ivushkin.
 * See LICENSE (MIT), NOTICE and THIRD-PARTY.md.
 *
 * plan.md §10.1, word for word: "Load a .hex, run N frames with a fixed synthetic
 * input script, print per-frame FNV-1a over the 84x48 framebuffer + checksum of
 * EEPROM + audio RMS. Compare with tests/golden/hashes.txt (turn #40: snapshots
 * frozen after eyeball approval). Exit non-zero on any mismatch; print the diff
 * frame index."
 *
 * This is a MEASURING instrument, not a model: it links the same engine the core
 * links (all of src/ except the libretro glue) and drives it the way
 * src/libretro.c's retro_run() does — one 266 666-cycle frame budget
 * (gbuc_board_run_frame), keys published once per frame (gbuc_board_set_keys), the
 * panel composed (gbuc_board_compose), the audio frame drained (gbuc_audio_frame).
 * It takes NO bus hook, issues no veto and touches no register, so it cannot change
 * what the guest sees.
 *
 * Determinism is what the gate stands on, so every hashed field is an integer:
 *   fb=    FNV-1a/32 over the composed 84x48 0RGB1555 buffer as bytes (4032 px x 2 B
 *          = 8064 B, host byte order; x86-64 and the tg5040's aarch64 are both
 *          little-endian, so the hash describes the same 1-bit stream on both),
 *   lit=   the panel's lit-segment count (gbuc_lcd_lit_pixels, plan.md §6.4),
 *   ee=    FNV-1a/32 over the 1 KB EEPROM array (plan.md §6.6),
 *   rms=   root mean square of the frame's 735 emitted samples, ROUNDED TO AN INTEGER
 *          — IEEE-754 divide and sqrt are correctly rounded, so an integer rms is
 *          bit-reproducible, while a printed float is a formatting question,
 *   pc=    the word address the frame ends on, so a diff line names a place,
 *   halted= ctx->halted at the frame end (plan.md §9 M4: only this means halted).
 * No wall clock and no RNG enters a hash field: gbuc_opt.rng_mode has no consumer in
 * src/ (measured: grep -rn rng_seed src/ finds the ctx field only; plan.md §12 OD-17
 * took the menu row out and left the code default `random`), and the perf
 * numbers go on their own P line, which the gate never compares (plan.md §10.2's bar
 * is the tg5040 number).
 *
 * The fixed synthetic input script (plan.md §10.1) is the house script every probe in
 * this repo uses: joypad A pressed at frame 30, released at 42. Probe masks are
 * joypad bit ids (plan.md §6.9: A = 8, B = 0, UP = 4, DOWN = 5, LEFT = 6, RIGHT = 7,
 * C/X = 9). Extra masks are accepted for A/B work; the frozen golden is generated
 * with the house script only, and the script is written into the golden file's header
 * so a tests/run-tests.sh run (which passes no keys) reproduces it.
 *
 * `--selftest` is the harness's own gate, and it is the reason a harness bug here is
 * not silent:
 *   A the joypad bit -> Gamebuino key map, all seven keys, through gbuc_keys_update();
 *   B INPUT IS VISIBLE: the same title runs twice, once with A held from frame 2 and
 *     once with nothing pressed, and the two frame-hash streams must DIFFER (AGENTS:
 *     "silent input is not proof" — this harness shipped once with a dropped
 *     n_presses++ and pressed nothing, which is exactly what this check catches);
 *   C the same script twice gives byte-identical hashes.
 *
 * Output (stdout; the LAST line is the one tests/run-tests.sh compares):
 *   K <the knob census of this build>
 *   L <tag> ihex census (dates the .hex by CRC32 — doc/source_comparison.md)
 *   S <tag> frames= script= white= vol= audio= keys=   (the harness's own settings)
 *   F <frame> fb= lit= ee= rms= pc= halted=             (one per frame, plan.md §10.1)
 *   P <tag> cycles= cycles_per_s= speed%= frames= stalls=  (plan.md §10.2, informational)
 *   <tag> frames=N fnv1a= fbhash= eeprom= audio_rms= cycles= halts=   (summary)
 *
 * `--golden=<file>` is plan.md §10.1's comparison mode: it reads this tag's frozen
 * per-frame lines, compares frame by frame, prints the diff frame index and exits
 * non-zero. The summary line is compared too. A knob difference between the build and
 * the frozen header is reported loudly: rebuilding with -D flags does not touch
 * timestamps, so a knob build silently relinking the harness is the trap progress.txt
 * records twice.
 *
 * Usage: tests/smoke <game.hex> [frames] [frame=pressbits...]
 *        flags (anywhere, never positional):
 *          --golden=<file>  compare with the frozen hashes, exit 1 on a mismatch
 *          --selftest       run the harness's own checks A/B/C on this title
 *          --tag=<name>     name used in the golden file (default: basename of argv[1])
 *          --frames-out=0   suppress the per-frame F lines
 *          --artfile=<path> write the ASCII picture of --artframe=<n> (default: last frame)
 *          --vol=N          audio level override (code default GBUC_AUDIO_VOLUME = 100,
 *                          plan.md §12 OD-15 — the menu has no volume entry any more)
 *          --audio=0        audio off for this run (GBUC_AUDIO_ENABLED = 0, plan.md §12
 *                          OD-15 — the harness's A/B of the mute axis)
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "../src/audio.h"
#include "../src/board.h"
#include "../src/cpu.h"
#include "../src/ctx.h"
#include "../src/diag.h"
#include "../src/eeprom.h"
#include "../src/ihex.h"
#include "../src/input.h"
#include "../src/lcd.h"
#include "../src/options.h"
#include "../src/settings.h"
#include "../src/spi.h"
#include "../src/usart.h"

#define FB_PIXELS (GBUC_LCD_W * GBUC_LCD_H)

/* FNV-1a/32, the same parameters for every hash in this file. */
#define FNV_SEED      2166136261u
#define FNV_PRIME       16777619u

#define PRESS_MAX  64u
#define FRAME_MAX 4000u
#define SM_LINE_MAX  160
#define KNOBS_MAX   320

/* --settings=defaults: build the machine with the OD-12 defaults page written at load, the shape
 * retro_load_game() runs on the device. 0 (the default) keeps the harness in the shape the frozen
 * plan.md §10.1 hashes were measured in. */
static int g_settings_page;

struct press {
	unsigned frame;
	uint64_t bits;
};

/* One frame, the shape an F line and a golden file line share. fmt_rec() writes it
 * and parse_rec() reads it, so the two formats cannot drift apart. */
struct rec {
	unsigned f;
	uint32_t fb;
	unsigned lit;
	uint32_t ee;
	int rms;
	uint16_t pc;
	int halted;
};

/* What one pass of the board leaves behind (the summary's raw material). */
struct runout {
	uint32_t fbhash;
	uint32_t last_fb;
	uint32_t last_ee;
	int rms_all;
	unsigned long long cycles;
	unsigned long long halts;
	unsigned frames_run;
	double secs;
};

static struct press presses[PRESS_MAX];      /* the script argv/house gave: immutable */
static unsigned n_presses;

/* The script the frame loop is answering right now (--selftest runs arms, so the
 * active script is separate from the one the census describes). */
static const struct press *cur;
static unsigned n_cur;

static void arm(const struct press *p, unsigned n)
{
	cur = p;
	n_cur = n;
}

static char knobs[KNOBS_MAX];
static char script[SM_LINE_MAX];
static char keys_desc[SM_LINE_MAX];

static uint32_t fnv1a(const void *data, size_t n, uint32_t h)
{
	const uint8_t *p = (const uint8_t *)data;
	size_t i;

	for (i = 0u; i < n; i++) {
		h ^= (uint32_t)p[i];
		h *= FNV_PRIME;
	}
	return h;
}

/* The build's knob census. Every value here is a macro the headers export, so a
 * frozen snapshot can be dated to the build that produced it. */
static void knob_census(char *out, size_t n)
{
	snprintf(out, n,
		"K SP_MASK=%04X ACTIVE=%d PIN_IDLE_LOW=%d LCD_RST_GATE=%d LEGALITY_GOLDEN=%d "
		"IRQ_QUEUE=%d USART_GOLDEN=%d EE_GOLDEN=%d EE_DELAY=%u EE_RESET_ZERO=%d EE_EERIE=%d "
		"EE_FILE=%d SPIF_CLEAR_ON_READ=%d SPI_BITBANG=%d AUDIO_GOLDEN=%d AUDIO_DCBLOCK=%d "
		"AUDIO_MODE=%d AUDIO_RC=%d EXEC_CENSUS=%d",
		(unsigned)GBUC_SP_MASK, GBUC_ACTIVE, GBUC_PIN_IDLE_LOW, GBUC_LCD_RST_GATE,
		GBUC_LEGALITY_GOLDEN, GBUC_IRQ_QUEUE, GBUC_USART_GOLDEN, GBUC_EE_GOLDEN,
		(unsigned)GBUC_EE_DELAY, GBUC_EE_RESET_ZERO, GBUC_EE_EERIE, GBUC_EE_FILE,
		GBUC_SPIF_CLEAR_ON_READ, GBUC_SPI_BITBANG, GBUC_AUDIO_GOLDEN, GBUC_AUDIO_DCBLOCK,
		GBUC_AUDIO_MODE, GBUC_AUDIO_RC, GBUC_EXEC_CENSUS);
}

static void fmt_rec(const struct rec *r, char *out, size_t n)
{
	snprintf(out, n, "%u fb=%08X lit=%u ee=%08X rms=%d pc=%04X halted=%d",
		r->f, (unsigned)r->fb, r->lit, (unsigned)r->ee, r->rms, (unsigned)r->pc, r->halted);
}

static int parse_rec(const char *line, struct rec *r)
{
	unsigned fb, ee, pc;

	if (sscanf(line, "%u fb=%X lit=%u ee=%X rms=%d pc=%X halted=%d",
		&r->f, &fb, &r->lit, &ee, &r->rms, &pc, &r->halted) != 7)
		return -1;
	r->fb = (uint32_t)fb;
	r->ee = (uint32_t)ee;
	r->pc = (uint16_t)pc;
	return 0;
}

static void add_press(unsigned frame, uint64_t bits)
{
	if (n_presses < PRESS_MAX) {
		presses[n_presses].frame = frame;
		presses[n_presses].bits = bits;
		n_presses++;
	}
}

/* The pad at frame f: the last press at or before f (the house script's "release"
 * entry is a press of 0 bits, exactly as tests/probe_*.c do it). */
static uint64_t pad_at(unsigned f)
{
	uint64_t v = 0u;
	unsigned i;

	for (i = 0u; i < n_cur; i++)
		if (f >= cur[i].frame)
			v = cur[i].bits;
	return v;
}

static char *read_file(const char *path, size_t *len_out)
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
	if (!buf) {
		fclose(f);
		return NULL;
	}
	if (fread(buf, 1u, n, f) != n) {
		fclose(f);
		free(buf);
		return NULL;
	}
	fclose(f);
	buf[n] = 0;
	*len_out = n;
	return buf;
}

static const char *basename_of(const char *path)
{
	const char *slash = strrchr(path, '/');

	return slash ? slash + 1 : path;
}

/* ---------------------------------------------------- one frame-hash pass */
struct pass {
	struct gbuc_board *b;
	const uint8_t *image;
	uint16_t *fb;
	int16_t *sbuf;
	struct rec *recs;          /* NULL = no per-frame records kept */
	uint16_t *art;             /* NULL = no picture wanted */
	unsigned art_frame;
	int print_frames;
	unsigned vol;
	int audio;
};

/* Reset the machine, run `frames` frames the way retro_run() does, hash every frame.
 * The board is rebuilt from the loaded image on every pass, so two passes are
 * independent runs and not a continuation. */
static void run_pass(struct pass *p, unsigned frames, struct runout *out)
{
	uint32_t fbhash = FNV_SEED;
	uint64_t sq_all = 0u, samples_all = 0u;
	int white = gbuc_options_white_level();
	unsigned f;
	double t0, t1;

	gbuc_board_init(p->b);
	/* --settings=defaults runs the device machine (the page written at load, what
	 * retro_load_game() does); the default `erased` runs the machine the frozen plan.md §10.1
	 * hashes describe. OD-12 measured that the two are NOT frame-identical (readSettings() costs
	 * cycles), so a baseline for the page machine has to be frozen explicitly. */
	if (g_settings_page)
		gbuc_board_set_settings_page(p->b, gbuc_settings_defaults);
	gbuc_board_load_flash(p->b, p->image, GBUC_FLASH_SIZE);

	memset(out, 0, sizeof(*out));
	t0 = (double)clock() / (double)CLOCKS_PER_SEC;

	for (f = 0u; f < frames; f++) {
		struct gbuc_board *b = p->b;
		struct gbuc_audio *a = gbuc_board_audio(b);
		struct gbuc_keys keys;
		uint64_t c0 = b->ctx.cycles;
		uint64_t sq = 0u;
		struct rec r;
		unsigned k;

		memset(&r, 0, sizeof(r));
		gbuc_keys_update(&keys, (uint32_t)pad_at(f), 0, 0);
		gbuc_board_set_keys(b, &keys);
		(void)gbuc_board_run_frame(b);
		gbuc_board_compose(b, p->fb, white);

		r.f = f;
		r.fb = fnv1a(p->fb, sizeof(p->fb[0]) * FB_PIXELS, FNV_SEED);
		r.lit = gbuc_lcd_lit_pixels(gbuc_board_lcd(b));
		r.ee = fnv1a(b->ctx.eeprom, GBUC_EEPROM_SIZE, FNV_SEED);
		gbuc_audio_frame(a, c0, GBUC_CYCLES_PER_FRAME, p->sbuf,
			GBUC_AUDIO_SAMPLES_PER_FRAME, p->audio, p->vol);
		for (k = 0u; k < GBUC_AUDIO_SAMPLES_PER_FRAME; k++)
			sq += (uint64_t)((int64_t)p->sbuf[k] * (int64_t)p->sbuf[k]);
		r.rms = (int)llround(sqrt((double)sq / (double)GBUC_AUDIO_SAMPLES_PER_FRAME));
		r.pc = (uint16_t)(b->ctx.pc % GBUC_FLASH_WORDS);
		r.halted = b->ctx.halted ? 1 : 0;

		fbhash = fnv1a(&r.fb, sizeof(r.fb), fbhash);
		sq_all += sq;
		samples_all += GBUC_AUDIO_SAMPLES_PER_FRAME;
		if (r.halted)
			out->halts++;
		if (p->recs)
			p->recs[f] = r;
		if (p->art && f == p->art_frame)
			memcpy(p->art, p->fb, sizeof(p->fb[0]) * FB_PIXELS);
		if (p->print_frames) {
			char line[SM_LINE_MAX];

			fmt_rec(&r, line, sizeof(line));
			printf("F %s\n", line);
		}
	}
	t1 = (double)clock() / (double)CLOCKS_PER_SEC;

	out->fbhash = fbhash;
	out->last_fb = frames ? p->recs[0].fb : 0u;
	out->last_ee = frames ? p->recs[0].ee : 0u;
	if (frames && p->recs) {
		out->last_fb = p->recs[frames - 1u].fb;
		out->last_ee = p->recs[frames - 1u].ee;
	}
	out->rms_all = (int)llround(sqrt((double)sq_all / (double)(samples_all ? samples_all : 1u)));
	out->cycles = (unsigned long long)gbuc_board_cycles_ran(p->b);
	out->frames_run = (unsigned)p->b->frames_ran;
	out->secs = t1 - t0;
}
static void fmt_summary(const char *tag, const struct runout *o, char *out, size_t n)
{
	snprintf(out, n, "%s frames=%u fnv1a=%08X fbhash=%08X eeprom=%08X audio_rms=%d "
		"cycles=%llu halts=%llu",
		tag, o->frames_run, (unsigned)o->last_fb, (unsigned)o->fbhash, (unsigned)o->last_ee,
		o->rms_all, o->cycles, o->halts);
}

/* ------------------------------------------------- golden file, parsed per tag */
struct gold {
	char *text;
	unsigned n;
	struct rec rec[FRAME_MAX];
	char summary[SM_LINE_MAX];
	char knobs[KNOBS_MAX];
};

/* The `@<tag>` block (per-frame lines) and the `<tag> ` summary line. Comment lines
 * are ignored, except the knob census line `# K ...`. */
static int golden_load(const char *path, const char *tag, struct gold *g)
{
	size_t len = 0;
	char *text, *line, *save = NULL;
	int in_block = 0, found = 0;

	memset(g, 0, sizeof(*g));
	text = read_file(path, &len);
	if (!text) {
		fprintf(stderr, "cannot read golden file %s\n", path);
		return -1;
	}
	g->text = text;

	line = strtok_r(text, "\n", &save);
	while (line) {
		if (!strncmp(line, "# K ", 4)) {
			snprintf(g->knobs, sizeof(g->knobs), "%s", line + 2);
		} else if (line[0] == '@') {
			in_block = (strcmp(line + 1, tag) == 0);
			if (in_block)
				found = 1;
		} else if (in_block && line[0] != '#') {
			if (g->n < FRAME_MAX) {
				if (parse_rec(line, &g->rec[g->n]) == 0)
					g->n++;
			} else
				break;
		} else if (!strncmp(line, tag, strlen(tag)) && line[strlen(tag)] == ' ') {
			snprintf(g->summary, sizeof(g->summary), "%s", line);
		}
		line = strtok_r(NULL, "\n", &save);
	}
	if (!found) {
		fprintf(stderr, "golden file %s has no @%s block\n", path, tag);
		return -1;
	}
	return 0;
}

/* The picture of one frame as text: the eyeball artifact plan.md §10.1 requires
 * before a snapshot may be frozen. A lit segment composes to pixel 0x0000 (§6.4: a
 * lit segment is black, the background is the white level), so '#' is a segment. */
static int write_art(const char *path, const uint16_t *fb, const char *tag,
	unsigned frame, int white, unsigned lit)
{
	FILE *f = fopen(path, "w");
	int row, col;

	if (!f) {
		fprintf(stderr, "cannot write art file %s\n", path);
		return -1;
	}
	fprintf(f, "# %s frame %u — composed 0RGB1555, white level %d per channel, lit=%u\n",
		tag, frame, white, lit);
	fprintf(f, "# '#' = lit segment (pixel 0x0000), '.' = background. 84x48.\n");
	for (row = 0; row < GBUC_LCD_H; row++) {
		fputc('#', f);
		for (col = 0; col < GBUC_LCD_W; col++)
			fputc(fb[row * GBUC_LCD_W + col] ? '.' : '#', f);
		fputc('#', f);
		fputc('\n', f);
	}
	fclose(f);
	return 0;
}

/* --------------------------------------------------- --selftest (checks A, B, C) */
static int selftest(struct pass *p, struct rec *recs, uint16_t *fb_art)
{
	static const struct { int key; int pad; const char *name; } map[GBUC_KEY_COUNT] = {
		{ GBUC_KEY_UP,    GBUC_PAD_UP,    "UP" },
		{ GBUC_KEY_DOWN,  GBUC_PAD_DOWN,  "DOWN" },
		{ GBUC_KEY_LEFT,  GBUC_PAD_LEFT,  "LEFT" },
		{ GBUC_KEY_RIGHT, GBUC_PAD_RIGHT, "RIGHT" },
		{ GBUC_KEY_A,     GBUC_PAD_A,     "A" },
		{ GBUC_KEY_B,     GBUC_PAD_B,     "B" },
		{ GBUC_KEY_C,     GBUC_PAD_X,     "C" },
	};
	static struct gbuc_board b1, b2;
	struct press held[PRESS_MAX], none[PRESS_MAX], house[PRESS_MAX];
	struct runout a, bb, c, d;
	struct gbuc_keys keys;
	unsigned i;
	int ok = 1;
	const unsigned n = 40u;

	p->b = &b1;
	p->art = fb_art;
	p->art_frame = n - 1u;
	p->recs = recs;
	p->print_frames = 0;

	/* A: the joypad bit -> Gamebuino key map, every key, through the real mapping. */
	printf("A key map (joypad bit -> Gamebuino key -> port/pin bit):\n");
	for (i = 0u; i < (unsigned)GBUC_KEY_COUNT; i++) {
		uint64_t bit = 1ull << (unsigned)map[i].pad;

		gbuc_keys_update(&keys, (uint32_t)bit, 0, 0);
		printf("  %s: pad bit %d -> pressed=%d  port %d bit %d  mask 0x%02X\n",
			map[i].name, map[i].pad, gbuc_keys_pressed(&keys, map[i].key),
			gbuc_key_port(map[i].key), gbuc_key_bit(map[i].key),
			gbuc_key_mask(gbuc_key_port(map[i].key)));
		if (!gbuc_keys_pressed(&keys, map[i].key))
			ok = 0;
	}
	/* The footprint the map must land on is the one plan.md §2/§6.9 freezes: PB0/PB1,
	 * PC3, PD2/PD4/PD6/PD7 — i.e. the port masks 0x03, 0x08, 0xD4. */
	if (gbuc_key_mask(GBUC_PORT_B) == 0x03u && gbuc_key_mask(GBUC_PORT_C) == 0x08u
		&& gbuc_key_mask(GBUC_PORT_D) == 0xD4u)
		printf("    ok: all %d keys map, port masks B=0x%02X C=0x%02X D=0x%02X "
			"(plan.md §2/§6.9 footprint)\n", (int)GBUC_KEY_COUNT,
			gbuc_key_mask(GBUC_PORT_B), gbuc_key_mask(GBUC_PORT_C), gbuc_key_mask(GBUC_PORT_D));
	else {
		printf("  FAIL: port masks B=0x%02X C=0x%02X D=0x%02X are not the §6.9 footprint\n",
			gbuc_key_mask(GBUC_PORT_B), gbuc_key_mask(GBUC_PORT_C), gbuc_key_mask(GBUC_PORT_D));
		ok = 0;
	}

	/* B: input IS visible. Same title, same frame count, twice: A held from frame 2,
	 * then nothing pressed. A harness whose input plumbing is broken gives the same
	 * hashes on both arms — the shape AGENTS names "silent input is not proof". */
	memset(held, 0, sizeof(held));
	memset(none, 0, sizeof(none));
	held[0].frame = 2u;
	held[0].bits = 1u << GBUC_PAD_A;
	arm(held, 1u);
	run_pass(p, n, &a);
	arm(none, 0u);
	p->b = &b2;
	run_pass(p, n, &bb);
	printf("B input visible: A held from frame 2 -> fbhash=%08X eeprom=%08X rms=%d | "
		"no press -> fbhash=%08X eeprom=%08X rms=%d\n",
		(unsigned)a.fbhash, (unsigned)a.last_ee, a.rms_all,
		(unsigned)bb.fbhash, (unsigned)bb.last_ee, bb.rms_all);
	/* "Input is live" means the script shows up SOMEWHERE the harness hashes. A title
	 * that answers a key press with sound and not with pixels (sndfx.ino.hex) is a real
	 * Gamebuino behaviour, so the panel hash alone would be a false alarm: the audio
	 * column is the second half of the proof, and a silent harness fails both. */
	if (a.fbhash != bb.fbhash || a.rms_all != bb.rms_all)
		printf("    ok: the press shows on %s%s%s\n",
			a.fbhash != bb.fbhash ? "the panel" : "",
			a.fbhash != bb.fbhash && a.rms_all != bb.rms_all ? " and " : "",
			a.rms_all != bb.rms_all ? "the audio" : "");
	else {
		printf("  FAIL: the press changed nothing — the harness's input is not live\n");
		ok = 0;
	}

	/* C: the same script twice, byte for byte. */
	memset(house, 0, sizeof(house));
	house[0].frame = 30u;
	house[0].bits = 1u << GBUC_PAD_A;
	house[1].frame = 42u;
	house[1].bits = 0u;
	arm(house, 2u);
	p->b = &b1;
	run_pass(p, n, &c);
	{
		struct rec *recs_b = malloc(sizeof(*recs_b) * FRAME_MAX);
		struct pass pb = *p;
		unsigned j, diff = 0u;

		if (!recs_b)
			return 1;
		pb.b = &b2;
		pb.recs = recs_b;
		run_pass(&pb, n, &d);
		for (j = 0u; j < n; j++)
			if (memcmp(&p->recs[j], &recs_b[j], sizeof(struct rec)))
				diff++;
		free(recs_b);
		printf("C determinism: run1 fbhash=%08X last_fb=%08X ee=%08X rms=%d cycles=%llu | "
			"run2 fbhash=%08X last_fb=%08X ee=%08X rms=%d cycles=%llu (per-frame records "
			"differing: %u)\n",
			(unsigned)c.fbhash, (unsigned)c.last_fb, (unsigned)c.last_ee, c.rms_all, c.cycles,
			(unsigned)d.fbhash, (unsigned)d.last_fb, (unsigned)d.last_ee, d.rms_all, d.cycles, diff);
		if (c.fbhash == d.fbhash && c.last_fb == d.last_fb && c.last_ee == d.last_ee
			&& c.rms_all == d.rms_all && c.cycles == d.cycles && diff == 0u)
			printf("    ok: two runs of the same script are identical\n");
		else {
			printf("  FAIL: the same script gave two different runs\n");
			ok = 0;
		}
	}
	return ok ? 0 : 1;
}

int main(int argc, char **argv)
{
	static struct gbuc_board board;
	static struct gold gold;
	static struct rec recs[FRAME_MAX];
	static uint16_t fb[FB_PIXELS];
	static uint16_t fb_art[FB_PIXELS];
	static int16_t sbuf[GBUC_AUDIO_SAMPLES_PER_FRAME];
	static struct pass p;
	char summary[SM_LINE_MAX];
	char tag[128];
	char golden_path[512];
	char art_file[512];
	const char *hex_path;
	char *text;
	uint8_t *image;
	size_t len = 0;
	struct ihex_stats st;
	struct runout out;
	unsigned frames = 600u;
	unsigned i;
	unsigned frames_out = 1u, perf_out = 1u, vol, audio_on;
	unsigned art_frame = 0u, art_set = 0u;
	int have_golden = 0, want_selftest = 0, frames_seen = 0;
	int white;

	gbuc_options_set_defaults();   /* code defaults: audio on, vol 100 (§12 OD-15), ramp normal */
	vol = (unsigned)gbuc_opt.audio_volume;
	audio_on = (unsigned)gbuc_opt.audio_enabled;
	tag[0] = 0;
	golden_path[0] = 0;
	art_file[0] = 0;

	hex_path = (argc > 1) ? argv[1] : NULL;
	if (!hex_path) {
		fprintf(stderr, "usage: smoke game.hex [frames] [frame=pressbits...] "
			"[--golden=file] [--selftest] [--tag=name] [--artfile=path] [--artframe=n] "
			"[--vol=n] [--audio=0] [--frames-out=0]\n");
		return 2;
	}
	if (argc > 2)
		frames = 0u;   /* the first non-flag argument after argv[1] is the frame count */
	snprintf(tag, sizeof(tag), "%s", basename_of(hex_path));
	for (i = 2u; i < (unsigned)argc; i++) {
		char *eq = strchr(argv[i], '=');

		if (argv[i][0] == '-' && argv[i][1] == '-') {
			if (!strcmp(argv[i], "--selftest")) {
				want_selftest = 1;
				continue;
			}
			if (!strncmp(argv[i], "--golden=", 9)) {
				snprintf(golden_path, sizeof(golden_path), "%s", argv[i] + 9);
				have_golden = 1;
				continue;
			}
			if (!strncmp(argv[i], "--tag=", 6)) {
				snprintf(tag, sizeof(tag), "%s", argv[i] + 6);
				continue;
			}
			if (!strncmp(argv[i], "--artfile=", 10)) {
				snprintf(art_file, sizeof(art_file), "%s", argv[i] + 10);
				continue;
			}
			if (!strncmp(argv[i], "--artframe=", 11)) {
				art_frame = (unsigned)atoi(argv[i] + 11);
				art_set = 1u;
				continue;
			}
			if (!strncmp(argv[i], "--frames-out=", 13)) {
				frames_out = atoi(argv[i] + 13) ? 1u : 0u;
				continue;
			}
			if (!strncmp(argv[i], "--perf-out=", 11)) {
				perf_out = atoi(argv[i] + 11) ? 1u : 0u;
				continue;
			}
			if (!strncmp(argv[i], "--vol=", 6)) {
				vol = (unsigned)atoi(argv[i] + 6);
				gbuc_opt.audio_volume = (int)vol;
				continue;
			}
			if (!strncmp(argv[i], "--audio=", 8)) {
				audio_on = (unsigned)(atoi(argv[i] + 8) ? 1 : 0);
				gbuc_opt.audio_enabled = (int)audio_on;
				continue;
			}
			if (!strncmp(argv[i], "--settings=", 11)) {
				if (!strcmp(argv[i] + 11, "defaults"))
					g_settings_page = 1;
				else if (!strcmp(argv[i] + 11, "erased"))
					g_settings_page = 0;
				else {
					fprintf(stderr, "--settings= wants defaults or erased\n");
					return 2;
				}
				continue;
			}
			fprintf(stderr, "unknown flag %s\n", argv[i]);
			return 2;
		}
		if (!frames_seen) {
			frames = (unsigned)atoi(argv[i]);
			frames_seen = 1;
			continue;
		}
		if (!eq) {
			fprintf(stderr, "bad argument %s (want frame=pressbits or a --flag)\n", argv[i]);
			return 2;
		}
		add_press((unsigned)atoi(argv[i]), (uint64_t)strtoul(eq + 1, NULL, 0));
	}
	if (frames == 0u)
		frames = 600u;
	if (frames > FRAME_MAX) {
		fprintf(stderr, "frames=%u above the harness bound %u\n", frames, FRAME_MAX);
		return 2;
	}
	if (n_presses == 0u) {            /* the fixed script of plan.md §10.1 */
		add_press(30u, 1u << GBUC_PAD_A);
		add_press(42u, 0u);
	}
	if (!art_set)
		art_frame = frames - 1u;
	arm(presses, n_presses);

	{
		unsigned k;

		script[0] = 0;
		for (k = 0u; k < n_presses; k++)
			snprintf(script + strlen(script), sizeof(script) - strlen(script),
				"%s%u=0x%llX", k ? " " : "", presses[k].frame,
				(unsigned long long)presses[k].bits);
	}

	text = read_file(hex_path, &len);
	if (!text) {
		fprintf(stderr, "cannot read %s\n", hex_path);
		return 2;
	}
	image = malloc(GBUC_FLASH_SIZE);
	if (!image) {
		fprintf(stderr, "out of memory\n");
		return 2;
	}
	if (ihex_load(text, len, image, GBUC_FLASH_SIZE, &st) != 0) {
		fprintf(stderr, "load failed: %s\n", st.error);
		return 2;
	}

	knob_census(knobs, sizeof(knobs));
	printf("%s\n", knobs);
	printf("L %s records=%u bytes=%u 0x%04X..0x%04X crc32=%08X\n", tag,
		st.data_records, st.bytes_written, st.min_addr, st.max_addr, (unsigned)st.crc32);

	/* The input plumbing, described before it is used: the key bytes the script
	 * publishes, from the same gbuc_keys_update() the frame loop calls. */
	{
		struct gbuc_keys keys;

		gbuc_keys_update(&keys, (uint32_t)pad_at(presses[0].frame), 0, 0);
		snprintf(keys_desc, sizeof(keys_desc), "B=%02X C=%02X D=%02X",
			keys.pressed[GBUC_PORT_B], keys.pressed[GBUC_PORT_C], keys.pressed[GBUC_PORT_D]);
	}
	printf("S %s frames=%u script=\"%s\" white=%d vol=%u audio=%d keys=%s\n", tag, frames,
		script, gbuc_options_white_level(), vol, audio_on, keys_desc);

	p.b = &board;
	p.image = image;
	p.fb = fb;
	p.sbuf = sbuf;
	p.recs = recs;
	p.art = fb_art;
	p.art_frame = art_frame;
	p.print_frames = (int)frames_out;
	p.vol = vol;
	p.audio = (int)audio_on;
	white = gbuc_options_white_level();

	if (want_selftest)
		return selftest(&p, recs, fb_art);

	arm(presses, n_presses);
	run_pass(&p, frames, &out);

	if (art_file[0])
		(void)write_art(art_file, fb_art, tag, art_frame, white,
			frames ? recs[art_frame].lit : 0u);

	{
		double cps = out.secs > 0.0 ? (double)out.cycles / out.secs : 0.0;

		if (!perf_out)
			;   /* the P line carries a wall clock: suppress it for a byte-for-byte diff */
		else
			printf("P %s cycles=%llu cycles_per_s=%.0f speed%%=%.1f frames=%u stalls=%llu\n",
				tag, out.cycles, cps, cps * 100.0 / 16000000.0, out.frames_run,
				(unsigned long long)board.stalls);
	}

	fmt_summary(tag, &out, summary, sizeof(summary));
	printf("%s\n", summary);

	if (have_golden) {
		char want[SM_LINE_MAX], got[SM_LINE_MAX];
		unsigned diffs = 0u, first_diff = 0u;
		int bad = 0;

		if (golden_load(golden_path, tag, &gold) != 0)
			return 2;
		if (gold.knobs[0] && strcmp(gold.knobs, knobs) != 0)
			printf("WARN knobs differ (golden frozen with):\n  %s\n  ours:\n  %s\n",
				gold.knobs, knobs);
		if (gold.n != frames) {
			printf("DIFF frame index 0: golden has %u frames for %s, this run ran %u\n",
				gold.n, tag, frames);
			bad = 1;
		}
		for (i = 0u; i < frames && i < gold.n; i++) {
			fmt_rec(&recs[i], got, sizeof(got));
			fmt_rec(&gold.rec[i], want, sizeof(want));
			if (strcmp(want, got) != 0) {
				if (diffs < 8u)
					printf("DIFF frame %u:\n  golden: %s\n  ours:   %s\n",
						recs[i].f, want, got);
				if (!diffs)
					first_diff = recs[i].f;
				diffs++;
			}
		}
		if (gold.summary[0] && strcmp(gold.summary, summary) != 0) {
			printf("DIFF summary:\n  golden: %s\n  ours:   %s\n", gold.summary, summary);
			bad = 1;
		}
		if (diffs) {
			printf("MISMATCH %s: %u frame(s) differ, first diff frame index %u\n",
				tag, diffs, first_diff);
			bad = 1;
		}
		if (!bad)
			printf("ok: %s matches %s (%u frames compared, no diff frame)\n",
				tag, golden_path, frames);
		return bad ? 1 : 0;
	}
	return 0;
}
