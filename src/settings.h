/* GBUC — the SETTINGS_PAGE (plan.md §12 OD-12, plan2-port §2 D32)
 *
 * MIT — Gamebuino Classic (GBUC) libretro core, Copyright (c) 2026 Andrii Ivushkin.
 * See LICENSE (MIT), NOTICE and THIRD-PARTY.md.
 *
 * WHAT THE PAGE IS. The Gamebuino library reads the last 128 bytes of APP-space flash
 * (0x7800-128 = 0x7780) at every `gb.begin()`: `Gamebuino.cpp:48` calls `readSettings()`,
 * which compares the 16-bit token word at offset 0 with `SETTINGS_TOKEN 0xC001` and, when it
 * matches, loads the console's settings out of that page (contrast, backlight min/max, ambient
 * light min/max, volume max/default, start-menu timer, four battery thresholds, the player
 * name). When it does not match, every value falls back to the constant compiled into the game
 * (`Gamebuino.cpp:551-565`). The page is written by **SETTINGS.HEX, an app** (`saveSettings()`
 * -> `write_flash_page(SETTINGS_PAGE, buffer)`), never by the bootloader, so plan.md §12 OD-11
 * (no bootloader) removes nothing here.
 *
 * THE RULING (owner, 2026-11-26, after the OD-12 measurement below): **"we don't need so many
 * options for the settings dump — just put the defaults into RAM."** So GBUC has **no core
 * option for this and no input file**: the 128-byte defaults page is authored in
 * src/settings.c (the core's own data = the "in RAM" of the ruling) and copied into the
 * machine's flash window by gbuc_board_load_flash(), on every image, exactly like the loader
 * shim of plan.md §12 OD-10. OD-12's other two shapes stay named and stay measurable: the
 * **erased** page (the pre-OD-12 machine, reachable with `gbuc_board_set_settings_page(NULL)`,
 * which is what the golden engine is in and what tests/board_test.c stage 21 asserts against)
 * and the **core-options** materialisation (not built, and NOT measured as a shape: the page axes
 * the corpus titles do read — contrast, the four battery words, the name — are exactly the axes a
 * page-carried option would move, so "moves nothing" was never true and is not claimed).
 *
 * MEASURED (2026-11-26, host):
 *  - Every corpus ROM reads the page, in `readSettings()`, **thirteen times**: the token test at
 *    0x7780 and the twelve field reads at 0x7796..0x77A6 (offsets 22..39), the same 13 addresses
 *    in all six ROMs. The scan is the word pair `ldi r30,K` = 0xE0E0|… then `ldi r31,0x77` =
 *    0xE7F7 (how avr-gcc materialises `(const char *)SETTINGS_PAGE`), and its first hit is the
 *    token test — WORD addresses blocks 0x1300, a2k 0x0DD6, braverats 0x185E, moumou 0x1633,
 *    sndfx 0x06F9, 101STARS 0x24F5 (plan.md §12 OD-12's numbers are the same sites as BYTE
 *    addresses). The block that follows (blocks.hex 0x2600: `lpm r18,Z+ / lpm r19,Z /
 *    cpi r18,0x01 / sbci r19,0xC0 / breq`) is the token test, and the reads are offsets 22..39
 *    ONLY — contrast, backlight, ambient, volume, menu timer, battery. **No corpus title reads
 *    the player name** (offset 11): that is `getDefaultName()` (`Gamebuino.cpp:571`) and none of
 *    the six calls it.
 *  - The page's default values ARE the compiled fallbacks (contrast 60 = SCR_CONTRAST, volume
 *    1/1 = VOLUME_GLOBAL_MAX, timer 255 = START_MENU_TIMER, thresholds 3500/3550/3700/3900 =
 *    BAT_LVL_*, backlight 0/255, ambient 800/980), so writing the defaults page changes the
 *    `settingsAvailable()` branch, not the numbers the game runs on. **The volume pair is the one field
 *    whose "maximum" is library-generation dependent** (measured 2026-12-06, doc/simulation-flaws.md
 *    §F21/§F21a): the 2015 corpus library scales amplitude by `globalVolume` (Sound.cpp:437,
 *    VOLUME_GLOBAL_MAX 1) while the 2016 board-manager library uses it as a bit SHIFT,
 *    `(out*chanVol*stepVol) << globalVolume) / 128` (Gamebuino-Classic/utility/Sound.cpp:437,
 *    VOLUME_GLOBAL_MAX 7), so a 2016-era title plays at 1/64 scale with our page (COMMUNIT on tg5040:
 *    OCR2B 0..2, -48 dBFS). Raising the pair to 7/7 makes those titles audible (16 titles, +6…+23 dB)
 *    and costs the 2015-era ones 1.3 dB (52 titles, duty ceiling 252 → 228; 79-ROM census, median
 *    x0.862), so the owner ruled 2026-12-06: **the page stays 1/1 and COMMUNIT support is dropped.**
 *  - No app reaches the page window: the widest corpus app ends at 0x6B53 (101STARS), so all
 *    128 bytes of 0x7780..0x77FF are free on all six ROMs.
 *
 * WHAT WE SHIP. The table in src/settings.c is **authored here**: the layout is a hardware fact
 * (`settings.c:48-62` of the corpus build root — an address, a token, twelve byte offsets) and
 * the values are that file's own compiled defaults. No byte of SETTINGS.HEX is in this build,
 * and the Settings example (`~/Arduino/Gamebuino-Classic/examples/4.Utilities/Settings/`, the
 * program that writes such a page on a real console) is a read-only reference, plan.md §4.
 */
#ifndef GBUC_SETTINGS_H
#define GBUC_SETTINGS_H

#include <stddef.h>
#include <stdint.h>

#include "ctx.h"      /* struct gbuc_ctx, the word-addressed flash[] */

/* ================================================================ the page (facts)
 * settings.c:48-62 of the corpus build root (Rodot/Gamebuino @ 599123a, plan.md §2):
 *   #define SETTINGS_PAGE ((const char *)(0x7800-128))
 *   #define SETTINGS_TOKEN 0xC001
 * The offsets below are that file's numbers, transcribed as facts. */
#define GBUC_SETTINGS_PAGE       0x7780u     /* byte address; word address 0x3BC0   */
#define GBUC_SETTINGS_WORDS      (GBUC_SETTINGS_PAGE / 2u)
#define GBUC_SETTINGS_SIZE       128u
#define GBUC_SETTINGS_TOKEN      0xC001u

#define GBUC_SET_OFF_GAME        2u      /* 9 bytes: the LOADER's "current game" */
#define GBUC_SET_GAME_LEN        9u
#define GBUC_SET_OFF_USERNAME    11u     /* USERNAME_LENGTH = 10 */
#define GBUC_SET_USERNAME_LEN    10u
#define GBUC_SET_OFF_CONTRAST    22u     /* SCR_CONTRAST = 60; SETTINGS.HEX adjusts 30..80 */
#define GBUC_SET_OFF_BKLIT_MIN   23u     /* BACKLIGHT_MIN = 0   */
#define GBUC_SET_OFF_BKLIT_MAX   24u     /* BACKLIGHT_MAX = 255 */
#define GBUC_SET_OFF_LIGHT_MIN   25u     /* word: AMBIENTLIGHT_MIN = 800 */
#define GBUC_SET_OFF_LIGHT_MAX   27u     /* word: AMBIENTLIGHT_MAX = 980 */
#define GBUC_SET_OFF_VOL_MAX     29u     /* VOLUME_GLOBAL_MAX = 1 (shipped; §F21a for the axis) */
#define GBUC_SET_OFF_VOL_DEF     30u     /* VOLUME_GLOBAL_MAX = 1 (shipped; §F21a for the axis) */
#define GBUC_SET_OFF_MENU_TIMER  31u     /* START_MENU_TIMER = 255 */
#define GBUC_SET_OFF_BAT_CRITIC  32u     /* word: BAT_LVL_CRITIC = 3500 */
#define GBUC_SET_OFF_BAT_LOW     34u     /* word: BAT_LVL_LOW    = 3550 */
#define GBUC_SET_OFF_BAT_MED     36u     /* word: BAT_LVL_MED    = 3700 */
#define GBUC_SET_OFF_BAT_FULL    38u     /* word: BAT_LVL_FULL   = 3900 */
/* saveSettings() writes nothing past offset 39 and eraseSettings() memsets the whole 128-byte
 * buffer, so 40..127 are zeros on a page SETTINGS.HEX wrote. Read window ends at 0x77A6. */
#define GBUC_SET_TAIL            40u

/* The authored defaults page: the byte-exact image a real console holds after SETTINGS.HEX runs
 * on a console that had no page (`Settings.ino` setup(): `if(!gb.settingsAvailable()){
 * restoreSettings(); Wizard(); saveSettings(); }`, with `byte buffer[128]` in .bss = zeros and
 * saveSettings() filling only offsets 0..39). Token at offset 0, so the library ACCEPTS it.
 * This is the page GBUC writes into every machine (the owner's "defaults into RAM"). */
extern const uint8_t gbuc_settings_defaults[GBUC_SETTINGS_SIZE];

/* ------------------------------------------------------------- the apply rule
 * The page lives in APP space, so it can collide with a game: an app big enough to reach 0x7780
 * owns those bytes (an app's own bytes are content, not absence — the rule plan.md §12
 * OD-10/OD-11 settled for the loader vector: "the app wins its own window"). The rule is
 * therefore per byte: a page byte is written only where the loaded image left the byte ERASED
 * (0xFF = erased flash, plan.md §6.1). Measured: all 128 bytes are free on all six corpus ROMs.
 *
 * Returns the bytes placed (0..128) and fills *out (NULL allowed). */
struct gbuc_settings_census {
	unsigned placed;        /* page bytes written into flash             */
	unsigned kept_app;      /* bytes the loaded image owns — not touched */
	uint16_t token;         /* the page's word 0 AFTER the apply        */
};

int gbuc_settings_apply(struct gbuc_ctx *ctx, const uint8_t *page,
	struct gbuc_settings_census *out);

/* The word the machine now holds at the page start: 0xFFFF = erased page (no settings),
 * 0xC001 = the page the library accepts, 0x0000 = SETTINGS.HEX's "Erase settings page" write. */
uint16_t gbuc_settings_token(const struct gbuc_ctx *ctx);

/* One byte of the machine's page (off 0..127); 0xFF outside the window. The load line prints
 * the fields the library reads (contrast, the volume pair, the menu timer) out of this. */
uint8_t gbuc_settings_byte(const struct gbuc_ctx *ctx, unsigned off);

/* 1 = the machine's page is the shape the library accepts (token == 0xC001), i.e.
 * Gamebuino::settingsAvailable() is true and readSettings() loads the page. */
int gbuc_settings_available(const struct gbuc_ctx *ctx);

/* The census the load line prints: how many sites in this image load 0x77xx into Z (the pair
 * avr-gcc compiles `(const char *)SETTINGS_PAGE` into), and the first site's WORD address
 * (byte address = 2 * that). Reporting only — the plan.md §12 OD-10 `find_loader_call`
 * precedent: it never changes what the machine does, and it is per ROM, never per pak.
 *
 * Measured 2026-11-26 on the §10.4 corpus, all six ROMs: **13 sites each, at the same 13
 * addresses** — the token test at 0x7780 (the first site, K = 0x80) plus the twelve field reads
 * at 0x7796, 97, 98, 99, 9B, 9D, 9E, 9F, A0, A2, A4 and A6, i.e. offsets 22..39. That is
 * readSettings(), compiled identically in every ROM, and no corpus title has a getDefaultName()
 * site (it would show as K = 0x8B, address 0x778B). The first site's WORD address is what the
 * load line prints: blocks 0x1300, a2k 0x0DD6, braverats 0x185E, moumou 0x1633, sndfx 0x06F9,
 * 101STARS 0x24F5. */
int gbuc_settings_find_read(const struct gbuc_ctx *ctx, uint16_t *first_word);

#endif /* GBUC_SETTINGS_H */
