/* GBUC — M0 packaging test card (plan.md §9 M0)
 *
 * MIT — Gamebuino Classic (GBUC) libretro core, Copyright (c) 2026 Andrii Ivushkin.
 * See LICENSE, NOTICE, THIRD-PARTY.md.
 */
#include "pattern.h"

#include <stddef.h>

/* 3x5 digit glyphs, row 0 = top; bit 2 (0x4) = leftmost column. */
static const uint8_t glyph[10][5] = {
	{ 0x7, 0x5, 0x5, 0x5, 0x7 }, /* 0 */
	{ 0x2, 0x6, 0x2, 0x2, 0x7 }, /* 1 */
	{ 0x7, 0x1, 0x7, 0x4, 0x7 }, /* 2 */
	{ 0x7, 0x1, 0x7, 0x1, 0x7 }, /* 3 */
	{ 0x5, 0x5, 0x7, 0x1, 0x1 }, /* 4 */
	{ 0x7, 0x4, 0x7, 0x1, 0x7 }, /* 5 */
	{ 0x7, 0x4, 0x7, 0x5, 0x7 }, /* 6 */
	{ 0x7, 0x1, 0x1, 0x1, 0x1 }, /* 7 */
	{ 0x7, 0x5, 0x7, 0x5, 0x7 }, /* 8 */
	{ 0x7, 0x5, 0x7, 0x1, 0x7 }, /* 9 */
};

static uint16_t px(int v)
{
	uint32_t c = (uint32_t)(v & 31);
	return (uint16_t)(c | (c << 5) | (c << 10));
}

static void digit(uint16_t *fb, int x, int y, int d, uint16_t ink, uint16_t bg)
{
	int r, c;

	for (r = 0; r < 5; r++)
		for (c = 0; c < 3; c++)
			fb[(y + r) * GBUC_W + x + c] = (glyph[d][r] & (4 >> c)) ? ink : bg;
}

void gbuc_pattern_render(uint16_t *fb, uint32_t frame, int white, uint32_t pad)
{
	const uint16_t on = px(white);
	const uint16_t off = 0u;
	int x, y;

	for (y = 0; y < GBUC_H; y++) {
		for (x = 0; x < GBUC_W; x++) {
			uint16_t v;

			if (x < 60)
				v = (((x >> 2) ^ (y >> 2)) & 1) ? on : off;
			else
				v = ((x >> 1) & 1) ? on : off;

			if (x == 0 || y == 0 || x == GBUC_W - 1 || y == GBUC_H - 1)
				v = on;

			fb[y * GBUC_W + x] = v;
		}
	}

	/* frame counter, 6 digits: black ink on a white plate covering only the
	 * counter's own area, so it stays readable over the checkerboard. */
	{
		uint32_t n = frame % 1000000u;
		int i;

		for (y = 1; y <= 9; y++)
			for (x = 1; x <= 27; x++)
				fb[y * GBUC_W + x] = on;

		for (i = 0; i < 6; i++) {
			uint32_t div = 100000u;
			int d, k;
			/* i=0 is the leftmost (most significant) digit: divide i times. */
			for (k = 0; k < i; k++)
				div /= 10u;
			d = (int)((n / div) % 10u);
			digit(fb, 3 + i * 4, 3, d, off, on);
		}
	}

	/* sweep bar: proves frames are advancing, and at what rate */
	{
		int bx = (int)(frame % (uint32_t)GBUC_W);
		for (y = 10; y < 32; y++)
			fb[y * GBUC_W + bx] = on;
	}

	/* key indicators: UP DOWN LEFT RIGHT A B C (plan.md §6.9 map) */
	{
		/* UP DOWN LEFT RIGHT A B C == JOYPAD_UP..RIGHT, JOYPAD_A, JOYPAD_B, JOYPAD_X
		 * (plan.md §6.9: GB A<-A, GB B<-B, GB C<-X) */
		static const unsigned ids[7] = { 4, 5, 6, 7, 8, 0, 9 };
		int i;
		for (i = 0; i < 7; i++) {
			int x0 = 3 + i * 12;
			int pressed = (pad & (1u << ids[i])) != 0u;
			int r, c;
			for (r = 0; r < 5; r++)
				for (c = 0; c < 6; c++) {
					int edge = (r == 0 || r == 4 || c == 0 || c == 5);
					fb[(35 + r) * GBUC_W + x0 + c] =
						(pressed || edge) ? on : off;
				}
		}
	}

	/* progress strip: fills over 60 frames = one sweep per second at 60 fps */
	{
		int fill = (int)((frame % 60u) * (uint32_t)(GBUC_W - 2) / 60u);
		for (x = 1; x < GBUC_W - 1; x++)
			fb[44 * GBUC_W + x] = (x - 1) <= fill ? on : off;
		for (x = 1; x < GBUC_W - 1; x += 4)
			fb[46 * GBUC_W + x] = on;
	}
}
