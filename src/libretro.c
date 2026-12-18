/* gbuc_libretro.so — Gamebuino Classic (GBUC) libretro core
 *
 * MIT — Gamebuino Classic (GBUC) libretro core, Copyright (c) 2026 Andrii Ivushkin.
 * See LICENSE (MIT), NOTICE and THIRD-PARTY.md for provenance: the emulation
 * semantics this core implements are a port of Myndale/Simbuino's
 * Simbuino.Emulator (MIT). No GPL-licensed AVR emulator source is linked,
 * included or translated (plan.md §4, OD-1 Option A).
 *
 * Milestone M0 (plan.md §9): the packaging / API skeleton.
 *   - geometry 84x48, 7:4, square pixels, no border, 60 fps   (§6.12)
 *   - pixel format 0RGB1555 with XRGB8888 / RGB565 fallbacks  (§6.12)
 *   - the §6.10 core-options menu, registered and read
 *   - input polled once per frame                             (§6.9)
 *   - 44.1 kHz mono audio, 735 samples per frame, from the OCR2B sound model
 *   - header-only save state; the body lands with state.c     (§6.11)
 *   - M0 test card from pattern.c, replaced by lcd.c at M1
 * M1-a (plan.md §6.1) adds the Intel HEX loader: retro_load_game() decodes the
 * .hex into the 32 KB flash image and reports the census + CRC32 that the
 * save-state header (§6.11) validates. Nothing steps an ATmega yet:
 * cpu.c/bus.c/timer.c/board.c are the next M1 units.
 * M1-b (plan.md §6.2, handoff §7.5) moves flash ownership into struct gbuc_ctx
 * (ctx->flash, word-addressed) via gbuc_ctx_load_flash(); the loader API and the
 * CRC/size reporting stay byte-identical because the CRC keys the state header.
 * M1-c (plan.md §9 M1, §5, §6.3, §6.9) puts the machine behind board.c and runs
 * it: retro_run() polls input once, publishes the key switches to the ioport
 * model, then steps the CPU for the frame budget (266 666 cycles in 4096-cycle
 * slices). With a ROM loaded the picture is the PCD8544 panel (plan.md §6.4,
 * 1-bit stream -> 84x48 0RGB1555, contrast ramp honoured, invert/all-on/blank
 * honoured); the M0 test card stays as the no-content screen so the M0 device
 * checklist remains runnable. The §10.1 frame hashes key on that panel.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "libretro.h"
#include "board.h"
#include "cpu.h"      /* the step batch: gbuc_cpu_set_step_batch (plan.md §12 OD-9 (b)) */
#include "ctx.h"
#include "eeprom.h"
#include "ihex.h"
#include "input.h"
#include "lcd.h"
#include "log.h"
#include "state.h"
#include "options.h"
#include "pattern.h"
#include "settings.h"

#define GBUC_CORE_ID        "gbuc"            /* minarch core name, turn #17 */
#define GBUC_CORE_NAME_LONG "Gamebuino Classic"
#define GBUC_CORE_VERSION   "1.1.0"   /* the published version: version == tag == asset (publish.sh gate 1) */

#define GBUC_FPS             60.0
#define GBUC_SAMPLE_RATE     44100.0
#define GBUC_SAMPLES_PER_FRAME 735 /* 44100 / 60 (plan.md §5) */

/* plan.md §10.2 wants "AVR cycles/s on tg5040" as a recorded number, and a hang
 * report needs the same line. One INFO line per second of gameplay (60 frames)
 * carries it, plus the panel census and the stub-touch counters from diag.c, so
 * a device run is diagnosable from GBUC.txt without the per-frame DEBUG firehose
 * (gbuc_logging, plan.md §6.10). INFO, so it is visible with logging off. */
#define GBUC_PERF_LOG_FRAMES 60u

/* plan2-port §4 P3 unit 5 (the tg5040 braverats buzz). Golden's own AudioPlayer, run
 * on all five corpus titles at 120 frames with the house key script, never exceeds
 * 17 sample-to-sample transitions in one frame:
 *   node tests/golden/golden_trace.js tests/games/<t>.hex 30 42 120 --audio
 * 2026-11-26, chg=17 on blocks/a2k/moumou/sndfx/braverats, always in the first 20
 * frames. A frame with more transitions than that is not a tone the guest wrote; it
 * is the model moving the level on its own, which is what a piezo hears as a buzz.
 * Our shipped DCBLOCK=1 side measures 734 (every sample of every frame); DCBLOCK=0
 * measures 17..18. The WARN is therefore a MEASURED bound, not a tuned one (§10.5). */
#define GBUC_AUDIO_CHG_ALARM 17u

/* How often the WARN above repeats: it fires once per second of gameplay while the
 * condition holds, which on the shipped DCBLOCK=1 side is nearly every second of a
 * run. Three lines name it, the fourth says how many there were, the rest are kept
 * out of GBUC.txt so the log stays readable (plan.md §6.12). */
#define GBUC_AUDIO_WARN_MAX 3u

/* Startup breadcrumbs (device debugging).
 *
 * Every libretro entry point a frontend calls in sequence, plus each stage of
 * load/startup, logs one INFO "trace:" line. src/log.c mirrors every line to
 * stderr flushed, and launch.sh redirects stderr into $LOGS_PATH/GBUC.txt, so the
 * LAST line in that file is the last thing the core did before it died - which is
 * how a device-side segfault (inside the frontend, in a callback, in a hook) gets
 * localised without a debugger. Lines stop after the first frames (g_trace) so the
 * steady-state log stays the one-per-second perf line. */
static int g_trace = 1;
#define TRACE(...)                                   \
	do {                                         \
		if (g_trace)                         \
			gbuc_log(RETRO_LOG_INFO, "trace: " __VA_ARGS__); \
	} while (0)

/* Save state: plan.md §6.11, plan2-port §4 P5. The payload is src/state.c's business
 * (magic, version, the ROM identity fields, the 11 model blocks, the layout selftest);
 * the glue supplies what only the glue knows — the loaded ROM's identity for the §6.11
 * gate (risk R10: a state of another ROM is refused, with a message) and the §6.6
 * EEPROM flush that a save point means. M0 reported a 16-byte header only; v1 was
 * plan2-port §4 P5's first step (header alone) and v2 is the full layout. */

/* ------------------------------------------------------------------ globals */

static retro_environment_t g_env;
static retro_video_refresh_t g_video;
static retro_audio_sample_batch_t g_audio_batch;
static retro_input_poll_t g_input_poll;
static retro_input_state_t g_input_state;

static enum retro_pixel_format g_pixfmt = RETRO_PIXEL_FORMAT_0RGB1555;
static const char *g_system_dir;
static const char *g_save_dir;
static int g_have_bitmasks;

static uint16_t g_fb[GBUC_W * GBUC_H];
static int16_t g_audio[GBUC_SAMPLES_PER_FRAME];

/* The libretro batch contract (docs.libretro.com, "Batch audio"): one audio frame is TWO
 * int16_t, left then right, and num_frames counts stereo frames. The Gamebuino has ONE
 * PWM line, so src/audio.c is mono by design and the pairing belongs to this glue.
 * Measured 2026-11-26: the core used to pass the mono array as num_frames int16_t, so the
 * frontend read 735 int16_t = 367 stereo frames — half of the frame's time on the wire
 * (an audio-ring underrun twice per frame: the F11 buzz that no audio knob moves) and
 * every other sample of a tune on a channel (pitch an octave low).
 *
 * plan2-port §2 D28 (the same delivery axis) shipped as `off`, the plan.md §5 contract:
 * every frame hands the frontend exactly 735 stereo frames. The wall-time spread that
 * `on` did is REMOVED with the menu option (plan.md §12 **OD-14**, 2026-11-30): the
 * device verdict was `off` sounds more accurate (flaws §F11 item 11), so there is one
 * delivery shape and it is the contract. The frame's wall time is still measured, for
 * the `dt=` field of the perf line only. */
static int32_t g_audio_st[GBUC_SAMPLES_PER_FRAME] __attribute__((aligned(16)));
static double g_frame_dt = 1.0 / GBUC_FPS;   /* EMA of wall seconds per frame (perf `dt=`) */
static double g_frame_t_last;
static int g_frame_have_t;
static uint64_t g_frame_cycle;   /* the machine cycle the current frame's budget started at */
static uint32_t g_frame;
/* The transition-WARN tally of the loaded run (GBUC_AUDIO_CHG_ALARM, unit 5): it
 * counts every perf line that fired, so the 4th line can report how many there were.
 * Reset with the content (retro_load_game / retro_reset). */
static uint64_t g_audio_warn;
static uint32_t g_pad;
static uint32_t g_rom_crc32;  /* CRC32 of the loaded flash image (ihex.c, §6.1) */
static uint32_t g_rom_size;   /* loaded image size = max_addr + 1             */
static int g_have_rom;
/* plan.md §6.6 (plan2-port §4 P2 unit 2): the EEPROM file is named after the ROM,
 * so the path minarch handed us is kept for the whole session. */
static char g_rom_path[512];

/* The 32 KB flash image, byte addressed (plan.md §2). libretro.c keeps it only as
 * the ihex.c staging buffer; the address spaces the CPU sees live in g_ctx
 * (handoff §7.5 — flash ownership moved via gbuc_ctx_load_flash's byte->word
 * pack). ihex.c's CRC/size census is computed on these bytes, unchanged. */
static uint8_t g_flash[GBUC_FLASH_SIZE];
/* plan.md §12 OD-10: the app decodes here, alone, so the ROM identity (crc32/size, §6.11)
 * is the game's own bytes even when a LOADER image is overlaid under it. */
static uint8_t g_app[GBUC_FLASH_SIZE];
/* The one machine, behind the plan.md §6.2 board handle: pin map, ioport model,
 * timer wiring and the frame/step budget live in board.c, so the CPU modules
 * stay engine-agnostic. */
static struct gbuc_board g_board;
static struct gbuc_keys g_keys;

/* plan.md §10.2 wall clock: the frontend's perf interface when it has one, and
 * libc clock() as the fallback (CPU time of a single-threaded core tracks wall
 * closely enough for a speed percentage; no threads are started, plan.md §8). */
static struct retro_perf_callback g_perf;
static double g_perf_t_base;
static uint64_t g_perf_c_base;

/* plan.md §12 OD-9 (b): the §6.10 gbuc_step_batch value, pushed onto the machine. Its
 * definition sits with the reset/load paths; the prototype is here because
 * retro_set_environment is the first caller. */
static void apply_step_batch(void);
static void apply_sd_enabled(void);
static void sd_file_open(void);

static double wall_seconds(void)
{
	if (g_perf.get_time_usec)
		return (double)g_perf.get_time_usec() / 1000000.0;
	return (double)clock() / (double)CLOCKS_PER_SEC;
}

/* The joypad bit positions input.c hard-codes must equal the libretro ids
 * (input.h keeps libretro out of the engine modules, so the check lives here).
 * GBUC_PAD_X is the Gamebuino C button (plan.md §6.9, turn #30). */
_Static_assert(RETRO_DEVICE_ID_JOYPAD_B      == GBUC_PAD_B,      "joypad id B");
_Static_assert(RETRO_DEVICE_ID_JOYPAD_Y      == GBUC_PAD_Y,      "joypad id Y");
_Static_assert(RETRO_DEVICE_ID_JOYPAD_SELECT == GBUC_PAD_SELECT, "joypad id SELECT");
_Static_assert(RETRO_DEVICE_ID_JOYPAD_START  == GBUC_PAD_START,  "joypad id START");
_Static_assert(RETRO_DEVICE_ID_JOYPAD_UP     == GBUC_PAD_UP,     "joypad id UP");
_Static_assert(RETRO_DEVICE_ID_JOYPAD_DOWN   == GBUC_PAD_DOWN,   "joypad id DOWN");
_Static_assert(RETRO_DEVICE_ID_JOYPAD_LEFT   == GBUC_PAD_LEFT,   "joypad id LEFT");
_Static_assert(RETRO_DEVICE_ID_JOYPAD_RIGHT  == GBUC_PAD_RIGHT,  "joypad id RIGHT");
_Static_assert(RETRO_DEVICE_ID_JOYPAD_A      == GBUC_PAD_A,      "joypad id A");
_Static_assert(RETRO_DEVICE_ID_JOYPAD_X      == GBUC_PAD_X,      "joypad id X");

/* Fallback surfaces for frontends that refuse 0RGB1555; allocated once. */
static uint32_t *g_conv32; /* XRGB8888 */
static uint16_t *g_conv16; /* RGB565   */

/* ------------------------------------------------------------------ helpers */

static void gbuc_message(const char *msg)
{
	struct retro_message m;

	if (!g_env || !msg)
		return;
	m.msg = msg;
	m.frames = 240;
	g_env(RETRO_ENVIRONMENT_SET_MESSAGE, &m);
}

static void emit_frame(void)
{
	const unsigned npx = GBUC_W * GBUC_H;
	unsigned i;

	if (!g_video)
		return;

	switch (g_pixfmt) {
	case RETRO_PIXEL_FORMAT_0RGB1555:
		g_video(g_fb, GBUC_W, GBUC_H, GBUC_W * sizeof(uint16_t));
		return;
	case RETRO_PIXEL_FORMAT_XRGB8888:
		if (!g_conv32)
			g_conv32 = malloc(npx * sizeof(uint32_t));
		if (!g_conv32) {
			g_video(g_fb, GBUC_W, GBUC_H, GBUC_W * sizeof(uint16_t));
			return;
		}
		for (i = 0; i < npx; i++) {
			uint32_t p = g_fb[i];
			g_conv32[i] = ((p & 31u) << 19) | (((p >> 5) & 31u) << 11)
				| ((p >> 10) & 31u) << 3;
		}
		g_video(g_conv32, GBUC_W, GBUC_H, GBUC_W * sizeof(uint32_t));
		return;
	case RETRO_PIXEL_FORMAT_RGB565:
	default:
		if (!g_conv16)
			g_conv16 = malloc(npx * sizeof(uint16_t));
		if (!g_conv16) {
			g_video(g_fb, GBUC_W, GBUC_H, GBUC_W * sizeof(uint16_t));
			return;
		}
		for (i = 0; i < npx; i++) {
			uint32_t p = g_fb[i];
			g_conv16[i] = (uint16_t)((((p & 31u) >> 1) << 11)
				| ((((p >> 5) & 31u) >> 1) << 5)
				| (((p >> 10) & 31u) >> 1));
		}
		g_video(g_conv16, GBUC_W, GBUC_H, GBUC_W * sizeof(uint16_t));
		return;
	}
}

static void pick_pixel_format(void)
{
	/* minarch is native 0RGB1555 (plan.md §6.12); the fallbacks keep the core
	 * usable in other frontends. */
	static const enum retro_pixel_format order[3] = {
		RETRO_PIXEL_FORMAT_0RGB1555,
		RETRO_PIXEL_FORMAT_XRGB8888,
		RETRO_PIXEL_FORMAT_RGB565,
	};
	static const char *const names[3] = { "0RGB1555", "XRGB8888", "RGB565" };
	unsigned i;

	for (i = 0; i < 3; i++) {
		enum retro_pixel_format f = order[i];
		if (g_env(RETRO_ENVIRONMENT_SET_PIXEL_FORMAT, &f)) {
			g_pixfmt = f;
			LOGI("pixel format: %s", names[i]);
			return;
		}
	}
	LOGW("frontend accepted no pixel format; assuming the libretro default 0RGB1555");
	g_pixfmt = RETRO_PIXEL_FORMAT_0RGB1555;
}

/* ------------------------------------------------------------- libretro API */

unsigned retro_api_version(void)
{
	TRACE("retro_api_version");
	return RETRO_API_VERSION;
}

void retro_set_environment(retro_environment_t cb)
{
	static const struct retro_input_descriptor inputs[] = {
		{ 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_LEFT,  "D-pad left" },
		{ 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_RIGHT, "D-pad right" },
		{ 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_UP,    "D-pad up" },
		{ 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_DOWN,  "D-pad down" },
		{ 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_A,     "A (Gamebuino A)" },
		{ 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_B,     "B (Gamebuino B)" },
		{ 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_X,     "X (Gamebuino C)" },
		{ 0, 0, 0, 0, NULL },
	};
	static const bool no_game = false;
	struct retro_log_callback log_cb;
	bool bitmasks = false;
	int ver;

	g_env = cb;
	if (!cb)
		return;

	TRACE("retro_set_environment: enter");

	/* 0RGB1555 first: minarch's native format (plan.md §6.12). */
	pick_pixel_format();
	TRACE("retro_set_environment: SET_PIXEL_FORMAT done -> %d", (int)g_pixfmt);

	/* Paths: EEPROM and saves go under $SAVES_PATH/GBUC (plan.md §6.6).
	 * launch.sh creates both $SAVES_PATH/GBUC and $BIOS_PATH/GBUC. */
	if (cb(RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY, &g_save_dir) && g_save_dir)
		LOGI("save dir: %s", g_save_dir);
	if (cb(RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY, &g_system_dir) && g_system_dir)
		LOGI("system dir: %s", g_system_dir);
	TRACE("retro_set_environment: dirs done (save=%s system=%s)",
		g_save_dir ? g_save_dir : "none", g_system_dir ? g_system_dir : "none");

	memset(&log_cb, 0, sizeof(log_cb));
	if (cb(RETRO_ENVIRONMENT_GET_LOG_INTERFACE, &log_cb))
		gbuc_log_set_interface(&log_cb);
	TRACE("retro_set_environment: GET_LOG_INTERFACE %s (log=%s)",
		log_cb.log ? "installed" : "not provided", log_cb.log ? "set" : "NULL");

	if (cb(RETRO_ENVIRONMENT_GET_INPUT_BITMASKS, &bitmasks) && bitmasks)
		g_have_bitmasks = 1;
	TRACE("retro_set_environment: GET_INPUT_BITMASKS -> %d", g_have_bitmasks);

	ver = 0;
	if (cb(RETRO_ENVIRONMENT_GET_CORE_OPTIONS_VERSION, &ver))
		LOGI("core options version: %d", ver);
	TRACE("retro_set_environment: GET_CORE_OPTIONS_VERSION -> %d", ver);

	gbuc_options_set_defaults();
	TRACE("retro_set_environment: calling gbuc_options_register");
	gbuc_options_register(cb);
	TRACE("retro_set_environment: gbuc_options_register returned");

	cb(RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS, (void *)inputs);
	TRACE("retro_set_environment: SET_INPUT_DESCRIPTORS done");
	cb(RETRO_ENVIRONMENT_SET_SUPPORT_NO_GAME, (void *)&no_game);
	TRACE("retro_set_environment: SET_SUPPORT_NO_GAME done");

	gbuc_options_read(cb);
	TRACE("retro_set_environment: gbuc_options_read done");
	apply_step_batch();
	apply_sd_enabled();   /* plan2-port §4 P4b: the gbuc_sd_enabled switch */
	LOGI("options: contrast=%d logging=%d sd=%s | code defaults: "
		"batch=%d gray=%d rng=random audio=%d vol=%d dcblock=%d loader=%s pacing=off (%d stereo frames/frame)",
		gbuc_opt.contrast_ramp, gbuc_opt.logging, gbuc_opt.sd_enabled ? "on" : "off",
		(int)gbuc_cpu_step_batch(&g_board.ctx),
		gbuc_opt.gray_blend, GBUC_AUDIO_ENABLED, GBUC_AUDIO_VOLUME,
		GBUC_AUDIO_DCBLOCK, GBUC_LOADER_SHIM ? "shim" : "off",
		(int)GBUC_SAMPLES_PER_FRAME);
}

/* plan.md §12 OD-9 (b) / **OD-18** / plan2-port §2 D30 — push the step batch onto the
 * machine. Its value is gbuc_opt.step_batch, seeded by gbuc_options_set_defaults() from
 * GBUC_STEP_BATCH (src/ctx.h) and NEVER read from the frontend: the §6.10 menu row was removed
 * by the owner's ruling of 2026-11-28, so the only knob is the build (-DGBUC_STEP_BATCH=<n>).
 * It is a setting, not state (src/state.c does not serialize it), and gbuc_ctx_reset() re-seeds
 * the compiled default, so EVERY path that (re)builds the machine re-applies it:
 * set_environment, reset, load_game and the option-change branch of retro_run. */
static void apply_step_batch(void)
{
	gbuc_cpu_set_step_batch(&g_board.ctx, gbuc_opt.step_batch);
}

/* plan.md §6.7 + plan2-port §4 P4b: push the menu switch onto the card model, the same
 * shape as apply_step_batch (a setting; every path that (re)builds the machine
 * re-applies it). Off reproduces §6.7: the model publishes nothing, MISO stays 0xFF. */
static void apply_sd_enabled(void)
{
	gbuc_sd_set_enabled(gbuc_board_sd(&g_board), gbuc_opt.sd_enabled);
}

/* -------------------------------------------------- EEPROM file (plan.md §6.6) */

/* minarch serves $SAVES_PATH/GBUC as the save directory (measured on tg5040:
 * "save dir: /mnt/SDCARD/Saves/GBUC", doc/device-logs/GBUC-blocks.txt), and
 * launch.sh creates it (plan.md §7), so the file is <that>/<rom basename>.SAV.
 * A frontend that serves no save directory falls back to the system directory; a
 * frontend that serves neither gets the "not persisted" WARN and nothing else. */
static const char *eeprom_dir(void)
{
	if (g_save_dir && g_save_dir[0])
		return g_save_dir;
	if (g_system_dir && g_system_dir[0])
		return g_system_dir;
	return NULL;
}

/* Load the saved array into the machine. Call after every (re)load/reset: the
 * machine reset erases the array (src/ctx.c's reset fill), the file restores it —
 * that is plan.md §9 M2's "high score survives reboot" on the core's own path. */
static void eeprom_file_open(void)
{
	struct gbuc_eeprom *e = gbuc_board_eeprom(&g_board);
	const char *dir = eeprom_dir();
	int r = gbuc_eeprom_file_open(e, &g_board.ctx, dir, g_have_rom ? g_rom_path : NULL);

	LOGI("eeprom file: %s (dir=%s, GBUC_EE_FILE=%d, path=%s)",
		r == 1 ? "loaded" : (r == 0 ? "no file, array stays erased" : "no target"),
		dir ? dir : "none", GBUC_EE_FILE, e->path[0] ? e->path : "<none>");
}

/* The forced flushes of plan.md §6.6 (unload, serialize). The ~10 s tick is the
 * model's own gate, so retro_run calls gbuc_eeprom_maybe_flush() per frame. */
static void eeprom_file_flush(const char *why)
{
	if (gbuc_eeprom_file_save(gbuc_board_eeprom(&g_board)) < 0)
		LOGW("eeprom: flush on %s failed (plan.md §6.6)", why);
}

/* The card image of plan2-port §4 P4b: the SAME directory §6.6 measured
 * (/mnt/SDCARD/Saves/GBUC on tg5040, launch.sh creates it) and the shared file name
 * doc/sdcard.md settled (SDCARD.IMG: one card per machine, not a folder, not per-ROM —
 * the LOADER's own job is reading and writing the files of OTHER titles).
 * Read-only: gbuc_sd_file_open() opens O_RDONLY and nothing in src/sd.c writes. */
static void sd_file_open(void)
{
	struct gbuc_sd *sd = gbuc_board_sd(&g_board);
	const char *dir = eeprom_dir();
	int r = gbuc_sd_file_open(sd, dir);

	LOGI("sd image: %s (dir=%s, GBUC_SD_ENABLED=%d, enabled=%d, path=%s, blocks=%llu)",
		r == 1 ? "read-only card in the slot"
			: (r == 0 ? "no target: plan.md §6.7's no-card branch (MISO answers 0xFF)"
				   : "target would not open"),
		dir ? dir : "none", GBUC_SD_ENABLED, gbuc_opt.sd_enabled,
		sd->path[0] ? sd->path : "<none>",
		(unsigned long long)gbuc_sd_blocks(sd));
}

void retro_set_video_refresh(retro_video_refresh_t cb)
{
	g_video = cb;
}

void retro_set_audio_sample(retro_audio_sample_t cb)
{
	(void)cb; /* GBUC emits whole frames: 735 samples at 44.1 kHz (plan.md §5) */
}

void retro_set_audio_sample_batch(retro_audio_sample_batch_t cb)
{
	g_audio_batch = cb;
}

void retro_set_input_poll(retro_input_poll_t cb)
{
	g_input_poll = cb;
}

void retro_set_input_state(retro_input_state_t cb)
{
	g_input_state = cb;
}

void retro_get_system_info(struct retro_system_info *info)
{
	memset(info, 0, sizeof(*info));
	info->library_name = GBUC_CORE_ID;
	info->library_version = GBUC_CORE_VERSION;
	info->valid_extensions = "hex";     /* plan.md §6.12, turn #12 */
	info->need_fullpath = false;
	info->block_extract = false;
	TRACE("retro_get_system_info: %s %s ext=%s need_fullpath=%d",
		info->library_name, info->library_version, info->valid_extensions,
		(int)info->need_fullpath);
}

void retro_get_system_av_info(struct retro_system_av_info *info)
{
	memset(info, 0, sizeof(*info));
	info->geometry.base_width   = GBUC_W;   /* native 84x48, turn #13 */
	info->geometry.base_height  = GBUC_H;
	info->geometry.max_width    = GBUC_W;   /* no border, minarch scales */
	info->geometry.max_height   = GBUC_H;
	info->geometry.aspect_ratio = (float)GBUC_W / (float)GBUC_H; /* 7:4 */
	info->timing.fps            = GBUC_FPS;
	info->timing.sample_rate    = GBUC_SAMPLE_RATE;
	TRACE("retro_get_system_av_info: %ux%u max %ux%u fps=%.2f sr=%.0f",
		(unsigned)info->geometry.base_width, (unsigned)info->geometry.base_height,
		(unsigned)info->geometry.max_width, (unsigned)info->geometry.max_height,
		(double)info->timing.fps, (double)info->timing.sample_rate);
}

void retro_set_controller_port_device(unsigned port, unsigned device)
{
	TRACE("retro_set_controller_port_device: port=%u device=%u", port, device);
	if (device != RETRO_DEVICE_JOYPAD)
		LOGI("port %u: GBUC exposes the Gamebuino keypad as JOYPAD only", port);
}

void retro_init(void)
{
	struct retro_perf_callback perf;

	LOGI("gbuc_libretro %s — M1: CPU steps behind board.c (%u cycles/frame in %u-cycle "
		"slices), picture = the plan.md §6.4 PCD8544 panel; the M0 card stays as the "
		"no-content screen",
		GBUC_CORE_VERSION, GBUC_CYCLES_PER_FRAME, GBUC_SLICE_CYCLES);

	memset(&perf, 0, sizeof(perf));
	if (g_env(RETRO_ENVIRONMENT_GET_PERF_INTERFACE, &perf)) {
		g_perf = perf;   /* wall clock for the §10.2 speed line */
		LOGI("frontend perf interface available (wall clock for the speed line)");
	} else {
		LOGI("no frontend perf interface: the speed line uses libc clock()");
	}
	TRACE("retro_init: perf interface done (get_time_usec=%s)",
		g_perf.get_time_usec ? "set" : "NULL");

	/* Handoff §7.5/§7.1: the machine exists from retro_init on; device models attach
	 * their I/O hooks inside gbuc_board_init() (timer + ioport), which runs after
	 * gbuc_ctx_init() clears the hook tables, and gbuc_ctx_reset() keeps them. */
	TRACE("retro_init: calling gbuc_board_init");
	gbuc_board_init(&g_board);
	gbuc_keys_zero(&g_keys);
	TRACE("retro_init: done (pc=0x%X sp=0x%X)", (unsigned)g_board.ctx.pc,
		(unsigned)g_board.ctx.sp);
}

void retro_deinit(void)
{
	TRACE("retro_deinit");
	/* plan.md §6.6: "flush on retro_unload_context" — a frontend may call deinit with no
	 * preceding unload, so both paths flush (the model costs nothing when nothing is
	 * dirty, so a second call is a counted skip, never a second write). */
	if (g_have_rom)
		eeprom_file_flush("deinit");
	LOGI("unloading (the EEPROM file flush is the plan.md §6.6 rule, wired into "
		"retro_unload_game / retro_serialize / the ~10 s tick of retro_run — plan2-port "
		"§4 P2 unit 2)");
	free(g_conv32);
	free(g_conv16);
	g_conv32 = NULL;
	g_conv16 = NULL;
}

void retro_reset(void)
{
	TRACE("retro_reset");
	/* The CPU port owns the reset path (plan.md §6.1: PC = 0, SP = RAMEND);
	 * board.c reseeds the pin levels and releases the keys with it.
	 *
	 * plan.md §6.6 + §9 M2, plan2-port §4 P2 unit 2: the machine reset ERASES the
	 * EEPROM array (src/ctx.c's reset fill), so the file is flushed before the reset
	 * and read back after it. That is the core's own "high score survives reboot". */
	eeprom_file_flush("reset");
	gbuc_board_reset(&g_board);
	apply_step_batch();   /* the reset re-seeded GBUC_STEP_BATCH (plan.md §12 OD-9 (b)) */
	apply_sd_enabled();
	eeprom_file_open();
	sd_file_open();   /* plan2-port §4 P4b: a reboot re-reads the card, like §6.6's file */
	g_frame = 0;
	g_audio_warn = 0;
	LOGI("reset: PC=0, SP=0x%X", (unsigned)g_board.ctx.sp);
}

/* ------------------------------------------------- LOADER vector (plan.md §12 OD-10/OD-11)
 *
 * GBUC ships and reads NO bootloader (OD-11, ratified 2026-11-26): what answers the
 * library's call at flash word 0x3FFE is our own ret (`shim`, the shipped default — the case
 * the library's own "No SD card or no LOADER.HEX" path covers) or the erased word (`off`, the
 * measuring stick). The decision lives in the machine: GBUC_LOADER_SHIM (src/board.h) is read by
 * gbuc_board_load_flash(), so the dev probes and the device run the same machine. It is not a
 * menu option since plan.md §12 **OD-14** (2026-11-30); the measuring stick is a build,
 * `make EXTRA_CFLAGS=-DGBUC_LOADER_SHIM=0` (wipe build/obj first, AGENTS.md). The user's
 * gamebuino_boot.hex overlay (`bios`) and the ask-the-frontend-to-exit mode (`require`) are
 * removed with the loader feature, together with their unmeasured RETRO_ENVIRONMENT_SHUTDOWN
 * probe. */

bool retro_load_game(const struct retro_game_info *game)
{
	struct ihex_stats st;

	/* A game switch without an unload must not lose the outgoing game's writes:
	 * the model's path is still the previous ROM's here, so the flush lands where it
	 * belongs (plan.md §6.6). */
	if (g_have_rom)
		eeprom_file_flush("game switch");

	TRACE("retro_load_game: enter (data=%p size=%lld path=%s)",
		(void *)(game ? game->data : NULL),
		game ? (long long)game->size : -1LL,
		(game && game->path) ? game->path : "none");

	if (!game || !game->data || game->size <= 0) {
		LOGE("GBUC: no .hex data in the content file");
		gbuc_message("GBUC: not a Gamebuino .hex file");
		return false;
	}

	size_t fi;

	/* plan.md §12 OD-10/OD-11: the core reads **no** bootloader, so the image starts erased
	 * and the app decodes into its own window; everything past the app stays 0xFF = erased
	 * flash. What answers flash word 0x3FFE is the shim set below, applied by
	 * gbuc_board_load_flash() (the dev probes measure the same machine). */
	memset(g_flash, 0xFF, sizeof(g_flash));

	if (ihex_load(game->data, (size_t)game->size, g_app, sizeof(g_app),
			&st) != 0) {
		const char *why = st.error[0] ? st.error : "load failed";

		LOGE("GBUC: %s", why);
		gbuc_message(why);            /* plan.md §9 M4: report, never crash */
		return false;
	}
	if (st.warning[0])
		LOGW("GBUC: %s", st.warning);
	TRACE("retro_load_game: ihex_load ok (%u bytes, crc 0x%08X)",
		(unsigned)st.bytes_written, (unsigned)st.crc32);
	if (st.bytes_dropped_boot)
		LOGI("GBUC: dropped %u bytes of the appended bootloader at 0x%X "
			"(no bootloader emulation, plan.md §6.1)",
			(unsigned)st.bytes_dropped_boot, (unsigned)GBUC_BOOT_REGION);
	if (st.bytes_kept_boot)
		LOGI("GBUC: loader: kept %u appended boot-section bytes from the content file "
			"(0x%04X..0x%04X; the core ships and reads no bootloader, plan.md §12 OD-11)",
			(unsigned)st.bytes_kept_boot, (unsigned)st.boot_min_addr,
			(unsigned)st.boot_max_addr);
	if (st.bytes_dropped_far)
		LOGI("GBUC: ignored %u data bytes outside the flash window", (unsigned)st.bytes_dropped_far);
	if (st.lines_after_eof)
		LOGI("GBUC: ignored %u line(s) after the end-of-file record",
			(unsigned)st.lines_after_eof);

	g_rom_size = st.size;
	g_rom_crc32 = st.crc32;
	g_have_rom = 1;
	g_frame = 0;
	g_audio_warn = 0;
	snprintf(g_rom_path, sizeof(g_rom_path), "%s", game->path ? game->path : "");

	/* The shim policy is the machine's own (GBUC_LOADER_SHIM, src/board.h) and is applied by
	 * gbuc_board_load_flash() to every image, so the dev probes measure the machine the device
	 * runs: shim writes our ret at word 0x3FFE, the -DGBUC_LOADER_SHIM=0 build leaves the
	 * erased word. No core option since plan.md §12 OD-14. */

	/* plan.md §12 **OD-12** (owner's ruling 2026-11-26: "we don't need so many options for the
	 * settings dump — just put the defaults into RAM"): the machine gets GBUC's authored
	 * defaults page at app-space 0x7780 (flash WORD 0x3BC0 - the guest resolves PROGMEM addresses as
	 * flash[Z >> 1], src/cpu.c:1566), unconditionally and with no core option. It is the page
	 * SETTINGS.HEX writes on a fresh console (src/settings.c: token 0xC001, contrast 60,
	 * backlight 0/255, ambient 800/980, volume 1/1, start-menu timer 255, battery thresholds
	 * 3500/3550/3700/3900 = BAT_LVL_* (library settings.c:84-87), player "John Smith"
	 * = restoreSettings.ino:3), so `settingsAvailable()` is true and the library takes the values
	 * out of flash instead of its compiled fallbacks - and every one of those values IS its
	 * fallback (the else-branch at Gamebuino.cpp:551-566 assigns the same constants, volume 1/1
	 * included — the pair stays 1/1 by the owner's ruling of 2026-12-06, doc/simulation-flaws.md §F21a:
	 * 7/7 would make the 2016-era titles audible at 1.3 dB off every 2015-era title, and COMMUNIT support
	 * is dropped), which is why this shape needs no knob: the levers stay where they were
	 * (gbuc_lcd_contrast_ramp, and the audio pair that left the menu on 2026-11-30: the
	 * code defaults GBUC_AUDIO_ENABLED / GBUC_AUDIO_VOLUME, plan.md §12 OD-15). Set BEFORE the pack, like the shim, so the dev
	 * probes measure the device's machine; the apply is per byte and never overwrites a byte the
	 * app owns. Measured cost: readSettings() costs cycles, so the page machine is not
	 * frame-identical to the erased one - panel stream identical on 4 of the 5 gate titles, sndfx
	 * moves (board_test stage 21 H); the frozen §10.1 hashes are the erased machine's. */
	gbuc_board_set_settings_page(&g_board, gbuc_settings_defaults);

	/* The app wins its WHOLE decoded window, 0xFF bytes included - an app's own 0xFF is
	 * content, not absence, and the pre-OD-10 rule "non-0xFF wins" corrupted every 0xFF
	 * byte of the app with a loader byte (measured 2026-11-28: blocks/braverats went
	 * lit=0 in bios mode). Outside the app's window the LOADER image keeps the bytes,
	 * which is exactly golden's shape: Bootloader.js decoded full 0x0000..0x7FFF, then
	 * the app decode over its own records. */
	for (fi = st.min_addr; fi <= st.max_addr && fi < sizeof(g_flash); fi++)
		g_flash[fi] = g_app[fi];

	/* handoff §7.5: pack the 32 KB image into ctx->flash (low byte at the even
	 * word, tail padded 0xFFFF = erased flash) and reset the machine. */
	gbuc_board_load_flash(&g_board, g_flash, GBUC_FLASH_SIZE);
	apply_step_batch();   /* the flash load resets the machine (plan.md §12 OD-9 (b)) */
	TRACE("retro_load_game: gbuc_board_load_flash done (pc=0x%X sp=0x%X halted=%d)",
		(unsigned)g_board.ctx.pc, (unsigned)g_board.ctx.sp, (int)g_board.ctx.halted);

	/* plan.md §12 OD-10: what answers the library's loader call (the icall to flash
	 * word 0x3FFE = byte 0x7FFC). Measured 2026-11-28: the idiom is in blocks (byte
	 * 0x1CD0), a2k (0x1774) and 101STARS (0x471A); braverats and sndfx have none and
	 * run app-only, which is why this is decided per ROM here and not in launch.sh. */
	{
		uint16_t at = 0;
		int calls = gbuc_board_find_loader_call(&g_board, &at);
		unsigned vector = (unsigned)g_board.ctx.flash[GBUC_LOADER_VECTOR];

		if (vector == 0x9508u) {
			LOGI("GBUC: loader: shim = our own ret at word 0x3FFE (no LOADER present, "
				"the case the library's own message covers)");
		} else if (vector != 0xFFFF) {
			LOGI("GBUC: loader: word 0x3FFE = 0x%04X from the loaded image",
				vector);
		} else {
			LOGI("GBUC: loader: off (GBUC_LOADER_SHIM=0), word 0x3FFE = erased flash%s",
				calls ? " and this ROM calls it" : "");
		}
		if (calls)
			LOGI("GBUC: loader: this ROM calls the LOADER vector (ldi r30,0xFE / "
				"ldi r31,0x3F / icall at byte 0x%04X)", (unsigned)at);
	}

	/* plan.md §12 OD-12: the settings page this machine now has, and what the ROM does with it.
	 * The numbers below are read back out of flash (gbuc_settings_byte), not out of the table, so
	 * the line describes the machine - the same rule as the loader line above. */
	{
		const struct gbuc_settings_census *sc = gbuc_board_settings_census(&g_board);
		uint16_t site = 0;
		int reads = gbuc_board_find_settings_read(&g_board, &site);

		LOGI("GBUC: settings: defaults page at 0x%04X (word 0x%04X) = %u of %u bytes written "
			"(%u kept by the app), token 0x%04X -> settingsAvailable()=%s; "
			"contrast=%u backlight=%u/%u ambient=%u/%u volume=%u/%u menu timer=%u "
			"battery=%u/%u/%u/%u player=\"%c%c%c%c%c%c%c%c%c%c\"",
			(unsigned)GBUC_SETTINGS_PAGE, (unsigned)GBUC_SETTINGS_WORDS,
			sc ? sc->placed : 0u, (unsigned)GBUC_SETTINGS_SIZE, sc ? sc->kept_app : 0u,
			(unsigned)gbuc_settings_token(&g_board.ctx),
			gbuc_settings_available(&g_board.ctx) ? "yes" : "no",
			(unsigned)gbuc_settings_byte(&g_board.ctx, GBUC_SET_OFF_CONTRAST),
			(unsigned)gbuc_settings_byte(&g_board.ctx, GBUC_SET_OFF_BKLIT_MIN),
			(unsigned)gbuc_settings_byte(&g_board.ctx, GBUC_SET_OFF_BKLIT_MAX),
			(unsigned)(gbuc_settings_byte(&g_board.ctx, GBUC_SET_OFF_LIGHT_MIN) |
				((uint16_t)gbuc_settings_byte(&g_board.ctx, GBUC_SET_OFF_LIGHT_MIN + 1u) << 8)),
			(unsigned)(gbuc_settings_byte(&g_board.ctx, GBUC_SET_OFF_LIGHT_MAX) |
				((uint16_t)gbuc_settings_byte(&g_board.ctx, GBUC_SET_OFF_LIGHT_MAX + 1u) << 8)),
			(unsigned)gbuc_settings_byte(&g_board.ctx, GBUC_SET_OFF_VOL_MAX),
			(unsigned)gbuc_settings_byte(&g_board.ctx, GBUC_SET_OFF_VOL_DEF),
			(unsigned)gbuc_settings_byte(&g_board.ctx, GBUC_SET_OFF_MENU_TIMER),
			(unsigned)(gbuc_settings_byte(&g_board.ctx, GBUC_SET_OFF_BAT_CRITIC) |
				((uint16_t)gbuc_settings_byte(&g_board.ctx, GBUC_SET_OFF_BAT_CRITIC + 1u) << 8)),
			(unsigned)(gbuc_settings_byte(&g_board.ctx, GBUC_SET_OFF_BAT_LOW) |
				((uint16_t)gbuc_settings_byte(&g_board.ctx, GBUC_SET_OFF_BAT_LOW + 1u) << 8)),
			(unsigned)(gbuc_settings_byte(&g_board.ctx, GBUC_SET_OFF_BAT_MED) |
				((uint16_t)gbuc_settings_byte(&g_board.ctx, GBUC_SET_OFF_BAT_MED + 1u) << 8)),
			(unsigned)(gbuc_settings_byte(&g_board.ctx, GBUC_SET_OFF_BAT_FULL) |
				((uint16_t)gbuc_settings_byte(&g_board.ctx, GBUC_SET_OFF_BAT_FULL + 1u) << 8)),
			gbuc_settings_byte(&g_board.ctx, GBUC_SET_OFF_USERNAME + 0),
			gbuc_settings_byte(&g_board.ctx, GBUC_SET_OFF_USERNAME + 1),
			gbuc_settings_byte(&g_board.ctx, GBUC_SET_OFF_USERNAME + 2),
			gbuc_settings_byte(&g_board.ctx, GBUC_SET_OFF_USERNAME + 3),
			gbuc_settings_byte(&g_board.ctx, GBUC_SET_OFF_USERNAME + 4),
			gbuc_settings_byte(&g_board.ctx, GBUC_SET_OFF_USERNAME + 5),
			gbuc_settings_byte(&g_board.ctx, GBUC_SET_OFF_USERNAME + 6),
			gbuc_settings_byte(&g_board.ctx, GBUC_SET_OFF_USERNAME + 7),
			gbuc_settings_byte(&g_board.ctx, GBUC_SET_OFF_USERNAME + 8),
			gbuc_settings_byte(&g_board.ctx, GBUC_SET_OFF_USERNAME + 9));
		if (reads)
			LOGI("GBUC: settings: this ROM reads the page at word 0x%04X (byte 0x%04X) = "
				"ldi r30,0x80 / ldi r31,0x77 (%d site%s in the image; readSettings() reads "
				"offsets 22..39 only)",
				(unsigned)site, (unsigned)(2u * site), reads, reads == 1 ? "" : "s");
		else
			LOGI("GBUC: settings: this ROM never reads the page (no ldi r31,0x77 site) - "
				"the defaults page is inert for it");
	}

	/* plan.md §6.6: the saved EEPROM array comes back AFTER the reset the flash load
	 * just did (the reset erases it), and BEFORE the first retro_run. */
	eeprom_file_open();
	apply_sd_enabled();
	sd_file_open();   /* plan2-port §4 P4b: the card is per-MACHINE (doc/sdcard.md: the
	                 * loader's job needs one shared card), so a game switch re-points the
	                 * same image instead of picking a per-ROM one. */

	/* A new game is a new measurement: restart the speed window and the stub
	 * counters so a log line can be read as "this game did this". */
	gbuc_diag_reset(gbuc_board_diag(&g_board));
	g_perf_t_base = 0.0;
	g_perf_c_base = gbuc_board_cycles_ran(&g_board);
	TRACE("retro_load_game: diag+perf window reset, done");

	LOGI("loaded %s: %u bytes of Intel HEX text -> %u bytes at 0x%04X..0x%04X, "
		"crc32=0x%08X, %u data records", game->path ? game->path : "<memory>",
		(unsigned)game->size, (unsigned)st.bytes_written, (unsigned)st.min_addr,
		(unsigned)st.max_addr, g_rom_crc32, (unsigned)st.data_records);
	return true;
}

void retro_unload_game(void)
{
	TRACE("retro_unload_game");
	if (g_have_rom)
		eeprom_file_flush("unload");   /* plan.md §6.6, before the machine is wiped */
	gbuc_sd_file_close(gbuc_board_sd(&g_board));   /* P4b: the fd is per machine, close it */
	g_have_rom = 0;
	g_rom_size = 0;
	g_rom_crc32 = 0;
	g_frame = 0;
	g_audio_warn = 0;
	memset(g_flash, 0xFF, sizeof(g_flash));
	gbuc_board_load_flash(&g_board, g_flash, GBUC_FLASH_SIZE);
}

bool retro_load_game_special(unsigned type, const struct retro_game_info *info,
	size_t num)
{
	(void)type;
	(void)info;
	(void)num;
	return false; /* single screen, single content */
}

void retro_cheat_reset(void)
{
	/* No cheat API use in GBUC v1 (plan.md §6.12: CHEATS: none). */
}

void retro_cheat_set(unsigned index, bool enabled, const char *code)
{
	(void)index;
	(void)enabled;
	(void)code;
}

unsigned retro_get_region(void)
{
	return RETRO_REGION_NTSC;
}

size_t retro_get_memory_size(unsigned id)
{
	(void)id;
	return 0; /* SRAM window is exposed by ctx.c at M1 (plan.md §6.2) */
}

void *retro_get_memory_data(unsigned id)
{
	(void)id;
	return NULL;
}

/* -------------------------------------------------------------- save state */

/* plan.md §6.11 / plan2-port §4 P5. The payload layout is src/state.c's;
 * GBUC_STATE_FLASH is the layout line measured on both sides: at 1 the 32 KB flash array
 * is emitted (40 658 B), at 0 it is not (7890 B, the SHIPPED default, which is what
 * plan.md §6.11 asks for — its own line says the flash "does not need to be included:
 * the front end reloads the ROM path on demand"). Sizes and the round-trip proof:
 * tests/board_test stage 19 and tests/probe_restart --state/--restore.
 *
 * A restore rebuilds the two things a payload of bytes cannot carry:
 *   - the bus hook chains (POINTERS: ctx.h's save-state note) → gbuc_board_hooks_attach;
 *   - the §6.6 file's relation to the restored 1 KB array → gbuc_eeprom_file_sync, which
 *     marks the array dirty so the NEXT flush saves it. The file is never read over a
 *     state — gbuc_eeprom_file_open() is the reboot path (plan.md §9 M2), not this one.
 * The PIN bytes are re-published from the LIVE pad: the payload carries no keys (§6.11
 * "input: none (transient)"), and a stale PIN byte answers a button nobody presses.
 */
size_t retro_serialize_size(void)
{
	size_t n = gbuc_state_size();

	TRACE("retro_serialize_size -> %u (version %u, GBUC_STATE_FLASH=%d)",
		(unsigned)n, GBUC_STATE_VERSION, GBUC_STATE_FLASH);
	return n;
}

bool retro_serialize(void *data, size_t size)
{
	const struct gbuc_state_census *c;

	TRACE("retro_serialize: enter (size=%u, need %u)",
		(unsigned)size, (unsigned)gbuc_state_size());
	if (size < gbuc_state_size()) {
		LOGE("savestate: the front end offered %zu B, the payload needs %zu B",
			size, gbuc_state_size());
		return false;
	}
	eeprom_file_flush("serialize");   /* plan.md §6.6: the state and the file agree */
	if (!gbuc_state_serialize(&g_board, data, size, g_rom_crc32, g_rom_size))
		return false;
	c = gbuc_state_census();
	TRACE("retro_serialize: %u B (version %u, fnv1a 0x%08X, flash %s, saves=%llu, "
		"frames=%llu)",
		(unsigned)size, GBUC_STATE_VERSION, (unsigned)c->last_fnv,
		GBUC_STATE_FLASH ? "in payload" : "NOT in payload",
		(unsigned long long)c->saves, (unsigned long long)g_frame);
	return true;
}

bool retro_unserialize(const void *data, size_t size)
{
	struct gbuc_state_refusal why;
	const struct gbuc_state_census *c;
	char msg[256];

	TRACE("retro_unserialize: enter (size=%u)", (unsigned)size);
	if (!gbuc_state_deserialize(&g_board, data, size, g_rom_crc32, g_rom_size, &why)) {
		/* plan.md §6.11: "refused with a message". state.c logs the full text with the
		 * numbers; risk R10 is a SILENT cross-game save, so the front end sees it too —
		 * tg5040 has a toast, not a terminal. */
		gbuc_state_refusal_message(&why, msg, sizeof(msg));
		gbuc_message(msg);
		return false;
	}

	gbuc_board_hooks_attach(&g_board);
	gbuc_eeprom_file_sync(gbuc_board_eeprom(&g_board), &g_board.ctx, eeprom_dir(),
						   g_have_rom ? g_rom_path : NULL);
	/* plan2-port §4 P4b: the restored block carries the image PATH, not the fd (a handle
	 * is in the pointer class state.h excludes), so the restore opens it here. A card
	 * that is gone by restore time leaves the model in plan.md §6.7's no-card branch. */
	{
		struct gbuc_sd *sd = gbuc_board_sd(&g_board);
		int sr = gbuc_sd_set_path(sd, sd->path[0] ? sd->path : NULL);

		TRACE("retro_unserialize: sd image %s (path=%s, blocks=%llu)",
			sr == 1 ? "re-opened" : (sr == 0 ? "no path in the state" : "would not open"),
			sd->path[0] ? sd->path : "<none>",
			(unsigned long long)gbuc_sd_blocks(sd));
		(void)gbuc_diag_sd_card(gbuc_board_diag(&g_board), sd->present, sd->blocks);
	}
	gbuc_board_set_keys(&g_board, &g_keys);
	c = gbuc_state_census();
	TRACE("retro_unserialize: restored %u B (fnv1a 0x%08X, loads=%llu, refused=%llu, "
		"pc=0x%X cycles=%llu ee_writes=%llu)",
		(unsigned)size, (unsigned)c->last_fnv, (unsigned long long)c->loads,
		(unsigned long long)c->refused, (unsigned)g_board.ctx.pc,
		(unsigned long long)g_board.ctx.cycles,
		(unsigned long long)gbuc_board_eeprom(&g_board)->write_ok);
	return true;
}

/* --------------------------------------------------------------------- run */

void retro_run(void)
{
	static const unsigned ids[14] = {
		RETRO_DEVICE_ID_JOYPAD_B,     RETRO_DEVICE_ID_JOYPAD_Y,
		RETRO_DEVICE_ID_JOYPAD_SELECT,RETRO_DEVICE_ID_JOYPAD_START,
		RETRO_DEVICE_ID_JOYPAD_UP,    RETRO_DEVICE_ID_JOYPAD_DOWN,
		RETRO_DEVICE_ID_JOYPAD_LEFT,  RETRO_DEVICE_ID_JOYPAD_RIGHT,
		RETRO_DEVICE_ID_JOYPAD_A,     RETRO_DEVICE_ID_JOYPAD_X,
		RETRO_DEVICE_ID_JOYPAD_L,     RETRO_DEVICE_ID_JOYPAD_R,
		RETRO_DEVICE_ID_JOYPAD_L2,    RETRO_DEVICE_ID_JOYPAD_R2,
	};
	unsigned k;
	bool updated = false;
	int16_t lx = 0, ly = 0;

	TRACE("retro_run: enter (frame %u, rom=%d, pixfmt=%d, have_rom=%d)",
		(unsigned)g_frame, (int)g_have_rom, (int)g_pixfmt, (int)g_have_rom);

	/* The frame's wall time, for the perf line's `dt=` field only (measured before the
	 * machine runs, so it is what the FRONTEND spent on the previous frame). The delivery
	 * size never follows it: the plan.md §5 contract is 735 stereo frames per frame
	 * (plan2-port D28 shipped `off`, removed from the menu by plan.md §12 OD-14). */
	{
		const double t = wall_seconds();

		if (g_frame_have_t) {
			const double dt = t - g_frame_t_last;
			if (dt > 1.0 / 4000.0 && dt < 1.0 / 4.0)
				g_frame_dt += (dt - g_frame_dt) * 0.1;   /* EMA, ~10 frames */
		}
		g_frame_t_last = t;
		g_frame_have_t = 1;
	}

	/* One poll per frame (plan.md §6.9), MASK-first with a per-bit fallback (ratified by the owner
	 * 2026-11-30 as the "middle" shape): read the MASK when the frontend advertises bitmasks; only
	 * when the MASK reports nothing do we poll the 14 ids. Authoritative MASK -> 3 calls/frame and no
	 * chance of a phantom key from the per-bit path; a frontend that advertises bitmasks and answers
	 * the MASK with 0 is still served (fallback in every idle frame, 17 calls/frame). Not a device fix:
	 * tg5040's MASK carries the presses (measured on both 101STARS logs, `keys: B=00 C=00 D=10 ->
	 * PINB=DF PINC=FB PIND=E7`), and `pad=0x0000` in the perf lines is the once-per-60-frames sample
	 * (`GBUC_PERF_LOG_FRAMES`, flaws §F6). Proof: `tests/hostview --mask off` (fallback) and
	 * `--bits-stub=VAL` (a spurious per-bit source, which the MASK path must ignore). */
	if (g_input_poll)
		g_input_poll();
	g_pad = 0;
	if (g_input_state) {
		if (g_have_bitmasks) {
			g_pad = (uint32_t)g_input_state(0, RETRO_DEVICE_JOYPAD, 0,
				RETRO_DEVICE_ID_JOYPAD_MASK);
		}
		if (!g_pad) {
			for (k = 0; k < 14; k++)
				if (g_input_state(0, RETRO_DEVICE_JOYPAD, 0, ids[k]))
					g_pad |= 1u << ids[k];
		}
		/* Left stick, same poll (plan.md §6.9: dpad + left stick, 30%
		 * deadzone — the deadzone is applied in input.c). A frontend with no
		 * analog device returns 0. */
		lx = (int16_t)g_input_state(0, RETRO_DEVICE_ANALOG,
			RETRO_DEVICE_INDEX_ANALOG_LEFT, RETRO_DEVICE_ID_ANALOG_X);
		ly = (int16_t)g_input_state(0, RETRO_DEVICE_ANALOG,
			RETRO_DEVICE_INDEX_ANALOG_LEFT, RETRO_DEVICE_ID_ANALOG_Y);
	}

	/* Keypad -> the §6.3 open-collector model (PB0/PB1/PC3/PD2/PD4/PD6/PD7). */
	gbuc_keys_update(&g_keys, g_pad, lx, ly);
	gbuc_board_set_keys(&g_board, &g_keys);

	if (g_env(RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE, &updated) && updated) {
		if (gbuc_options_read(g_env)) {
			apply_step_batch();   /* plan.md §12 OD-9 (b): the machine follows the code default */
			apply_sd_enabled();   /* plan2-port §4 P4b: the card switch follows the menu */
			LOGI("options: contrast=%d logging=%d sd=%s | code defaults: "
				"batch=%d gray=%d rng=random audio=%d vol=%d dcblock=%d loader=%s pacing=off (%d stereo frames/frame)",
				gbuc_opt.contrast_ramp, gbuc_opt.logging,
				gbuc_opt.sd_enabled ? "on" : "off",
				(int)gbuc_cpu_step_batch(&g_board.ctx),
				gbuc_opt.gray_blend,
				GBUC_AUDIO_ENABLED, GBUC_AUDIO_VOLUME,
				GBUC_AUDIO_DCBLOCK, GBUC_LOADER_SHIM ? "shim" : "off",
				(int)GBUC_SAMPLES_PER_FRAME);
		}
	}

	/* plan2-port §F14 addendum 6 — the RAM-seed switch, OFF in the shipped build.
	 *
	 * Measured on the host (tests/probe_restart --pokeframe1=0x712=8A,0x713=04): seeding the app's
	 * object base pair 0x0712:0x0713 = 0x048A at the frame-0/frame-1 boundary keeps Timer1 alive
	 * (the app's own `st Z,r22` at pc=0x233C writes base+0x7E instead of the register file, so
	 * TCCR1B stays 0x04), the app takes ~136 IRQ/frame instead of 16, and our core streams a SECOND
	 * page (panel data=1008, frames=2, against 504/1 unseeded). It is a compile-time knob because the
	 * seed is a named guest-RAM cell at a named frame boundary — the §F14 C-C hypothesis (does the
	 * app's PROGMEM chain ptr+0xBB9 fill that cell on real hardware?) becomes device-testable with
	 * it, and the device census row below is the measurement. Shipped default: 0 = no seed, no code.
	 */
#ifndef GBUC_SEED_F1
#define GBUC_SEED_F1 0
#endif
/* plan2-port §F14 addendum 8 — the TICK seed, also OFF in the shipped build.
 * With -DGBUC_SEED_T1=1 the core writes TCCR1B = 0x09 (CTC, prescale 1 = the loader-era value) at the
 * frame-0/frame-1 boundary. Host measurement: the app keeps sending pages in frames 2..6 (3 000 SPDR
 * bytes against 1 039 with the base seed alone), but with D/C low (PORTC=0x03), so the panel counts them
 * as commands (data stays 504, lit=0) — the experiment asks the device the same question the host cannot
 * settle alone: is the missing state the inherited Timer1 tick?
 */
#ifndef GBUC_SEED_T1
#define GBUC_SEED_T1 0
#endif
#define GBUC_SEED_T1_REG 0x81u   /* TCCR1B */
#define GBUC_SEED_T1_VAL 0x09u

#define GBUC_SEED_F1_ADDR 0x712u   /* the app's base pair low byte; 0x713 = 0x048A>>8 */
#define GBUC_SEED_F1_ADDR2 0x713u
#define GBUC_SEED_F1_VAL 0x8Au
#define GBUC_SEED_F1_VAL2 0x04u

	/* The frame budget (plan.md §5): 266 666 AVR cycles in 4096-cycle slices.
	 * The PCD8544 panel drains inside that loop through the SPDR/PORTC hooks
	 * board.c attaches (plan.md §6.4), so there is nothing to post-process.
	 * Audio drains hang off the same loop at §6.5 (M2): nothing to drain yet. */
	if (g_have_rom) {
		g_frame_cycle = g_board.ctx.cycles;   /* the plan.md §5 window start */
		gbuc_board_run_frame(&g_board);

#if GBUC_SEED_F1 || GBUC_SEED_T1
		if (g_board.frames_ran == 1u) {   /* the frame-0/frame-1 boundary, behind the app's .bss clear */
#if GBUC_SEED_T1
			gbuc_mem_write(&g_board.ctx, GBUC_SEED_T1_REG, GBUC_SEED_T1_VAL);
			gbuc_log(RETRO_LOG_INFO, "seedT1: TCCR1B=0x%02X at frame 1 (now 0x%02X) — §F14 addendum 8",
				GBUC_SEED_T1_VAL, gbuc_mem_read(&g_board.ctx, GBUC_SEED_T1_REG));
#endif
#if GBUC_SEED_F1
			gbuc_mem_write(&g_board.ctx, GBUC_SEED_F1_ADDR, GBUC_SEED_F1_VAL);
			gbuc_mem_write(&g_board.ctx, GBUC_SEED_F1_ADDR2, GBUC_SEED_F1_VAL2);
			gbuc_log(RETRO_LOG_INFO, "seed: 0x%03X=%02X 0x%03X=%02X at frame 1 "
				   "(now 0x%02X:%02X) — §F14 addendum 6 experiment",
				   GBUC_SEED_F1_ADDR, GBUC_SEED_F1_VAL, GBUC_SEED_F1_ADDR2, GBUC_SEED_F1_VAL2,
				   gbuc_mem_read(&g_board.ctx, GBUC_SEED_F1_ADDR),
				   gbuc_mem_read(&g_board.ctx, GBUC_SEED_F1_ADDR2));
#endif
		}
#endif

		/* plan.md §6.6: "flush ... every ~10 s of gameplay" — counted on the machine
		 * clock (10 s x 16 MHz = 160 000 000 cycles = 600 frames), and only when the
		 * array is dirty. plan2-port §4 P2 unit 2. */
		gbuc_eeprom_maybe_flush(gbuc_board_eeprom(&g_board), &g_board.ctx);

		/* plan.md §6.4: the 1-bit panel stream -> 84x48 0RGB1555, white level from
		 * the contrast-ramp option. The §6.4 temporal blend is the M2 unit, so the
		 * gray-blend depth stays a code default with no consumer here
		 * (gbuc_opt.gray_blend, plan.md §12 OD-17): the panel is composed 1-bit, exactly
		 * as the library drives it, and the library's own dithering is the 4-shade appearance. */
		gbuc_board_compose(&g_board, g_fb, gbuc_options_white_level());
		LOGD("frame %u: lcd %s, %u lit, vop=%u, x=%u y=%u, %llu data bytes, "
			"%llu frames sent, %llu ignored (in reset), %llu with CE high", (unsigned)g_frame,
			gbuc_lcd_mode_name(gbuc_board_lcd(&g_board)),
			gbuc_lcd_lit_pixels(gbuc_board_lcd(&g_board)),
			(unsigned)gbuc_board_lcd(&g_board)->vop,
			(unsigned)gbuc_board_lcd(&g_board)->x,
			(unsigned)gbuc_board_lcd(&g_board)->y,
			(unsigned long long)gbuc_board_lcd(&g_board)->bytes_data,
			(unsigned long long)gbuc_board_lcd(&g_board)->frames_sent,
			(unsigned long long)gbuc_board_lcd(&g_board)->bytes_ignored,
			(unsigned long long)gbuc_board_lcd(&g_board)->bytes_ce_high);

		/* plan.md §6.5, plan2-port §4 P3 units 1-2: the Timer2 write stream of this frame
		 * -> 735 samples. The window is the frame BUDGET (266 666 cycles), not the
		 * cycles the CPU ran: a halted machine (plan.md §9 M4 — a halted core keeps
		 * producing frames) is silent, never a click, and every frame costs exactly 735
		 * samples at the declared 44 100 Hz. Volume/mute are the plan.md §12 **OD-15** code
		 * defaults (GBUC_AUDIO_VOLUME = 100 = unity, GBUC_AUDIO_ENABLED = 1, src/audio.h, no
		 * menu entry); the DC-block side is the machine's build default (GBUC_AUDIO_DCBLOCK,
		 * plan.md §12 OD-14). */
		gbuc_audio_frame(gbuc_board_audio(&g_board), g_frame_cycle, GBUC_CYCLES_PER_FRAME,
			g_audio, GBUC_SAMPLES_PER_FRAME, gbuc_opt.audio_enabled,
			(unsigned)gbuc_opt.audio_volume);
		LOGD("audio: w=%llu samples=%llu peak=%d rms=%d dc=%d muted=%llu lost=%llu "
			"chg=%u ac=%d tone=%u.%02uHz dc_n=%llu gaps=%llu/%llu/%llu "
			"mode=%u d=%u dw=%llu frz=%llu "
			"(audio=%d vol=%d dcblock=%d, GBUC_AUDIO_GOLDEN=%d GBUC_AUDIO_DCBLOCK=%d "
			"GBUC_AUDIO_MODE=%d GBUC_AUDIO_RC=%d)",
			(unsigned long long)g_board.audio.w,
			(unsigned long long)g_board.audio.samples,
			(int)g_board.audio.peak_frame, (int)g_board.audio.rms_frame,
			(int)g_board.audio.dc, (unsigned long long)g_board.audio.muted,
			(unsigned long long)g_board.audio.events_lost,
			(unsigned)g_board.audio.chg_frame,
			(int)gbuc_audio_ac_frame(&g_board.audio),
			(unsigned)(g_board.audio.tone_hz100 / 100u),
			(unsigned)(g_board.audio.tone_hz100 % 100u),
			(unsigned long long)g_board.audio.dc_n,
			(unsigned long long)(g_board.audio.gap_n ? g_board.audio.gap_min : 0u),
			(unsigned long long)(g_board.audio.gap_n ? g_board.audio.gap_sum / g_board.audio.gap_n : 0u),
			(unsigned long long)g_board.audio.gap_max,
			(unsigned)g_board.audio.mode_cur, (unsigned)(g_board.audio.d16 >> 8),
			(unsigned long long)g_board.audio.wave_changed,
			(unsigned long long)g_board.audio.wave_frozen,
			gbuc_opt.audio_enabled, gbuc_opt.audio_volume, (int)g_board.audio.dcblock,
			GBUC_AUDIO_GOLDEN, GBUC_AUDIO_DCBLOCK, GBUC_AUDIO_MODE, GBUC_AUDIO_RC);
	} else {
		/* No content: the M0 packaging test card (plan.md §9 M0). minarch always
		 * starts this core with a .hex, so this is the diagnostic screen a core
		 * launched without a game shows; the M0 device checklist uses it. Silent. */
		gbuc_pattern_render(g_fb, g_frame, gbuc_options_white_level(), g_pad);
		memset(g_audio, 0, sizeof(g_audio));
	}
	emit_frame();

	/* One batch per frame, plan.md §5: the frame's 735 samples at 44.1 kHz, as the
	 * OCR2B model made them (plan.md §6.5, plan2-port §4 P3 unit 1); the no-content card
	 * is silence. Mono on the machine, stereo on the wire: every sample goes out on both
	 * channels, once per frame, in the frame's own order — the delivery size is the contract,
	 * never a function of the frame's wall time (plan2-port D28 shipped `off`, menu option
	 * removed by plan.md §12 OD-14). */
	if (g_audio_batch) {
		unsigned i;

		for (i = 0; i < GBUC_SAMPLES_PER_FRAME; i++) {
			const uint32_t v = (uint32_t)(uint16_t)g_audio[i];
			g_audio_st[i] = (int32_t)(v * 0x00010001u);   /* L = R = the sample */
		}
		g_audio_batch((const int16_t *)g_audio_st, GBUC_SAMPLES_PER_FRAME);
	}

	g_frame++;

	/* One line per second of gameplay: the plan.md §10.2 numerator (AVR cycles/s
	 * against the 16 MHz target), where the CPU is, what the panel is doing, and
	 * the stub-touch counters. On tg5040 this is what turns "the app hung" into a
	 * number + a PC + a named stub, and it is INFO: readable with gbuc_logging
	 * off. The watch fires a WARN when the panel stops changing while the CPU
	 * keeps burning cycles - the shape of a guest busy-wait on a register no
	 * model answers yet (plan.md §6.6/§6.7/§6.8). */
	if (g_have_rom && (g_frame % GBUC_PERF_LOG_FRAMES) == 0u) {
		struct gbuc_lcd *l = gbuc_board_lcd(&g_board);
		struct gbuc_diag *d = gbuc_board_diag(&g_board);
		char sum[GBUC_DIAG_SUMMARY_LEN];
		char bus[96];
		const uint64_t cycles = gbuc_board_cycles_ran(&g_board);
		const double t = wall_seconds();
		double mcs = 0.0;
		int watch;

		if (g_perf_t_base > 0.0 && t > g_perf_t_base)
			mcs = (double)(cycles - g_perf_c_base) / (t - g_perf_t_base) / 1000000.0;
		g_perf_t_base = t;
		g_perf_c_base = cycles;

		gbuc_diag_summary(d, sum, sizeof(sum));
		gbuc_bus_summary(&g_board.ctx, bus, sizeof(bus));

		LOGI("perf: %.2f M AVR cycles/s = %.0f%% of 16 MHz | frame %llu PC=0x%X "
			"halted=%d stalls=%llu pad=0x%04X batch=%d isr=%llu | lcd %s lit=%u sent=%llu dc_hi=%llu byte=0x%02X | "
			"audio w=%llu chg=%u ac=%d tone=%u.%02uHz rms=%d peak=%d gaps=%llu/%llu/%llu "
			"| av=%u stereo frames/frame (%u int16) dt=%.2fms | %s | %s",
			mcs, mcs * 6.25, (unsigned long long)g_board.frames_ran,
			(unsigned)g_board.ctx.pc, (int)g_board.ctx.halted,
			(unsigned long long)g_board.stalls, g_pad,
			(int)gbuc_cpu_step_batch(&g_board.ctx),   /* plan.md §12 OD-9 (b) */
			(unsigned long long)g_board.ctx.irq_taken,   /* vectors taken since reset: F19's ISR cadence */
			gbuc_lcd_mode_name(l), (unsigned)gbuc_lcd_lit_pixels(l),
			(unsigned long long)l->bytes_data,
			(unsigned long long)l->bytes_dc_high, (unsigned)l->mode_byte,
			(unsigned long long)g_board.audio.w,
			(unsigned)g_board.audio.chg_frame,
			(int)gbuc_audio_ac_frame(&g_board.audio),
			(unsigned)(g_board.audio.tone_hz100 / 100u),
			(unsigned)(g_board.audio.tone_hz100 % 100u),
			(int)g_board.audio.rms_frame, (int)g_board.audio.peak_frame,
			(unsigned long long)(g_board.audio.gap_n ? g_board.audio.gap_min : 0u),
			(unsigned long long)(g_board.audio.gap_n ? g_board.audio.gap_sum / g_board.audio.gap_n : 0u),
			(unsigned long long)g_board.audio.gap_max,
			(unsigned)GBUC_SAMPLES_PER_FRAME, (unsigned)(2u * GBUC_SAMPLES_PER_FRAME),
			g_frame_dt * 1000.0,
			sum, bus);

		/* plan.md §12 OD-26 (2026-12-06): the SAME facts in a line the device keeps. The tg5040 logger
		 * cuts a line at 1083 chars (measured on the COMMUNIT run: every `perf:` row there ends mid-
		 * `spm`, so the self-programming census never reaches the log). This line is ~200 chars and
		 * carries only what a silent-audio / no-card question needs: the amplitude axis the guest
		 * actually drives (OCR2B values), the frame's loudness in dB, the card census, the SPM census
		 * and the boot-section executions. */
		{
			const struct gbuc_sd *sd = gbuc_board_sd(&g_board);
			/* COMMUNIT's song buffer as the machine sees it. COMMUNIT.HEX self-programs 1024 bytes at program
			 * byte 0x7380 (the patched library's SOUNDBUFFER_OFFSET = 0x7380, word 0x39C0) and plays it as
			 * track 0/1; playTrack() reads 0xFFFF as end-of-track. So the leading words tell the whole story:
			 * 0xFFFF... = the song read was answered with erased bytes, the game programmed an empty song and
			 * the audio axis is the silence floor. Measured 2026-12-06 on the device
			 * (GBUC-2026-12-06-communit-2.txt: vals 0..2, -48..-54 dBFS, spm 536/512/8/8, boot 5408) and
			 * reproduced on the host by a 0xFF-filled SOUND.DAT: -54 dB, 7 writes, same spm/boot census. */
			char song[8 * 5 + 1];
			size_t song_at = 0;

			song[0] = '\0';
			for (unsigned sk = 0u; sk < 8u; sk++)
				song_at += (size_t)snprintf(song + song_at, sizeof(song) - song_at, "%s%04X",
				                                sk ? " " : "", g_board.ctx.flash[0x39C0u + sk]);

			LOGI("key: f=%llu pc=0x%X | audio w=%llu vals=%u..%u chg=%u ac=%d peak=%d db=%d "
				"| song@0x7380 %s | sd %s cmd17=%llu bytes=%llu zero=%llu oob=%llu "
				"| spm e=%llu ld=%llu er=%llu pg=%llu ref=%llu/%llu/%llu win=%llu | boot=%llu",
				(unsigned long long)g_board.frames_ran, (unsigned)g_board.ctx.pc,
				(unsigned long long)g_board.audio.w,
				(unsigned)g_board.audio.val_min, (unsigned)g_board.audio.val_max,
				(unsigned)g_board.audio.chg_frame,
				(int)gbuc_audio_ac_frame(&g_board.audio),
				(int)(g_board.audio.peak_frame ? g_board.audio.peak_frame : g_board.audio.peak),
				gbuc_audio_peak_db(&g_board.audio),
				song,
				sd->present ? "card" : "nocard",
				(unsigned long long)sd->cmd[GBUC_SD_CMD17],
				(unsigned long long)sd->bytes_sent,
				(unsigned long long)sd->zeros,
				(unsigned long long)sd->out_of_range,
				(unsigned long long)g_board.ctx.spm_writes,
				(unsigned long long)g_board.ctx.spm_loads,
				(unsigned long long)g_board.ctx.spm_erases,
				(unsigned long long)g_board.ctx.spm_pages,
				(unsigned long long)g_board.ctx.spm_priv_fail,
				(unsigned long long)g_board.ctx.spm_ee_block,
				(unsigned long long)g_board.ctx.spm_noenable,
				(unsigned long long)g_board.ctx.spm_window_expired,
				(unsigned long long)g_board.ctx.boot_exec);
		}

		/* Device-visible switch of the buzz census: the frame that ends this line
		 * transitioned the output more often than golden's own AudioPlayer ever does
		 * on any corpus title (17, measured above), so what the piezo is being fed is
		 * the model's own ramps, not a tone the guest wrote. Fires with gbuc_logging
		 * off. `mode=/GBUC_AUDIO_DCBLOCK=` names the side of the knobs it fired on. */
		if (g_board.audio.chg_frame > GBUC_AUDIO_CHG_ALARM) {
			LOGW("audio: frame %llu made %u sample transitions (golden's own "
				"AudioPlayer never exceeds %u on any corpus title). duty=%u "
				"rms=%d ac=%d tone=%u.%02uHz, OCR2B writes %llu (gaps %llu..%llu cycles), "
				"mode=%u dc=%d dc_n=%llu, dcblock=%d (build default GBUC_AUDIO_DCBLOCK=%d) "
				"GBUC_AUDIO_MODE=%d. "
				"chg>17 = the model is moving the level itself: the DC-block's running mean "
				"(dc_n) has a time constant of dc_n samples, so it never settles and every "
				"sample of the frame differs from the last. Compare per frame: "
				"tools/audio-compare.sh %s %llu",
				(unsigned long long)g_board.frames_ran, (unsigned)g_board.audio.chg_frame,
				(unsigned)GBUC_AUDIO_CHG_ALARM,
				(unsigned)(g_board.audio.d16 >> 8),
				(int)g_board.audio.rms_frame, (int)gbuc_audio_ac_frame(&g_board.audio),
				(unsigned)(g_board.audio.tone_hz100 / 100u),
				(unsigned)(g_board.audio.tone_hz100 % 100u),
				(unsigned long long)g_board.audio.w,
				(unsigned long long)(g_board.audio.gap_n ? g_board.audio.gap_min : 0u),
				(unsigned long long)g_board.audio.gap_max,
				(unsigned)g_board.audio.mode_cur,
				(int)g_board.audio.dc, (unsigned long long)g_board.audio.dc_n,
				(int)g_board.audio.dcblock, GBUC_AUDIO_DCBLOCK, GBUC_AUDIO_MODE,
				g_rom_path, (unsigned long long)g_board.frames_ran);
			g_audio_warn++;
			if (g_audio_warn == GBUC_AUDIO_WARN_MAX) {
				LOGW("audio: %llu frames in this run tripped the transition WARN; "
					"GBUC.txt keeps the first %u, the rest are suppressed",
					(unsigned long long)g_audio_warn, (unsigned)GBUC_AUDIO_WARN_MAX);
			} else if (g_audio_warn > GBUC_AUDIO_WARN_MAX) {
				g_audio_warn = GBUC_AUDIO_WARN_MAX * 1000u;   /* stay silent */
			}
		}

		watch = gbuc_diag_watch(d, l->bytes_data, (uint64_t)gbuc_lcd_lit_pixels(l));
		if (watch == 1) {
			/* A notice, not a verdict. No panel refresh for ~3 s is what a hang
			 * looks like, and it is also what the library's heavy drawing looks
			 * like: with ENABLE_GRAYSCALE one on-screen pixel costs 4 dithered
			 * drawPixel() passes, and the picture only reaches the panel at
			 * Display::update(). A title screen waiting for a key press is
			 * neither, because that loop keeps refreshing the panel, so `sent`
			 * climbs with a pixel-identical picture and this never fires.
			 * Disambiguate with PC (a drawing sequence wanders through the
			 * library's drawing code; a busy-wait sits on one small range) and
			 * with the counters (millions of EECR/ADCSRA reads = a poll; plan2-port §4 P2
			 * named the EEPROM shape: eeprom busy= with ok=0, not eeprom r= in the
			 * millions). */
			LOGW("no panel refresh for ~3 s (Display::update() sent nothing, "
				"lit=%u): PC=0x%X halted=%d pad=0x%04X. Could be a hang, could be "
				"the library's grayscale drawing (4 dithered passes per pixel "
				"between updates). Check the counters after the bar: eeprom busy= with ok=0 = a "
				"write in flight that never commits (§6.6 model, GBUC_EE_DELAY > 0), "
				"eeprom no= = EEPE strobes the EEMPE guard rejected, adc r= "
				"millions = stuck polling ADCSRA.ADSC (§6.8), sd active=yes = the "
				"game enabled the card (§6.7). A menu waiting for a key press is "
				"NOT this - a menu keeps refreshing the panel",
				(unsigned)gbuc_lcd_lit_pixels(l), (unsigned)g_board.ctx.pc,
				(int)g_board.ctx.halted, g_pad);
		} else if (watch == 2) {
			LOGI("panel refresh resumed: PC=0x%X", (unsigned)g_board.ctx.pc);
		}
	}

	/* Startup trace window closed: from here on the log is the one-per-second perf
	 * line plus whatever WARN/halt lines appear (see the TRACE macro comment). */
	if (g_frame >= 4u)
		g_trace = 0;
}
