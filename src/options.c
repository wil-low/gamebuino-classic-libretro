/* GBUC — core options implementation (plan.md §6.10)
 *
 * MIT — Gamebuino Classic (GBUC) libretro core, Copyright (c) 2026 Andrii Ivushkin.
 * See LICENSE, NOTICE, THIRD-PARTY.md.
 */
#include "options.h"
#include "audio.h"   /* GBUC_AUDIO_ENABLED / GBUC_AUDIO_VOLUME, plan.md §12 OD-15 */
#include "ctx.h"      /* GBUC_STEP_BATCH, the compiled default of gbuc_step_batch */
#include "sd.h"       /* GBUC_SD_ENABLED, the compiled default of gbuc_sd_enabled (P4b) */
#include "log.h"

#include <stdio.h>
#include <string.h>

gbuc_options gbuc_opt;

/* GBUC_NOPTS = the option count; every table below is sized GBUC_NOPTS + 1 so the
 * last entry is the terminator each wire format needs (v2/v1: a zeroed definition,
 * v0: a zeroed retro_variable). Adding an option = GBUC_NOPTS + 1 + one set_opt().
 *
 * 2 = the §6.10 table as shipped. The axes that used to sit here were taken out of the
 * menu by the owner's rulings (OD-14/OD-15 on 2026-11-30, OD-17/OD-18 on the host's 2026-11-28)
 * and live in the code as their measured defaults:
 *   - gbuc_lcd_gray_blend, gbuc_rng_seed (plan.md §12 **OD-17**, owner's ruling of
 *     2026-11-28): a 1-bit panel has no gray to blend — the library already makes its
 *     4-shade appearance by fast black/white dithering, so the blend depth is a code
 *     constant (3, inert: no consumer in src/, the §6.4 temporal blend is the M2 unit)
 *     and the RNG is seeded `random` in code. gbuc_options_read() asks for neither key.
 *   - gbuc_audio_dcblock, gbuc_audio_pace, gbuc_loader (plan.md §12 **OD-14**):
 *     GBUC_AUDIO_DCBLOCK=1 (src/audio.h), the pacing-less delivery contract
 *     (src/libretro.c, plan2-port D28 shipped `off`) and GBUC_LOADER_SHIM=1
 *     (src/board.h, plan.md §12 OD-10/OD-11);
 *   - gbuc_audio_enabled, gbuc_audio_volume (plan.md §12 **OD-15**): GBUC_AUDIO_ENABLED=1
 *     and GBUC_AUDIO_VOLUME=100 (src/audio.h), seeded into gbuc_opt by set_defaults() and
 *     never read from the frontend again.
 * Each stays a build-time knob (`make EXTRA_CFLAGS=-DGBUC_AUDIO_DCBLOCK=0`,
 * `-DGBUC_LOADER_SHIM=0`, `-DGBUC_AUDIO_VOLUME=80`), not a menu item.
 *
 * gbuc_step_batch left the menu on the owner's ruling of 2026-11-28 (plan.md §12 **OD-18**,
 * after the curve of §12 OD-9 (b) was measured): the machine now runs **GBUC_STEP_BATCH = 16**
 * (src/ctx.h) — the smallest value the measured device anchors put over plan.md §10.2's
 * 16 M cycles/s — so there is nothing left for the player to pick, and the speed axis is
 * monotone in n with its measured plateau at 32/64. gbuc_opt.step_batch keeps its field, is
 * seeded from GBUC_STEP_BATCH and is never read from the frontend; the A/B stays
 * `make EXTRA_CFLAGS=-DGBUC_STEP_BATCH=<n>` (object tree wiped) and tests/probe_batchspeed.
 * History of the count: 8 (2026-11-26) -> 7 (OD-14, 2026-11-30) -> 5 (OD-15, same day) ->
 * 3 (OD-17, 2026-11-28) -> 2 (OD-18, same host day). */
#define GBUC_NOPTS 3
#define GBUC_NSTR(x) #x
#define GBUC_N(x) GBUC_NSTR(x)

static struct retro_core_option_v2_definition defs[GBUC_NOPTS + 1];

/* categories must NOT be NULL. minarch.elf (tg5040, .system/tg5040/bin/minarch.elf,
 * OptionList_v2_init @0x464040) dereferences it unconditionally at function entry:
 *
 *   464064: ldp x22, x0, [x19]   ; x22 = v2->categories, x0 = v2->definitions
 *   46406c: ldr x0, [x22]        ; categories[0].key  <- no NULL test on x22
 *
 * so `categories = NULL` (what an earlier cut of this file sent) is a SIGSEGV in the
 * frontend, one instruction after its own "OptionList_v2_init" log line - which is
 * exactly the device symptom (every ROM: black screen, back to the game list, shell
 * reports "Segmentation fault"). RetroArch tolerates NULL, minarch does not; the
 * encoding minarch supports for "no categories" is a NON-NULL array whose first key
 * is NULL (its +0x448 path: categories[0].key == NULL -> zero categories, options kept).
 * The shipping ZXS core sends exactly that (core_option_categories[] in
 * /home/willow/prj/nextui/zxspectrum/build/src/fuse-libretro/src/libretro.c:582).
 * One zeroed entry is therefore both the RetroArch and the minarch encoding. */
static struct retro_core_option_v2_category cats[1];
static struct retro_core_options_v2 options_v2;

/* The same options in the two older wire formats, so the register handshake
 * works on every frontend. The API-version call decides which one is sent:
 *   version >= 2 -> RETRO_ENVIRONMENT_SET_CORE_OPTIONS_V2 (67) with options_v2
 *   version == 1 -> RETRO_ENVIRONMENT_SET_CORE_OPTIONS    (53) with defs_v1[]
 *   version == 0 -> RETRO_ENVIRONMENT_SET_VARIABLES       (16) with vars[]
 * Passing a v2 struct to 53 (as an earlier cut of this file did) is not a
 * version mismatch the frontend can detect: 53 reads a retro_core_option_
 * definition[] and our v2 struct begins with `categories`, which we set to NULL,
 * so the frontend sees key == NULL at element 0 and registers ZERO options
 * ("This core has no options" in minarch) while the env call still returns true.
 * The env handler in tests/hostview used to read a v2 struct in the v1 case for
 * exactly this reason, which is why the host harness never caught it. */
static struct retro_core_option_definition defs_v1[GBUC_NOPTS + 1];
static struct retro_variable vars[GBUC_NOPTS + 1];
static char var_str[GBUC_NOPTS + 1][256];
static int registered;

static void build_legacy_tables(void);

static void set_opt(int idx, const char *key, const char *desc, const char *info,
    const char *v0, const char *v1, const char *v2, const char *v3,
    const char *v4, const char *def)
{
	const char *all[5] = { v0, v1, v2, v3, v4 };
	unsigned i;

	if (idx < 0 || idx >= GBUC_NOPTS)
		return;   /* never reached: every call site is inside the table */

	memset(&defs[idx], 0, sizeof(defs[idx]));
	defs[idx].key = key;
	defs[idx].desc = desc;
	defs[idx].desc_categorized = desc;
	defs[idx].info = info;
	defs[idx].info_categorized = info;
	defs[idx].default_value = def;
	for (i = 0; i < 5; i++)
		defs[idx].values[i].value = all[i];
	/* values[] is zero-filled: the { NULL, NULL } terminator is in place. */
}

static void build_defs(void)
{
	memset(defs, 0, sizeof(defs));

	set_opt(0, "gbuc_lcd_contrast_ramp", "LCD Contrast",
		"White level of lit pixels, matching the panel's VOP contrast.",
		"Low", "Normal", "High", NULL, NULL, "Low");

	set_opt(1, "gbuc_logging", "Debug Logging",
		"Write verbose lines to the log file ($LOGS_PATH/GBUC.txt).",
		"On", "Off", NULL, NULL, NULL, "Off");

	/* The READ-ONLY SD card (plan.md §6.7 + plan2-port §4 P4b, doc/sdcard.md): the card
	 * model answers the SPI commands of a guest that drives PB2 CS, reading 512-byte
	 * blocks out of $SAVES_PATH/GBUC/SDCARD.IMG (the shared-image shape doc/sdcard.md
	 * settled: one card per machine, not a folder, not per-ROM). It has NO write path —
	 * plan.md §2's "no SD writes" — so this row can never touch a file. It stays a menu
	 * row because its answer is NOT settled by measurement: no shipped title is known to
	 * drive CS active (doc/sdcard.md: five titles + the three OS apps, all active=no), so
	 * "does a read-only card help a real title?" is the question the device A/B answers.
	 * Count history: 8 -> 7 (OD-14) -> 5 (OD-15) -> 3 (OD-17) -> 2 (OD-18) -> 3 (P4b). */
	set_opt(2, "gbuc_sd_enabled", "SD Card (Read-Only)",
		"Answer SD commands from $SAVES_PATH/GBUC/SDCARD.IMG. Reads only - the core never writes the image.",
		"On", "Off", NULL, NULL, NULL, "On");

	/* No third row: gbuc_step_batch left the menu on the owner's ruling of 2026-11-28
	 * (plan.md §12 **OD-18**). The machine runs GBUC_STEP_BATCH = 16 (src/ctx.h), the A/B is a
	 * build knob, and gbuc_options_read() never asks for the key — see the GBUC_NOPTS comment
	 * at the top of this file. */

	build_legacy_tables();
}

/* defs[] (v2) is the single source of truth; these two are derived from it so a
 * new option is written once. v0 string format, per libretro.h's retro_variable:
 * "<title> ; <default>|<rest...>", first value = default, so the default moves
 * to the front and the rest keep their menu order. */
static void build_legacy_tables(void)
{
	int i, k;

	for (i = 0; i < GBUC_NOPTS; i++) {
		size_t n;

		memset(&defs_v1[i], 0, sizeof(defs_v1[i]));
		defs_v1[i].key           = defs[i].key;
		defs_v1[i].desc          = defs[i].desc;
		defs_v1[i].info          = defs[i].info;
		defs_v1[i].default_value = defs[i].default_value;
		for (k = 0; k < RETRO_NUM_CORE_OPTION_VALUES_MAX && defs[i].values[k].value; k++)
			defs_v1[i].values[k].value = defs[i].values[k].value;

		n = (size_t)snprintf(var_str[i], sizeof(var_str[i]), "%s ; %s",
			defs[i].desc, defs[i].default_value);
		for (k = 0; k < RETRO_NUM_CORE_OPTION_VALUES_MAX && defs[i].values[k].value; k++) {
			if (strcmp(defs[i].values[k].value, defs[i].default_value) == 0)
				continue;
			snprintf(var_str[i] + n, sizeof(var_str[i]) - n, "|%s",
				defs[i].values[k].value);
			n = strlen(var_str[i]);
		}
		vars[i].key   = defs[i].key;
		vars[i].value = var_str[i];
	}

	/* Terminators: v1 ends on a zeroed definition (all fields zero, so key and
	 * values[0].value are both NULL), v0 ends on a zeroed retro_variable. */
	memset(&defs_v1[GBUC_NOPTS], 0, sizeof(defs_v1[GBUC_NOPTS]));
	memset(&vars[GBUC_NOPTS], 0, sizeof(vars[GBUC_NOPTS]));
}

void gbuc_options_set_defaults(void)
{
	/* Not menu options any more (plan.md §12 OD-15): the audio pair IS a code default,
	 * seeded from src/audio.h so a knobbed build shows its knob. */
	gbuc_opt.audio_enabled = GBUC_AUDIO_ENABLED;
	gbuc_opt.audio_volume  = GBUC_AUDIO_VOLUME;
	/* Not menu options any more (plan.md §12 **OD-17**): the blend depth and the RNG mode
	 * are code defaults, seeded here and never read from the frontend. gray_blend is 3 as
	 * §6.10 records it, and it is INERT today — no consumer in src/ (src/lcd.c renders the
	 * panel 1-bit), because the §6.4 temporal blend is the unshipped M2 unit. rng_mode is
	 * `random` (1): the real console seeds from ADC noise, so a fixed sequence was never
	 * the console's behaviour. */
	gbuc_opt.gray_blend    = 3;
	gbuc_opt.contrast_ramp = 1; /* normal */
	gbuc_opt.rng_mode      = 1; /* random  */
	gbuc_opt.logging       = 0;
	/* The read-only card switch (plan.md §6.7 + plan2-port §4 P4b): seeded from
	 * src/sd.h so a knobbed build (-DGBUC_SD_ENABLED=0) shows its knob; the menu row can
	 * move it, and gbuc_sd_set_enabled() is the machine-side answer. */
	gbuc_opt.sd_enabled    = GBUC_SD_ENABLED;
	/* Not a menu option any more (plan.md §12 **OD-18**, owner's ruling 2026-11-28: "make 16
	 * as define in code, remove Step batch emulator option"): seeded from src/ctx.h so a
	 * knobbed build (-DGBUC_STEP_BATCH=<n>) shows its knob, and never read from the frontend. */
	gbuc_opt.step_batch    = GBUC_STEP_BATCH;
	gbuc_log_set_verbose(0);
}

void gbuc_options_register(retro_environment_t env)
{
	unsigned ver = 0;

	if (registered)
		return;

	build_defs();
	memset(cats, 0, sizeof(cats));      /* { NULL, NULL, NULL } = "no categories" */
	options_v2.categories = cats;       /* never NULL: see the cats[] comment above */
	options_v2.definitions = defs;
	registered = 1;

	if (!env) {
		LOGW("no environment callback; using defaults");
		return;
	}

	/* Ask before sending: the answer selects the wire format. A frontend that
	 * does not implement the version query answers 0 and takes the v0 path. */
	env(RETRO_ENVIRONMENT_GET_CORE_OPTIONS_VERSION, &ver);

	/* Logged BEFORE each registration call, and flushed (src/log.c mirrors every line
	 * to stderr, which launch.sh redirects into $LOGS_PATH/GBUC.txt): if the frontend
	 * dies inside one of these calls, the call it died in is the last line in the file. */
	if (ver >= 2) {
		LOGI("core options: calling SET_CORE_OPTIONS_V2 (version %u, " GBUC_N(GBUC_NOPTS) " options, "
			"categories=%p [key=%s] definitions=%p [key=%s])", ver,
			(void *)options_v2.categories,
			cats[0].key ? cats[0].key : "NULL",
			(void *)options_v2.definitions,
			defs[0].key ? defs[0].key : "NULL");
		if (env(RETRO_ENVIRONMENT_SET_CORE_OPTIONS_V2, &options_v2)) {
			LOGI("core options registered: SET_CORE_OPTIONS_V2 (version %u), " GBUC_N(GBUC_NOPTS) " options", ver);
			return;
		}
		LOGW("core options: SET_CORE_OPTIONS_V2 refused by the frontend");
	}
	if (ver >= 1) {
		LOGI("core options: calling SET_CORE_OPTIONS (version %u, " GBUC_N(GBUC_NOPTS) " options)", ver);
		if (env(RETRO_ENVIRONMENT_SET_CORE_OPTIONS, defs_v1)) {
			LOGI("core options registered: SET_CORE_OPTIONS (version %u), " GBUC_N(GBUC_NOPTS) " options", ver);
			return;
		}
		LOGW("core options: SET_CORE_OPTIONS (v1 array) refused by the frontend");
	}
	LOGI("core options: calling SET_VARIABLES (version %u, " GBUC_N(GBUC_NOPTS) " options)", ver);
	if (env(RETRO_ENVIRONMENT_SET_VARIABLES, (void *)vars)) {
		LOGI("core options registered: SET_VARIABLES (version %u), " GBUC_N(GBUC_NOPTS) " options", ver);
		return;
	}
	LOGW("frontend accepted no core options API (version %u); using defaults", ver);
}

/* Returns the INDEX of the selected value in vals[] (menu order), or fallback.
 * Callers that store a number with a different meaning than the menu index
 * (the two "enabled/disabled" toggles) map it explicitly below. */
static int read_str(retro_environment_t env, const char *key, const char *const *vals,
	int nvals, int fallback)
{
	struct retro_variable v;
	int i;

	v.key = key;
	v.value = NULL;
	if (!env || !env(RETRO_ENVIRONMENT_GET_VARIABLE, &v) || !v.value)
		return fallback;
	for (i = 0; i < nvals; i++)
		if (strcmp(v.value, vals[i]) == 0)
			return i;
	return fallback;
}

bool gbuc_options_read(retro_environment_t env)
{
	static const char *const on_off[2] = { "On", "Off" };
	static const char *const ramp[3]       = { "Low", "Normal", "High" };
	gbuc_options prev = gbuc_opt;
	int n;

	/* plan.md §12 **OD-15**: no audio GET_VARIABLE here. gbuc_opt.audio_enabled /
	 * audio_volume keep whatever gbuc_options_set_defaults() seeded from
	 * GBUC_AUDIO_ENABLED / GBUC_AUDIO_VOLUME, so a menu change never touches them and
	 * gbuc_options_read() never reports a spurious change on the audio axis.
	 *
	 * plan.md §12 **OD-17** (owner, 2026-11-28: the LCD option shows no difference — a
	 * monochrome panel simulates gray by fast black/white switching, so there is nothing
	 * for the player to pick; the RNG seed line goes with it, `random` stays in code):
	 * no GET_VARIABLE for gbuc_lcd_gray_blend or gbuc_rng_seed either. gbuc_opt.gray_blend
	 * and gbuc_opt.rng_mode keep what gbuc_options_set_defaults() seeded, so a stale
	 * minarch.cfg entry for a removed key cannot move the machine.
	 *
	 * plan.md §12 **OD-18** (owner, 2026-11-28: "make 16 as define in code, remove Step batch
	 * emulator option"): no GET_VARIABLE for gbuc_step_batch either. gbuc_opt.step_batch keeps
	 * the value gbuc_options_set_defaults() seeded from GBUC_STEP_BATCH (= 16), the same rule as
	 * the two axes above, so a stale minarch.cfg "Step batch" line cannot move the machine. */

	/* "enabled" is index 0 and "disabled" index 1: the boolean is the INVERSE of
	 * the menu index, so map it (logging default = disabled = 0). The host preview
	 * harness (tests/hostview) caught this. */
	gbuc_opt.contrast_ramp = read_str(env, "gbuc_lcd_contrast_ramp", ramp, 3, 1);
	n = read_str(env, "gbuc_logging", on_off, 2, 1);
	gbuc_opt.logging       = (n == 0) ? 1 : 0;
	/* The read-only card row (plan2-port §4 P4b): "On" is index 0, so the boolean is the
	 * menu index directly (the logging toggle above is the inverse shape). */
	n = read_str(env, "gbuc_sd_enabled", on_off, 2, GBUC_SD_ENABLED ? 0 : 1);
	gbuc_opt.sd_enabled    = (n == 0) ? 1 : 0;

	gbuc_log_set_verbose(gbuc_opt.logging);

	return memcmp(&prev, &gbuc_opt, sizeof(gbuc_opt)) != 0;
}

int gbuc_options_white_level(void)
{
	/* 0RGB1555: 5 bits per channel. The panel's VOP contrast shows up to the eye
	 * as lit-pixel brightness, so the ramp scales the lit level. */
	static const int level[3] = { 20, 31, 31 };
	int v = level[gbuc_opt.contrast_ramp >= 0 && gbuc_opt.contrast_ramp <= 2
		? gbuc_opt.contrast_ramp : 1];
	if (gbuc_opt.contrast_ramp == 2)
		v = 31; /* high: full white, achieved with the panel's boost mode later */
	return v;
}
