/* GBUC — the SETTINGS_PAGE (plan.md §12 OD-12, plan2-port §2 D32)
 *
 * MIT — Gamebuino Classic (GBUC) libretro core, Copyright (c) 2026 Andrii Ivushkin.
 * See LICENSE (MIT), NOTICE and THIRD-PARTY.md.
 *
 * No Simbuino port and no LGPL transcription. The layout here is the address and the twelve
 * offsets of the corpus library's `settings.c:48-62` (facts: one address, one token, byte
 * positions), the values are that file's own compiled defaults, and the 128-byte image is
 * authored in this file. SETTINGS.HEX (the program that writes such a page on a real console)
 * ships nothing here and is read only as a reference, like every other reference tree
 * (plan.md §4); the licence line is the same as plan.md §12 OD-10's bootloader image: the
 * input is not the payload.
 *
 * The ruling this file implements (owner, 2026-11-26): "we don't need so many options for the
 * settings dump — just put the defaults into RAM." One authored table, copied into the machine
 * by gbuc_board_load_flash(), no core option, no input file.
 */
#include "settings.h"
#include "ihex.h"    /* GBUC_BOOT_REGION, asserted against below */
#include "log.h"

#include <string.h>

/* ==================================================== compile-time layout checks
 * avr-gcc loads a 16-bit flash address into Z with two LDI instructions, so the page pointer's
 * encoding is part of the machine, and so is the token's byte order. A layout constant that
 * drifts from the library's is a silent mis-read of every game, so these are build-time
 * assertions (a negative array size is a build error), not comments.
 *
 * LDI encoding (ATmega328P instruction set, "LDI — Load Immediate"):
 *   1110 KKKK rrrr KKKK  ->  word = 0xE000 | (Khi << 8) | ((Rd-16) << 4) | Klo
 * verified against corpus bytes: `ee ef` at byte 0x1CD0 of blocks.hex is word 0xEFEE =
 * ldi r30,0xFE of the loader idiom (plan.md §12 OD-10), and blocks.hex word 0x1300 is
 * `e0 e8 f7 e7` = 0xE8E0 (ldi r30,0x80) then 0xE7F7 (ldi r31,0x77) = the page site.
 */
#define GBUC_LDI(rd, k) \
	(0xE000u | (((k) & 0xF0u) << 4u) | ((((rd) - 16u) & 0xFu) << 4u) | ((k) & 0xFu))
#define GBUC_LDI30(k) GBUC_LDI(30u, (k))
#define GBUC_LDI31(k) GBUC_LDI(31u, (k))

typedef char gbuc_set_token_is_little_endian[
	(((uint16_t)(0x01u | (0xC0u << 8))) == GBUC_SETTINGS_TOKEN) ? 1 : -1];
typedef char gbuc_set_page_is_word_aligned[
	((GBUC_SETTINGS_PAGE & 1u) == 0u) ? 1 : -1];
typedef char gbuc_set_page_is_128_bytes[(GBUC_SETTINGS_SIZE == 128u) ? 1 : -1];
typedef char gbuc_set_ldi30_0x80_is_E8E0[(GBUC_LDI30(0x80) == 0xE8E0u) ? 1 : -1];
typedef char gbuc_set_ldi31_0x77_is_E7F7[(GBUC_LDI31(0x77) == 0xE7F7u) ? 1 : -1];
/* The corpus ground truth this encoding was fitted to: `ee ef` at byte 0x1CD0 of blocks.hex is
 * the loader idiom's ldi r30,0xFE = word 0xEFEE (plan.md §12 OD-10). */
typedef char gbuc_set_ldi30_0xFE_is_EFEE[(GBUC_LDI30(0xFE) == 0xEFEEu) ? 1 : -1];
typedef char gbuc_set_last_field_ends_at_0x77A6[
	((GBUC_SET_OFF_BAT_FULL + 1u) == 39u) ? 1 : -1];
typedef char gbuc_set_page_inside_app_space[
	((GBUC_SETTINGS_PAGE + GBUC_SETTINGS_SIZE) == GBUC_BOOT_REGION) ? 1 : -1];

/* ===================================================== the authored defaults page
 * The byte-exact image a real console holds after SETTINGS.HEX runs on a console with no page
 * (Settings.ino setup(): `if(!gb.settingsAvailable()){ restoreSettings(); Wizard();
 * saveSettings(); }`, where `byte buffer[128]` is a .bss array = zeros and saveSettings()
 * writes only offsets 0..39). Designated initializers: every value sits AT its named offset and
 * the tail is zeros by construction.
 *
 * restoreSettings() (restoreSettings.ino) is the value list, and every one of these is the same
 * number the library compiles into a game as its fallback, which is why writing this page
 * changes the settingsAvailable() branch and not the values a game runs on.
 *
 * The 16-bit fields are written from their DECIMAL value through GBUC_SET_LO/GBUC_SET_HI, so the
 * documented number is the source and the two bytes are computed. This is not style: the first
 * cut of this table had "3500" as A4 0D (= 3492) and "3550" as CE 0D (= 3534), and only the
 * byte-exact assertion in tests/board_test.c stage 21 could see it.
 */
#define GBUC_SET_LO(v) ((uint8_t)((uint16_t)(v) & 0xFFu))
#define GBUC_SET_HI(v) ((uint8_t)(((uint16_t)(v) >> 8) & 0xFFu))

const uint8_t gbuc_settings_defaults[GBUC_SETTINGS_SIZE] = {
	[0] = 0x01u, [1] = 0xC0u,                                   /* token 0xC001     */
	/* offsets 2..10: the LOADER's "current game" — zeros on a page SETTINGS.HEX wrote, and
	 * no corpus title reads them (the page reads are offsets 22..39 only). */
	[GBUC_SET_OFF_USERNAME + 0] = 'J',   /* restoreSettings(): strcpy(userName,        */
	[GBUC_SET_OFF_USERNAME + 1] = 'o',   /* "John Smith") — the library's own default  */
	[GBUC_SET_OFF_USERNAME + 2] = 'h',   /* player name. USERNAME_LENGTH = 10, so the  */
	[GBUC_SET_OFF_USERNAME + 3] = 'n',   /* strcpy NUL lands on offset 21, which is 0  */
	[GBUC_SET_OFF_USERNAME + 4] = ' ',   /* in this layout by construction.            */
	[GBUC_SET_OFF_USERNAME + 5] = 'S',
	[GBUC_SET_OFF_USERNAME + 6] = 'm',
	[GBUC_SET_OFF_USERNAME + 7] = 'i',
	[GBUC_SET_OFF_USERNAME + 8] = 't',
	[GBUC_SET_OFF_USERNAME + 9] = 'h',
	[GBUC_SET_OFF_CONTRAST]       = 60u,   /* SCR_CONTRAST (settings.c:44)            */
	[GBUC_SET_OFF_BKLIT_MIN]      = 0u,    /* BACKLIGHT_MIN                           */
	[GBUC_SET_OFF_BKLIT_MAX]      = 255u,  /* BACKLIGHT_MAX                           */
	[GBUC_SET_OFF_LIGHT_MIN]      = GBUC_SET_LO(800),   /* AMBIENTLIGHT_MIN  800 = 0x0320 */
	[GBUC_SET_OFF_LIGHT_MIN + 1]  = GBUC_SET_HI(800),
	[GBUC_SET_OFF_LIGHT_MAX]      = GBUC_SET_LO(980),   /* AMBIENTLIGHT_MAX  980 = 0x03D4 */
	[GBUC_SET_OFF_LIGHT_MAX + 1]  = GBUC_SET_HI(980),
	[GBUC_SET_OFF_VOL_MAX]        = 1u,    /* VOLUME_GLOBAL_MAX (corpus settings.c:78) = 1 */
	[GBUC_SET_OFF_VOL_DEF]        = 1u,    /* the fallback assigns VOLUME_GLOBAL_MAX to BOTH fields
	                                       * (Gamebuino.cpp:558-559), so the page equals the compiled
	                                       * fallback and `tests/board_test` :3786/:3972 assert exactly
	                                       * that. Measured 2026-12-06, doc/simulation-flaws.md §F21/§F21a:
	                                       * the 2016 board-manager library uses this byte as a bit SHIFT
	                                       * (`(out*chanVol*stepVol) << globalVolume) / 128`,
	                                       * Gamebuino-Classic/utility/Sound.cpp:437, VOLUME_GLOBAL_MAX 7),
	                                       * so 1 plays such a title at 1/64 scale (COMMUNIT on tg5040:
	                                       * OCR2B 0..2, -48 dBFS). 7 fixes those titles and costs the
	                                       * 2015-era ones 1.3 dB (79-ROM census, median x0.862), so the
	                                       * owner ruled (2026-12-06): **stay at 1/1, drop COMMUNIT
	                                       * support** - the corpus ceiling 252 is the machine's answer. */
	[GBUC_SET_OFF_MENU_TIMER]     = 255u,  /* START_MENU_TIMER: menu until A is hit   */
	[GBUC_SET_OFF_BAT_CRITIC]     = GBUC_SET_LO(3500),  /* BAT_LVL_CRITIC 3500 = 0x0DAC */
	[GBUC_SET_OFF_BAT_CRITIC + 1] = GBUC_SET_HI(3500),
	[GBUC_SET_OFF_BAT_LOW]        = GBUC_SET_LO(3550),  /* BAT_LVL_LOW    3550 = 0x0DDE */
	[GBUC_SET_OFF_BAT_LOW + 1]    = GBUC_SET_HI(3550),
	[GBUC_SET_OFF_BAT_MED]        = GBUC_SET_LO(3700),  /* BAT_LVL_MED    3700 = 0x0E74 */
	[GBUC_SET_OFF_BAT_MED + 1]    = GBUC_SET_HI(3700),
	[GBUC_SET_OFF_BAT_FULL]       = GBUC_SET_LO(3900),  /* BAT_LVL_FULL   3900 = 0x0F3C */
	[GBUC_SET_OFF_BAT_FULL + 1]   = GBUC_SET_HI(3900)
};

/* ------------------------------------------------------------- the apply rule */

int gbuc_settings_apply(struct gbuc_ctx *ctx, const uint8_t *page,
	struct gbuc_settings_census *out)
{
	unsigned placed = 0u, kept = 0u;
	unsigned a;

	if (ctx == NULL || page == NULL)
		return 0;

	/* Per byte, into the word-addressed image. 0xFFFF is erased flash (plan.md §6.1), so a
	 * byte the loaded image left erased is free and a byte it wrote is content: the app wins
	 * its own window (plan.md §12 OD-10/OD-11). Measured 2026-11-26: no corpus app reaches
	 * this window (the widest is 101STARS, ending at 0x6B53), so kept_app is 0 on all six. */
	for (a = 0u; a < GBUC_SETTINGS_SIZE; a++) {
		uint16_t byte_addr = (uint16_t)(GBUC_SETTINGS_PAGE + a);
		uint16_t w = (uint16_t)(byte_addr >> 1);
		uint16_t *word = &ctx->flash[w % GBUC_FLASH_WORDS];
		uint16_t cur = (uint16_t)(((byte_addr & 1u) ? ((word[0] >> 8) & 0xFFu)
			: (word[0] & 0xFFu)));

		if (cur != 0xFFu) {
			kept++;                                   /* the app owns this byte */
			continue;
		}
		*word = (uint16_t)((byte_addr & 1u)
			? (uint16_t)((word[0] & 0x00FFu) | ((uint16_t)page[a] << 8))
			: (uint16_t)((word[0] & 0xFF00u) | page[a]));
		placed++;
	}

	if (out) {
		out->placed = placed;
		out->kept_app = kept;
		out->token = ctx->flash[GBUC_SETTINGS_WORDS % GBUC_FLASH_WORDS];
	}
	return (int)placed;
}

uint16_t gbuc_settings_token(const struct gbuc_ctx *ctx)
{
	if (ctx == NULL)
		return 0xFFFFu;
	return ctx->flash[GBUC_SETTINGS_WORDS % GBUC_FLASH_WORDS];
}

uint8_t gbuc_settings_byte(const struct gbuc_ctx *ctx, unsigned off)
{
	uint16_t word;

	if (ctx == NULL || off >= GBUC_SETTINGS_SIZE)
		return 0xFFu;                        /* outside the window: erased flash */
	word = ctx->flash[(GBUC_SETTINGS_PAGE + off) >> 1];
	return (uint8_t)((off & 1u) ? ((word >> 8) & 0xFFu) : (word & 0xFFu));
}

int gbuc_settings_available(const struct gbuc_ctx *ctx)
{
	return gbuc_settings_token(ctx) == GBUC_SETTINGS_TOKEN;
}

int gbuc_settings_find_read(const struct gbuc_ctx *ctx, uint16_t *first_word)
{
	const uint16_t *f;
	uint32_t i;
	unsigned sites = 0u;

	if (ctx == NULL)
		return 0;
	f = ctx->flash;

	/* A page site is `ldi r30,K` immediately followed by `ldi r31,0x77`: K is the low byte of
	 * the address, so K >= 0x80 means the pointer lands inside 0x7780..0x77FF. readSettings()
	 * compiles the token test with K = 0x80 and each of its twelve field reads with K = 0x96..0xA6;
	 * a title that called getDefaultName() would add a site at K = 0x8B. Measured 2026-11-26 on the
	 * §10.4 corpus: 13 sites in every ROM, at the same 13 addresses, the first being the token
	 * test at word blocks 0x1300 / a2k 0x0DD6 / braverats 0x185E / moumou 0x1633 / sndfx 0x06F9 /
	 * 101STARS 0x24F5. */
	for (i = 0u; i + 1u < GBUC_FLASH_WORDS; i++) {
		uint16_t lo = f[i], hi = f[i + 1u];
		uint16_t k;

		if ((lo & 0xF0F0u) != GBUC_LDI30(0x00))          /* LDI (opcode nibble E) into r30? */
			continue;
		if (hi != GBUC_LDI31(0x77))
			continue;
		k = (uint16_t)(((lo & 0x0F00u) >> 4u) | (lo & 0x000Fu));
		if (k < 0x80u)
			continue;                                    /* not the page window */
		if (sites == 0u && first_word)
			*first_word = (uint16_t)i;
		sites++;
	}
	return (int)sites;
}
