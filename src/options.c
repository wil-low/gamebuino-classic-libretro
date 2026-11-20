/* GBUC — core options implementation (plan.md §6.10)
 *
 * MIT — Gamebuino Classic (GBUC) libretro core contributors, 2026.
 * See LICENSE, NOTICE, THIRD-PARTY.md.
 */
#include "options.h"
#include "log.h"

#include <stdio.h>
#include <string.h>

gbuc_options gbuc_opt;

/* Volume menu: 0..100 in steps of 5 (21 values, default 80). */
#define VOL_STEPS 21
static char vol_label[VOL_STEPS][4];
static struct retro_core_option_value vol_values[VOL_STEPS + 1];

static struct retro_core_option_v2_definition defs[7]; /* 6 options + terminator */
static struct retro_core_options_v2 options_v2;
static int registered;

static void set_opt(int idx, const char *key, const char *desc, const char *info,
    const char *v0, const char *v1, const char *v2, const char *v3,
    const char *v4, const char *def)
{
	const char *all[5] = { v0, v1, v2, v3, v4 };
	unsigned i;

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
}

void gbuc_options_set_defaults(void)
{
	gbuc_opt.audio_enabled = 1;
	gbuc_opt.audio_volume  = 80;
	gbuc_opt.gray_blend    = 3;
	gbuc_opt.contrast_ramp = 1; /* normal */
	gbuc_opt.rng_mode      = 0; /* fixed   */
	gbuc_opt.logging       = 0;
	gbuc_log_set_verbose(0);
}

void gbuc_options_register(retro_environment_t env)
{
	if (registered)
		return;

	build_defs();
	options_v2.categories = NULL;
	options_v2.definitions = defs;
	registered = 1;

	if (env && env(RETRO_ENVIRONMENT_SET_CORE_OPTIONS, &options_v2))
		LOGI("core options registered (plan.md §6.10)");
	else
		LOGW("frontend rejected SET_CORE_OPTIONS; using defaults");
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
