/* GBUC — libretro input -> Gamebuino keypad (plan.md §6.9 mapping, §6.3 pins)
 *
 * MIT — Gamebuino Classic (GBUC) libretro core, Copyright (c) 2026 Andrii Ivushkin.
 * See LICENSE (MIT), NOTICE and THIRD-PARTY.md.
 *
 * Derived work (plan.md §4, OD-1 Option A) of Myndale/Simbuino's
 * Simbuino.Emulator/Buttons.cs (MIT, Copyright (c) 2014-2015 Mark Feldman):
 * the seven-key -> (port, pin bit) map is the upstream map, which matches
 * plan.md §2's authoritative pin map (Gamebuino R2 schematics,
 * vendor/simbuino/reference/Gamebuino_r2_schematics.pdf). The C11 here is our
 * own translation — see THIRD-PARTY.md "C# source -> C module".
 *
 * What is OURS, not upstream:
 *   - the libretro joypad bitmask / left-stick front end (upstream has no
 *     libretro; its UI drives the seven booleans directly);
 *   - the 30% left-stick deadzone (plan.md §6.9);
 *   - the key state is a *switch closed to GND* mask (plan.md §6.3
 *     open-collector model), not the pin level. Upstream's Buttons.Up setter
 *     writes the pin level directly ("value ? 0 : 1"), which forces a level
 *     into the pin whatever the game's DDR/PORT setup is; board.c is the place
 *     where the plan.md §6.3 pull-up rule turns this mask into a pin level.
 *
 * No libretro.h here on purpose: this module takes a plain joypad bitmask +
 * two axis values, so the host tests (tests/board_test.c) exercise the mapping
 * without a frontend. libretro.c checks the bit positions against the real
 * RETRO_DEVICE_ID_JOYPAD_* ids with _Static_assert.
 */
#ifndef GBUC_INPUT_H
#define GBUC_INPUT_H

#include <stdint.h>

/* Port index space, shared with board.c: index into struct gbuc_keys.pressed[]
 * and into board.c's PIN/DDR/PORT address tables (plan.md §2 ports). */
#define GBUC_PORT_B 0
#define GBUC_PORT_C 1
#define GBUC_PORT_D 2

/* The Gamebuino Classic keypad: 4-way + A + B + C, no Start, no Select
 * (plan.md §2 note, turn #30). */
enum gbuc_key {
	GBUC_KEY_UP = 0,
	GBUC_KEY_DOWN,
	GBUC_KEY_LEFT,
	GBUC_KEY_RIGHT,
	GBUC_KEY_A,
	GBUC_KEY_B,
	GBUC_KEY_C,
	GBUC_KEY_COUNT
};

/* libretro joypad bit positions (RETRO_DEVICE_ID_JOYPAD_* order). libretro.c
 * asserts these equal the header ids, so this header stays libretro-free. */
#define GBUC_PAD_B      0
#define GBUC_PAD_Y      1
#define GBUC_PAD_SELECT 2
#define GBUC_PAD_START  3
#define GBUC_PAD_UP     4
#define GBUC_PAD_DOWN   5
#define GBUC_PAD_LEFT   6
#define GBUC_PAD_RIGHT  7
#define GBUC_PAD_A      8
#define GBUC_PAD_X      9   /* Gamebuino C (plan.md §6.9, turn #30) */

/* Left stick: libretro axes are int16_t, negative = up/left (plan.md §6.9
 * "left stick deadzone 30%"). 30% of 32767 = 9830.1 -> 9831. */
#define GBUC_STICK_DEADZONE 9831

/* One byte per port; bit set == that key is PRESSED == the switch is closed
 * == the pin is connected to GND (plan.md §6.3). Not a pin level. */
struct gbuc_keys {
	uint8_t pressed[3];   /* [GBUC_PORT_B], [GBUC_PORT_C], [GBUC_PORT_D] */
};

void gbuc_keys_zero(struct gbuc_keys *keys);

/* Set one key (plan.md §6.9 key id) directly — host tests and scripted input. */
void gbuc_keys_set(struct gbuc_keys *keys, int key, int pressed);

/* Translate one polled frame of libretro state (plan.md §6.9):
 *   pad = bitmask of RETRO_DEVICE_ID_JOYPAD_* bits (the MASK result, or the
 *         per-id loop OR, as libretro.c builds it);
 *   lx/ly = left stick axes, deadzoned here.
 * Joypad START and SELECT set nothing: the Gamebuino has no such buttons.
 * L/R/L2/R2/Y set nothing: no Gamebuino function in v1 (plan.md §6.10 has no
 * turbo binding yet — turn #51 is unspent). */
void gbuc_keys_update(struct gbuc_keys *keys, uint32_t pad, int16_t lx, int16_t ly);

int gbuc_keys_pressed(const struct gbuc_keys *keys, int key);

/* plan.md §2 pin map for one key: port index (GBUC_PORT_*) and pin bit.
 * Returns -1 for an out-of-range key id. */
int gbuc_key_port(int key);
int gbuc_key_bit(int key);

/* The keypad's footprint on one port: the OR of the bits the seven keys occupy
 * there (PB0/PB1, PC3, PD2/PD4/PD6/PD7 -> 0x03, 0x08, 0xD4). Derived from the same
 * key_port[]/key_bit[] tables, never a second copy of the map.
 *
 * plan2-port §3 P0.4 uses it to separate the two classes of input bit:
 * a KEY bit (upstream's Buttons writes it: 1 released / 0 pressed, Buttons.cs:44-84)
 * and an IDLE bit, which upstream leaves at the value its zeroed register file has
 * and which plan.md §6.3 reads as pulled up. That is the GBUC_PIN_IDLE_LOW axis
 * (board.h, plan2-port §2 D4). Returns 0 for an out-of-range port. */
uint8_t gbuc_key_mask(int port);

#endif /* GBUC_INPUT_H */
