/* GBUC — host preview harness (dev tool, plan.md §9 M0 hand-off aid)
 *
 * MIT — Gamebuino Classic (GBUC) libretro core, Copyright (c) 2026 Andrii Ivushkin.
 * See LICENSE, NOTICE, THIRD-PARTY.md.
 *
 * Not part of the core and not part of the shipped pak: it dlopens
 * build/gbuc_libretro.so, plays the libretro role minarch plays on tg5040
 * (environment/video/audio/input callbacks), runs N frames and writes each one
 * as a scaled PPM so tools/host-view.sh can turn them into an MP4/GIF or feed
 * them to ffplay. That is how the M0 test card gets eyeballed *before* the
 * device hand-off (plan.md §9 M0 acceptance).
 *
 * It deliberately implements only the environment calls the core uses, so a
 * core that starts calling something else fails loudly here instead of
 * silently. Core options are served from a table; --opts2 switches the table at
 * --switch-frame N, which proves the SET_CORE_OPTIONS / GET_VARIABLE /
 * GET_VARIABLE_UPDATE path end to end.
 *
 * Usage: tests/hostview <core.so> <rom.hex> <frames> <out-dir> [scale] \
 *            [--opts k=v;k=v] [--opts2 k=v;k=v] [--switch-frame N] [--mask on|off]
 */
#include <ctype.h>
#include <dlfcn.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "../src/libretro.h"
#include "../src/cpu.h"   /* the plan.md §12 OD-9 (b) batch census: row ids + accessors */

#define MAXOPT 8
#define FRAMES_MAX 4096

/* ------------------------------------------------------------- core handles */

typedef void (*set_env_t)(retro_environment_t);
typedef void (*set_video_t)(retro_video_refresh_t);
typedef void (*set_audio_batch_t)(retro_audio_sample_batch_t);
typedef void (*set_input_poll_t)(retro_input_poll_t);
typedef void (*set_input_state_t)(retro_input_state_t);
typedef unsigned (*api_version_t)(void);
typedef void (*get_system_info_t)(struct retro_system_info *);
typedef void (*get_av_info_t)(struct retro_system_av_info *);
typedef bool (*load_game_t)(const struct retro_game_info *);
typedef void (*unload_game_t)(void);
typedef void (*run_t)(void);
typedef void (*init_t)(void);
typedef void (*deinit_t)(void);
typedef void (*reset_t)(void);

static struct {
	set_env_t set_environment;
	set_video_t set_video;
	set_audio_batch_t set_audio_batch;
	set_input_poll_t set_input_poll;
	set_input_state_t set_input_state;
	api_version_t api_version;
	get_system_info_t get_system_info;
	get_av_info_t get_av_info;
	load_game_t load_game;
	unload_game_t unload_game;
	run_t run;
	init_t init;
	deinit_t deinit;
	reset_t reset;
	void *handle;
} core;

/* ------------------------------------------------------------------ state */

static struct kv {
	char key[40];
	char val[40];
} optab[MAXOPT];
static int nopt;
static int opt_dirty;

static char *opts_a = (char *)"gbuc_logging=On";
static char *opts_b = (char *)"gbuc_lcd_contrast_ramp=Low";
static int switch_frame = -1;
static int stage;
static unsigned dwell_us;          /* --dwell MS: wall time to spend per frame */
static int core_opts_version = 2;   /* --core-options N: 2, 1 or 0 */
static int shutdown_seen;          /* RETRO_ENVIRONMENT_SHUTDOWN requests from the core */

static enum retro_pixel_format fmt = RETRO_PIXEL_FORMAT_0RGB1555;
static uint8_t *rgb;          /* w*h*3, RGB8 mirror of what the core drew */
static unsigned vw, vh;
static uint32_t pad_mask;
static int g_mask_off;   /* --mask off: answer RETRO_DEVICE_ID_JOYPAD_MASK with 0 while the per-bit
                          * ids stay correct — the shape of a frontend that advertises bitmasks and answers
                          * the MASK with 0 (the tg5040 minarch was suspected of this; measured 2026-11-30:
                          * tg5040's MASK DOES carry the presses, flaws §F6). */
static uint32_t g_bits_stub;   /* --bits-stub=VAL: per-bit ids answer (VAL >> id) & 1, i.e. a spurious
                               * key source the MASK never reports. With the MASK-first read the core must
                               * ignore it whenever the MASK is non-zero (plan.md §6.9, "middle" shape). */

static double audio_rms, audio_frames;
static size_t audio_min, audio_max, audio_ch_diff, audio_total;
static double audio_ms;
static int ncore_opts;

static void die(const char *msg)
{
	fprintf(stderr, "hostview: %s\n", msg);
	exit(1);
}

/* ------------------------------------------------------- option table I/O */

static void opt_set(const char *key, const char *val)
{
	int i;

	for (i = 0; i < nopt; i++) {
		if (strcmp(optab[i].key, key) == 0) {
			snprintf(optab[i].val, sizeof(optab[i].val), "%s", val);
			return;
		}
	}
	if (nopt == MAXOPT)
		return;
	snprintf(optab[nopt].key, sizeof(optab[nopt].key), "%s", key);
	snprintf(optab[nopt].val, sizeof(optab[nopt].val), "%s", val);
	nopt++;
}

static const char *opt_get(const char *key)
{
	int i;

	for (i = 0; i < nopt; i++)
		if (strcmp(optab[i].key, key) == 0)
			return optab[i].val;
	return NULL;
}

/* Parse "k=v;k=v" into the table (frontend side of a core-options file). */
static void opt_load(const char *spec)
{
	const char *p = spec;

	while (p && *p) {
		const char *eq, *end;
		char key[40], val[40];
		size_t n;

		eq = strchr(p, '=');
		if (!eq)
			break;
		end = strchr(p, ';');
		if (!end)
			end = p + strlen(p);
		n = (size_t)(eq - p);
		if (n >= sizeof(key))
			n = sizeof(key) - 1;
		memcpy(key, p, n);
		key[n] = '\0';
		n = (size_t)(end - eq - 1);
		if (n >= sizeof(val))
			n = sizeof(val) - 1;
		memcpy(val, eq + 1, n);
		val[n] = '\0';
		{
			char *t = key;
			while (*t == ' ')
				t++;
			opt_set(t, val);
		}
		p = (*end == ';') ? end + 1 : NULL;
	}
}

/* --------------------------------------------------------- libretro: env */

static bool env_cb(unsigned cmd, void *data)
{
	switch (cmd) {
	case RETRO_ENVIRONMENT_SET_PIXEL_FORMAT: {
		const enum retro_pixel_format *f = data;
		if (*f == RETRO_PIXEL_FORMAT_0RGB1555 || *f == RETRO_PIXEL_FORMAT_XRGB8888
			|| *f == RETRO_PIXEL_FORMAT_RGB565) {
			fmt = *f;
			return true;
		}
		return false;
	}
	case RETRO_ENVIRONMENT_GET_LOG_INTERFACE: {
		struct retro_log_callback *cb = data;
		cb->log = NULL; /* we print through our own logf below */
		return false;
	}
	case RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY:
	case RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY: {
		static const char *dir = "/tmp/gbuc-hostview";
		const char **out = data;
		*out = dir;
		return true;
	}
	case RETRO_ENVIRONMENT_GET_INPUT_BITMASKS: {
		bool *out = data;
		*out = true;
		return true;
	}
	case RETRO_ENVIRONMENT_GET_CORE_OPTIONS_VERSION: {
		unsigned *out = data;

		*out = (unsigned)core_opts_version;
		return true;
	}
	/* Core options, all three wire formats (the core picks one from the version it
	 * is told above). Reading a v2 struct in the v1 case is the bug that hid the
	 * "This core has no options" report on device, so each format is parsed
	 * exactly as libretro.h defines it and the count is printed for eyeballing. */
	case RETRO_ENVIRONMENT_SET_CORE_OPTIONS_V2: {
		const struct retro_core_options_v2 *o = data;
		int i;

		/* minarch.elf parity check (tg5040 .system/tg5040/bin/minarch.elf,
		 * OptionList_v2_init @0x464040):
		 *   464064: ldp x22, x0, [x19]  ; categories, definitions
		 *   46406c: ldr x0, [x22]       ; categories[0].key, NO NULL test
		 * so a core that sends categories == NULL segfaults the frontend on the
		 * device (that is the 2026-11-21 "every ROM closes back to the game list +
		 * Segmentation fault" report). This harness is the only place a host run can
		 * prove the payload is device-safe, so it refuses the payload loudly instead
		 * of silently accepting what the real frontend cannot. */
		if (!o->categories) {
			printf("  !! SET_CORE_OPTIONS_V2 with categories == NULL: minarch.elf "
				"dereferences categories at OptionList_v2_init+0x2c and SEGFAULTS. "
				"Send a non-NULL array terminated by { NULL, NULL, NULL }.\n");
			return false;
		}
		for (i = 0; o->categories[i].key; i++)
			printf("  category %s\n", o->categories[i].key);

		for (i = 0; o->definitions[i].key; i++) {
			const struct retro_core_option_v2_definition *d = &o->definitions[i];
			int k;

			ncore_opts++;
			printf("  option %-24s default=%-8s values=", d->key, d->default_value ? d->default_value : "?");
			for (k = 0; k < RETRO_NUM_CORE_OPTION_VALUES_MAX && d->values[k].value; k++)
				printf("%s%s", k ? "/" : "", d->values[k].value);
			printf("\n");
			if (!opt_get(d->key))
				opt_set(d->key, d->default_value);
		}
		return true;
	}
	case RETRO_ENVIRONMENT_SET_CORE_OPTIONS: {
		const struct retro_core_option_definition *d = data;
		int i;

		for (i = 0; d[i].key; i++) {
			int k;

			ncore_opts++;
			printf("  option %-24s default=%-8s values=", d[i].key,
				d[i].default_value ? d[i].default_value : "?");
			for (k = 0; k < RETRO_NUM_CORE_OPTION_VALUES_MAX && d[i].values[k].value; k++)
				printf("%s%s", k ? "/" : "", d[i].values[k].value);
			printf("\n");
			if (!opt_get(d[i].key))
				opt_set(d[i].key, d[i].default_value);
		}
		return true;
	}
	case RETRO_ENVIRONMENT_SET_VARIABLES: {
		const struct retro_variable *v = data;
		int i;

		for (i = 0; v[i].key; i++) {
			const char *sep = strchr(v[i].value, ';');
			const char *def = sep ? sep + 1 : v[i].value;
			char first[40];
			size_t n;

			while (*def == ' ')
				def++;
			n = strcspn(def, "|");
			if (n >= sizeof(first))
				n = sizeof(first) - 1;
			memcpy(first, def, n);
			first[n] = '\0';
			ncore_opts++;
			printf("  option %-24s default=%-8s values=%s\n", v[i].key, first, v[i].value);
			if (!opt_get(v[i].key))
				opt_set(v[i].key, first);
		}
		return true;
	}
	case RETRO_ENVIRONMENT_GET_VARIABLE: {
		struct retro_variable *v = data;
		const char *val = opt_get(v->key);
		v->value = val;
		return val != NULL;
	}
	case RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE: {
		bool *out = data;
		*out = opt_dirty != 0;
		opt_dirty = 0;
		return true;
	}
	case RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS: {
		const struct retro_input_descriptor *d = data;
		int i;
		for (i = 0; d[i].description; i++)
			printf("  input id %-3u -> \"%s\"\n", d[i].id, d[i].description);
		return true;
	}
	case RETRO_ENVIRONMENT_SET_MESSAGE: {
		const struct retro_message *m = data;
		printf("  core message: %s\n", m->msg);
		return true;
	}
	case RETRO_ENVIRONMENT_SHUTDOWN:
		printf("  core requested RETRO_ENVIRONMENT_SHUTDOWN\n");
		shutdown_seen++;
		return true;
	case RETRO_ENVIRONMENT_SET_SUPPORT_NO_GAME:
		return true;
	case RETRO_ENVIRONMENT_GET_PERF_INTERFACE:
		return false;
	default:
		fprintf(stderr, "hostview: core called unimplemented env cmd %u\n", cmd);
		return false;
	}
}

/* ------------------------------------------------------ libretro: video etc */

static void video_cb(const void *data, unsigned w, unsigned h, size_t pitch)
{
	unsigned x, y;
	const uint8_t *base = data;

	if (!data)
		return;
	if (w != vw || h != vh) {
		free(rgb);
		rgb = malloc((size_t)w * h * 3u);
		if (!rgb)
			die("out of memory");
		vw = w;
		vh = h;
	}
	for (y = 0; y < h; y++) {
		const uint8_t *row = base + (size_t)y * pitch;
		for (x = 0; x < w; x++) {
			uint32_t r = 0, g = 0, b = 0;
			if (fmt == RETRO_PIXEL_FORMAT_0RGB1555) {
				uint32_t p = ((const uint16_t *)row)[x];
				r = (p & 31u) << 3; g = ((p >> 5) & 31u) << 3; b = ((p >> 10) & 31u) << 3;
			} else if (fmt == RETRO_PIXEL_FORMAT_XRGB8888) {
				uint32_t p = ((const uint32_t *)row)[x];
				r = (p >> 16) & 0xFFu; g = (p >> 8) & 0xFFu; b = p & 0xFFu;
			} else { /* RGB565 */
				uint32_t p = ((const uint16_t *)row)[x];
				r = (p >> 11) << 3; g = ((p >> 5) & 0x3Fu) << 2; b = (p & 31u) << 3;
			}
			rgb[(y * w + x) * 3u + 0u] = (uint8_t)(r > 255u ? 255u : r);
			rgb[(y * w + x) * 3u + 1u] = (uint8_t)(g > 255u ? 255u : g);
			rgb[(y * w + x) * 3u + 2u] = (uint8_t)(b > 255u ? 255u : b);
		}
	}
}

/* The delivery contract (docs.libretro.com, "Batch audio"): `frames` counts STEREO
 * frames, so the buffer the core hands over holds 2*frames int16_t, left first. This
 * census reads all of them, splits the channels and times the delivery, because a core
 * that hands mono samples as `frames` (measured 2026-11-26, flaws F11) is only visible
 * on the frontend side: it reads 735 int16_t as 367 frames — half of the frame's audio
 * on the wire, so the audio ring underruns twice per frame.
 *
 * The RMS is over every int16_t in the batch, which is the same value set the old
 * mono-reading version saw, so the printed number is comparable across the fix. */
static size_t audio_batch_cb(const int16_t *data, size_t frames)
{
	size_t i;
	double acc = 0;

	for (i = 0; i < frames; i++) {
		const int16_t l = data[2 * i];
		const int16_t r = data[2 * i + 1];

		acc += (double)l * (double)l + (double)r * (double)r;
		if (l != r)
			audio_ch_diff++;
	}
	audio_rms += sqrt(acc / (2.0 * (frames ? frames : 1)));
	audio_frames += 1.0;
	audio_total += frames;
	if (audio_min == 0 || frames < audio_min)
		audio_min = frames;
	if (frames > audio_max)
		audio_max = frames;
	audio_ms += (double)frames / 44100.0 * 1000.0;   /* 44 100 Hz, plan.md §5 */
	return frames;
}

/* Scripted keypad: A first (the title-screen start press), a release slot so the
 * game's transition runs, then UP DOWN LEFT RIGHT A B C - the M0 card's 7 key
 * indicators - and a final release. KEY_DWELL frames per slot, so the presses are
 * 0.2 s apart at the core's 60 fps (GBUC fps = 60, plan.md §5: 266 666 cycles per
 * frame). A full cycle is KEY_SLOTS * KEY_DWELL frames; -n must cover that to
 * show every key. */
#define KEY_DWELL 12u
#define KEY_SLOTS 10u
#define KEY_NONE  0xFFFFu
static void input_poll_cb(void)
{
	static const unsigned seq[KEY_SLOTS] = {
		RETRO_DEVICE_ID_JOYPAD_A,   /* start the game from the title screen */
		KEY_NONE,                   /* release: the start transition runs */
		RETRO_DEVICE_ID_JOYPAD_UP,
		RETRO_DEVICE_ID_JOYPAD_DOWN,
		RETRO_DEVICE_ID_JOYPAD_LEFT,
		RETRO_DEVICE_ID_JOYPAD_RIGHT,
		RETRO_DEVICE_ID_JOYPAD_A,
		RETRO_DEVICE_ID_JOYPAD_B,
		RETRO_DEVICE_ID_JOYPAD_X,   /* the Gamebuino C key (plan.md §6.9) */
		KEY_NONE                    /* all released */
	};
	static uint32_t frame;
	unsigned slot = (frame / KEY_DWELL) % KEY_SLOTS;

	pad_mask = (seq[slot] == KEY_NONE) ? 0u : (1u << seq[slot]);
	frame++;
}

static int16_t input_state_cb(unsigned port, unsigned device, unsigned index, unsigned id)
{
	(void)port;
	(void)device;
	(void)index;
	if (id == RETRO_DEVICE_ID_JOYPAD_MASK)
		return g_mask_off ? 0 : (int16_t)pad_mask;
	if (g_bits_stub)
		return (g_bits_stub & (1u << id)) ? 1 : 0;
	return (pad_mask & (1u << id)) ? 1 : 0;
}

/* ------------------------------------------------------------------ output */

static void write_ppm(const char *path, unsigned scale)
{
	FILE *f = fopen(path, "wb");
	unsigned x, y, i;
	unsigned W = vw * scale, H = vh * scale;
	uint8_t *line;

	if (!f)
		die("cannot open output PPM");
	line = malloc((size_t)W * 3u);
	if (!line)
		die("out of memory");
	fprintf(f, "P6\n%u %u\n255\n", W, H);
	for (y = 0; y < vh; y++) {
		for (x = 0; x < vw; x++) {
			unsigned k, s;
			const uint8_t *src = &rgb[(y * vw + x) * 3u];
			for (s = 0; s < scale; s++)
				for (k = 0; k < 3u; k++)
					line[(x * scale + s) * 3u + k] = src[k];
		}
		for (i = 0; i < scale; i++)
			fwrite(line, 3u, W, f);
	}
	free(line);
	fclose(f);
}

static void *sym(void *handle, const char *name, bool required)
{
	void *p = dlsym(handle, name);
	if (!p && required) {
		fprintf(stderr, "hostview: core is missing export %s\n", name);
		exit(1);
	}
	return p;
}

/* dlsym() returns void*; casting an object pointer to a function pointer is
 * implementation-defined in ISO C and guaranteed by POSIX for dlsym, which is
 * the only way to bind libretro exports. The conversion is isolated here so
 * -Wpedantic stays on for the rest of the file. */
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wpedantic"

int main(int argc, char **argv)
{
	const char *corepath, *rompath;
	unsigned frames, scale = 8;
	char outdir[400];
	struct retro_system_info info;
	struct retro_system_av_info av;
	struct retro_game_info gi;
	uint8_t *rom = NULL;
	long romsize = 0;
	FILE *rf;
	size_t i;
	double t0, t1;
	struct timespec ts;

	if (argc < 5) {
		fprintf(stderr,
			"usage: %s <core.so> <rom.hex> <frames> <out-dir> [scale]"
			" [--opts k=v;k=v] [--opts2 k=v;k=v] [--switch-frame N]"
			" [--core-options 2|1|0] [--dwell MS] [--mask on|off] [--bits-stub=VAL]\n", argv[0]);
		return 2;
	}
	corepath = argv[1];
	rompath = argv[2];
	frames = (unsigned)strtoul(argv[3], NULL, 10);
	snprintf(outdir, sizeof(outdir), "%s", argv[4]);
	if (argc > 5 && isdigit((unsigned char)argv[5][0]))
		scale = (unsigned)strtoul(argv[5], NULL, 10);
	if (scale < 1u || scale > 16u)
		scale = 8u;
	if (frames == 0u || frames > FRAMES_MAX)
		frames = 240u;

	for (i = 6; (size_t)i < (size_t)argc; i += 2u) {
		if (strcmp(argv[i], "--opts") == 0 && (size_t)(i + 1) < (size_t)argc)
			opts_a = argv[i + 1u];
		else if (strcmp(argv[i], "--opts2") == 0 && (size_t)(i + 1) < (size_t)argc)
			opts_b = argv[i + 1u];
		else if (strcmp(argv[i], "--mask") == 0 && (size_t)(i + 1) < (size_t)argc)
			g_mask_off = (strcmp(argv[i + 1u], "off") == 0);
		else if (strncmp(argv[i], "--bits-stub=", 12) == 0)
			g_bits_stub = (uint32_t)strtoul(argv[i] + 12, NULL, 0);
		else if (strcmp(argv[i], "--switch-frame") == 0 && (size_t)(i + 1) < (size_t)argc)
			switch_frame = atoi(argv[i + 1u]);
		else if (strcmp(argv[i], "--dwell") == 0 && (size_t)(i + 1) < (size_t)argc)
			dwell_us = (unsigned)atoi(argv[++i]) * 1000u;
		else if (strcmp(argv[i], "--core-options") == 0 && (size_t)(i + 1) < (size_t)argc)
			core_opts_version = atoi(argv[i + 1u]);
	}

	rf = fopen(rompath, "rb");
	if (!rf)
		die("cannot open ROM");
	fseek(rf, 0, SEEK_END);
	romsize = ftell(rf);
	fseek(rf, 0, SEEK_SET);
	rom = malloc((size_t)romsize + 1u);
	if (!rom)
		die("out of memory");
	if (fread(rom, 1u, (size_t)romsize, rf) != (size_t)romsize)
		die("short read of ROM");
	fclose(rf);

	core.handle = dlopen(corepath, RTLD_NOW | RTLD_LOCAL);
	if (!core.handle)
		die(dlerror());

	core.api_version = (api_version_t)sym(core.handle, "retro_api_version", true);
	core.set_environment = (set_env_t)sym(core.handle, "retro_set_environment", true);
	core.set_video = (set_video_t)sym(core.handle, "retro_set_video_refresh", true);
	core.set_audio_batch = (set_audio_batch_t)sym(core.handle, "retro_set_audio_sample_batch", true);
	core.set_input_poll = (set_input_poll_t)sym(core.handle, "retro_set_input_poll", true);
	core.set_input_state = (set_input_state_t)sym(core.handle, "retro_set_input_state", true);
	core.get_system_info = (get_system_info_t)sym(core.handle, "retro_get_system_info", true);
	core.get_av_info = (get_av_info_t)sym(core.handle, "retro_get_system_av_info", true);
	core.load_game = (load_game_t)sym(core.handle, "retro_load_game", true);
	core.unload_game = (unload_game_t)sym(core.handle, "retro_unload_game", true);
	core.init = (init_t)sym(core.handle, "retro_init", true);
	core.deinit = (deinit_t)sym(core.handle, "retro_deinit", true);
	core.run = (run_t)sym(core.handle, "retro_run", true);
	core.reset = (reset_t)sym(core.handle, "retro_reset", false);
#pragma GCC diagnostic pop

	if (core.api_version() != RETRO_API_VERSION)
		die("core API version mismatch");

	printf("== hostview: %s + %s\n", corepath, rompath);
	opt_load(opts_a);
	printf("frontend core options version served: %d\n", core_opts_version);
	core.set_environment(env_cb);
	printf("core options seen: %d\n", ncore_opts);
	if (ncore_opts == 0)
		fprintf(stderr, "hostview: core registered NO options (this is the "
			"'This core has no options' state)\n");
	core.set_video(video_cb);
	core.set_audio_batch(audio_batch_cb);
	core.set_input_poll(input_poll_cb);
	core.set_input_state(input_state_cb);
	core.init();

	core.get_system_info(&info);
	core.get_av_info(&av);
	printf("core: %s %s ext=\"%s\" fullpath=%s\n", info.library_name,
		info.library_version, info.valid_extensions,
		info.need_fullpath ? "yes" : "no");
	printf("av: %ux%u (max %ux%u) aspect=%.4f fps=%.3f samplerate=%.0f\n",
		av.geometry.base_width, av.geometry.base_height,
		av.geometry.max_width, av.geometry.max_height,
		(double)av.geometry.aspect_ratio, av.timing.fps, av.timing.sample_rate);

	memset(&gi, 0, sizeof(gi));
	gi.path = rompath;
	gi.data = (const char *)rom;
	gi.size = (size_t)romsize;
	if (!core.load_game(&gi))
		die("retro_load_game refused the content");

	{
		char cmd[700];
		snprintf(cmd, sizeof(cmd), "mkdir -p '%s'", outdir);
		if (system(cmd) != 0)
			die("cannot create output dir");
	}

	clock_gettime(CLOCK_MONOTONIC, &ts);
	t0 = (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;

	for (i = 0; i < frames; i++) {
		char path[560];

		/* --dwell MS: spend wall time per frame, so the core sees the frontend's
		 * pacing on purpose. With this the tg5040 condition (a core that cannot reach
		 * 60 fps) is reproducible on the host, and the audio census below shows the
		 * ring deficit that the device buzz is (plan2-port §2 D28, flaws F11). */
		if (dwell_us > 0)
			usleep(dwell_us);

		if (switch_frame >= 0 && (int)i == switch_frame && opts_b && stage == 0) {
			stage = 1;
			nopt = 0;
			opt_load(opts_b);
			opt_dirty = 1;
			printf("== frame %u: core options switched (GET_VARIABLE_UPDATE path)\n",
				(unsigned)i);
		}
		core.run();
		if (!rgb)
			die("core produced no video frame");
		snprintf(path, sizeof(path), "%s/f%04u.ppm", outdir, (unsigned)i);
		write_ppm(path, scale);
	}

	clock_gettime(CLOCK_MONOTONIC, &ts);
	t1 = (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;

	printf("ran %u frames in %.3f s (%.1f fps wall, target %.0f fps)\n", frames,
		t1 - t0, (double)frames / (t1 - t0 > 0 ? t1 - t0 : 1.0), av.timing.fps);

	/* plan.md §12 OD-9 (b) / plan2-port §2 D30: read the batch census out of the loaded
	 * core. The shipped build compiles it out, so this prints the census only for
	 *   make BUILDDIR=build/census EXTRA_CFLAGS=-DGBUC_EXEC_CENSUS=1
	 * and then hostview against build/census/gbuc_libretro.so. This is the instrument
	 * that measures the axis at all: tests/probe_restart steps with gbuc_cpu_step() per
	 * instruction and therefore never enters gbuc_cpu_run()'s batched path (measured
	 * 2026-11-30: batches=0 at every --batch= value there). */
	{
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wpedantic"   /* dlsym returns void*, the sym() convention here */
		int (*f_on)(void) = (int (*)(void))sym(core.handle, "gbuc_cpu_batch_census_on", false);
		uint64_t (*f_b)(void) = (uint64_t (*)(void))sym(core.handle, "gbuc_cpu_batches", false);
		uint64_t (*f_i)(void) = (uint64_t (*)(void))sym(core.handle, "gbuc_cpu_batch_instructions", false);
		uint64_t (*f_c)(void) = (uint64_t (*)(void))sym(core.handle, "gbuc_cpu_irq_checks", false);
		uint64_t (*f_e)(unsigned) = (uint64_t (*)(unsigned))sym(core.handle, "gbuc_cpu_batch_end", false);

		if (f_on && f_b && f_i && f_c && f_e && f_on()) {
			const uint64_t b = f_b(), in = f_i(), ck = f_c();

			printf("batch census: batches=%llu instr=%llu mean=%.2f instr/batch "
			       "checks=%llu (=%.2f per 1000 instr) | ends vector=%llu halt=%llu "
			       "sleep=%llu sync=%llu budget=%llu\n",
			       (unsigned long long)b, (unsigned long long)in,
			       b ? (double)in / (double)b : 0.0,
			       (unsigned long long)ck,
			       in ? 1000.0 * (double)ck / (double)in : 0.0,
			       (unsigned long long)f_e(GBUC_BATCH_END_VECTOR),
			       (unsigned long long)f_e(GBUC_BATCH_END_HALT),
			       (unsigned long long)f_e(GBUC_BATCH_END_SLEEP),
			       (unsigned long long)f_e(GBUC_BATCH_END_SYNC),
			       (unsigned long long)f_e(GBUC_BATCH_END_BUDGET));
		} else {
			printf("batch census: not compiled in (this core is the shipped "
			       "GBUC_EXEC_CENSUS=0 build)\n");
		}
#pragma GCC diagnostic pop
	}

	printf("audio: %.0f batches, mean RMS %.1f\n", audio_frames,
		audio_frames > 0 ? audio_rms / audio_frames : 0.0);
	printf("audio deficit: %.1f ms of audio for %.1f ms of wall time = %.0f%% of the audio "
		"the frontend consumes (--dwell %u us/frame, %.0f fps wall)\n",
		audio_ms, (t1 - t0) * 1000.0, (t1 - t0) > 0 ? 100.0 * audio_ms / ((t1 - t0) * 1000.0) : 0.0,
		dwell_us, (double)frames / (t1 - t0 > 0 ? t1 - t0 : 1.0));
	printf("audio delivery: %.0f frames/batch (min %zu max %zu), %.1f ms of audio for %u "
		"video frames (%.1f ms at %.0f fps), L!=R in %zu of %zu frames\n",
		audio_frames > 0 ? (double)audio_total / audio_frames : 0.0,
		(size_t)audio_min, (size_t)audio_max, audio_ms, frames,
		(double)frames * 1000.0 / (av.timing.fps > 0 ? av.timing.fps : 60.0),
		(double)av.timing.fps, audio_ch_diff, audio_total);
	printf("input: scripted, %u frames (0.2 s) per press: A (start), release, then UP "
		"DOWN LEFT RIGHT A B C, then release; full cycle %u frames\n",
		KEY_DWELL, KEY_DWELL * KEY_SLOTS);
	printf("pixel format accepted: %s\n",
		fmt == RETRO_PIXEL_FORMAT_0RGB1555 ? "0RGB1555"
		: (fmt == RETRO_PIXEL_FORMAT_XRGB8888 ? "XRGB8888" : "RGB565"));
	printf("frames -> %s/f0000.ppm .. f%04u.ppm (%ux%u, x%u)\n", outdir, frames - 1u,
		vw * scale, vh * scale, scale);

	core.unload_game();
	core.deinit();
	dlclose(core.handle);
	free(rom);
	free(rgb);
	return 0;
}
