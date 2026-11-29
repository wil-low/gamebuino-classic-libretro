/* GBUC — M0 packaging test card (plan.md §9 M0: "static test-pattern framebuffer")
 *
 * MIT — Gamebuino Classic (GBUC) libretro core, Copyright (c) 2026 Andrii Ivushkin.
 * See LICENSE, NOTICE, THIRD-PARTY.md.
 *
 * M0-only scaffolding: it proves the pak contract (geometry 84x48, 7:4, pixel
 * format, fps, input, core options) on minarch before any engine code exists.
 * Deleted by M1, where lcd.c owns the framebuffer (plan.md §6.4).
 */
#ifndef GBUC_PATTERN_H
#define GBUC_PATTERN_H

#include <stdint.h>

#define GBUC_W 84
#define GBUC_H 48

/* Paint one 84x48 frame in 0RGB1555 (plan.md §6.12 pixel format).
 *
 * frame  : frame counter, drives the sweep bar + progress strip + counter
 * white  : lit-pixel level 0..31 per channel, from the contrast ramp option
 * pad    : RETRO_DEVICE_ID_JOYPAD_* bitmask, drives the 7 key indicators
 *
 * Layout: 4px checkerboard (x<60) + 2px vertical stripes (x>=60) + 1px border,
 * frame counter digits top-left, a 1px sweep bar, a 7-key indicator row and a
 * bottom progress strip that fills once per second at 60 fps. */
void gbuc_pattern_render(uint16_t *fb, uint32_t frame, int white, uint32_t pad);

#endif /* GBUC_PATTERN_H */
