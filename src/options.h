/* GBUC — core options (plan.md §6.10, turns #28/#38/#51)
 *
 * MIT — Gamebuino Classic (GBUC) libretro core, Copyright (c) 2026 Andrii Ivushkin.
 * See LICENSE, NOTICE, THIRD-PARTY.md.
 *
 * The menu is the §6.10 table: LCD contrast ramp, debug logging and the step batch. The
 * LCD gray blend and the RNG seed left it on the owner's ruling of 2026-11-28 (§12 **OD-17**:
 * a monochrome panel has no gray to blend — the library's 4-shade appearance already is fast
 * black/white switching — and the seed has no player-facing answer to give), so both are code
 * defaults below, seeded by gbuc_options_set_defaults() and never read from the frontend.
 * Frameskip is not offered, and
 * gbuc_cpu_speed / gbuc_turbo appear ONLY if the M1 aarch64 perf spike records a
 * tg5040 number below 16 MHz AVR (turn #51, risk R1; measured 2026-11-21:
 * 5.26-5.97 M on tg5040, so they are authorised by measurement and not written
 * yet).
 *
 * No LCD pin-map option: measured 2026-11-21 (see src/lcd.h and plan.md §2), the
 * panel lines are PC0/PC1/PC2 in every source of truth we have, so the fix for a
 * title that drives nothing is its own build, not a core option.
 *
 * NOT in the menu — the axes whose default the measurements (or the owner) settled are
 * defaults in the code:
 *   - the owner's ruling of 2026-11-28, plan.md §12 **OD-17**: the LCD gray-blend depth
 *     (`gbuc_opt.gray_blend = 3`, kept as §6.10 records it; INERT — `src/lcd.c` renders the
 *     panel 1-bit and nothing consumes the field until the §6.4 temporal blend lands, which
 *     is the unshipped M2 unit) and the RNG seed mode (`gbuc_opt.rng_mode = 1` = `random`,
 *     matching the real console, which seeds `random_register()` from ADC noise).
 *     No build knob for either: with no consumer there is nothing to A/B, so the A/B is the
 *     implementation that gives the field a consumer, not a flag.
 *   - the owner's ruling of 2026-11-30, plan.md §12 **OD-14**: the speaker DC-block
 *     (`GBUC_AUDIO_DCBLOCK`, src/audio.h, default 1 = enabled); audio pacing — removed
 *     outright, the core delivers exactly 735 stereo frames per frame, the plan.md §5
 *     contract (plan2-port D28 shipped `off`, device verdict `off` sounds more accurate,
 *     flaws §F11 item 11); the LOADER vector at flash word 0x3FFE (`GBUC_LOADER_SHIM`,
 *     src/board.h, default 1 = shim, plan.md §12 OD-10/OD-11);
 *   - the owner's ruling of 2026-11-30, plan.md §12 **OD-15**: the speaker enable and its
 *     output level (`GBUC_AUDIO_ENABLED = 1`, `GBUC_AUDIO_VOLUME = 100`, src/audio.h),
 *     seeded into the two fields below and never read from the frontend.
 * Each stays a named build-time knob (`make EXTRA_CFLAGS=-DGBUC_AUDIO_DCBLOCK=0`,
 * `-DGBUC_LOADER_SHIM=0`, `-DGBUC_AUDIO_VOLUME=80`) with its measurement cited at its
 * definition, so the A/B is reproducible without an entry in the user's menu.
 */
#ifndef GBUC_OPTIONS_H
#define GBUC_OPTIONS_H

#include <stdbool.h>
#include "libretro.h"

typedef struct {
	int audio_enabled;     /* NOT a menu option: GBUC_AUDIO_ENABLED   1 = on   (§12 OD-15) */
	int audio_volume;      /* NOT a menu option: GBUC_AUDIO_VOLUME    0..100   (§12 OD-15) */
	int gray_blend;        /* NOT a menu option any more: code default 3, §12 OD-17 (inert — no consumer) */
	int contrast_ramp;     /* gbuc_lcd_contrast_ramp        0/1/2    */
	int rng_mode;          /* NOT a menu option any more: code default 1 = random, §12 OD-17 */
	int logging;           /* gbuc_logging                  1 = on   */
	int sd_enabled;        /* gbuc_sd_enabled               1 = on: the READ-ONLY card
	                      * (plan.md §6.7 + plan2-port §4 P4b), seeded from GBUC_SD_ENABLED
	                      * (src/sd.h). It is a menu row because its answer is NOT settled by
	                      * measurement yet — AGENTS.md: a settled axis ships as a code
	                      * default, an unsettled one gets the device-visible switch. */
	int step_batch;        /* NOT a menu option: GBUC_STEP_BATCH = 16, plan.md §12 OD-18 */
} gbuc_options;

extern gbuc_options gbuc_opt;

/* Menu defaults from plan.md §6.10; applied before the frontend is asked. */
void gbuc_options_set_defaults(void);

/* Register the §6.10 menu with the frontend (RETRO_ENVIRONMENT_SET_CORE_OPTIONS). */
void gbuc_options_register(retro_environment_t env);

/* Pull every option value back out of the frontend (GET_VARIABLE).
 * Returns true if anything changed since the previous call. */
bool gbuc_options_read(retro_environment_t env);

/* White pixel level, 0..31 per channel, from the contrast ramp option. */
int gbuc_options_white_level(void);

#endif /* GBUC_OPTIONS_H */
