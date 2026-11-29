/* GBUC — libretro input -> Gamebuino keypad (plan.md §6.9, §6.3, §2)
 *
 * MIT — Gamebuino Classic (GBUC) libretro core, Copyright (c) 2026 Andrii Ivushkin.
 * See LICENSE (MIT), NOTICE and THIRD-PARTY.md.
 *
 * Derived work (plan.md §4, OD-1 Option A) of Myndale/Simbuino's
 * Simbuino.Emulator/Buttons.cs (MIT, Copyright (c) 2014-2015 Mark Feldman):
 * the (port, bit) map is upstream's, byte for byte (Buttons.cs UP/RIGHT/DOWN/
 * LEFT/A/B/C: B1, D7, D6, B0, D4, D2, C3), cross-checked against plan.md §2
 * (Gamebuino R2 schematics) and the Gamebuino library's Button.cpp pin list.
 * The libretro bitmask/stick front end, the deadzone and the switch-mask
 * representation are ours (see input.h for the divergence note).
 */
#include "input.h"

#include <stddef.h>

/* plan.md §2 pin map == Simbuino Buttons.cs. pressed[GBUC_PORT_*] bit
 * GBUC_KEY_* is the closed switch to GND. */
static const uint8_t key_port[GBUC_KEY_COUNT] = {
	GBUC_PORT_B,   /* UP    = PB1 = D9  */
	GBUC_PORT_D,   /* DOWN  = PD6 = D6  */
	GBUC_PORT_B,   /* LEFT  = PB0 = D8  */
	GBUC_PORT_D,   /* RIGHT = PD7 = D7  */
	GBUC_PORT_D,   /* A     = PD4 = D4  */
	GBUC_PORT_D,   /* B     = PD2 = D2  */
	GBUC_PORT_C    /* C     = PC3 = A3  */
};
static const uint8_t key_bit[GBUC_KEY_COUNT] = { 1u, 6u, 0u, 7u, 4u, 2u, 3u };

/* libretro joypad id -> Gamebuino key (plan.md §6.9 table, turn #30):
 *   UP/DOWN/LEFT/RIGHT -> the 4-way, A -> GB A, B -> GB B, X -> GB C.
 * The table is indexed by the joypad bit, 0..13 covers B..R2; -1 = no key. */
static const int8_t pad_key[14] = {
	(int8_t)GBUC_KEY_B,      /* 0  B      -> GB B (PD2) */
	-1,                      /* 1  Y      -> none       */
	-1,                      /* 2  SELECT -> none       */
	-1,                      /* 3  START  -> none       */
	(int8_t)GBUC_KEY_UP,     /* 4  UP     -> PB1        */
	(int8_t)GBUC_KEY_DOWN,   /* 5  DOWN   -> PD6        */
	(int8_t)GBUC_KEY_LEFT,   /* 6  LEFT   -> PB0        */
	(int8_t)GBUC_KEY_RIGHT,  /* 7  RIGHT  -> PD7        */
	(int8_t)GBUC_KEY_A,      /* 8  A      -> GB A (PD4) */
	(int8_t)GBUC_KEY_C,      /* 9  X      -> GB C (PC3) */
	-1, -1, -1, -1           /* 10..13 L, R, L2, R2 -> none (v1, §6.10) */
};

void gbuc_keys_zero(struct gbuc_keys *keys)
{
	if (keys == NULL) {
		return;
	}
	keys->pressed[GBUC_PORT_B] = 0u;
	keys->pressed[GBUC_PORT_C] = 0u;
	keys->pressed[GBUC_PORT_D] = 0u;
}

void gbuc_keys_set(struct gbuc_keys *keys, int key, int pressed)
{
	if (keys == NULL || key < 0 || key >= GBUC_KEY_COUNT) {
		return;
	}
	if (pressed) {
		keys->pressed[key_port[key]] |= (uint8_t)(1u << key_bit[key]);
	} else {
		keys->pressed[key_port[key]] &= (uint8_t)~(1u << key_bit[key]);
	}
}

void gbuc_keys_update(struct gbuc_keys *keys, uint32_t pad, int16_t lx, int16_t ly)
{
	unsigned i;

	if (keys == NULL) {
		return;
	}
	gbuc_keys_zero(keys);

	for (i = 0u; i < sizeof(pad_key) / sizeof(pad_key[0]); i++) {
		int k = pad_key[i];

		if (k < 0) {
			continue;   /* no Gamebuino function for this joypad id */
		}
		if (pad & (1u << i)) {
			gbuc_keys_set(keys, k, 1);
		}
	}

	/* Left stick mirrors the dpad (plan.md §6.9), 30% deadzone. libretro
	 * axis convention: negative is up and left. */
	if (lx < (int16_t)-GBUC_STICK_DEADZONE) {
		gbuc_keys_set(keys, GBUC_KEY_LEFT, 1);
	} else if (lx > GBUC_STICK_DEADZONE) {
		gbuc_keys_set(keys, GBUC_KEY_RIGHT, 1);
	}
	if (ly < (int16_t)-GBUC_STICK_DEADZONE) {
		gbuc_keys_set(keys, GBUC_KEY_UP, 1);
	} else if (ly > GBUC_STICK_DEADZONE) {
		gbuc_keys_set(keys, GBUC_KEY_DOWN, 1);
	}
}

int gbuc_keys_pressed(const struct gbuc_keys *keys, int key)
{
	if (keys == NULL || key < 0 || key >= GBUC_KEY_COUNT) {
		return 0;
	}
	return (keys->pressed[key_port[key]] & (uint8_t)(1u << key_bit[key])) != 0u;
}

int gbuc_key_port(int key)
{
	if (key < 0 || key >= GBUC_KEY_COUNT) {
		return -1;
	}
	return (int)key_port[key];
}

int gbuc_key_bit(int key)
{
	if (key < 0 || key >= GBUC_KEY_COUNT) {
		return -1;
	}
	return (int)key_bit[key];
}

uint8_t gbuc_key_mask(int port)
{
	uint8_t mask = 0u;
	int k;

	if (port < 0 || port > GBUC_PORT_D) {
		return 0u;
	}
	for (k = 0; k < GBUC_KEY_COUNT; k++) {
		if (key_port[k] == port) {
			mask |= (uint8_t)(1u << key_bit[k]);
		}
	}
	return mask;
}
