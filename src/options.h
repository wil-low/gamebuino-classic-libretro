/* GBUC — core options (plan.md §6.10, turns #28/#38/#51)
 *
 * MIT — Gamebuino Classic (GBUC) libretro core contributors, 2026.
 * See LICENSE, NOTICE, THIRD-PARTY.md.
 *
 * The menu is the §6.10 table: audio enable + volume + the speaker DC-block, LCD
 * gray blend, LCD contrast ramp, RNG seed, debug logging. Frameskip is not offered, and
 * gbuc_cpu_speed / gbuc_turbo appear ONLY if the M1 aarch64 perf spike records a
 * gbuc_cpu_speed / gbuc_turbo appear ONLY if the M1 aarch64 perf spike records a
 * tg5040 number below 16 MHz AVR (turn #51, risk R1; measured 2026-11-21:
 * 5.26-5.97 M on tg5040, so they are authorised by measurement and not written
 * yet).
 *
 * No LCD pin-map option: measured 2026-11-21 (see src/lcd.h and plan.md §2), the
 * panel lines are PC0/PC1/PC2 in every source of truth we have, so the fix for a
 * title that drives nothing is its own build, not a core option.
 *
 * gbuc_audio_dcblock is the device-visible side of the F11 A/B (plan2-port §2 D27):
 * GBUC_AUDIO_DCBLOCK is the reset default, this option is what the owner flips on the
 * device to hear the two sides of the running-mean DC-block on the same title.
 *
 * gbuc_audio_pace is the delivery axis (plan2-port §2 D28): with `off` the core hands the
 * frontend exactly 735 samples per frame (the plan.md §5 contract); with `on` it hands the
 * number of samples the wall time of that frame represents, so a core that cannot reach
 * 60 fps stops starving the frontend's audio ring. It is a delivery-layer knob: the
 * emulated machine's stream is unchanged, only how it is spread over wall time.
 */
#ifndef GBUC_OPTIONS_H
#define GBUC_OPTIONS_H

#include <stdbool.h>
#include "libretro.h"

typedef struct {
	int audio_enabled;     /* gbuc_audio_enabled            1 = on   */
	int audio_volume;      /* gbuc_audio_volume             0..100   */
	int audio_dcblock;     /* gbuc_audio_dcblock            1 = on   */
	int audio_pace;        /* gbuc_audio_pace               0 = off  */
	int gray_blend;        /* gbuc_lcd_gray_blend           1..4     */
	int contrast_ramp;     /* gbuc_lcd_contrast_ramp        0/1/2    */
	int rng_mode;          /* gbuc_rng_seed                 0/1/2    */
	int logging;           /* gbuc_logging                  1 = on   */
	int loader_mode;       /* gbuc_loader                   0/1      */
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

/* gbuc_loader (plan.md §12 OD-10; menu ratified by §12 **OD-11** on 2026-11-26): how the
 * core answers the library's LOADER call at flash word 0x3FFE. GBUC ships and reads **no**
 * bootloader, so there are exactly two shapes: shim = our own ret (the case the library's own
 * "No SD card or no LOADER.HEX" path covers), off = leave the vector erased (the measuring
 * stick). `bios` (the user's gamebuino_boot.hex overlay) and `require` (log + message +
 * RETRO_ENVIRONMENT_SHUTDOWN) are removed with the loader feature. Menu order = shim, off. */
#define GBUC_LOPT_SHIM    0
#define GBUC_LOPT_OFF     1

#endif /* GBUC_OPTIONS_H */
