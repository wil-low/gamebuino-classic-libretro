/* GBUC — core options implementation (plan.md §6.10)
 *
 * MIT — Gamebuino Classic (GBUC) libretro core contributors, 2026.
 * See LICENSE, NOTICE, THIRD-PARTY.md.
 */
#include "options.h"
#include "ctx.h"      /* GBUC_STEP_BATCH, the compiled default of gbuc_step_batch */
#include "log.h"

#include <stdio.h>
#include <string.h>

gbuc_options gbuc_opt;

/* Volume menu: 0..100 in steps of 5 (21 values, default 80). */
#define VOL_STEPS 21
static char vol_label[VOL_STEPS][4];
static struct retro_core_option_value vol_values[VOL_STEPS + 1];

/* GBUC_NOPTS = the option count; every table below is sized GBUC_NOPTS + 1 so the
 * last entry is the terminator each wire format needs (v2/v1: a zeroed definition,
 * v0: a zeroed retro_variable). Adding an option = GBUC_NOPTS + 1 + one set_opt().
 *
 * 6 = the §6.10 table as shipped. The three axes that used to sit here
 * (gbuc_audio_dcblock, gbuc_audio_pace, gbuc_loader) are removed from the menu on the
 * owner's ruling of 2026-11-30 (plan.md §12 **OD-14**) and live in the code as their
 * measured defaults: GBUC_AUDIO_DCBLOCK=1 (src/audio.h), the pacing-less delivery
 * contract (src/libretro.c, plan2-port D28 shipped `off`) and GBUC_LOADER_SHIM=1
 * (src/board.h, plan.md §12 OD-10/OD-11). They stay build-time knobs
 * (`make EXTRA_CFLAGS=-DGBUC_AUDIO_DCBLOCK=0`, `-DGBUC_LOADER_SHIM=0`), not menu items.
 *
 * 7 = + gbuc_step_batch, the §6.10 core option plan.md §12 OD-9 (b) names (the step
 * batch, plan2-port §2 D30): the menu default 1 is today's per-instruction gate, and the
 * tests/run-tests.sh option-count constant moves with this number by design (its own
 * comment says so). */
#define GBUC_NOPTS 7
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

/* The same seven options in the two older wire formats, so the register handshake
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
	unsigned i;

	for (i = 0; i < VOL_STEPS; i++) {
		snprintf(vol_label[i], sizeof(vol_label[i]), "%u", i * 5);
		vol_values[i].value = vol_label[i];
	}
	memset(&vol_values[VOL_STEPS], 0, sizeof(vol_values[VOL_STEPS]));

	memset(defs, 0, sizeof(defs));

	set_opt(0, "gbuc_audio_enabled", "Audio",
		"Emulate the Gamebuino's magnetic speaker (Timer2 / OC2B PWM).",
		"enabled", "disabled", NULL, NULL, NULL, "enabled");

	set_opt(1, "gbuc_audio_volume", "Audio volume",
		"Output level of the emulated speaker.",
		NULL, NULL, NULL, NULL, NULL, "80");
	memcpy(defs[1].values, vol_values, sizeof(vol_values));

	set_opt(2, "gbuc_lcd_gray_blend", "LCD gray blend",
		"Blend the last frames per pixel to imitate the panel's persistence and "
		"turn the library's dithering into 4 shades. off = raw 1-bit panel.",
		"off", "2", "3", "4", NULL, "3");

	set_opt(3, "gbuc_lcd_contrast_ramp", "LCD contrast",
		"White level of lit pixels, matching the panel's VOP contrast.",
		"low", "normal", "high", NULL, NULL, "normal");

	set_opt(4, "gbuc_rng_seed", "RNG seed",
		"The real console seeds its RNG from ADC noise; with ADC stubbed, fixed "
		"replays the same sequence every run.",
		"fixed", "random", "per-game", NULL, NULL, "fixed");

	set_opt(5, "gbuc_logging", "Debug logging",
		"Write verbose lines to the log file ($LOGS_PATH/GBUC.txt).",
		"enabled", "disabled", NULL, NULL, NULL, "disabled");

	/* plan.md §12 OD-9 (b) / plan2-port §2 D30 — the step batch, the device-visible
	 * switch the owner's ruling of 2026-11-28 asks for ("the batch is tried BEFORE
	 * gbuc_cpu_speed/gbuc_turbo, which sacrifice the clock"). Default 1 = one timer +
	 * interrupt service per instruction, i.e. the shipped gate and the licence source's
	 * own loop (AtmelProcessor.cs:125-153 Step()); 64 = Simbuino4Web's RunTo batch
	 * (AtmelProcessor.js:179-193), measured 87.3 M AVR cycles/s against our 33.8 M on
	 * 200 frames of 101STARS.HEX. The frame budget is not sacrificed at any value:
	 * gbuc_cpu_run() caps every batch by the cycles the frame slice still has. */
	set_opt(6, "gbuc_step_batch", "Step batch",
		"How many instructions run between two services of the timer + interrupt work. "
		"1 = every instruction (the shipped model, the exact gate). 8/32/64 amortize that "
		"work over a batch, which is how the reference engine reaches 2.6x our speed: an "
		"interrupt is then taken up to n-1 instructions late (64 = ~90 cycles = 0.034 % of "
		"a frame) and the 266 666-cycle frame budget stays exact. Raise it if the console "
		"runs slower than real time.",
		"1", "8", "32", "64", NULL, "1");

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
	gbuc_opt.audio_enabled = 1;
	gbuc_opt.audio_volume  = 80;
	gbuc_opt.gray_blend    = 3;
	gbuc_opt.contrast_ramp = 1; /* normal */
	gbuc_opt.rng_mode      = 0; /* fixed   */
	gbuc_opt.logging       = 0;
	gbuc_opt.step_batch    = GBUC_STEP_BATCH;   /* 1 = the gate; src/ctx.h's knob */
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

static int clampi(int x, int lo, int hi)
{
	return x < lo ? lo : (x > hi ? hi : x);
}

bool gbuc_options_read(retro_environment_t env)
{
	static const char *const on_off[2] = { "enabled", "disabled" };
	static const char *const blend[4]      = { "off", "2", "3", "4" };
	static const char *const ramp[3]       = { "low", "normal", "high" };
	static const char *const seed[3]       = { "fixed", "random", "per-game" };
	static const char *const batch[4]      = { "1", "8", "32", "64" };
	static const int batch_n[4]            = { 1, 8, 32, 64 };
	gbuc_options prev = gbuc_opt;
	struct retro_variable v;
	int n;

	/* "enabled" is index 0 and "disabled" index 1: the boolean is the INVERSE of
	 * the menu index, so map it (audio default = enabled = 1, logging default =
	 * disabled = 0). The host preview harness (tests/hostview) caught this. */
	n = read_str(env, "gbuc_audio_enabled", on_off, 2, 0);
	gbuc_opt.audio_enabled = (n == 0) ? 1 : 0;
	gbuc_opt.contrast_ramp = read_str(env, "gbuc_lcd_contrast_ramp", ramp, 3, 1);
	gbuc_opt.rng_mode      = read_str(env, "gbuc_rng_seed", seed, 3, 0);
	n = read_str(env, "gbuc_logging", on_off, 2, 1);
	gbuc_opt.logging       = (n == 0) ? 1 : 0;

	/* blend: off -> 1 frame (raw 1-bit), 2/3/4 frames */
	n = read_str(env, "gbuc_lcd_gray_blend", blend, 4, 3);
	gbuc_opt.gray_blend = (n == 0) ? 1 : (n + 1);

	v.key = "gbuc_audio_volume";
	v.value = NULL;
	gbuc_opt.audio_volume = 80;
	if (env && env(RETRO_ENVIRONMENT_GET_VARIABLE, &v) && v.value) {
		if (sscanf(v.value, "%d", &n) == 1)
			gbuc_opt.audio_volume = clampi(n, 0, 100);
	}

	/* plan.md §12 OD-9 (b): the menu index is not the value, so map it (the values are
	 * powers of two by design, and 1 = the shipped gate is index 0). A frontend that has
	 * no saved value for the key gets the COMPILED default (GBUC_STEP_BATCH), not index 0:
	 * a knobbed build must show its knob. */
	{
		int dflt = 0;

		for (n = 0; n < 4; n++)
			if (batch_n[n] == GBUC_STEP_BATCH)
				dflt = n;
		n = read_str(env, "gbuc_step_batch", batch, 4, dflt);
		gbuc_opt.step_batch = batch_n[n];
	}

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
