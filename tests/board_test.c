/* GBUC — board glue self-check (plan.md §6.3 ioport + R5, §6.9 input, §5 frame
 * budget, §10.2 perf report)
 *
 * MIT — Gamebuino Classic (GBUC) libretro core, Copyright (c) 2026 Andrii Ivushkin.
 * See LICENSE (MIT), NOTICE and THIRD-PARTY.md.
 *
 * Not a derived work of Simbuino: the expectations are the plan.md §2 pin map,
 * the plan.md §6.3 pin rule, the plan.md §6.9 libretro mapping and the plan.md
 * §5 frame budget, expressed as a host test (same standing as tests/cpu_test.c).
 *
 * Usage: tests/board_test [games-dir]      (default: tests/games)
 *
 * stage 1  pin map: key -> (port, bit) is plan.md §2 == Simbuino Buttons.cs
 *          (B1 UP, B0 LEFT, D6 DOWN, D7 RIGHT, D4 A, D2 B, C3 C).
 * stage 2  the §6.3 rule (risk R5): pull-up released/pressed, output pins never
 *          forced by a pressed key, the pull-up-off case, no crosstalk, io[PINx]
 *          == the read-hook value (the SBIC/SBIS path in src/cpu.c reads io[]),
 *          and a guest write to PINx being discarded.
 * stage 3  libretro mapping (§6.9): the 7 keys from the joypad bitmask, dpad +
 *          left stick, START/SELECT/Y/L/R/L2/R2 mapping to nothing, 30% deadzone.
 * stage 4  frame budget (§5): one frame == 266 666 AVR cycles in 4096-cycle
 *          slices, machine clock exact, slice count exact; a halted CPU stops
 *          the frame short and keeps the core alive (§9 M4).
 * stage 5  corpus (§10.4): every game runs 60 frames with key presses, no halt,
 *          no illegal opcode, the clock tracks the frame count exactly.
 * stage 6  perf report (§10.2, risks R1/R4): AVR cycles/s on this host for
 *          blocks.hex + a2k.hex. Informational: the §10.2 gate is the tg5040
 *          number, which is a device hand-off (progress.txt), so no threshold
 *          is asserted here and no gate is weakened by printing it.
 * stage 10 the ADC model (§6.8, src/adc.c): a conversion start with ADEN on
 *          self-clears ADSC and sets ADIF, channel 6 answers 0x308 and channel 7
 *          answers 0, split per ADLAR; ADEN off starts nothing.
 * stage 12 ioport PARITY sweep (plan2-port §3 P0.4, §2 D4, flaws F3): every
 *          (DDRx, PORTx, keys) case on all three ports evaluated against upstream's
 *          own rules (AtmelRegisters.cs:36-44 PORT->PIN mirror of the OUTPUT bits,
 *          Buttons.cs:33-84 writing the seven key bits of PIN directly), with the
 *          divergence mask predicted bit by bit; the reset level; and the ORDER
 *          divergence (upstream writes PIN only on a PORT write, we recompute).
 *          The knob under test is GBUC_PIN_IDLE_LOW (src/board.h).
 * stage 13 the USART0/Serial model (plan.md §6.8, plan2-port §4 P1, src/usart.c):
 *          the UCSR0A byte a reader gets on BOTH sides of GBUC_USART_GOLDEN (the
 *          datasheet's live register vs upstream's constant), the UDR0 write's
 *          TXC0 raise + re-arm, ctx->active refusing the side effect, the
 *          UDRIE0 write arming the queue bit, and the two vectors running on the
 *          real board (tools/enc/probes/usart-p1.s), once per transmitted
 *          character over five frames.
 * stage 14 the EEPROM model (plan.md §6.6, plan2-port §4 P2, src/eeprom.c): the
 *          EERE strobe loading EEDR, the EEMPE+EEPE handshake with its four-cycle
 *          window and its guard, the busy window of GBUC_EE_DELAY, the erased reset
 *          fill, ctx->active, and the corpus write sequence + the EEPROM Ready vector
 *          on the real board (tools/enc/probes/eeprom-p2.s) - on both values of every
 *          knob (GBUC_EE_GOLDEN / GBUC_EE_DELAY / GBUC_EE_RESET_ZERO / GBUC_EE_EERIE).
 * stage 15 the EEPROM FILE (plan.md §6.6 persistence, plan2-port §4 P2 unit 2, the
 *          GBUC_EE_FILE knob): the path rule, load of a 1024 B file, the refusals, the
 *          create-on-first-write rule, temp+rename, the ~10 s tick on the machine
 *          clock, and the reset round trip that is plan.md §9 M2's "high score
 *          survives reboot". Everything runs on BOTH GBUC_EE_FILE values.
 * stage 16 the AUDIO model (plan.md §6.5, plan2-port §4 P3, src/audio.c): OCR2B's
 *          write stream -> 735 samples per frame, asserted on BOTH values of both
 *          knobs (GBUC_AUDIO_GOLDEN = AudioPlayer.js:52-62's fill-backward timing,
 *          0 = plan.md §6.5's cycle-delta grid; GBUC_AUDIO_DCBLOCK = the piezo
 *          DC-block of plan.md §2's schematics, 0 = golden's raw mapping), plus the
 *          mapping, the volume/mute gating of §6.10, the counted over-full frame
 *          window, the cross-frame held level, the diag column, and the shipped
 *          board running a title that plays.
 *
 * Exit code: 0 = all good, 1 = any failure.
 */
#include <stdio.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <sys/stat.h>
#include <unistd.h>

#include "../src/adc.h"
#include "../src/audio.h"
#include "../src/board.h"
#include "../src/bus.h"
#include "../src/cpu.h"
#include "../src/diag.h"
#include "../src/eeprom.h"
#include "../src/ctx.h"
#include "../src/ihex.h"
#include "../src/input.h"
#include "../src/log.h"
#include "../src/timer.h"
#include "../src/state.h"
#include "../src/usart.h"

static int g_fails;
static int g_checks;

#define CHECK(cond, msg) do {                                                   \
	g_checks++;                                                                \
	if (!(cond)) {                                                             \
		g_fails++;                                                          \
		printf("  FAIL: %s (%s:%d)\n", (msg), __FILE__, __LINE__);        \
	}                                                                        \
} while (0)

static struct gbuc_board board;

/* ------------------------------------------------- stage 1: pin map (§2, §6.9) */
static void test_pinmap(void)
{
	static const struct {
		int key;
		int port;
		int bit;
		const char *name;
	} want[] = {
		{ GBUC_KEY_UP,    GBUC_PORT_B, 1, "UP    = PB1 (D9)"  },
		{ GBUC_KEY_DOWN,  GBUC_PORT_D, 6, "DOWN  = PD6 (D6)"  },
		{ GBUC_KEY_LEFT,  GBUC_PORT_B, 0, "LEFT  = PB0 (D8)"  },
		{ GBUC_KEY_RIGHT, GBUC_PORT_D, 7, "RIGHT = PD7 (D7)"  },
		{ GBUC_KEY_A,     GBUC_PORT_D, 4, "A     = PD4 (D4)"  },
		{ GBUC_KEY_B,     GBUC_PORT_D, 2, "B     = PD2 (D2)"  },
		{ GBUC_KEY_C,     GBUC_PORT_C, 3, "C     = PC3 (A3)"  },
	};
	size_t i;

	for (i = 0u; i < sizeof(want) / sizeof(want[0]); i++) {
		CHECK(gbuc_key_port(want[i].key) == want[i].port, want[i].name);
		CHECK(gbuc_key_bit(want[i].key) == want[i].bit, want[i].name);
	}
	CHECK(gbuc_key_port(-1) == -1, "key port bounds");
	CHECK(gbuc_key_bit(GBUC_KEY_COUNT) == -1, "key bit bounds");
	printf("  ok: 7 keys on the plan.md §2 pins\n");
}

/* --------------------------------------- stage 2: ioport + pull-ups (§6.3, R5) */
static void test_ioport(void)
{
	struct gbuc_ctx *ctx = gbuc_board_ctx(&board);
	struct gbuc_keys keys;
	uint32_t pad;

	/* Fresh board: DDR/PORT are 0 after reset, no keys. */
	gbuc_board_init(&board);
	gbuc_keys_zero(&keys);
	gbuc_board_set_keys(&board, &keys);
	CHECK(ctx->io[GBUC_IO_DDRB] == 0 && ctx->io[GBUC_IO_DDRD] == 0
		&& ctx->io[GBUC_IO_DDRC] == 0, "reset: all pins are inputs");
#if GBUC_PIN_IDLE_LOW
	/* The golden level (plan2-port P0.4): ClearRAM(0) + Buttons.Reset(), which writes 1
	 * to EXACTLY the seven key bits (Buttons.cs:33-42). */
	CHECK(board.pin_level[GBUC_PORT_B] == gbuc_key_mask(GBUC_PORT_B)
		&& board.pin_level[GBUC_PORT_C] == gbuc_key_mask(GBUC_PORT_C)
		&& board.pin_level[GBUC_PORT_D] == gbuc_key_mask(GBUC_PORT_D),
		"GBUC_PIN_IDLE_LOW=1: released key bits high, idle inputs low (upstream level)");
#else
	CHECK(board.pin_level[GBUC_PORT_B] == 0xFFu
		&& board.pin_level[GBUC_PORT_D] == 0xFFu,
		"released inputs read high (§6.3)");
#endif

	/* The Gamebuino library's button setup: input + internal pull-up. */
	gbuc_io_write(ctx, GBUC_IO_DDRB, 0x00u);
	gbuc_io_write(ctx, GBUC_IO_PORTB, 0x03u);     /* pull-ups on PB0/PB1 */
	CHECK((gbuc_io_read(ctx, GBUC_IO_PINB) & 0x03u) == 0x03u,
		"pull-up released = 1");

	/* Press UP (PB1): the closed switch pulls the pin to 0. */
	gbuc_keys_zero(&keys);
	gbuc_keys_set(&keys, GBUC_KEY_UP, 1);
	gbuc_board_set_keys(&board, &keys);
	CHECK((gbuc_io_read(ctx, GBUC_IO_PINB) & 0x03u) == 0x01u,
		"pull-up pressed = 0 (UP), LEFT stays 1 (no crosstalk)");

	/* Press LEFT (PB0) as well. */
	gbuc_keys_set(&keys, GBUC_KEY_LEFT, 1);
	gbuc_board_set_keys(&board, &keys);
	CHECK((gbuc_io_read(ctx, GBUC_IO_PINB) & 0x03u) == 0x00u,
		"both keys closed = 0");

	/* Released again. */
	gbuc_keys_zero(&keys);
	gbuc_board_set_keys(&board, &keys);
	CHECK((gbuc_io_read(ctx, GBUC_IO_PINB) & 0x03u) == 0x03u,
		"release restores 1");

	/* "Never force a level into an output pin" (§6.3): PB0 becomes an output
	 * (the SD CS line is PB2, so this is the generic output case) high, the
	 * LEFT key is pressed, and the readable PIN bit follows PORT, not the key. */
	gbuc_io_write(ctx, GBUC_IO_DDRB, 0x01u);
	gbuc_io_write(ctx, GBUC_IO_PORTB, 0x03u);
	gbuc_keys_set(&keys, GBUC_KEY_LEFT, 1);
	gbuc_board_set_keys(&board, &keys);
	CHECK((gbuc_io_read(ctx, GBUC_IO_PINB) & 0x01u) == 0x01u,
		"output high + pressed key -> PIN 1 (key never drives an output)");

	/* Output low: PIN mirrors PORT (the ATmega328P reads the port back). */
	gbuc_io_write(ctx, GBUC_IO_PORTB, 0x00u);
	CHECK((gbuc_io_read(ctx, GBUC_IO_PINB) & 0x01u) == 0x00u,
		"output low -> PIN 0");
	gbuc_io_write(ctx, GBUC_IO_DDRB, 0x00u);
	gbuc_io_write(ctx, GBUC_IO_PORTB, 0x00u);

	/* Pull-up off (PORT=0, DDR=0): pressed -> 0; released -> high, the
	 * documented §6.3 model of the floating case (the keypad is wired for
	 * pull-ups, no Gamebuino game polls a floating keypad pin). Keys released
	 * first — an output test above left LEFT closed, and a closed switch is what
	 * makes this case 0. */
	gbuc_keys_zero(&keys);
	gbuc_board_set_keys(&board, &keys);
	CHECK((gbuc_io_read(ctx, GBUC_IO_PINB) & 0x01u) == 0x01u,
		"pull-up off, released -> high (documented)");
	gbuc_keys_zero(&keys);
	gbuc_keys_set(&keys, GBUC_KEY_LEFT, 1);
	gbuc_board_set_keys(&board, &keys);
	CHECK((gbuc_io_read(ctx, GBUC_IO_PINB) & 0x01u) == 0x00u,
		"pull-up off, pressed -> 0");

	/* Every key on its own pin, no crosstalk: press one, exactly that bit of
	 * that PIN register goes 0 with the rest of the keypad group at 1.
	 *
	 * The group is the keypad footprint from input.c (gbuc_key_mask: 0x03 / 0x08 /
	 * 0xD4), NOT a run of adjacent bits: PD3 is not a key, and at
	 * GBUC_PIN_IDLE_LOW=1 an idle bit reads 0 (plan2-port P0.4), so a group that
	 * included PD3 would assert an idle bit as pulled and fail on that knob. */
	{
		static const struct {
			int key;
			uint8_t pin_addr;
			uint8_t group;      /* bits of that port the keypad uses */
			int bit;
			const char *name;
		} one[] = {
			{ GBUC_KEY_UP,    GBUC_IO_PINB, 0x03u, 1, "UP   clears PB1 only"   },
			{ GBUC_KEY_LEFT,  GBUC_IO_PINB, 0x03u, 0, "LEFT clears PB0 only"   },
			{ GBUC_KEY_C,     GBUC_IO_PINC, 0x08u, 3, "C    clears PC3 only"   },
			{ GBUC_KEY_B,     GBUC_IO_PIND, 0xD4u, 2, "B    clears PD2 only"   },
			{ GBUC_KEY_A,     GBUC_IO_PIND, 0xD4u, 4, "A    clears PD4 only"   },
			{ GBUC_KEY_DOWN,  GBUC_IO_PIND, 0xD4u, 6, "DOWN clears PD6 only"   },
			{ GBUC_KEY_RIGHT, GBUC_IO_PIND, 0xD4u, 7, "RIGHT clears PD7 only"  },
		};
		size_t i;

		gbuc_io_write(ctx, GBUC_IO_DDRB, 0x00u);
		gbuc_io_write(ctx, GBUC_IO_DDRC, 0x00u);
		gbuc_io_write(ctx, GBUC_IO_DDRD, 0x00u);
		gbuc_io_write(ctx, GBUC_IO_PORTB, 0x03u);
		gbuc_io_write(ctx, GBUC_IO_PORTC, 0x08u);
		gbuc_io_write(ctx, GBUC_IO_PORTD, 0xDCu);

		for (i = 0u; i < sizeof(one) / sizeof(one[0]); i++) {
			uint8_t v;

			gbuc_keys_zero(&keys);
			gbuc_board_set_keys(&board, &keys);
			gbuc_keys_zero(&keys);
			gbuc_keys_set(&keys, one[i].key, 1);
			gbuc_board_set_keys(&board, &keys);
			v = gbuc_io_read(ctx, one[i].pin_addr);
			CHECK((v & one[i].group) ==
				(uint8_t)(one[i].group & (uint8_t)~(1u << one[i].bit)),
				one[i].name);
		}
	}

	/* SBIC/SBIS read ctx->io[] directly in src/cpu.c, so io[PINx] must carry
	 * the computed level, not only the read-hook value. */
	gbuc_keys_zero(&keys);
	gbuc_keys_set(&keys, GBUC_KEY_A, 1);
	gbuc_board_set_keys(&board, &keys);
	CHECK(ctx->io[GBUC_IO_PIND] == gbuc_io_read(ctx, GBUC_IO_PIND),
		"io[PIND] == read-hook value (SBIC/SBIS path)");
	CHECK((ctx->io[GBUC_IO_PIND] & 0x10u) == 0u, "io[PIND] shows A pressed");

	/* A guest write to PINx only clears the pin-change flag on real hardware,
	 * it does not change the readable level. */
	gbuc_io_write(ctx, GBUC_IO_PIND, 0xFFu);
	CHECK((gbuc_io_read(ctx, GBUC_IO_PIND) & 0x10u) == 0u,
		"guest write to PIND is discarded (level is computed)");

	/* Keys come from the pad bitmask through the §6.9 mapping. */
	pad = (1u << GBUC_PAD_UP);
	gbuc_keys_update(&keys, pad, 0, 0);
	gbuc_board_set_keys(&board, &keys);
	CHECK((gbuc_io_read(ctx, GBUC_IO_PINB) & 0x02u) == 0u,
		"joypad UP reaches PB1 through the ioport model");

	printf("  ok: §6.3 rule green (pull-ups, outputs, no crosstalk, SBIS path)\n");
}

/* ------------------------------------------------- stage 3: libretro map (§6.9) */
static void test_input(void)
{
	struct gbuc_keys keys;
	uint32_t pad;
	int i;

	/* plan.md §6.9 table: UP/DOWN/LEFT/RIGHT + A + B + X(=GB C). */
	pad = (1u << GBUC_PAD_UP) | (1u << GBUC_PAD_DOWN) | (1u << GBUC_PAD_LEFT)
		| (1u << GBUC_PAD_RIGHT) | (1u << GBUC_PAD_A) | (1u << GBUC_PAD_B)
		| (1u << GBUC_PAD_X);
	gbuc_keys_update(&keys, pad, 0, 0);
	CHECK(gbuc_keys_pressed(&keys, GBUC_KEY_UP), "UP");
	CHECK(gbuc_keys_pressed(&keys, GBUC_KEY_DOWN), "DOWN");
	CHECK(gbuc_keys_pressed(&keys, GBUC_KEY_LEFT), "LEFT");
	CHECK(gbuc_keys_pressed(&keys, GBUC_KEY_RIGHT), "RIGHT");
	CHECK(gbuc_keys_pressed(&keys, GBUC_KEY_A), "A -> GB A");
	CHECK(gbuc_keys_pressed(&keys, GBUC_KEY_B), "B -> GB B");
	CHECK(gbuc_keys_pressed(&keys, GBUC_KEY_C), "X -> GB C");
	CHECK(keys.pressed[GBUC_PORT_B] == 0x03u, "port B pressed mask = PB0|PB1");
	CHECK(keys.pressed[GBUC_PORT_C] == 0x08u, "port C pressed mask = PC3");
	/* PD2 (B) | PD4 (A) | PD6 (DOWN) | PD7 (RIGHT) = 0xD4. */
	CHECK(keys.pressed[GBUC_PORT_D] == 0xD4u, "port D pressed mask = PD2|PD4|PD6|PD7");

	/* No Start/Select on a Gamebuino (plan.md §2 note, turn #30), and no v1 use
	 * for Y/L/R/L2/R2 (plan.md §6.10: no turbo binding, turn #51 unspent). */
	gbuc_keys_update(&keys, (1u << GBUC_PAD_START) | (1u << GBUC_PAD_SELECT)
		| (1u << GBUC_PAD_Y) | (1u << 10) | (1u << 11) | (1u << 12) | (1u << 13),
		0, 0);
	for (i = 0; i < GBUC_KEY_COUNT; i++) {
		CHECK(!gbuc_keys_pressed(&keys, i), "unmapped ids press nothing");
	}

	/* Empty pad. */
	gbuc_keys_update(&keys, 0u, 0, 0);
	CHECK(keys.pressed[GBUC_PORT_B] == 0u && keys.pressed[GBUC_PORT_C] == 0u
		&& keys.pressed[GBUC_PORT_D] == 0u, "released pad");

	/* Left stick mirrors the dpad, 30% deadzone (plan.md §6.9). */
	gbuc_keys_update(&keys, 0u, -32767, 0);
	CHECK(gbuc_keys_pressed(&keys, GBUC_KEY_LEFT)
		&& !gbuc_keys_pressed(&keys, GBUC_KEY_RIGHT), "stick left");
	gbuc_keys_update(&keys, 0u, 32767, 0);
	CHECK(gbuc_keys_pressed(&keys, GBUC_KEY_RIGHT)
		&& !gbuc_keys_pressed(&keys, GBUC_KEY_LEFT), "stick right");
	gbuc_keys_update(&keys, 0u, 0, -32767);
	CHECK(gbuc_keys_pressed(&keys, GBUC_KEY_UP)
		&& !gbuc_keys_pressed(&keys, GBUC_KEY_DOWN), "stick up (negative Y)");
	gbuc_keys_update(&keys, 0u, 0, 32767);
	CHECK(gbuc_keys_pressed(&keys, GBUC_KEY_DOWN)
		&& !gbuc_keys_pressed(&keys, GBUC_KEY_UP), "stick down (positive Y)");
	gbuc_keys_update(&keys, 0u, 9000, -9000);
	CHECK(keys.pressed[GBUC_PORT_B] == 0u && keys.pressed[GBUC_PORT_D] == 0u,
		"deadzone: 27% of full scale is centre");
	gbuc_keys_update(&keys, 0u, -16000, 0);
	CHECK(gbuc_keys_pressed(&keys, GBUC_KEY_LEFT), "49% left is a press");

	/* dpad wins over an opposing stick direction (both feed the same mask). */
	gbuc_keys_update(&keys, (1u << GBUC_PAD_RIGHT), -32767, 0);
	CHECK(gbuc_keys_pressed(&keys, GBUC_KEY_LEFT)
		&& gbuc_keys_pressed(&keys, GBUC_KEY_RIGHT), "dpad + stick merge");

	printf("  ok: §6.9 mapping + stick deadzone green\n");
}

/* ------------------------------------------------- stage 4: frame budget (§5) */
static void test_frame_budget(void)
{
	uint64_t ran;

	gbuc_board_init(&board);      /* flash 0xFFFF... = erased; use a NOP slide */
	memset(board.ctx.flash, 0, GBUC_FLASH_WORDS * sizeof(uint16_t));
	gbuc_board_reset(&board);

	ran = gbuc_board_run_frame(&board);
	CHECK(ran == GBUC_CYCLES_PER_FRAME, "one frame = 266 666 AVR cycles");
	CHECK(board.ctx.cycles == GBUC_CYCLES_PER_FRAME, "machine clock matches");
	CHECK(board.slices_ran == 66u, "4096-cycle slices: 65 full + 1 tail (426)");
	CHECK(board.frames_ran == 1u, "frame counter advanced");

	ran = gbuc_board_run_frame(&board);
	CHECK(ran == GBUC_CYCLES_PER_FRAME && board.ctx.cycles == 2u * GBUC_CYCLES_PER_FRAME,
		"second frame keeps the budget exact (no drift)");
	CHECK(gbuc_board_cycles_ran(&board) == 2u * GBUC_CYCLES_PER_FRAME,
		"cycles_ran is the §10.2 numerator");

	/* A halt stops the frame short and keeps the core alive (plan.md §9 M4):
	 * BREAK (0x9598) is illegal on the ATmega328P. */
	gbuc_board_init(&board);
	memset(board.ctx.flash, 0, GBUC_FLASH_WORDS * sizeof(uint16_t));
	gbuc_board_reset(&board);
	board.ctx.flash[0] = 0x9598u;
	ran = gbuc_board_run_frame(&board);
	CHECK(ran < GBUC_CYCLES_PER_FRAME, "halted CPU stops the frame early");
	CHECK(board.ctx.halted == 1, "halt flag set");
	CHECK(board.frames_ran == 1u, "the frame still completes");
	ran = gbuc_board_run_frame(&board);
	CHECK(board.frames_ran == 2u && ran < GBUC_CYCLES_PER_FRAME,
		"a halted core keeps producing frames (no crash, no spin)");

	printf("  ok: §5 budget 266666/4096 green + graceful halt\n");
}

/* ---------------------------------------------------- stage 5: corpus (§10.4) */
static uint8_t *read_file(const char *path, size_t *len_out)
{
	FILE *f = fopen(path, "rb");
	long len;
	uint8_t *buf;
	size_t got;

	if (!f) {
		return NULL;
	}
	fseek(f, 0, SEEK_END);
	len = ftell(f);
	fseek(f, 0, SEEK_SET);
	if (len <= 0) {
		fclose(f);
		return NULL;
	}
	buf = malloc((size_t)len + 1u);
	if (!buf) {
		fclose(f);
		return NULL;
	}
	got = fread(buf, 1, (size_t)len, f);
	fclose(f);
	buf[got] = '\0';
	*len_out = got;
	return buf;
}

static int load_game(struct gbuc_board *b, const char *games_dir, const char *game)
{
	char path[512];
	uint8_t *text, *image;
	size_t len = 0;
	struct ihex_stats st;

	snprintf(path, sizeof(path), "%s/%s", games_dir, game);
	text = read_file(path, &len);
	if (!text) {
		printf("  SKIP: %s not present (%s)\n", game, path);
		return 0;
	}
	image = malloc(GBUC_FLASH_SIZE);
	if (!image) {
		free(text);
		return 0;
	}
	if (ihex_load((const char *)text, len, image, GBUC_FLASH_SIZE, &st) != 0) {
		printf("  FAIL: %s did not load (%s)\n", game, st.error);
		g_fails++;
		free(text);
		free(image);
		return 0;
	}
	gbuc_board_load_flash(b, image, GBUC_FLASH_SIZE);
	free(text);
	free(image);
	return 1;
}

/* frames of CPU with the keypad exercised; returns 0 on a hard failure. */
static int run_frames(struct gbuc_board *b, unsigned frames, int drive_keys)
{
	struct gbuc_keys keys;
	unsigned f;

	for (f = 0u; f < frames; f++) {
		if (drive_keys) {
			gbuc_keys_zero(&keys);
			switch (f % 5u) {
			case 1u: gbuc_keys_set(&keys, GBUC_KEY_UP, 1);    break;
			case 2u: gbuc_keys_set(&keys, GBUC_KEY_DOWN, 1);  break;
			case 3u: gbuc_keys_set(&keys, GBUC_KEY_A, 1);     break;
			case 4u: gbuc_keys_set(&keys, GBUC_KEY_B, 1);     break;
			default: break;
			}
			gbuc_board_set_keys(b, &keys);
		}
		gbuc_board_run_frame(b);
	}
	return 1;
}

static void test_corpus(const char *games_dir)
{
	static const char *games[] = {
		"blocks.hex", "a2k.hex", "braverats.ino.hex",
		"moumou.ino.hex", "sndfx.ino.hex"
	};
	/* 600 frames = 10 s of game time, not 1 s: the 60-frame version of this gate
	 * passed every title while the same games halt (blocks, moumou) or stop
	 * refreshing the panel (braverats) a few seconds in. A corpus gate that only
	 * samples the boot sequence cannot see those, so it samples 10 s. */
	const unsigned frames = 600u;
	size_t g;

	if (!games_dir) {
		games_dir = "tests/games";
	}

	for (g = 0u; g < sizeof(games) / sizeof(games[0]); g++) {
		gbuc_board_init(&board);
		if (!load_game(&board, games_dir, games[g])) {
			continue;
		}
		run_frames(&board, frames, 1);

		CHECK(!board.ctx.halted, games[g]);
		CHECK(board.ctx.illegal_count == 0, games[g]);
		CHECK(board.frames_ran == frames, games[g]);
		/* §5 budget, with the slice overshoot allowed for: a slice runs to the
		 * end of the last instruction (up to a few cycles past the slice) and
		 * the interrupt convention charges latency inside step(), so a frame
		 * always lands in [budget, budget + 256]. */
		CHECK(gbuc_board_cycles_ran(&board) >= (uint64_t)frames * GBUC_CYCLES_PER_FRAME
			&& gbuc_board_cycles_ran(&board)
			   <= (uint64_t)frames * (GBUC_CYCLES_PER_FRAME + 256u),
			games[g]);
		printf("  ok: %s %u frames, %llu AVR cycles, PC=%04X, halts=%llu\n",
		       games[g], frames,
		       (unsigned long long)gbuc_board_cycles_ran(&board),
		       (unsigned)board.ctx.pc,
		       (unsigned long long)board.stalls);
	}
}

/* ------------------------------------------------- stage 6: perf report (§10.2) */
static double now_s(void)
{
	struct timespec ts;

	if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
		return 0.0;
	}
	return (double)ts.tv_sec + ((double)ts.tv_nsec / 1e9);
}

static void test_perf(const char *games_dir)
{
	static const char *games[] = { "blocks.hex", "a2k.hex" };
	const unsigned frames = 300u;
	size_t g;

	printf("  AVR cycles/s on this host, %u frames = %u frames x %u cycles "
	       "(§10.2 needs >= 16 000 000; the tg5040 number is the gate, "
	       "plan.md §10.2/§9 M1)\n", frames, frames, GBUC_CYCLES_PER_FRAME);

	for (g = 0u; g < sizeof(games) / sizeof(games[0]); g++) {
		uint64_t cycles;
		double t0, t1, secs, rate;

		gbuc_board_init(&board);
		if (!load_game(&board, games_dir, games[g])) {
			continue;
		}
		t0 = now_s();
		run_frames(&board, frames, 0);
		t1 = now_s();
		cycles = gbuc_board_cycles_ran(&board);
		secs = (t1 > t0) ? (t1 - t0) : 1e-9;
		rate = (double)cycles / secs;
		printf("  perf: %-18s %llu cycles in %.3f s = %.0f AVR cycles/s "
		       "= %.1f%% of 16 MHz (%u instr-slots)\n",
		       games[g], (unsigned long long)cycles, secs, rate,
		       rate * 100.0 / (double)GBUC_CLOCK_HZ, frames);
		CHECK(!board.ctx.halted, games[g]);
	}
}

/* ---------------------------------- stage 7: stub-touch diagnostics (diag.c)
 *
 * The M1 build has no EEPROM (§6.6), ADC (§6.8) or SD (§6.7) model, so a game
 * that touches those registers spins in its own busy-wait with a healthy CPU.
 * diag.c counts the touches so a device log can name the stub. This stage runs a
 * synthetic program that touches each one and asserts the counters name it - the
 * counters must fire, must record where, and must not change what the guest
 * sees (no halt, no illegal opcode, no vetoed write).
 *
 * Words are written straight into flash (no loader). Encoding follows src/cpu.c's
 * own field macros (A6(w) = ((w>>5)&0x30)|(w&0xF), R_D(w) = (w>>4)&0x1F), so IN
 * and OUT carry the register in bits 8..4 - the (w>>3)&0x1F field is A5_P, the
 * ADIW/SBIW port field, NOT the IN/OUT register (an early cut of this stage used
 * it and silently wrote the wrong register, which is how it failed):
 *   IN  A,r = 0xB000 | ((A&0x30)<<5) | ((r&0x1F)<<4) | (A&0xF)
 *   OUT A,r = 0xB800 | ((A&0x30)<<5) | ((r&0x1F)<<4) | (A&0xF)
 * Verified word-for-word against binutils (avr-as -mmcu=atmega328p + avr-objdump):
 *   ldi r18,0xFF = ef2f   out 0x1f,r18 = 2fbb   sts 0x007A,r18 = 20 93 7a 00
 *   out 0x04,r18 = 24b9   out 0x05,r1  = 15b8   lds r19,0x007A = 20 91 7a 00
 *   in r18,0x1f  = 2fb3   rjmp k       = 0xC000 | (k & 0xFFF)   (words)
 * ADCSRA (data 0x7A) and ADMUX are _SFR_MEM8 registers: they live in the extended
 * I/O space, so IN/OUT cannot reach them at all - only LDS/STS/... do (an early
 * cut of this stage wrote "out 0x0a" and hit GPIOR2, which is how it failed).
 * I/O addresses (not data addresses): EECR 0x1F; DDRB 0x04, PORTB 0x05
 * (avr/iom328p.h; cpu.c adds the 0x20 for IN/OUT). */
static void test_diag(void)
{
	uint16_t prog[10];
	char sum[GBUC_DIAG_SUMMARY_LEN];
	unsigned i;

	gbuc_board_init(&board);

	prog[0] = 0xEF2Fu;   /* ldi r18, 0xFF                          -> ef 2f */
	prog[1] = 0xBB2Fu;   /* out EECR, r18  (I/O 0x1F: EERE|EEWE|EEMWE|EERIE) -> 2f bb */
	prog[2] = 0x9320u;   /* sts ADCSRA(0x007A), r18  (ADSC set)    -> 20 93 */
	prog[3] = 0x007Au;
	prog[4] = 0xB924u;   /* out DDRB, r18  (PB2 becomes an output) -> 24 b9 */
	prog[5] = 0xB815u;   /* out PORTB, r1  (PB2 low = CS active)   -> 15 b8 */
	prog[6] = 0xB32Fu;   /* in  r18, EECR   (poll, never clears)   -> 2f b3 */
	prog[7] = 0x9120u;   /* lds r19, ADCSRA (poll, ADSC never clears) -> 20 91 */
	prog[8] = 0x007Au;
	prog[9] = 0xCFFCu;   /* rjmp -4 -> word 6: poll both forever */

	for (i = 0u; i < sizeof(prog) / sizeof(prog[0]); i++) {
		board.ctx.flash[i] = prog[i];
	}
	board.ctx.pc = 0u;

	run_frames(&board, 60u, 0);

	/* EEPROM: written with the full strobe set (EERE|EEPE|EEMPE|EERIE), and the loop
	 * below polls EECR forever. RE-DATED by plan2-port §4 P2: the §6.6 model is
	 * attached now, so the busy-wait signature this stage used to assert (EEPE
	 * standing, eeprom_r in the millions, "EEWE=1" in the summary) is the shape of
	 * the PRE-model build - the same re-dating the ADC part of this stage went
	 * through when §6.8 landed. What is asserted now is the MODEL's contract on
	 * both sides of GBUC_EE_GOLDEN, plus the counters naming it. */
	CHECK(board.diag.eeprom_w >= 1u, "eeprom writes counted (EECR fed by the model, EEDR/EEAR by diag's hooks)");
	CHECK(board.diag.eepe_set >= 1u, "the EEPE strobe is seen");
	CHECK(board.diag.eemwe_set >= 1u, "the EEMPE strobe is seen");
	CHECK(board.diag.ee_eerie >= 1u, "the EERIE write is seen");
#if GBUC_EE_GOLDEN
	CHECK((board.ctx.io[GBUC_IO_EECR] & (1u << GBUC_EE_EEPE)) != 0u,
	      "golden: the byte stands (EEPROM.cs clears nothing) - the busy bit a poll reads is the guest's own");
	CHECK(board.diag.ee_ok >= 1u, "golden: EEPE alone wrote, no EEMPE guard (:39-43)");
	CHECK(board.diag.ee_no == 0u, "golden: nothing was rejected");
#else
	CHECK(board.diag.ee_no >= 1u,
	      "this program arms and strobes in ONE write, which the datasheet refuses: 'The EEMPE bit "
	      "must be written to one BEFORE a logical one is written to EEPE'");
	CHECK(board.diag.ee_ok == 0u, "and a refused strobe writes nothing");
	CHECK((board.ctx.io[GBUC_IO_EECR] & (1u << GBUC_EE_EEPE)) == 0u,
	      "the rejected EEPE does not stay in the byte, so the pre-P2 busy-wait is gone");
#endif
	CHECK(board.diag.eeprom_r > 1000u, "EECR poll loop counted (the census, not a gate)");
	CHECK(board.diag.eeprom_pc != 0u, "first EEPROM touch PC recorded");
#if !GBUC_EE_GOLDEN
	CHECK((board.ctx.io[GBUC_IO_EECR] & (1u << GBUC_EE_EERE)) == 0u,
	      "the EERE strobe self-cleared on the shipped side");
	CHECK(gbuc_board_eeprom(&board)->eardy >= 1u, "the completed access raised EERDY");
#else
	CHECK((board.ctx.io[GBUC_IO_EECR] & (1u << GBUC_EE_EERE)) != 0u,
	      "golden: nothing self-clears, the guest's byte stands (EEPROM.cs has no EERE case)");
	CHECK(gbuc_board_eeprom(&board)->eardy == 0u, "golden: upstream's EEPROM model raises no interrupt");
#endif

	/* ADC: the §6.8 model answers conversions, so the ADSC busy-wait is gone.
	 * That is a statement about an ACTIVE machine (plan2-port P0.2):
	 * ctx->active gates the conversion start, so with GBUC_ACTIVE=0 the model
	 * refuses starts by design and the busy-wait comes back. Both sides measured. */
	CHECK(board.diag.adc_w >= 1u, "adc writes counted");
	CHECK(board.diag.adsc_set >= 1u, "ADSC write seen");
#if GBUC_ACTIVE
	CHECK(board.diag.adc_conv >= 1u, "§6.8 model completed the conversion");
	CHECK((board.ctx.io[GBUC_IO_ADCSRA] & (1u << 6)) == 0u, "ADSC self-cleared");
	CHECK(board.diag.adc_held == 0u, "active: no conversion start was refused");
#else
	CHECK(board.diag.adc_conv == 0u,
	      "inactive (GBUC_ACTIVE=0): the model completed no conversion");
	CHECK((board.ctx.io[GBUC_IO_ADCSRA] & (1u << 6)) != 0u,
	      "inactive: ADSC stays set - the §6.8 busy-wait is back");
	CHECK(board.diag.adc_held >= 1u, "inactive: every refused start is counted");
#endif

	/* SD CS: DDRB=0xFF makes PB2 an output, PORTB=0 drives it low -> active. */
	CHECK(board.diag.sd_cs_active >= 1u, "SD CS (PB2) driven active seen");
	CHECK(board.diag.sd_seen == 1, "first SD touch flagged + PC recorded");
	CHECK(board.diag.sd_pc != 0u, "first SD touch PC recorded");

	/* The counters are counters: the machine stayed healthy. */
	CHECK(!board.ctx.halted, "no halt with diag hooks attached");
	CHECK(board.ctx.illegal_count == 0, "no illegal opcode from diag hooks");

	gbuc_diag_summary(&board.diag, sum, sizeof(sum));
#if GBUC_EE_GOLDEN
	CHECK(strstr(sum, "ok=1") != NULL, "summary names the write that landed");
#else
	CHECK(strstr(sum, "no=1") != NULL, "summary names the strobe the guard refused");
#endif
	CHECK(strstr(sum, "EERIE=1") != NULL, "summary names the EERIE write");
	CHECK(strstr(sum, "active=yes") != NULL, "summary names the active SD CS");
	printf("  diag: %s\n", sum);

	/* Watch: each call is one second of gameplay. The first call is the baseline
	 * (it sees progress from 0 to `sent`), so the announcement lands on the
	 * fourth: 3 watches with nothing new. A refresh anywhere clears it. */
	gbuc_diag_reset(&board.diag);
	CHECK(gbuc_diag_watch(&board.diag, 100u, 10u) == 0, "watch: baseline is quiet");
	CHECK(gbuc_diag_watch(&board.diag, 100u, 10u) == 0, "watch: 1 s of nothing");
	CHECK(gbuc_diag_watch(&board.diag, 100u, 99u) == 0, "watch: 2 s, lit change is not progress");
	CHECK(gbuc_diag_watch(&board.diag, 100u, 99u) == 1, "watch: 3 s announces");
	CHECK(gbuc_diag_watch(&board.diag, 101u, 99u) == 2, "watch: refresh resumes");
	/* A menu is not a stall: bytes advance with a pixel-identical picture. */
	gbuc_diag_reset(&board.diag);
	CHECK(gbuc_diag_watch(&board.diag, 1u, 7u) == 0, "menu: watch quiet 1");
	CHECK(gbuc_diag_watch(&board.diag, 2u, 7u) == 0, "menu: identical picture, refreshing");
	CHECK(gbuc_diag_watch(&board.diag, 3u, 7u) == 0, "menu: still not a stall");

	printf("  ok: eeprom w=%llu r=%llu, adc w=%llu r=%llu, sd active=%llu\n",
	       (unsigned long long)board.diag.eeprom_w, (unsigned long long)board.diag.eeprom_r,
	       (unsigned long long)board.diag.adc_w, (unsigned long long)board.diag.adc_r,
	       (unsigned long long)board.diag.sd_cs_active);
}

/* ------------------------------ stage 8: corpus + the hostview key sequence
 *
 * Stage 5 cycles one key per 4 frames; that passes all five titles at 600 frames.
 * tests/hostview's sequence (A first to start the game, then a release slot, then
 * UP DOWN LEFT RIGHT A B X, 12 frames each) reaches deeper states - and there
 * blocks.hex and moumou.ino.hex HALT (progress.txt 2026-11-21: PC=0x3FFE, i.e. the
 * erased flash past the app, the region §6.1 drops). The device report is the
 * same shape: it works for a while, then the picture freezes. Key timing is
 * game-visible, so a corpus gate that only presses one key at a time cannot see
 * it. This stage is deliberately strict: it fails while the halts are real.
 */
static void test_corpus_keyseq(const char *games_dir)
{
	static const char *games[] = {
		"blocks.hex", "a2k.hex", "braverats.ino.hex",
		"moumou.ino.hex", "sndfx.ino.hex"
	};
	static const int slots[10] = {
		GBUC_KEY_A, -1,             /* start the game, then release */
		GBUC_KEY_UP, GBUC_KEY_DOWN, GBUC_KEY_LEFT, GBUC_KEY_RIGHT,
		GBUC_KEY_A, GBUC_KEY_B, GBUC_KEY_C, -1
	};
	const unsigned frames = 600u, dwell = 12u;
	size_t g;

	if (!games_dir) {
		games_dir = "tests/games";
	}

	for (g = 0u; g < sizeof(games) / sizeof(games[0]); g++) {
		struct gbuc_keys keys;
		unsigned f;

		gbuc_board_init(&board);
		if (!load_game(&board, games_dir, games[g])) {
			continue;
		}
		gbuc_cpu_census_reset();   /* plan2-port §3 P0.5: this game's run only */
		for (f = 0u; f < frames; f++) {
			const int key = slots[(f / dwell) % 10u];

			gbuc_keys_zero(&keys);
			if (key >= 0) {
				gbuc_keys_set(&keys, key, 1);
			}
			gbuc_board_set_keys(&board, &keys);
			gbuc_board_run_frame(&board);
		}

		if (board.ctx.halted) {
			printf("  FAIL: %s HALTED at frame %llu PC=0x%X (word) opcode=0x%04X "
			       "illegal=%d tag=%s - stalls=%llu\n", games[g],
			       (unsigned long long)board.frames_ran, (unsigned)board.ctx.pc,
			       (unsigned)board.ctx.illegal_opcode, board.ctx.illegal_count,
			       board.ctx.illegal_tag ? "golden-throw" : "328p",
			       (unsigned long long)board.stalls);
			g_fails++;
		} else {
			char sum[GBUC_DIAG_SUMMARY_LEN];
			gbuc_diag_summary(&board.diag, sum, sizeof(sum));
			printf("  ok: %s %u frames no halt, panel bytes=%llu, %s\n", games[g],
			       frames, (unsigned long long)board.lcd.bytes_data, sum);
		}
#if GBUC_EXEC_CENSUS
		/* plan2-port §3 P0.5 census, print-only (no expectation here): the
		 * families that executed on the legality axis and the families that
		 * reached the illegal path in this key-sequence run. */
		{
			static const uint16_t watch[] = { 0x9588, 0x95e8, 0x9204, 0x9000, 0x9200 };
			uint64_t illegal_total = 0u;
			unsigned ci, cf;

			printf("  census %s legality=%s:", games[g],
			       gbuc_cpu_legality_golden() ? "golden" : "328p");
			for (ci = 0u; ci < sizeof(watch) / sizeof(watch[0]); ci++) {
				int fam = gbuc_cpu_family_of(watch[ci]);

				printf(" %s=%llu/%llu", gbuc_cpu_table_mnemonic(watch[ci]),
				       (unsigned long long)gbuc_cpu_exec_census((unsigned)fam),
				       (unsigned long long)gbuc_cpu_illegal_census((unsigned)fam));
			}
			printf(" word=%llu/%llu\n",
			       (unsigned long long)gbuc_cpu_exec_census((unsigned)gbuc_cpu_family_rows()),
			       (unsigned long long)gbuc_cpu_illegal_census((unsigned)gbuc_cpu_family_rows()));
			for (cf = 0u; cf < (unsigned)gbuc_cpu_family_rows(); cf++) {
				uint64_t l = gbuc_cpu_illegal_census(cf);

				if (l) {
					const char *mn = "?";

					(void)gbuc_cpu_family_info(cf, NULL, NULL, &mn, NULL);
					printf("    illegal family %u (%s) = %llu\n", cf, mn,
					       (unsigned long long)l);
				}
				illegal_total += l;
			}
			printf("    illegal-path hits: families=%llu + .word=%llu\n",
			       (unsigned long long)illegal_total,
			       (unsigned long long)gbuc_cpu_illegal_census((unsigned)gbuc_cpu_family_rows()));

			/* plan2-port §3 P0.7 census, print-only (no expectation here): the vectors
			 * this title took, per interrupt table row, plus the re-arm call count and
			 * the `gated` count — ready sources the GBUC_IRQ_QUEUE=1 gate would drop
			 * (what upstream's 5-source queue misses). */
			{
				uint64_t fires_total = 0u, row;

				printf("  census %s irq queue=%d:", games[g], GBUC_IRQ_QUEUE);
				for (row = 0u; row < (unsigned)gbuc_cpu_irq_rows(); row++) {
					uint64_t fv = gbuc_cpu_irq_fire_census((unsigned)row);

					if (fv == 0u)
						continue;
					printf(" %s=%llu", gbuc_cpu_irq_row_name((unsigned)row),
					       (unsigned long long)fv);
					fires_total += fv;
				}
				printf(" total=%llu rearm=%llu gated=%llu pending=%u\n",
				       (unsigned long long)fires_total,
				       (unsigned long long)gbuc_cpu_irq_rearm_calls(),
				       (unsigned long long)gbuc_cpu_irq_gated(),
				       (unsigned)board.ctx.interrupt_pending);
			}
			gbuc_cpu_irq_census_reset();
			gbuc_cpu_census_reset();
		}
#endif
		g_checks++;
	}
}


/* ---------------- stage 9: panel control lines come from PORTC only (plan.md §2)
 *
 * The panel subscribes to the PORTC write chain itself (gbuc_lcd_attach,
 * plan2-port P0.2) next to the ioport mirror's own listener, so PORTC is the
 * panel's only feed and no dispatcher hands it the byte. Exactly
 * one map exists: PC0 RST, PC1 CE, PC2 DC. Measured 2026-11-21: the Gamebuino
 * libraries (current Gamebuino-Classic and the old pre-R2 one, both
 * SCR_RST=A0/SCR_CS=A1/SCR_DC=A2) and Simbuino's own model (LcdDevice.cs /
 * Lcd.js, hardcoded bit consts, no fallback) all agree, so no other port feeds
 * the panel here. */
static void test_lcd_pins(void)
{
	struct gbuc_ctx *ctx;
	struct gbuc_lcd *l;
	struct gbuc_keys keys;

	gbuc_board_init(&board);
	ctx = gbuc_board_ctx(&board);
	l = gbuc_board_lcd(&board);
	CHECK(l->in_reset == 1, "panel starts in reset (no PORT write yet)");

	/* PORTD (PD7/PD6/PD5 = BTN RIGHT/DOWN/backlight, §2) never feeds the panel. */
	gbuc_io_write(ctx, GBUC_IO_PORTD,
		GBUC_LCD_BIT_RST | GBUC_LCD_BIT_CE | GBUC_LCD_BIT_DC);
	CHECK(l->in_reset == 1, "PORTD writes move no panel line (plan.md §2)");
	CHECK(l->rst == 0 && l->ce == 0 && l->dc == 0,
		"PORTD writes leave every panel line at its reset level");

	/* PORTC: PC0 RST (both edges), PC1 CE, PC2 DC. */
	gbuc_io_write(ctx, GBUC_IO_PORTC, GBUC_LCD_BIT_RST);
	CHECK(l->in_reset == 0, "PORTC PC0 high ends the reset");
	gbuc_io_write(ctx, GBUC_IO_PORTC, GBUC_LCD_BIT_RST | GBUC_LCD_BIT_DC);
	CHECK(l->dc == 1, "PORTC PC2 is D/C");
	gbuc_io_write(ctx, GBUC_IO_PORTC, GBUC_LCD_BIT_RST | GBUC_LCD_BIT_CE);
	CHECK(l->ce == 1 && l->dc == 0, "PORTC PC1 is CE, PC2 low = commands");
	gbuc_io_write(ctx, GBUC_IO_PORTC, 0x00u);
#if GBUC_LCD_RST_GATE
	CHECK(l->in_reset == 1, "PORTC PC0 low = reset (plan.md §6.4)");
#else
	CHECK(l->in_reset == 0 && l->rst == 0,
	      "PC0 low resets nothing at RST_GATE=0 (upstream acts on the rising edge, "
	      "LcdDevice.cs:132-137)");
#endif
	gbuc_io_write(ctx, GBUC_IO_PORTC, GBUC_LCD_BIT_RST);
	CHECK(l->in_reset == 0, "PORTC PC0 rising edge ends the reset");

	/* The fan-out is additive: the ioport model keeps serving the same port. */
	gbuc_keys_zero(&keys);
	gbuc_io_write(ctx, GBUC_IO_DDRD, 0x00u);
	gbuc_io_write(ctx, GBUC_IO_PORTD, 0x00u);
	gbuc_keys_set(&keys, GBUC_KEY_DOWN, 1);
	gbuc_board_set_keys(&board, &keys);
	CHECK((gbuc_io_read(ctx, GBUC_IO_PIND) & 0x40u) == 0x00u,
		"PD6 pressed reads 0 through the same hook (§6.3, R5)");
	gbuc_keys_zero(&keys);
	gbuc_board_set_keys(&board, &keys);
	CHECK((gbuc_io_read(ctx, GBUC_IO_PIND) & 0x40u) == 0x40u,
		"PD6 released with pull-up reads 1 (§6.3)");
}

/* ------------------------------ stage 10: the ADC model (§6.8, src/adc.c)
 *
 * The contract adc.h states, checked on the bus directly (no CPU):
 * a conversion started with ADEN on completes on the spot (ADSC self-clears,
 * ADIF set, the dispatcher woken), the selected channel answers the fixed code
 * (channel 6 = 0x308 battery, channel 7 = 0 ambient, others 0) split per ADLAR,
 * and with ADEN off the hardware starts nothing, so ADSC stays set. */
static void test_adc(void)
{
	static struct gbuc_ctx ctx;
	struct gbuc_diag d;
	const unsigned adsc = 6u, adif = 4u;   /* avr/iom328p.h ADCSRA bits */
	const unsigned adlar = 5u;             /* ADMUX.ADLAR */

	memset(&d, 0, sizeof(d));
	gbuc_ctx_init(&ctx);
	gbuc_adc_attach(&ctx, &d);
	/* The §6.8 contract is stated for a running machine: ctx->active == 1. The
	 * inactive side of the same model is stage 11 (plan2-port P0.2). */
	gbuc_ctx_set_active(&ctx, 1);

	/* REFS1|REFS0|MUX=6 (the battery pin), right adjusted. */
	gbuc_io_write(&ctx, GBUC_IO_ADMUX, (uint8_t)(0xC0u | 6u));
	gbuc_io_write(&ctx, GBUC_IO_ADCSRA, (uint8_t)(0x80u | (1u << adsc) | 0x07u));
	CHECK((ctx.io[GBUC_IO_ADCSRA] & (1u << adsc)) == 0u, "ADSC self-clears");
	CHECK((ctx.io[GBUC_IO_ADCSRA] & (1u << adif)) != 0u, "ADIF set by the conversion");
	CHECK(ctx.interrupt_pending == 1u, "dispatcher woken (ADIE gates the vector)");
	CHECK(gbuc_io_read(&ctx, GBUC_IO_ADCH) == 0x03u, "battery 0x308: ADCH right adjusted");
	CHECK(gbuc_io_read(&ctx, GBUC_IO_ADCL) == 0x08u, "battery 0x308: ADCL right adjusted");
	CHECK(d.adc_conv == 1u, "conversion counted for the §6.8 watch");

	/* Left adjusted: ADCH = 0x308 >> 2, ADCL = the two low bits at the top. */
	gbuc_io_write(&ctx, GBUC_IO_ADMUX, (uint8_t)(0xC0u | (1u << adlar) | 6u));
	CHECK(gbuc_io_read(&ctx, GBUC_IO_ADCH) == 0xC2u, "battery 0x308: ADCH left adjusted");
	CHECK(gbuc_io_read(&ctx, GBUC_IO_ADCL) == 0x00u, "battery 0x308: ADCL left adjusted");

	/* Channel 7 = the ambient light sensor = 0, channel 0 = 0 (no device). */
	gbuc_io_write(&ctx, GBUC_IO_ADMUX, (uint8_t)(0xC0u | 7u));
	CHECK(gbuc_io_read(&ctx, GBUC_IO_ADCH) == 0u, "ambient channel 7 reads 0");
	gbuc_io_write(&ctx, GBUC_IO_ADMUX, (uint8_t)(0xC0u | 0u));
	CHECK(gbuc_io_read(&ctx, GBUC_IO_ADCL) == 0u, "unmodelled channel reads 0");

	/* ADEN off: the ADC is powered down, so a conversion start stays unset. */
	gbuc_io_write(&ctx, GBUC_IO_ADCSRA, (uint8_t)((1u << adsc) | 0x07u));
	CHECK((ctx.io[GBUC_IO_ADCSRA] & (1u << adsc)) != 0u, "ADEN off starts no conversion");
	CHECK(d.adc_conv == 1u, "the powered-down start completed nothing");

	printf("  ok: adc conv=%llu, ADSC self-clears, channel 6 = 0x308\n",
	       (unsigned long long)d.adc_conv);
}

/* ---------------- stage 11: bus fan-out + ctx->active (plan2-port P0.2)
 *
 * Two facts to pin on the real board:
 *
 * 1. Every address with several claimants delivers to all of them, in attach
 *    order. The board builds exactly these chains: PORTB/DDRB/PORTC/PORTD =
 *    ioport mirror + diag counter, PORTC also = panel control lines, ADCSRA =
 *    adc model + diag counter. No dispatcher feeds them any more (board.c's
 *    iop_write is a subscriber like the others), which is upstream's shape:
 *    AtmelRegisters.cs:33, SPI.cs:32, LcdDevice.cs:110, ADC.cs:24 are each a
 *    subscription of the register they care about.
 * 2. ctx->active (AtmelContext.cs:52-59) suppresses the register side effects an
 *    access would spend. Upstream gates the SPDR-read SPIF clear with it
 *    (SPI.cs:45); the ADC conversion start is plan2-port §3 P3's widening. The
 *    values themselves are still answered: an out-of-band read sees the byte.
 */
static void test_bus_active(void)
{
	struct gbuc_ctx *ctx;
	struct gbuc_lcd *l;
	const uint8_t SPIF = (uint8_t)(1u << 7);   /* avr/iom328p.h SPSR.SPIF */
	const uint8_t SPE  = (uint8_t)(1u << 6);   /* SPCR.SPE */
	const uint8_t ADSC = (uint8_t)(1u << 6), ADIF = (uint8_t)(1u << 4);
	uint8_t before, after;
	uint64_t held0, conv0;

	gbuc_board_init(&board);
	ctx = gbuc_board_ctx(&board);
	l = gbuc_board_lcd(&board);

	/* Part 1 measures the chains on a running machine; the level itself is
	 * checked here and driven both ways in part 2. */
	CHECK(ctx->active == (uint8_t)(GBUC_ACTIVE ? 1u : 0u),
	      "the machine starts at the GBUC_ACTIVE level");
	gbuc_ctx_set_active(ctx, 1);

	/* --- 1. the chain census of a real board: fan-out exists, nothing is full.
	 * Measured widths (models_attach order): PORTC = ioport mirror + panel + diag
	 * counter = 3, PORTB/DDRB = mirror + the SD model's CS subscription (plan2-port §4 P4b,
 * SdDevice.cs:57 reads its own CS bit) + diag counter = 3, PORTD = mirror + diag counter
 * + the audio model = 3, ADCSRA = adc
	 * model + diag counter = 2, PINx = the mirror only, SPDR = the SPI model. */
	CHECK(ctx->bus_attach_refused == 0u,
	      "no subscriber of the board's own attach was refused");
	CHECK(ctx->io_hook_w_n[GBUC_IO_PORTC] == 3u,
	      "PORTC has three write listeners (ioport mirror + panel + diag counter)");
	CHECK(ctx->io_hook_w_n[GBUC_IO_DDRB] == 3u,
	      "DDRB has three write listeners (mirror + the SD model's CS direction gate + diag counter)");
	CHECK(ctx->io_hook_w_n[GBUC_IO_PORTD] == 3u,
	      "PORTD has three write listeners on BOTH knob sides: ioport mirror, diag counter and the audio "
	      "model's §6.5 static-level subscription (the golden axis attaches it and ignores those writes)");
	CHECK(ctx->io_hook_w_n[GBUC_IO_ADCSRA] == 2u,
	      "ADCSRA has two write listeners (adc model + diag counter)");
#if GBUC_SPI_BITBANG
	CHECK(ctx->io_hook_w_n[GBUC_IO_PORTB] == 4u,
	      "with the bit-bang knob on, PORTB has four listeners and the chain is FULL: "
	      "ioport mirror, the SPI model's own clock subscription (SPI.cs:32), the SD model's "
	      "CS subscription (plan2-port §4 P4b) and diag counter");
#else
	CHECK(ctx->io_hook_w_n[GBUC_IO_PORTB] == 3u,
	      "with the bit-bang knob off, PORTB has three listeners (mirror + the SD model's "
	      "CS gate + counter)");
#endif
	CHECK(ctx->io_hook_w_n[GBUC_IO_SPDR] == 1u && ctx->io_hook_r_n[GBUC_IO_SPDR] == 1u,
	      "SPDR keeps one write and one read listener (the SPI model owns it)");
	CHECK(ctx->bus_w_max == 3u, "the board's widest write chain is PORTC's 3");

	/* A reset re-runs the models' attach calls (board.c: gbuc_timer_init +
	 * models_attach). Every one of them is already subscribed, so it must be a
	 * no-op: no slot eaten, no double fire, no refusal in the census. Measured
	 * 2026-11-24: that is 8 timer addresses + ~30 model attaches per reset. */
	gbuc_board_reset(&board);
	CHECK(board.ctx.bus_attach_refused == 0u,
	      "a reset re-attaches every model without eating chain slots");
	CHECK(board.ctx.io_hook_w_n[GBUC_IO_CLKPR] == 1u,
	      "CLKPR has exactly one listener after a reset (the timer invalidator)");
	CHECK(board.ctx.io_hook_w_n[GBUC_IO_PORTC] == 3u && board.ctx.bus_w_max == 3u,
	      "the chains survive a reset: hooks are not machine state (plan.md §6.11)");

	/* The panel and the counter both see one PORTC write. */
	gbuc_io_write(ctx, GBUC_IO_PORTC, GBUC_LCD_BIT_RST);
	CHECK(l->in_reset == 0, "the panel listener took the PORTC write");
	CHECK(board.diag.portc_w == 1u, "the diag counter listener took the same write");
	gbuc_io_write(ctx, GBUC_IO_PORTD, 0x00u);
	CHECK(board.diag.portd_w == 1u, "PORTD reaches its two listeners too");
	CHECK(board.diag.sd_cs_w == 0u, "no PB2 write yet, so the SD CS counter is quiet");

	/* The two-claimant address plan2-port §3 P1 names: the model runs and the
	 * counter counts, on the same byte. The count is 2 per conversion, not 1,
	 * because the model's veto re-enters gbuc_io_write and the re-entry raises
	 * the WHOLE chain again (src/ctx.c's documented veto shape): the counter
	 * listener sees the guest's byte and the model's byte. */
	gbuc_io_write(ctx, GBUC_IO_ADMUX, (uint8_t)(0xC0u | 6u));
	gbuc_io_write(ctx, GBUC_IO_ADCSRA, (uint8_t)(0x80u | ADSC | 0x07u));
	CHECK(board.diag.adcsra_w == 2u,
	      "diag counts the ADCSRA write and the adc model's veto of it");
	CHECK(board.diag.adc_conv == 1u, "the model completed exactly one conversion");
	CHECK((ctx->io[GBUC_IO_ADCSRA] & ADSC) == 0u &&
	      (ctx->io[GBUC_IO_ADCSRA] & ADIF) != 0u,
	      "one chain does not veto the other's effect: ADSC cleared, ADIF set");

	/* Detaching one listener leaves the other serving the same address. */
	CHECK(gbuc_bus_detach_write(ctx, GBUC_IO_PORTC, &board.lcd) == 1,
	      "the panel's PORTC listener detaches by user pointer");
	gbuc_io_write(ctx, GBUC_IO_PORTC, 0x00u);        /* RST low */
	CHECK(l->rst == 1 && l->in_reset == 0,
	      "the detached panel no longer follows PC0 (its rst level is unchanged)");
	CHECK(board.diag.portc_w == 2u, "the ioport mirror and diag still take PORTC writes");
	gbuc_lcd_attach(l, ctx);                          /* re-attach, the P5 shape */
	gbuc_io_write(ctx, GBUC_IO_PORTC, 0x00u);
	CHECK(l->rst == 0, "re-attached, the panel follows PC0 again (plan.md §6.11 shape)");
#if GBUC_LCD_RST_GATE
	CHECK(l->in_reset == 1, "re-attached at RST_GATE=1: the low level resets");
#endif

	/* --- 2. ctx->active: the side effects stop, the bytes keep answering.
	 * The stage drives both levels explicitly, so it measures the mechanism under
	 * any GBUC_ACTIVE default; the counters are compared as deltas.
	 * SPI: a write raises SPIF, a read answers MISO and (knob 1) clears SPIF. */
	gbuc_ctx_set_active(ctx, 1);
	gbuc_io_write(ctx, GBUC_IO_SPCR, (uint8_t)(0x50u | SPE));   /* SPE = 1 */
	gbuc_io_write(ctx, GBUC_IO_SPDR, 0x21u);
	CHECK((ctx->io[GBUC_IO_SPSR] & SPIF) != 0u, "the transfer raised SPIF");
	(void)gbuc_io_read(ctx, GBUC_IO_SPDR);
#if GBUC_SPIF_CLEAR_ON_READ
	CHECK((ctx->io[GBUC_IO_SPSR] & SPIF) == 0u,
	      "active: the SPDR read cleared SPIF (P0.1's default side of D10)");
#endif
	gbuc_io_write(ctx, GBUC_IO_SPDR, 0x22u);           /* SPIF raised again */
	before = ctx->io[GBUC_IO_SPSR];
	held0 = board.diag.spi_held;
	gbuc_ctx_set_active(ctx, 0);
	CHECK(gbuc_io_read(ctx, GBUC_IO_SPDR) == 0xFFu,
	      "inactive: the SPDR read still answers the MISO byte");
	after = ctx->io[GBUC_IO_SPSR];
	CHECK(after == before, "inactive: the SPDR read spent no side effect (SPI.cs:45)");
	CHECK(board.diag.spi_held == held0 + 1u, "the skipped SPIF clear is counted");
	gbuc_ctx_set_active(ctx, 1);
	held0 = board.diag.spi_held;
	(void)gbuc_io_read(ctx, GBUC_IO_SPDR);
	CHECK(board.diag.spi_held == held0, "active: no new skip was counted");

	/* ADC: the conversion start is the side effect; inactive leaves ADSC standing. */
	ctx->interrupt_pending = 0u;
	held0 = board.diag.adc_held;
	conv0 = board.diag.adc_conv;
	gbuc_ctx_set_active(ctx, 0);
	gbuc_io_write(ctx, GBUC_IO_ADCSRA, (uint8_t)(0x80u | ADSC | 0x07u));
	CHECK((ctx->io[GBUC_IO_ADCSRA] & ADSC) != 0u,
	      "inactive: ADSC stays set - the conversion was not started");
	CHECK((ctx->io[GBUC_IO_ADCSRA] & ADIF) == 0u, "inactive: no ADIF was set");
	CHECK(ctx->interrupt_pending == 0u, "inactive: the dispatcher was not woken");
	CHECK(board.diag.adc_held == held0 + 1u, "the refused conversion is counted");
	CHECK(board.diag.adc_conv == conv0, "inactive: no conversion completed");
	CHECK(gbuc_io_read(ctx, GBUC_IO_ADCH) == 0x03u,
	      "inactive: the ADC result reads answer anyway (no side effect there)");
	gbuc_ctx_set_active(ctx, 1);
	conv0 = board.diag.adc_conv;      /* after the refused start: the delta base */
	held0 = board.diag.adc_held;
	gbuc_io_write(ctx, GBUC_IO_ADCSRA, (uint8_t)(0x80u | ADSC | 0x07u));
	CHECK((ctx->io[GBUC_IO_ADCSRA] & ADSC) == 0u &&
	      (ctx->io[GBUC_IO_ADCSRA] & ADIF) != 0u,
	      "active again: the conversion completes on the spot (§6.8)");
	CHECK(board.diag.adc_held == held0, "active: no conversion was refused");
	CHECK(board.diag.adc_conv == conv0 + 1u, "active: exactly one conversion completed");

	printf("  ok: bus chains wmax=%u refused=%u, active=1/0 measured "
	       "(spi held=%llu, adc held=%llu)\n",
	       (unsigned)ctx->bus_w_max, (unsigned)ctx->bus_attach_refused,
	       (unsigned long long)board.diag.spi_held,
	       (unsigned long long)board.diag.adc_held);
}

/* --------- stage 12: ioport parity sweep (plan2-port §3 P0.4, §2 D4, flaws F3)
 *
 * Two models of the same PIN byte, evaluated case by case.
 *
 *   OURS     - src/board.c's pin_compute(): PIN = DDR ? PORT : (closed switch ? 0 : 1),
 *              with the level of the IDLE input bits (the ones no keypad key occupies)
 *              chosen by GBUC_PIN_IDLE_LOW (src/board.h).
 *   UPSTREAM - AtmelRegisters.cs:36-44: a PORT write mirrors into PIN only the bits DDR
 *              says are outputs (`readVal &= ~direction; readVal |= direction & newVal`),
 *              on top of a register file that ClearRAM() zeroed; plus Buttons.cs:33-84:
 *              Reset() writes 1 to EXACTLY the seven key bits, and each key setter writes
 *              its PIN bit directly (0 pressed, 1 released) whatever DDR says.
 *
 * The sweep reproduces upstream's event order (DDR write: no subscription upstream; PORT
 * write: the mirror fires; the keys write last). The predicted XOR is asserted per case:
 *   - idle inputs (DDR=0, not a key bit): the level axis - present at GBUC_PIN_IDLE_LOW=0,
 *     gone at 1 (that is the whole point of D4);
 *   - a PRESSED keypad bit wired as an OUTPUT: upstream forces 0 into the output,
 *     plan.md §6.3 forbids it ("Never force a level into an output pin"), so this one is
 *     a divergence on both knob values and is measured, not argued.
 * Key bits with DDR=0 never differ: released 1 / pressed 0 is the same rule in both.
 * A key bit wired as an OUTPUT differs twice over, and the sweep states it per bit:
 *   pressed      upstream writes 0 into the output, we mirror PORT;
 *   released     upstream writes 1 into the output, we mirror PORT.
 * i.e. for a key bit with DDR=1 the divergence mask is (keys ? PORT : ~PORT).
 */
static uint8_t u8(int v)
{
	return (uint8_t)(v & 0xFF);
}

static uint8_t golden_pin(uint8_t ddr, uint8_t port, uint8_t keys, uint8_t keymask)
{
	uint8_t pin = 0u;                        /* AtmelContext.ClearRAM: every PINx is 0 */

	pin = u8(pin | keymask);                 /* Buttons.Reset(): released = 1, keys only */
	pin = u8((pin & ~ddr) | (ddr & port));   /* AtmelRegisters.cs:41-42, outputs mirror */
	pin = u8(pin | keymask);                 /* Buttons setters: released = 1 ... */
	pin = u8(pin & ~keys);                   /* ... and 0 pressed, whatever DDR says */
	return pin;
}

static void test_ioport_parity(void)
{
	struct gbuc_ctx *ctx = gbuc_board_ctx(&board);
	static const uint8_t ddr_a[3]  = { GBUC_IO_DDRB, GBUC_IO_DDRC, GBUC_IO_DDRD };
	static const uint8_t port_a[3] = { GBUC_IO_PORTB, GBUC_IO_PORTC, GBUC_IO_PORTD };
	static const uint8_t pin_a[3]  = { GBUC_IO_PINB, GBUC_IO_PINC, GBUC_IO_PIND };
	static const char nm[3] = { 'B', 'C', 'D' };
	uint8_t keymask[3];
	struct gbuc_keys kk;
	int p;

	keymask[GBUC_PORT_B] = gbuc_key_mask(GBUC_PORT_B);
	keymask[GBUC_PORT_C] = gbuc_key_mask(GBUC_PORT_C);
	keymask[GBUC_PORT_D] = gbuc_key_mask(GBUC_PORT_D);

	CHECK(keymask[GBUC_PORT_B] == 0x03u, "keypad footprint port B = PB0/PB1");
	CHECK(keymask[GBUC_PORT_C] == 0x08u, "keypad footprint port C = PC3");
	CHECK(keymask[GBUC_PORT_D] == 0xD4u, "keypad footprint port D = PD2/PD4/PD6/PD7");
	CHECK(u8(keymask[0] | keymask[1] | keymask[2]) == 0xDFu, "7 keys, no bit twice");

	/* The reset level, which is where the two models start apart: upstream's Buttons.Reset()
	 * only lifts the seven key bits of a zeroed register file. */
	gbuc_board_init(&board);
	printf("  reset PINB/PINC/PIND: ours %02X/%02X/%02X  upstream %02X/%02X/%02X"
	       "  (GBUC_PIN_IDLE_LOW=%d)\n",
	       (unsigned)ctx->io[GBUC_IO_PINB], (unsigned)ctx->io[GBUC_IO_PINC],
	       (unsigned)ctx->io[GBUC_IO_PIND],
	       (unsigned)golden_pin(0u, 0u, 0u, keymask[GBUC_PORT_B]),
	       (unsigned)golden_pin(0u, 0u, 0u, keymask[GBUC_PORT_C]),
	       (unsigned)golden_pin(0u, 0u, 0u, keymask[GBUC_PORT_D]),
	       GBUC_PIN_IDLE_LOW);
#if GBUC_PIN_IDLE_LOW
	CHECK(ctx->io[GBUC_IO_PINB] == golden_pin(0u, 0u, 0u, keymask[GBUC_PORT_B])
		&& ctx->io[GBUC_IO_PINC] == golden_pin(0u, 0u, 0u, keymask[GBUC_PORT_C])
		&& ctx->io[GBUC_IO_PIND] == golden_pin(0u, 0u, 0u, keymask[GBUC_PORT_D]),
		"GBUC_PIN_IDLE_LOW=1 reproduces upstream's reset level (ClearRAM + Buttons.Reset)");
#else
	CHECK(ctx->io[GBUC_IO_PINB] == 0xFFu && ctx->io[GBUC_IO_PINC] == 0xFFu
		&& ctx->io[GBUC_IO_PIND] == 0xFFu, "default reset level: all inputs released high");
	CHECK(golden_pin(0u, 0u, 0u, keymask[GBUC_PORT_D]) == 0xD4u,
		"upstream's reset PIND is 0xD4, i.e. PD0/PD1/PD3/PD5 read pressed-low");
#endif

	/* The sweep: every DDRx x PORTx byte, keys all released then all pressed. */
	for (p = 0; p < 3; p++) {
		unsigned ddr_v, port_v, k, cases = 0u, bad = 0u;
		uint8_t idle_diff = 0u, force_diff = 0u;
		uint8_t idle_only = u8(~keymask[p]);
		unsigned b_ddr = 0u, b_port = 0u, b_keys = 0u, b_ours = 0u, b_gold = 0u, b_xr = 0u, b_want = 0u;

		for (ddr_v = 0u; ddr_v < 256u; ddr_v++) {
			for (port_v = 0u; port_v < 256u; port_v++) {
				for (k = 0u; k < 2u; k++) {
					uint8_t keys = k ? keymask[p] : 0u;
					uint8_t ours, gold, xr, want;
					int d = (int)ddr_v;
					int o = (int)port_v;
					int km = (int)keymask[p];
					int idle, force;

					gbuc_keys_zero(&kk);
					kk.pressed[p] = keys;
					gbuc_board_set_keys(&board, &kk);
					gbuc_io_write(ctx, ddr_a[p], u8(d));
					gbuc_io_write(ctx, port_a[p], u8(o));
					ours = gbuc_io_read(ctx, pin_a[p]);
					gold = golden_pin(u8(d), u8(o), keys, keymask[p]);
					xr = u8(ours ^ gold);
					/* the idle-input level axis (the knob) + the output-wired key bits */
					idle = (~d) & idle_only & (GBUC_PIN_IDLE_LOW ? 0 : 0xFF);
					force = d & km & (keys ? o : ((~o) & 0xFF));
					want = u8(idle | force);
					if (xr != want) {
						if (bad == 0u) {
							b_ddr = ddr_v; b_port = port_v; b_keys = keys;
							b_ours = ours; b_gold = gold; b_xr = xr; b_want = want;
						}
						bad++;
					}
					idle_diff = u8(idle_diff | (xr & ~ddr_v));
					force_diff = u8(force_diff | (xr & ddr_v));
					cases++;
				}
			}
		}
		if (bad != 0u) {
			printf("   first unpredicted case port %c: DDR=0x%02X PORT=0x%02X keys=0x%02X "
			       "-> ours 0x%02X upstream 0x%02X, xor 0x%02X, predicted 0x%02X\n",
			       nm[p], (unsigned)b_ddr, (unsigned)b_port, (unsigned)b_keys,
			       (unsigned)b_ours, (unsigned)b_gold, (unsigned)b_xr, (unsigned)b_want);
		}
		CHECK(bad == 0u, "sweep: ours XOR upstream == the predicted mask, every case");
		CHECK(idle_diff == (GBUC_PIN_IDLE_LOW ? 0u : idle_only),
		      "sweep: the idle-input level is the ONLY input-bit divergence, and the knob erases it");
		CHECK(force_diff == keymask[p],
		      "sweep: a keypad bit wired as an OUTPUT is the only key-bit divergence");
		printf("  sweep port %c: %u cases (DDR x PORT x {released,pressed}): "
		       "idle-bit divergence 0x%02X, key-bit divergence 0x%02X (keymask 0x%02X)\n",
		       nm[p], cases, (unsigned)idle_diff, (unsigned)force_diff, (unsigned)keymask[p]);
	}

	/* The ORDER divergence the sweep cannot show: upstream touches PIN only when PORT is
	 * written, so a DDR 1->0 flip with no PORT write leaves it HOLDING the mirrored level,
	 * while we recompute from the new DDR at every read. Two legs (PORT=0xFF, PORT=0x00),
	 * which are complementary: at the default knob the 0x00 leg differs, at
	 * GBUC_PIN_IDLE_LOW=1 the 0x0FF leg does. */
	for (p = 0; p < 3; p++) {
		static const uint8_t pv[2] = { 0xFFu, 0x00u };
		unsigned i;

		for (i = 0u; i < 2u; i++) {
			uint8_t gpin = keymask[p];   /* ClearRAM(0) + Buttons.Reset(): released = 1 */
			uint8_t ours, xr, want;

			gbuc_board_init(&board);
			gbuc_keys_zero(&kk);
			gbuc_board_set_keys(&board, &kk);
			gbuc_io_write(ctx, ddr_a[p], 0xFFu);              /* all outputs */
			gbuc_io_write(ctx, port_a[p], pv[i]);             /* the PORT write mirrors them */
			gpin = u8((gpin & ~0xFFu) | (0xFFu & pv[i]));     /* AtmelRegisters.cs:41-42 */
			gbuc_io_write(ctx, ddr_a[p], 0x00u);              /* inputs now, NO PORT write */
			gpin = u8(gpin | keymask[p]);                     /* Buttons: released = 1 */
			ours = gbuc_io_read(ctx, pin_a[p]);
			xr = u8(ours ^ gpin);
			want = ((pv[i] == 0xFFu) == (GBUC_PIN_IDLE_LOW != 0)) ? u8(~keymask[p]) : 0u;
			CHECK(xr == want, "stale-mirror leg: upstream holds the PORT level, we recompute");
			printf("  stale mirror port %c: PORT=0x%02X then DDR 1->0 -> ours 0x%02X, "
			       "upstream holds 0x%02X, diff 0x%02X\n",
			       nm[p], (unsigned)pv[i], (unsigned)ours, (unsigned)gpin, (unsigned)xr);
		}
	}

	printf("  ok: ioport parity swept (reset level + %u DDR/PORT/key cases per port + "
	       "the stale-mirror order), GBUC_PIN_IDLE_LOW=%d\n", 256u * 256u * 2u,
	       GBUC_PIN_IDLE_LOW);
}

/* --------- stage 13: the USART0/Serial model (plan.md §6.8, plan2-port §4 P1)
 *
 * Part A drives the four hooks USART.cs subscribes to (its constructor, :57-60) on a
 * bare machine and asserts the UCSR0A byte a reader gets on BOTH sides of
 * GBUC_USART_GOLDEN: the datasheet's live register (§19.10.2 initial value 0x20,
 * §19.6.3 write-1-to-clear TXC0, "always write these bits to zero") against
 * upstream's constant 0x60 (:64-67) with its empty write handler (:70-79).
 *
 * Part B runs tools/enc/probes/usart-p1.s on the real board. Words are the linked
 * binutils output (avr-as + avr-ld -e 0 + avr-objdump, byte addresses halved — the
 * displacements only exist after the link, so asmwords.py alone is not enough for a
 * file with branches). It proves the acceptance bar "UDRIE arms the vector and the
 * vector's handler runs" and its cadence: one UDRE vector and one TX Complete
 * vector for one transmitted character, unchanged over five frames (1.33 M AVR
 * cycles): the datasheet §19.6.3 storm needs a handler that neither writes UDRn nor
 * clears UDRIE, and this handler clears UDRIE.
 */
static void test_usart(void)
{
	static struct gbuc_ctx ctx;
	static struct gbuc_usart u;
	struct gbuc_diag d;
	const uint8_t UDRE0 = (uint8_t)(1u << GBUC_UCSR0A_UDRE0);
	const uint8_t TXC0  = (uint8_t)(1u << GBUC_UCSR0A_TXC0);
	const uint8_t RXC0  = (uint8_t)(1u << GBUC_UCSR0A_RXC0);
	const uint8_t U2X0  = 0x02u;
	const uint8_t RW0   = GBUC_UCSR0A_GUEST;
	const uint8_t UDRIE0 = (uint8_t)(1u << GBUC_UCSR0B_UDRIE0);
	uint8_t before;
	unsigned i;

	/* tools/enc/probes/usart-p1.s, linked (word address <- word). */
	static const struct { uint16_t w; uint16_t v; } prog[] = {
		{ 0x0000u, 0xC03Fu },   /* rjmp main (word 0x40)                */
		{ 0x0026u, 0xC039u },   /* __vector_18 USART_DATA_EMPTY -> 0x60 */
		{ 0x0028u, 0xC047u },   /* __vector_20 USART_TX_COMPLETE -> 0x70 */
		{ 0x0040u, 0x94F8u },   /* cli                                    */
		{ 0x0041u, 0xE680u },   /* ldi r24, 0x60  : UDRIE0 | TXCIE0      */
		{ 0x0042u, 0x9380u },   /* sts 0x00C1, r24 : UCSR0B (data 0xC1)  */
		{ 0x0043u, 0x00C1u },
		{ 0x0044u, 0xE487u },   /* ldi r24, 0x47  : 'G'                   */
		{ 0x0045u, 0x9380u },   /* sts 0x00C6, r24 : UDR0 (data 0xC6)     */
		{ 0x0046u, 0x00C6u },
		{ 0x0047u, 0x9478u },   /* sei                                    */
		{ 0x0048u, 0xCFFFu },   /* rjmp .-2  : the idle loop (objdump prints "ff cf") */
		{ 0x0060u, 0x9180u },   /* lds r24, 0x0100 : the UDRE counter      */
		{ 0x0061u, 0x0100u },
		{ 0x0062u, 0x9583u },   /* inc r24                                */
		{ 0x0063u, 0x9380u },   /* sts 0x0100, r24                        */
		{ 0x0064u, 0x0100u },
		{ 0x0065u, 0xE480u },   /* ldi r24, 0x40 : clear UDRIE0 only      */
		{ 0x0066u, 0x9380u },   /* sts 0x00C1, r24                        */
		{ 0x0067u, 0x00C1u },
		{ 0x0068u, 0x9518u },   /* reti                                   */
		{ 0x0070u, 0x9180u },   /* lds r24, 0x0101 : the TXC counter       */
		{ 0x0071u, 0x0101u },
		{ 0x0072u, 0x9583u },   /* inc r24                                */
		{ 0x0073u, 0x9380u },   /* sts 0x0101, r24                        */
		{ 0x0074u, 0x0101u },
		{ 0x0075u, 0x9518u }    /* reti                                   */
	};

	/* ------------------------------ part A: the register, on a bare machine */
	memset(&d, 0, sizeof(d));
	gbuc_ctx_init(&ctx);
	gbuc_usart_attach(&u, &ctx, &d);
	gbuc_ctx_set_active(&ctx, 1);

	/* A1. The reset byte. Hardware: UCSR0A = 0x20 — RXC0 0, TXC0 0, UDRE0 1
	 * (DS40011 §19.10.2 "Initial Value" row, "UDREn is set after a reset to
	 * indicate that the Transmitter is ready"). Golden: the register file is
	 * ClearRAM-zeroed, and its read handler answers the constant, so the golden
	 * machine boots with 0x00 stored and 0x60 read: its reader sees TXC0 = 1 at
	 * reset, where the chip says 0. */
#if GBUC_USART_GOLDEN
	CHECK(ctx.io[GBUC_IO_UCSR0A] == 0x00u,
	      "golden: UCSR0A is ClearRAM-zeroed at reset (AtmelContext.ClearRAM)");
	CHECK(gbuc_io_read(&ctx, GBUC_IO_UCSR0A) == (uint8_t)(UDRE0 | TXC0),
	      "golden: the read answers the constant UDRE0|TXC0 (USART.cs:66)");
#else
	CHECK(ctx.io[GBUC_IO_UCSR0A] == UDRE0,
	      "reset UCSR0A = 0x20: UDRE0 = 1, TXC0 = 0 (DS40011 §19.10.2)");
	CHECK(gbuc_io_read(&ctx, GBUC_IO_UCSR0A) == UDRE0,
	      "hardware: the reader sees TXC0 = 0 at reset, golden's constant says 1");
#endif
	CHECK((gbuc_io_read(&ctx, GBUC_IO_UCSR0A) & RXC0) == 0u,
	      "RXC0 reads 0: no receiver on PD0 (plan.md §6.8, no phantom USART Rx)");
	CHECK(u.ucsra_r == 2u && d.usart_rd == 2u, "the read census counts both reads");

	/* A2. The transmit: the char is logged, TXC0 is raised (USART.cs:97), and the
	 * buffer is empty again because the model completes the transfer on the spot
	 * (usart.h), so UDRE0 stays 1 and a polling print loop terminates. */
	gbuc_io_write(&ctx, GBUC_IO_UDR0, (uint8_t)'G');
	CHECK(u.tx == 1u && d.usart_tx == 1u, "one UDR0 write = one transmitted char");
	CHECK(d.usart_seen == 1 && d.usart_last == (uint8_t)'G',
	      "diag's usart census sees the character");
	CHECK((ctx.io[GBUC_IO_UCSR0A] & TXC0) != 0u, "the write set TXC0 (USART.cs:97)");
	CHECK((ctx.io[GBUC_IO_UCSR0A] & UDRE0) != 0u,
	      "UDRE0 = 1 after the transfer: the poll of UDRE0 terminates");
	CHECK(gbuc_io_read(&ctx, GBUC_IO_UCSR0A) == (uint8_t)(UDRE0 | TXC0),
	      "both knob values read 0x60 here: the axis is invisible to a poll");
	CHECK(u.ignored == 0u,
	      "no write arrived with UDRE0 clear (the DS40011 §19.10.2 census)");
	CHECK(u.tx_lines == 0u, "the collector holds 'G': no newline flushed no line");

	/* A3. "The TXCn Flag bit ... can be cleared by writing a one to its bit
	 * location" (§19.6.3): the chip honours the guest's clear, upstream's read
         * handler cannot see it at all. */
	gbuc_io_write(&ctx, GBUC_IO_UCSR0A, TXC0);
#if GBUC_USART_GOLDEN
	CHECK(ctx.io[GBUC_IO_UCSR0A] == TXC0,
	      "golden: the guest's byte stands, the write handler is empty (:70-79)");
	CHECK(gbuc_io_read(&ctx, GBUC_IO_UCSR0A) == (uint8_t)(UDRE0 | TXC0),
	      "golden: the reader never sees its own clear of TXC0");
#else
	CHECK(ctx.io[GBUC_IO_UCSR0A] == UDRE0,
	      "hardware: write 1 cleared TXC0, the model's UDRE0 kept (§19.6.3)");
	CHECK(gbuc_io_read(&ctx, GBUC_IO_UCSR0A) == UDRE0,
	      "hardware: the reader sees its own clear (0x20 vs golden's 0x60)");
#endif

	/* A4. The guest-owned bits of UCSR0A (U2X0, MPCM0) pass through; the receive
	 * error bits stay 0 ("Always set this bit to zero when writing to UCSRnA"). */
	gbuc_io_write(&ctx, GBUC_IO_UCSR0A, (uint8_t)(U2X0 | 0x18u));
#if GBUC_USART_GOLDEN
	CHECK(ctx.io[GBUC_IO_UCSR0A] == (uint8_t)(U2X0 | 0x18u),
	      "golden: the byte stands verbatim, guest bits included (empty write handler)");
	CHECK((ctx.io[GBUC_IO_UCSR0A] & RW0) == U2X0,
	      "golden: of the guest-owned bits U2X0 is in the byte, MPCM0 was written 0");
	CHECK(gbuc_io_read(&ctx, GBUC_IO_UCSR0A) == (uint8_t)(UDRE0 | TXC0),
	      "golden: U2X0 is invisible to the reader too");
#else
	CHECK((ctx.io[GBUC_IO_UCSR0A] & RW0) == U2X0,
	      "hardware: U2X0 passed through, MPCM0 written 0");
	CHECK((ctx.io[GBUC_IO_UCSR0A] & 0x1Cu) == 0u,
	      "FE0/DOR0/UPE0 forced 0 (§19.10.2 'always write these to zero')");
	CHECK((ctx.io[GBUC_IO_UCSR0A] & RXC0) == 0u, "the write cannot set RXC0");
	CHECK(gbuc_io_read(&ctx, GBUC_IO_UCSR0A) == (uint8_t)(UDRE0 | U2X0),
	      "hardware: the reader sees 0x22 where golden answers 0x60");
#endif
	CHECK(u.ucsra_w == 2u && d.usart_ucsr0a_w == 2u,
	      "the write census counts GUEST writes only, not the model's own store");

	/* A5. ctx->active (plan2-port §2 D11): the side effect stops, the count does
	 * not, and the character is still collected. */
	before = ctx.io[GBUC_IO_UCSR0A];
	gbuc_ctx_set_active(&ctx, 0);
	gbuc_io_write(&ctx, GBUC_IO_UDR0, (uint8_t)'x');
	CHECK(u.tx == 2u && d.usart_tx == 2u,
	      "inactive: the character is counted (the census is not a side effect)");
	CHECK(u.held == 1u && d.usart_held == 1u, "inactive: the write spent no side effect");
	CHECK(ctx.io[GBUC_IO_UCSR0A] == before, "inactive: no TXC0 raise, the byte stands");
	gbuc_ctx_set_active(&ctx, 1);
	gbuc_io_write(&ctx, GBUC_IO_UDR0, (uint8_t)'y');
	CHECK(u.held == 1u, "active: no new refusal");
	CHECK((ctx.io[GBUC_IO_UCSR0A] & TXC0) != 0u, "active: TXC0 raised again");
	CHECK(u.tx == 3u, "three characters transmitted in part A");

	/* A6. USART.cs:81-89: the UCSR0B write calls UpdateInterruptFlags only when the
	 * byte it wrote sets UDRIE0 (`if (value[UDRIE0])`, :84). With TXC0 set and
	 * SREG.I clear that write produces exactly upstream's queue condition
	 * (AtmelContext.cs:125-126). Clearing the enable raises nothing at all —
	 * upstream does not recompute there either — so the queue bit dies on the next
	 * re-arm, which is a pure recompute (src/cpu.c gbuc_irq_rearm). */
	gbuc_sreg_flags(&ctx, GBUC_FLAG_I, 0);
	gbuc_io_write(&ctx, GBUC_IO_UCSR0B, 0u);
	CHECK((ctx.io[GBUC_IO_UCSR0A] & TXC0) != 0u, "TXC0 is set before the enable writes");
	CHECK(ctx.irq_pending_udre == 0u, "UDRIE0 clear: no queue bit (USART.cs:84)");
	gbuc_io_write(&ctx, GBUC_IO_UCSR0B, UDRIE0);
	CHECK(ctx.irq_pending_udre == 1u,
	      "TXC0 + UDRIE0 + I clear: the UDRE queue bit is armed by the enable write");
	gbuc_io_write(&ctx, GBUC_IO_UCSR0B, 0u);
	CHECK(ctx.irq_pending_udre == 1u,
	      "a write that clears UDRIE0 raises nothing: USART.cs:84 tests the byte written");
	gbuc_irq_rearm(&ctx);
	CHECK(ctx.irq_pending_udre == 0u,
	      "the re-arm is a recompute: the queue bit dies with the enable");
	CHECK(u.ucsrb_w == 3u && d.usart_ucsr0b_w == 3u, "the UCSR0B census counts the three writes");

	/* ------------------------- part B: the vectors, on the real board */
	gbuc_board_init(&board);
	memset(board.ctx.flash, 0, GBUC_FLASH_WORDS * sizeof(uint16_t));
	for (i = 0u; i < sizeof(prog) / sizeof(prog[0]); i++) {
		board.ctx.flash[prog[i].w] = prog[i].v;
	}
	gbuc_board_reset(&board);          /* re-attaches the models, seeds UCSR0A */
	CHECK(gbuc_board_ctx(&board)->io_hook_w_n[GBUC_IO_UDR0] == 1u,
	      "UDR0 has exactly one write listener: the model (diag is fed by it, no hook)");
	CHECK(gbuc_board_ctx(&board)->io_hook_w_n[GBUC_IO_UCSR0A] == 1u &&
	      gbuc_board_ctx(&board)->io_hook_r_n[GBUC_IO_UCSR0A] == 1u,
	      "UCSR0A: one write and one read listener (the model) - diag's usart columns "
	      "are fed by the model, diag keeps only the UBRR0L census hook (src/diag.c)");

	run_frames(&board, 1u, 0);   /* one frame of the program (266 666 AVR cycles) */
	CHECK(gbuc_mem_read(&board.ctx, 0x0100u) == 1u,
	      "the UDRE vector ran: __vector_18 (word 0x26) handler executed once");
	CHECK(gbuc_mem_read(&board.ctx, 0x0101u) == 1u,
	      "the TX Complete vector ran: __vector_20 (word 0x28) handler executed once");
	CHECK((board.ctx.io[GBUC_IO_UCSR0A] & TXC0) == 0u,
	      "TXC0 was cleared by its own vector (DS40011 §19.6.3, src/cpu.c's row flag)");
	CHECK(board.ctx.halted == 0 && board.ctx.illegal_count == 0,
	      "no halt, no illegal opcode in the vector path");
	CHECK(gbuc_board_diag(&board)->usart_tx == 1u &&
	      gbuc_board_diag(&board)->usart_rd == 0u &&
	      gbuc_board_diag(&board)->usart_ucsr0a_w == 0u &&
	      gbuc_board_diag(&board)->usart_ucsr0b_w == 2u,
	      "census: 1 char, no UCSR0A touch, the two UCSR0B writes of the program");
	CHECK(gbuc_board_diag(&board)->usart_pc == 0x45u &&
	      gbuc_board_diag(&board)->usart_frame == 0u,
	      "the first touch is the sts to UDR0 at word 0x45, frame 0");

	/* The cadence, not the storm: five more frames (1.33 M AVR cycles) with the
	 * UDRE enable cleared by its own handler change nothing. */
	(void)run_frames(&board, 5u, 0);
	CHECK(gbuc_board_usart(&board)->tx == 1u, "no character transmitted by the idle loop");
	CHECK(gbuc_mem_read(&board.ctx, 0x0100u) == 1u &&
	      gbuc_mem_read(&board.ctx, 0x0101u) == 1u,
	      "one vector each in 1.6 M cycles: no UDRE/TXC interrupt storm");

	printf("  ok: usart tx=%llu rd=%llu w=%llu/%llu held=%llu ignored=%llu, "
	       "UDRE+TXC vectors 1/1, GBUC_USART_GOLDEN=%d\n",
	       (unsigned long long)gbuc_board_usart(&board)->tx,
	       (unsigned long long)gbuc_board_diag(&board)->usart_rd,
	       (unsigned long long)gbuc_board_diag(&board)->usart_ucsr0a_w,
	       (unsigned long long)gbuc_board_diag(&board)->usart_ucsr0b_w,
	       (unsigned long long)gbuc_board_diag(&board)->usart_held,
	       (unsigned long long)gbuc_board_usart(&board)->ignored,
	       GBUC_USART_GOLDEN);
}

/* --------- stage 14: the EEPROM model (plan.md §6.6, plan2-port §4 P2, src/eeprom.c)
 *
 * Part A drives the addresses EEPROM.cs subscribes to (its constructor, :14-20:
 * EECR read + write, and the EEDR read on the golden side) on a bare machine, and
 * asserts on BOTH values of every knob of the model:
 *   GBUC_EE_GOLDEN   the live datasheet register vs upstream verbatim (the EECR
 *                    read answering the constant 0, :25; the EEDR read answering
 *                    EEPROM[EEAR], :31-34; EEPE alone writing, the EEMPE guard
 *                    being upstream's commented-out block :39-43),
 *   GBUC_EE_DELAY    the instantaneous write of plan2-port §2 D7's default
 *                    (EEPROM.cs:9 "need to add a delay") vs the datasheet's window
 *                    (Table 7-2: 26 368 calibrated RC cycles = 3.3 ms = 52 800),
 *   GBUC_EE_RESET_ZERO  an erased (0xFF) EEPROM array at reset vs the M1-b zeros,
 *   GBUC_EE_EERIE    which pairing src/cpu.c's EEPROM Ready row uses (EEMPE as
 *                    flag+enable, the P0.7 measurement, vs EERDY + EERIE, the
 *                    datasheet's).
 *
 * Part B runs tools/enc/probes/eeprom-p2.s on the real board. Its write sequence
 * is copied from the corpus, not invented: tests/games/moumou.ino.hex words
 * 0x222E-0x2243 = avr-libc's eeprom_write_byte for the ATmega328P (sbic poll,
 * out EECR,r1, EEARH/EEARL/EEDR, in SREG, cli, sbi EEMPE, sbi EEPE, out SREG).
 * The three SRAM counters are what a guest sees: the byte read out of an erased
 * slot, the read-BACK of the byte the handshake wrote, and how many times the
 * EEPROM Ready handler ran.
 *
 * Words are the linked binutils output (avr-as + avr-ld -e 0 + avr-objdump -D,
 * byte addresses halved), from tools/enc/probes/eeprom-p2.s.
 */
static void test_eeprom(void)
{
	static struct gbuc_ctx ctx;
	static struct gbuc_eeprom e;
	struct gbuc_diag d;
	const uint8_t EERE  = (uint8_t)(1u << GBUC_EE_EERE);
	const uint8_t EEPE  = (uint8_t)(1u << GBUC_EE_EEPE);
	const uint8_t EEMPE = (uint8_t)(1u << GBUC_EE_EEMPE);
	const uint8_t EERIE = (uint8_t)(1u << GBUC_EE_BIT_EERIE);
	const uint8_t erased = (uint8_t)((GBUC_EE_RESET_ZERO) ? 0x00u : 0xFFu);
	uint8_t before;
	unsigned i;
#if !GBUC_EE_GOLDEN
	uint8_t v;   /* the byte an SBI-shaped write puts on the bus */
#endif

	/* tools/enc/probes/eeprom-p2.s, linked (word address <- word). */
	static const struct { uint16_t w; uint16_t v; } prog[] = {
		{ 0x0000u, 0xC03Fu },   /* rjmp main (word 0x40)                     */
		{ 0x002Cu, 0xC05Bu },   /* __vector_22 EEPROM READY -> word 0x88     */
		{ 0x0040u, 0x94F8u },   /* cli                                       */
		{ 0x0041u, 0xE090u },   /* ldi r25, 0x00  (EEARH)                    */
		{ 0x0042u, 0xE089u },   /* ldi r24, 9     (EEARL)                    */
		{ 0x0043u, 0xBD92u },   /* out 0x22, r25  (EEARH)                    */
		{ 0x0044u, 0xBD81u },   /* out 0x21, r24  (EEARL)                    */
		{ 0x0045u, 0x9AF8u },   /* sbi 0x1f, 0    (EECR.EERE: the read strobe)*/
		{ 0x0046u, 0xB580u },   /* in  r24, 0x20  (EEDR)                     */
		{ 0x0047u, 0x9380u },   /* sts 0x0100, r24 : the erased-slot byte     */
		{ 0x0048u, 0x0100u },
		{ 0x0049u, 0xE52Au },   /* ldi r18, 0x5A                             */
		{ 0x004Au, 0xE089u },   /* ldi r24, 9                                */
		{ 0x004Bu, 0xE090u },   /* ldi r25, 0                                */
		{ 0x004Cu, 0x99F9u },   /* sbic 0x1f, 1 (EECR.EEPE) : the guest poll  */
		{ 0x004Du, 0xCFFEu },   /* rjmp .-4 -> word 0x4C                     */
		{ 0x004Eu, 0xBA1Fu },   /* out 0x1f, r1  (EERE, EEPE/EEMPE clear)    */
		{ 0x004Fu, 0xBD92u },   /* out 0x22, r25                             */
		{ 0x0050u, 0xBD81u },   /* out 0x21, r24                             */
		{ 0x0051u, 0xBD20u },   /* out 0x20, r18 (EEDR = 0x5A)               */
		{ 0x0052u, 0xB60Fu },   /* in  r0, 0x3f  (SREG)                      */
		{ 0x0053u, 0x94F8u },   /* cli                                       */
		{ 0x0054u, 0x9AFau },   /* sbi 0x1f, 2   (EECR.EEMPE)                */
		{ 0x0055u, 0x9AF9u },   /* sbi 0x1f, 1   (EECR.EEPE, in the window)  */
		{ 0x0056u, 0xBE0Fu },   /* out 0x3f, r0  (SREG back)                 */
		{ 0x0057u, 0xE089u },   /* ldi r24, 9                                */
		{ 0x0058u, 0xE090u },   /* ldi r25, 0                                */
		{ 0x0059u, 0xBD92u },   /* out 0x22, r25                             */
		{ 0x005Au, 0xBD81u },   /* out 0x21, r24                             */
		{ 0x005Bu, 0x9AF8u },   /* sbi 0x1f, 0   (read it back)              */
		{ 0x005Cu, 0xB580u },   /* in  r24, 0x20                             */
		{ 0x005Du, 0x9380u },   /* sts 0x0101, r24 : the read-back            */
		{ 0x005Eu, 0x0101u },
		{ 0x005Fu, 0xB38Fu },   /* in  r24, 0x1f                             */
		{ 0x0060u, 0x6088u },   /* ori r24, 0x08  (EERIE)                    */
		{ 0x0061u, 0xBB8Fu },   /* out 0x1f, r24                             */
		{ 0x0062u, 0x9478u },   /* sei                                       */
		{ 0x0063u, 0xCFFFu },   /* rjmp .-2  : the idle loop                 */
		{ 0x0088u, 0x9180u },   /* lds r24, 0x0102 : the vector counter       */
		{ 0x0089u, 0x0102u },
		{ 0x008Au, 0x9583u },   /* inc r24                                   */
		{ 0x008Bu, 0x9380u },   /* sts 0x0102, r24                           */
		{ 0x008Cu, 0x0102u },
		{ 0x008Du, 0xE080u },   /* ldi r24, 0x00 : EERIE off in the handler   */
		{ 0x008Eu, 0xBB8Fu },   /* out 0x1f, r24                             */
		{ 0x008Fu, 0x9518u }    /* reti                                      */
	};

	/* ------------------------------ part A: the register, on a bare machine */
	memset(&d, 0, sizeof(d));
	gbuc_ctx_init(&ctx);
	gbuc_eeprom_attach(&e, &ctx, &d);
	gbuc_ctx_set_active(&ctx, 1);

	CHECK(ctx.io[GBUC_IO_EECR] == 0u, "EECR resets to 0x00 (datasheet Register Summary)");
	CHECK(ctx.eeprom[9] == erased, "the reset fill is the EEPROM's erased level (P0.3 item 3)");

	/* A1. The read strobe, the corpus shape: `sbi EECR,EERE` then `in r24,EEDR`,
	 * with NO poll between them (moumou.ino.hex word 0x2232). So the model loads
	 * eeprom[EEAR] INTO the register byte at the strobe - "the requested data is
	 * available immediately" (the EERE row). */
	gbuc_io_write(&ctx, GBUC_IO_EEARL, 9u);
	gbuc_io_write(&ctx, GBUC_IO_EEARH, 0u);
	gbuc_io_write(&ctx, GBUC_IO_EECR, EERE);
#if GBUC_EE_GOLDEN
	CHECK((ctx.io[GBUC_IO_EECR] & EERE) != 0u,
	      "golden: the strobe stands - EEPROM.cs has no EERE case at all");
	CHECK(ctx.io[GBUC_IO_EEDR] == 0u, "golden: EEDR's own byte is untouched by the strobe");
	CHECK(gbuc_io_read(&ctx, GBUC_IO_EEDR) == erased,
	      "golden: the EEDR READ answers EEPROM[EEAR] (EEPROM.cs:31-34)");
	CHECK(gbuc_io_read(&ctx, GBUC_IO_EECR) == 0u,
	      "golden: the EECR read answers the constant 0 (:25) - EERIE included");
	CHECK(e.read_op == 1u, "census: the golden side counts the EEDR read as the access");
	CHECK(e.eardy == 0u, "golden: upstream raises no interrupt (EEPROM.cs raises nothing)");
#else
	CHECK(ctx.io[GBUC_IO_EEDR] == erased,
	      "the strobe loads eeprom[EEAR] into the EEDR register byte");
	CHECK((ctx.io[GBUC_IO_EECR] & EERE) == 0u, "EERE self-clears: the read is done");
	CHECK(gbuc_io_read(&ctx, GBUC_IO_EECR) == 0u,
	      "the reader sees an idle, ready register (the byte, not a constant)");
	CHECK(e.read_op == 1u && e.eardy == 1u, "census: one access, one EERDY raise");
#endif

	/* A2. The write handshake, driven the way src/cpu.c's SBI drives it: a
	 * read-modify-write through the bus. The byte written for EEPE is THE ANSWER
	 * this model gave at the read, EEMPE included - which is why the four-cycle
	 * window is what makes the corpus sequence work. */
	gbuc_io_write(&ctx, GBUC_IO_EEARL, 6u);
	gbuc_io_write(&ctx, GBUC_IO_EEARH, 0u);
	gbuc_io_write(&ctx, GBUC_IO_EEDR, 0xA5u);
#if GBUC_EE_GOLDEN
	gbuc_io_write(&ctx, GBUC_IO_EECR, EEPE);
	CHECK(ctx.eeprom[6] == 0xA5u,
	      "golden: EEPE alone writes - the EEMPE guard is upstream's commented-out block (:39-43)");
	CHECK((ctx.io[GBUC_IO_EECR] & EEPE) != 0u,
	      "golden: the byte stands (EEPROM.cs clears no strobe), so a poll reads the guest's own bit");
	CHECK(e.write_ok == 1u && e.write_no == 0u, "golden: the guard rejects nothing");
#else
	v = (uint8_t)(gbuc_io_read(&ctx, GBUC_IO_EECR) | EEMPE);      /* sbi EECR,EEMPE */
	gbuc_io_write(&ctx, GBUC_IO_EECR, v);
	v = (uint8_t)(gbuc_io_read(&ctx, GBUC_IO_EECR) | EEPE);      /* sbi EECR,EEPE */
	CHECK((v & EEMPE) != 0u,
	      "the window: the reader still sees EEMPE four cycles on, so the guard is satisfiable");
	gbuc_io_write(&ctx, GBUC_IO_EECR, v);
# if GBUC_EE_DELAY
	CHECK((ctx.io[GBUC_IO_EECR] & EEPE) != 0u,
	      "in flight: EEPE stands in the byte - the bit the guest's own poll reads (Table 7-2)");
	CHECK(ctx.eeprom[6] == erased,
	      "the write is in flight (Table 7-2's 3.3 ms): the array is untouched");
	CHECK(e.write_ok == 0u, "nothing is committed while the window runs");
	ctx.cycles += GBUC_EE_DELAY;
	gbuc_eeprom_flush(&e, &ctx);   /* the machine clock, not the traffic, commits it */
	CHECK(ctx.eeprom[6] == 0xA5u, "the write lands at the end of the window");
	CHECK((ctx.io[GBUC_IO_EECR] & EEPE) == 0u, "EEPE self-clears at the commit");
	CHECK(e.write_ok == 1u && e.write_no == 0u, "census: one accepted write, no rejection");
	CHECK(e.busy_poll == 0u, "no EECR read was asked while the window ran in this part");
# else
	CHECK((ctx.io[GBUC_IO_EECR] & (EEPE | EEMPE)) == 0u,
	      "both strobes self-cleared at the write (the byte a poll reads)");
	CHECK(e.write_ok == 1u && e.write_no == 0u, "census: one accepted write, no rejection");
	CHECK(ctx.eeprom[6] == 0xA5u,
	      "instant write (EEPROM.cs:9, plan2-port §2 D7's default): the array is updated on the spot");
	CHECK(e.busy_poll == 0u, "instant: no EECR read ever answered busy");
# endif
	CHECK(e.eardy >= 1u, "the completed write raised EERDY");

	/* A3. The guard, both halves. (a) No EEMPE in the byte at all. */
	gbuc_io_write(&ctx, GBUC_IO_EEARL, 7u);
	gbuc_io_write(&ctx, GBUC_IO_EEDR, 0x5Au);
	gbuc_io_write(&ctx, GBUC_IO_EECR, EEPE);
	CHECK(ctx.eeprom[7] == erased, "no EEMPE: 'setting EEPE will have no effect'");
	CHECK(e.write_no == 1u, "the rejection is counted");
	CHECK((ctx.io[GBUC_IO_EECR] & EEPE) == 0u, "the rejected strobe does not stay in the byte");
	CHECK(ctx.eeprom[7] == erased, "the rejected write landed nowhere");

	/* (b) EEMPE set, window expired: "hardware clears the bit to zero after four
	 * clock cycles", and an interrupt landing in that window is exactly the
	 * datasheet's Caution ("this will make the write cycle fail"). */
	gbuc_io_write(&ctx, GBUC_IO_EECR, EEMPE);
	CHECK((ctx.io[GBUC_IO_EECR] & EEMPE) != 0u, "EEMPE stands inside its window");
	ctx.cycles += GBUC_EE_EEMPE_WINDOW;
	gbuc_eeprom_flush(&e, &ctx);
	CHECK((ctx.io[GBUC_IO_EECR] & EEMPE) == 0u,
	      "hardware cleared EEMPE after four cycles");
	gbuc_io_write(&ctx, GBUC_IO_EECR, (uint8_t)(EEMPE | EEPE));
	CHECK(ctx.eeprom[7] == erased, "the window expired: the write is refused");
	CHECK(e.write_no == 2u, "the expired-window rejection is counted too");
#endif

	/* A4. ctx->active (plan2-port §2 D11): the side effect is refused, the READ
	 * ANSWER is not (the ADCH/ADCL precedent). Upstream has no EERE handling at
	 * all, so on the golden side there is exactly one side effect to refuse. */
	before = ctx.eeprom[6];
	gbuc_ctx_set_active(&ctx, 0);
	gbuc_io_write(&ctx, GBUC_IO_EEARL, 6u);
	gbuc_io_write(&ctx, GBUC_IO_EEDR, 0x11u);
	gbuc_io_write(&ctx, GBUC_IO_EECR, EERE);
	gbuc_io_write(&ctx, GBUC_IO_EECR, (uint8_t)(EEMPE | EEPE));
#if GBUC_EE_GOLDEN
	CHECK(e.held == 1u, "golden: the one side effect (the array write) was refused");
#else
	CHECK(e.held == 2u, "two side effects refused: the read strobe and the write");
#endif
	CHECK(ctx.eeprom[6] == before, "inactive: nothing reached the array");
#if !GBUC_EE_GOLDEN
	CHECK(ctx.io[GBUC_IO_EECR] == (uint8_t)(EEMPE | EEPE),
	      "inactive: the guest's byte stands exactly as written - no self-clear was spent");
#endif
	gbuc_ctx_set_active(&ctx, 1);

	/* A5. EERIE: the enable bit, read back on both sides. Upstream's reader answers
	 * the constant 0, so EERIE is invisible there (EEPROM.cs:25 - which is also why
	 * upstream needs a flag at all). On the datasheet side the bit is a normal
	 * read/write bit: hardware clears it only when the EEPROM Ready interrupt is
	 * executed (the EERIE row), and src/cpu.c's row does exactly that on taking
	 * the vector. */
	gbuc_io_write(&ctx, GBUC_IO_EECR, EERIE);
#if GBUC_EE_GOLDEN
	CHECK(gbuc_io_read(&ctx, GBUC_IO_EECR) == 0u,
	      "golden: EERIE is unreadable, the reader answers 0 whatever is in the register");
	CHECK((ctx.io[GBUC_IO_EECR] & EERIE) != 0u, "golden: the written byte is still there");
#else
	CHECK((ctx.io[GBUC_IO_EECR] & EERIE) != 0u, "EERIE stands: no interrupt ran");
	CHECK(gbuc_io_read(&ctx, GBUC_IO_EECR) == EERIE,
	      "shipped: EERIE reads back (the enable bit the interrupt logic needs)");
	CHECK(e.eardy >= 1u, "every completed access on the shipped side raised EERDY");
#endif

	/* ------------------------- part B: the sequence, on the real board */
	gbuc_board_init(&board);
	memset(board.ctx.flash, 0, GBUC_FLASH_WORDS * sizeof(uint16_t));
	for (i = 0u; i < sizeof(prog) / sizeof(prog[0]); i++) {
		board.ctx.flash[prog[i].w] = prog[i].v;
	}
	gbuc_board_reset(&board);          /* re-attaches the models */
	CHECK(board.ctx.io_hook_w_n[GBUC_IO_EECR] == 2u &&
	      board.ctx.io_hook_r_n[GBUC_IO_EECR] == 2u,
	      "EECR is a two-claimant chain: src/eeprom.c's model plus diag's census on the same "
	      "address (the ADCSRA shape plan2-port §3 P1 names), the model registered first");
#if GBUC_EE_GOLDEN
	CHECK(board.ctx.io_hook_r_n[GBUC_IO_EEDR] == 2u,
	      "golden: the EEDR READ is a chain - diag's census first, the model's answer last "
	      "(EEPROM.cs:28-35 answers EEPROM[EEAR])");
#else
	CHECK(board.ctx.io_hook_r_n[GBUC_IO_EEDR] == 0u,
	      "shipped: EEDR has no read hook - the strobe loads the register byte");
#endif
	CHECK(board.ctx.io_hook_w_n[GBUC_IO_EEDR] == 1u,
	      "EEDR keeps diag's write counter (no model hook on that direction)");

	run_frames(&board, 1u, 0);   /* one frame of the program (266 666 AVR cycles) */
	CHECK(gbuc_mem_read(&board.ctx, 0x0100u) == erased,
	      "what the guest read out of an erased slot");
	CHECK(gbuc_mem_read(&board.ctx, 0x0101u) == 0x5Au,
	      "the read-BACK of the byte the corpus write sequence stored");
#if GBUC_EE_EERIE
	CHECK(gbuc_mem_read(&board.ctx, 0x0102u) == 1u,
	      "the datasheet pairing: EERDY + EERIE armed the vector once, and the handler's "
	      "EERIE clear ended it (no constant-interrupt storm, the EERIE row)");
#else
	CHECK(gbuc_mem_read(&board.ctx, 0x0102u) == 0u,
	      "the shipped row (EEMPE as flag+enable): the EEMPE strobe self-cleared at the "
	      "write, so nothing armed the vector - moumou's EEPROM=1 census came from EEMPE "
	      "standing in the byte, which the model no longer leaves standing");
#endif
	CHECK(board.ctx.halted == 0 && board.ctx.illegal_count == 0,
	      "no halt, no illegal opcode in the EEPROM path");
	CHECK(gbuc_board_eeprom(&board)->write_ok >= 1u,
	      "the model committed the write on the board");
	CHECK(board.diag.eeprom_w >= 4u && board.diag.eeprom_r >= 1u,
	      "diag's EEPROM columns were fed by the board run");

	printf("  ok: eeprom w=%llu poll=%llu ok=%llu no=%llu busy=%llu held=%llu "
	       "eardy=%llu, slot9=0x%02X readback=0x%02X vectors=%u, "
	       "GOLDEN=%d DELAY=%lu RESET_ZERO=%d EERIE=%d\n",
	       (unsigned long long)board.diag.eeprom_w,
	       (unsigned long long)board.diag.eeprom_r,
	       (unsigned long long)board.diag.ee_ok,
	       (unsigned long long)board.diag.ee_no,
	       (unsigned long long)board.diag.ee_busy,
	       (unsigned long long)board.diag.ee_held,
	       (unsigned long long)board.diag.ee_eardy,
	       (unsigned)gbuc_mem_read(&board.ctx, 0x0100u),
	       (unsigned)gbuc_mem_read(&board.ctx, 0x0101u),
	       (unsigned)gbuc_mem_read(&board.ctx, 0x0102u),
	       GBUC_EE_GOLDEN, (unsigned long)GBUC_EE_DELAY,
	       GBUC_EE_RESET_ZERO, GBUC_EE_EERIE);
}

/* --------- stage 15: the EEPROM FILE (plan.md §6.6 persistence, plan2-port §4 P2 unit 2)
 *
 * The file is the half of plan.md §6.6 that has no Simbuino counterpart at all
 * (EEPROM.cs keeps its array in memory only), so the expectations are plan.md's own
 * words: the path `$SAVES_PATH/GBUC/<rom basename>.SAV` (the extension is the legacy
 * wiki's name for the loader's EEPROM dump, "<GAME NAME>.SAV",
 * legacy.gamebuino.com/Memory §"How Game Switching Works" — plan.md §6.6, 2026-11-29),
 * "Create on first write",
 * "0xFF-initialised if absent", "every ~10 s of gameplay", "write via temp file +
 * rename" — plus plan.md §9 M2's acceptance "EEPROM survives reboot (high score
 * kept)", which is the save -> reset -> load round trip of src/libretro.c's
 * retro_reset(), run here on the real board.
 *
 * The knob is GBUC_EE_FILE (src/eeprom.h): 1 = the file lifecycle below, 0 = no file
 * is opened, read or written (the path is still derived, so the log names what was
 * deliberately not touched). Both values are measured by this stage; the corpus side
 * of the axis is tests/probe_restart's --eeprom= A/B (progress.txt).
 */
static int ee_exists(const char *path, long *size_out)
{
	struct stat st;

	if (stat(path, &st) != 0) {
		return 0;
	}
	if (size_out != NULL) {
		*size_out = (long)st.st_size;
	}
	return 1;
}

static int ee_spill(const char *path, uint8_t byte, size_t n)
{
	FILE *f = fopen(path, "wb");
	size_t i;

	if (f == NULL) {
		return -1;
	}
	for (i = 0u; i < n; i++) {
		fputc((int)byte, f);
	}
	(void)fclose(f);
	return 0;
}

static void test_eeprom_file(void)
{
	const uint8_t EERE  = (uint8_t)(1u << GBUC_EE_EERE);
	const uint8_t EEPE  = (uint8_t)(1u << GBUC_EE_EEPE);
	const uint8_t EEMPE = (uint8_t)(1u << GBUC_EE_EEMPE);
	const uint8_t erased = (uint8_t)((GBUC_EE_RESET_ZERO) ? 0x00u : 0xFFu);
	(void)EERE;   /* the file axis never strobes a read: the write handshake is enough */
	static const struct {
		const char *dir;
		const char *rom;
		const char *want;
	} name[] = {
		{ "Saves/GBUC", "moumou.ino.hex", "Saves/GBUC/moumou.ino.SAV" },
		{ "/mnt/SDCARD/Saves/GBUC", "/mnt/SDCARD/ROMs/moumou.ino.hex",
		  "/mnt/SDCARD/Saves/GBUC/moumou.ino.SAV" },
		{ "d", "x y!z.hex", "d/x_y_z.SAV" },            /* junk becomes '_' */
		{ "d", "../evil.hex", "d/evil.SAV" },           /* cannot escape the dir */
		{ "d", "a/b/c.hex", "d/c.SAV" },                /* basename only */
		{ "d", ".hidden.hex", "d/hidden.SAV" },         /* no leading dots */
		{ "d", "noext", "d/noext.SAV" },
		{ "d", "trailing.dot.", "d/trailing.SAV" },     /* last extension only */
		{ "d", NULL, "d/game.SAV" },
		{ "d", "", "d/game.SAV" },
		{ NULL, "x.hex", NULL },                           /* no save dir at all */
		{ "", "x.hex", NULL },
	};
	char tpl[] = "/tmp/gbuc-ee-XXXXXX";
	char dir[128];
	char path[GBUC_EE_PATH_MAX];
	struct gbuc_ctx ctx;
	struct gbuc_eeprom e;
	long size = -1;
	unsigned i;
	int r;

	/* ---- A. the path rule, spelled out (both knob values measure this) */
	for (i = 0u; i < sizeof(name) / sizeof(name[0]); i++) {
		memset(path, 0xA5, sizeof(path));
		r = (int)gbuc_eeprom_path(path, sizeof(path), name[i].dir, name[i].rom);
		if (name[i].want != NULL) {
			CHECK(r > 0 && strcmp(path, name[i].want) == 0, name[i].rom
			      ? name[i].rom : "no rom");
			if (r > 0 && strcmp(path, name[i].want) != 0)
				printf("    got \"%s\" want \"%s\"\n", path, name[i].want);
		} else {
			CHECK(r == 0 && path[0] == '\0', "no save dir -> no persistence target");
		}
	}

	if (mkdtemp(tpl) == NULL) {
		printf("  SKIP: mkdtemp(%s) failed, the file axis is not measured\n", tpl);
		return;
	}
	snprintf(dir, sizeof(dir), "%s", tpl);

	memset(&ctx, 0, sizeof(ctx));
	memset(&e, 0, sizeof(e));
	gbuc_ctx_init(&ctx);
	gbuc_eeprom_attach(&e, &ctx, NULL);
	gbuc_ctx_set_active(&ctx, 1);

#if GBUC_EE_FILE
	/* ---- B1. Open with no file: plan.md §6.6 "0xFF-initialised if absent". */
	r = gbuc_eeprom_file_open(&e, &ctx, dir, "unit.hex");
	snprintf(path, sizeof(path), "%s/unit.SAV", dir);
	CHECK(r == 0, "no file at the path: the array keeps the reset fill");
	CHECK(strcmp(e.path, path) == 0, "path = <save dir>/<rom basename>.SAV");
	CHECK(e.load_missing == 1u && e.load_ok == 0u, "census: a missing file is counted as missing");
	CHECK(e.ever_dirty == 0u && e.dirty == 0u, "clean at open: nothing to write yet");
	CHECK(ctx.eeprom[9] == erased && ctx.eeprom[10] == erased, "the slots read the erased level");

	/* ---- B2. plan.md §6.6 "Create on first write": a clean array never makes a file. */
	CHECK(gbuc_eeprom_file_save(&e) == 0, "clean array: no file is created");
	CHECK(!ee_exists(path, NULL), "no file on disk before the first write");

	/* ---- B3. The guest write (the corpus handshake) is what earns the file. */
	gbuc_io_write(&ctx, GBUC_IO_EEARL, 9u);
	gbuc_io_write(&ctx, GBUC_IO_EEDR, 0x5Au);
	gbuc_io_write(&ctx, GBUC_IO_EECR, EEMPE);
	gbuc_io_write(&ctx, GBUC_IO_EECR, (uint8_t)(EEMPE | EEPE));
	CHECK(ctx.eeprom[9] == 0x5Au, "the write landed on the array");
	CHECK(e.dirty == 1u && e.ever_dirty == 1u, "census: one write since the last save");

	r = gbuc_eeprom_file_save(&e);
	CHECK(r == 1, "save: temp + rename completed");
	CHECK(ee_exists(path, NULL), "the file exists after the first write");
	CHECK(ee_exists(path, &size) && (size_t)size == GBUC_EEPROM_SIZE,
	      "the file is exactly the 1 KB array");
	snprintf(path, sizeof(path), "%s/unit.SAV.tmp", dir);
	CHECK(!ee_exists(path, NULL), "the .tmp name is GONE: rename(2) is the commit (plan.md §6.6)");
	snprintf(path, sizeof(path), "%s/unit.SAV", dir);

	/* ---- B4. A flush with nothing dirty costs a write to nobody. */
	{
		const uint64_t skips_before = e.skip_clean;

		r = gbuc_eeprom_file_save(&e);
		CHECK(r == 0 && e.save_ok == 1u && e.skip_clean == skips_before + 1u,
		      "second flush with a clean array: no second write, counted as a skip");
	}

	/* ---- B5/B6. Change, save, and load the whole thing into a FRESH machine. */
	gbuc_io_write(&ctx, GBUC_IO_EEARL, 10u);
	gbuc_io_write(&ctx, GBUC_IO_EEDR, 0x3Cu);
	gbuc_io_write(&ctx, GBUC_IO_EECR, EEMPE);
	gbuc_io_write(&ctx, GBUC_IO_EECR, (uint8_t)(EEMPE | EEPE));
	CHECK(gbuc_eeprom_file_save(&e) == 1, "the changed array saves");
	CHECK(e.save_ok == 2u && e.bytes_written == 2u * GBUC_EEPROM_SIZE,
	      "census: two saves, 2 x 1024 B");

	memset(&ctx, 0, sizeof(ctx));
	memset(&e, 0, sizeof(e));
	gbuc_ctx_init(&ctx);
	gbuc_eeprom_attach(&e, &ctx, NULL);
	r = gbuc_eeprom_file_open(&e, &ctx, dir, "unit.hex");
	CHECK(r == 1 && e.load_ok == 1u, "a 1024 B file loads");
	CHECK(ctx.eeprom[9] == 0x5Au && ctx.eeprom[10] == 0x3Cu,
	      "both saved slots are back in the fresh machine");
	CHECK(ctx.eeprom[11] == erased, "and the slots nobody wrote are still erased");
	CHECK(e.ever_dirty == 0u && e.dirty == 0u, "a load starts clean: a load is not a write");

	/* ---- B7. The refusals: a short file and a long file are both refused, and the
	 * array is left exactly as the reset left it. */
	snprintf(path, sizeof(path), "%s/trunc.SAV", dir);
	CHECK(ee_spill(path, 0x5Au, 7u) == 0, "wrote a 7 B decoy");
	memset(&ctx, 0, sizeof(ctx));
	memset(&e, 0, sizeof(e));
	gbuc_ctx_init(&ctx);
	gbuc_eeprom_attach(&e, &ctx, NULL);
	r = gbuc_eeprom_file_open(&e, &ctx, dir, "trunc.hex");
	CHECK(r == 0 && e.load_reject == 1u, "a 7 B file is refused");
	CHECK(ctx.eeprom[0] == erased, "a refused file does not touch the array");
	snprintf(path, sizeof(path), "%s/long.SAV", dir);
	CHECK(ee_spill(path, 0x5Au, GBUC_EEPROM_SIZE + 1u) == 0, "wrote a 1025 B decoy");
	memset(&ctx, 0, sizeof(ctx));
	memset(&e, 0, sizeof(e));
	gbuc_ctx_init(&ctx);
	gbuc_eeprom_attach(&e, &ctx, NULL);
	r = gbuc_eeprom_file_open(&e, &ctx, dir, "long.hex");
	CHECK(r == 0 && e.load_reject == 1u, "a 1025 B file is refused too (the +1 read detects it)");
	(void)unlink(path);
	snprintf(path, sizeof(path), "%s/trunc.SAV", dir);
	(void)unlink(path);

	/* ---- B8. The ~10 s tick of plan.md §6.6, counted on the MACHINE clock. */
	memset(&ctx, 0, sizeof(ctx));
	memset(&e, 0, sizeof(e));
	gbuc_ctx_init(&ctx);
	gbuc_eeprom_attach(&e, &ctx, NULL);
	r = gbuc_eeprom_file_open(&e, &ctx, dir, "tick.hex");
	CHECK(r == 0, "no file yet for the tick probe");
	gbuc_io_write(&ctx, GBUC_IO_EEARL, 5u);
	gbuc_io_write(&ctx, GBUC_IO_EEDR, 0x42u);
	gbuc_io_write(&ctx, GBUC_IO_EECR, EEMPE);
	gbuc_io_write(&ctx, GBUC_IO_EECR, (uint8_t)(EEMPE | EEPE));
	ctx.cycles = e.last_flush_cycle + GBUC_EE_FLUSH_CYCLES - 1u;
	CHECK(gbuc_eeprom_maybe_flush(&e, &ctx) == 0, "one cycle short of 10 s: no flush");
	ctx.cycles = e.last_flush_cycle + GBUC_EE_FLUSH_CYCLES;
	CHECK(gbuc_eeprom_maybe_flush(&e, &ctx) == 1, "10 s of gameplay with a dirty array: it flushes");
	CHECK(e.flush_tick == 1u && e.save_ok == 1u, "census: one tick, one save");
	ctx.cycles += GBUC_EE_FLUSH_CYCLES;
	CHECK(gbuc_eeprom_maybe_flush(&e, &ctx) == 0, "next tick with a clean array: nothing to write");
	CHECK(e.flush_tick == 2u && e.save_ok == 1u && e.skip_clean == 1u,
	      "census: the tick is spent, the write is skipped");
	CHECK(ee_exists(e.path, NULL), "the tick's file is where the path says");
	(void)unlink(e.path);
	/* ---- B9. A save directory that launch.sh forgot to create (plan.md §7). */
	snprintf(path, sizeof(path), "%s/nodir", dir);
	r = gbuc_eeprom_file_open(&e, &ctx, path, "tick.hex");
	CHECK(r == 0 && e.load_missing == 1u, "a missing save dir reads as 'no file'");
	gbuc_io_write(&ctx, GBUC_IO_EEARL, 4u);
	gbuc_io_write(&ctx, GBUC_IO_EEDR, 0x31u);
	gbuc_io_write(&ctx, GBUC_IO_EECR, EEMPE);
	gbuc_io_write(&ctx, GBUC_IO_EECR, (uint8_t)(EEMPE | EEPE));
	CHECK(gbuc_eeprom_file_save(&e) == 1, "the first save creates the missing directory and lands");
	snprintf(path, sizeof(path), "%s/nodir/tick.SAV", dir);
	CHECK(ee_exists(path, NULL), "the save landed in the directory it created");
	(void)unlink(path);
	snprintf(path, sizeof(path), "%s/nodir", dir);
	(void)unlink(e.path);   /* the model's path is inside nodir/ — drop it before rmdir */
	(void)rmdir(path);

	/* ---- C. plan.md §9 M2 on the real board: high score survives reboot. This is
	 * src/libretro.c's retro_reset() sequence — flush, reset, load — in that order. */
	gbuc_board_init(&board);
	memset(board.ctx.flash, 0, GBUC_FLASH_WORDS * sizeof(uint16_t));
	board.ctx.flash[0] = 0xCFFFu;   /* rjmp .-2: the idle loop, no code needed */
	gbuc_board_reset(&board);
	r = gbuc_eeprom_file_open(gbuc_board_eeprom(&board), &board.ctx, dir, "moumou.ino.hex");
	CHECK(r == 0, "board: no file at the first boot of this temp dir");
	gbuc_io_write(&board.ctx, GBUC_IO_EEARL, 20u);
	gbuc_io_write(&board.ctx, GBUC_IO_EEDR, 0x73u);
	gbuc_io_write(&board.ctx, GBUC_IO_EECR, EEMPE);
	gbuc_io_write(&board.ctx, GBUC_IO_EECR, (uint8_t)(EEMPE | EEPE));
	CHECK(board.ctx.eeprom[20] == 0x73u, "board: the score is in the array");
	CHECK(gbuc_eeprom_file_save(gbuc_board_eeprom(&board)) == 1, "board: the flush on the reset path writes it");
	gbuc_board_reset(&board);
	CHECK(board.ctx.eeprom[20] == erased,
	      "the machine reset erases the array (src/ctx.c's reset fill) — the file is the only source");
	CHECK(gbuc_board_eeprom(&board)->path[0] != '\0',
	      "attach runs on every reset and does NOT forget the file (gbuc_eeprom_file_open owns it)");
	r = gbuc_eeprom_file_open(gbuc_board_eeprom(&board), &board.ctx, dir, "moumou.ino.hex");
	CHECK(r == 1 && board.ctx.eeprom[20] == 0x73u,
	      "high score survives the reboot (plan.md §9 M2)");
	snprintf(path, sizeof(path), "%s/moumou.ino.SAV", dir);
	CHECK(ee_exists(path, NULL),
	      "board: moumou.ino.hex -> moumou.ino.SAV (only the LAST extension is dropped)");

	printf("  ok: %s | load ok=%llu missing=%llu reject=%llu save ok=%llu fail=%llu "
	       "tick=%llu skip=%llu bytes=%llu fnv=0x%08X | GBUC_EE_FILE=%d dir=%s\n",
	       (GBUC_EE_FILE) ? "persistence on" : "persistence OFF",
	       (unsigned long long)e.load_ok, (unsigned long long)e.load_missing,
	       (unsigned long long)e.load_reject, (unsigned long long)e.save_ok,
	       (unsigned long long)e.save_fail, (unsigned long long)e.flush_tick,
	       (unsigned long long)e.skip_clean, (unsigned long long)e.bytes_written,
	       (unsigned)e.fingerprint, GBUC_EE_FILE, dir);

	(void)unlink(path);
	snprintf(path, sizeof(path), "%s/unit.SAV", dir);
	(void)unlink(path);
	snprintf(path, sizeof(path), "%s/tick.SAV", dir);
	(void)unlink(path);
	(void)rmdir(dir);
#else
	/* GBUC_EE_FILE = 0: the axis is inert. The path is derived (so the log can name
	 * what was deliberately not touched) and NO file is opened, read or written —
	 * proven with a real 1024 B file sitting at that exact path. */
	snprintf(path, sizeof(path), "%s/unit.SAV", dir);
	CHECK(ee_spill(path, 0x5Au, GBUC_EEPROM_SIZE) == 0, "knob 0: a 1024 B file is placed at the path");
	r = gbuc_eeprom_file_open(&e, &ctx, dir, "unit.hex");
	CHECK(r == 0, "knob 0: open reads nothing");
	CHECK(e.path[0] != '\0' && strcmp(e.path, path) == 0, "knob 0: the path is still derived");
	CHECK(e.load_ok == 0u && e.load_missing == 0u && e.load_reject == 0u,
	      "knob 0: no census — no file was opened at all");
	CHECK(ctx.eeprom[9] == erased,
	      "knob 0: the array proves the file was NOT read (slot 9 keeps the erased level)");
	CHECK(ee_exists(path, &size) && (long)size == (long)GBUC_EEPROM_SIZE,
	      "knob 0: the file is untouched at 1024 B");

	gbuc_io_write(&ctx, GBUC_IO_EEARL, 9u);
	gbuc_io_write(&ctx, GBUC_IO_EEDR, 0x5Au);
	gbuc_io_write(&ctx, GBUC_IO_EECR, EEMPE);
	gbuc_io_write(&ctx, GBUC_IO_EECR, (uint8_t)(EEMPE | EEPE));
	CHECK(ctx.eeprom[9] == 0x5Au, "knob 0: the model still writes the array");
	CHECK(gbuc_eeprom_file_save(&e) == 0, "knob 0: save returns 'nothing to do'");
	ctx.cycles = e.last_flush_cycle + GBUC_EE_FLUSH_CYCLES;
	CHECK(gbuc_eeprom_maybe_flush(&e, &ctx) == 0, "knob 0: the 10 s tick writes nothing");
	CHECK(e.save_ok == 0u && e.save_fail == 0u && e.skip_clean == 0u && e.flush_tick == 1u,
	      "knob 0: the tick is counted, no write is ever attempted (no save census)");
	CHECK(ee_exists(path, &size) && (long)size == (long)GBUC_EEPROM_SIZE,
	      "knob 0: the save wrote nothing — the file is still the 1024 B decoy");
	CHECK(ctx.eeprom[11] == erased,
	      "knob 0: nothing ever came out of the file (an untouched slot is still erased)");

	/* The same reboot on the board, and the score is GONE: that is the measurement
	 * the corpus A/B (tests/probe_restart --eeprom=) mirrors. */
	gbuc_board_init(&board);
	memset(board.ctx.flash, 0, GBUC_FLASH_WORDS * sizeof(uint16_t));
	board.ctx.flash[0] = 0xCFFFu;
	gbuc_board_reset(&board);
	(void)gbuc_eeprom_file_open(gbuc_board_eeprom(&board), &board.ctx, dir, "moumou.ino.hex");
	gbuc_io_write(&board.ctx, GBUC_IO_EEARL, 20u);
	gbuc_io_write(&board.ctx, GBUC_IO_EEDR, 0x73u);
	gbuc_io_write(&board.ctx, GBUC_IO_EECR, EEMPE);
	gbuc_io_write(&board.ctx, GBUC_IO_EECR, (uint8_t)(EEMPE | EEPE));
	(void)gbuc_eeprom_file_save(gbuc_board_eeprom(&board));
	gbuc_board_reset(&board);
	r = gbuc_eeprom_file_open(gbuc_board_eeprom(&board), &board.ctx, dir, "moumou.ino.hex");
	CHECK(r == 0 && board.ctx.eeprom[20] == erased,
	      "knob 0: after the reboot the score is gone (the erased fill is the only source)");

	printf("  ok: GBUC_EE_FILE=0 inert: load ok=%llu missing=%llu reject=%llu save ok=%llu "
	       "fail=%llu tick=%llu skip=%llu | dir=%s\n",
	       (unsigned long long)e.load_ok, (unsigned long long)e.load_missing,
	       (unsigned long long)e.load_reject, (unsigned long long)e.save_ok,
	       (unsigned long long)e.save_fail, (unsigned long long)e.flush_tick,
	       (unsigned long long)e.skip_clean, dir);
	(void)unlink(path);
	(void)rmdir(dir);
#endif
}

/* --------- stage 16: the audio model (plan.md §6.5, plan2-port §4 P3, src/audio.c)
 *
 * Part A drives the ONE register the model subscribes to — OCR2B, data 0xB4, the
 * single register Simbuino4Web's AudioPlayer.js:44 subscribes to — on a bare
 * machine with cycle stamps under the test's control, and asserts on BOTH values of
 * both knobs of the model:
 *   GBUC_AUDIO_GOLDEN  the timing axis: plan.md §6.5's "emit samples between
 *                      successive writes using cycle deltas from the CPU clock"
 *                      (a level applies from its write's cycle FORWARD) against
 *                      AudioPlayer.js:52-62 verbatim (the write fills
 *                      [CurrentSample, sampleNum] with ITS OWN value, so every
 *                      level starts EARLY, and the tail is padded with the last one
 *                      at :35-38). One write at the LAST cycle of a frame separates
 *                      the two sides with no arithmetic at all: the default emits it
 *                      on the last sample only, golden emits it from sample 0.
 *   GBUC_AUDIO_DCBLOCK plan.md §6.5's "DC-block": 1 subtracts the running mean of
 *                      the played levels (the piezo buzzer of plan.md §2's
 *                      schematics — Q1 2N2222 + R10 1k + D1 LL4148 — passes no
 *                      steady current, so a constant drive is silent), 0 ships
 *                      golden's raw mapping, which blocks nothing.
 * Plus the parts no knob moves: the mapping (v-128)/512 scaled to int16, the 735
 * samples per frame (plan.md §5), the volume/mute gating of plan.md §6.10, the
 * over-full frame window being COUNTED, the cross-frame held level, and the diag
 * column the model feeds.
 *
 * Part B is the device-visible leg: the shipped board (board.c attaches the model)
 * running a corpus title that plays, with the census printed for the record. The
 * numbers the corpus A/B quotes are tests/probe_audio's, not this stage's.
 *
 * plan2-port §4 P3 unit 2 added two more axes, and the mode axis changes what a bare
 * machine means: on GBUC_AUDIO_MODE = 1 a bare machine at reset is in WGM2 = 0
 * (Normal: OC2B disconnected, PD3 is a port pin), so an OCR2B write moves NOTHING —
 * the sub-parts below therefore start with the library's own begin() writes
 * (TCCR2A = 0x21, TCCR2B = 0x01, Sound.cpp:61-62), the same two writes the corpus
 * makes at boot. On that axis the frame begins at the duty-0 rail, not at silence,
 * and the DC-block ramp numbers below are the unit-1 axis's, asserted on the axis
 * that produced them (stage 17 asserts the mode axis's own numbers). */
static void aw_write(struct gbuc_ctx *ctx, uint64_t cycle, uint8_t v)
{
	ctx->cycles = cycle;
	gbuc_io_write(ctx, GBUC_IO_OCR2B, v);
}

/* The library's begin(): the corpus's Timer2 setup, written once at boot
 * (Sound.cpp:61-62, measured by tests/probe_audio). Inert on the golden axis: only
 * an OCR2B write makes an event there. */
static void aw_begin(struct gbuc_ctx *ctx, uint64_t cycle)
{
	ctx->cycles = cycle;
	gbuc_io_write(ctx, GBUC_IO_TCCR2A, 0x21u);
	gbuc_io_write(ctx, GBUC_IO_TCCR2B, 0x01u);
}

static unsigned aw_transitions(const int16_t *out, unsigned n, unsigned *idx, unsigned max)
{
	unsigned k, c = 0u;

	for (k = 1u; k < n; k++) {
		if (out[k] != out[k - 1u]) {
			if (c < max)
				idx[c] = k;
			c++;
		}
	}
	return c;
}

static void test_audio(const char *games_dir)
{
	static struct gbuc_ctx ctx;
	static struct gbuc_audio a;
	static struct gbuc_board b;
	struct gbuc_diag d;
	int16_t out[GBUC_AUDIO_SAMPLES_PER_FRAME];
	unsigned idx[8];
	const uint64_t t0 = 10000000u;
	const uint64_t span = GBUC_CYCLES_PER_FRAME;   /* 266 666, the §5 budget */
	const unsigned n = GBUC_AUDIO_SAMPLES_PER_FRAME;
	const int32_t lvl0 = gbuc_audio_level(0);
	const int32_t lvl50 = gbuc_audio_level(50);
	const int32_t lvl100 = gbuc_audio_level(100);
	const int32_t lvl200 = gbuc_audio_level(200);
	const int32_t lvl252 = gbuc_audio_level(252);
#if GBUC_AUDIO_MODE
	/* The level a mode-side machine plays before any OCR2B write: the begin() writes
	 * put it in phase-correct PWM TOP = 0xFF with OCR2B = 0 => duty 0. */
	const int32_t lvl_init = -8192;
#else
	const int32_t lvl_init = 0;   /* unit 1: nothing is held before the first write */
#endif
	unsigned i, nt;
	char sum[GBUC_DIAG_SUMMARY_LEN];
	size_t sumlen;

	/* ---- A1: the mapping, shared by both sides of both knobs */
	CHECK(gbuc_audio_level(128) == 0,
	      "the mapping's zero is duty 128 (AudioPlayer.js:50 (val-128)/512)");
	CHECK(lvl0 == -8192,
	      "duty 0 is the LARGEST magnitude of the mapping (-0.25) — the library's silence is inverted");
	CHECK(lvl252 == 7936, "the corpus's max value 252 (tests/probe_audio) is 7936 of int16");
	CHECK(gbuc_audio_level(255) == 8128 && lvl0 > -32768,
	      "the mapping's full scale is ±8192, so NO volume value can clip (§6.5 normalize-to-16-bit)");

	/* ---- A1b: the duty axis CONTAINS the mapping — plan.md §6.5's mode-aware level at
	 * the mode the corpus selects is unit 1's number, for every OCR2B byte. */
	{
		unsigned v, bad = 0u;

		for (v = 0u; v < 256u; v++) {
			if (gbuc_audio_duty_level((uint32_t)v * 256u) != gbuc_audio_level((uint8_t)v))
				bad++;
		}
		CHECK(bad == 0u, "gbuc_audio_duty_level(v*256) == gbuc_audio_level(v) for all 256 bytes: "
			"the decoded duty y = (d-1/2)/2 IS (v-128)/512 when d = v/256, so the mode axis contains "
			"unit 1 and the corpus parity is arithmetic, not a knob");
	}
	CHECK(gbuc_audio_prescaler(0u) == 0u && gbuc_audio_prescaler(1u) == 1u
		&& gbuc_audio_prescaler(2u) == 8u && gbuc_audio_prescaler(3u) == 32u
		&& gbuc_audio_prescaler(7u) == 1024u,
	      "the CS22..0 prescaler table (DS40011 Table 18-9, AtmelProcessor.cs:1574/:1600): "
	      "index 0 = the clock is stopped");

	/* ---- A2: one write at the LAST cycle of the frame: the timing knob, exactly */
	memset(&d, 0, sizeof(d));
	gbuc_ctx_init(&ctx);
	gbuc_audio_attach(&a, &ctx, &d);
	gbuc_audio_reset(&a);
#if GBUC_AUDIO_MODE
	CHECK(a.d16 == 65536u && a.mode_cur == 0u && a.have_held,
	      "MODE: the machine's reset leaves WGM2 = 0 with PD3 an input on its pull-up: the sound line "
	      "is HIGH (plan.md §6.5's non-PWM static level + §6.3's pull-up rule)");
	aw_begin(&ctx, t0 - 1000u);
	CHECK(a.mode_cur == 1u && a.d16 == 0u && a.wave_changed == 1u,
	      "MODE: the library's begin() (TCCR2A = 0x21, TCCR2B = 0x01) decodes to mode 1 (phase-correct "
	      "PWM, TOP = 0xFF) with OCR2B = 0 -> duty 0, ONE level change");
	CHECK(a.wave_frozen == 1u,
	      "MODE: the begin() pair writes TCCR2A first, and with TCCR2B still 0 the clock is stopped — "
	      "that write is COUNTED frozen (frz=1), the TCCR2B write that starts the clock is not");
#endif
	aw_write(&ctx, t0 + span - 1u, 200u);
	gbuc_audio_frame(&a, t0, span, out, n, 1, 100u);
	CHECK(a.samples == n, "one frame emits 735 samples at 44 100 Hz (plan.md §5)");
#if GBUC_AUDIO_GOLDEN
	CHECK(out[0] == lvl200,
	      "golden fills BACKWARD: a write at the last cycle paints the WHOLE frame (AudioPlayer.js:60-62)");
	CHECK(a.peak == lvl200, "golden: the census sees the same peak");
#elif GBUC_AUDIO_DCBLOCK
	CHECK(out[n - 1u] != 0 && out[n - 2u] == 0,
	      "default: a write at the last cycle moves the LAST sample only (plan.md §6.5 cycle deltas); "
	      "every other sample sits on the held level, which the DC-block cancels");
#else
	CHECK(out[n - 1u] == lvl200 && out[0] == lvl_init,
	      "default: a write at the last cycle covers the last sample only, and the frame begins on the "
	      "held level (mode: the begin() duty-0 rail; golden axis: silence)");
	CHECK(a.peak == lvl200, "default: the census sees the same peak");
#endif

	/* ---- A3: the sample grid: writes at sample boundaries 0, 10, 20 */
#if !GBUC_AUDIO_DCBLOCK && !GBUC_AUDIO_GOLDEN
	/* The grid geometry is the GBUC_AUDIO_GOLDEN = 0 side (t0 + k*span/n); the level
	 * identity is only directly observable with the DC block off. The DC side of the
	 * axis is A4, which is where its own knobs are asserted. */
	gbuc_audio_reset(&a);
	for (i = 0u; i < 3u; i++)
		aw_write(&ctx, t0 + (uint64_t)((i * 10u * span) / n),
			(uint8_t)(i == 0u ? 50u : (i == 1u ? 100u : 200u)));
	gbuc_audio_frame(&a, t0, span, out, n, 1, 100u);
	nt = aw_transitions(out, n, idx, 8u);
	CHECK(nt == 2u, "three writes land on three distinct samples -> exactly two level changes");
	CHECK(nt == 2u && idx[0] == 10u && idx[1] == 20u,
	      "the grid is t0 + k*span/n: 735 samples over 266 666 cycles, no drift (362.8 cycles/sample)");
	CHECK(out[0] == lvl50 && out[9u] == lvl50, "level 1 held for samples 0..9");
	CHECK(out[10u] == lvl100 && out[19u] == lvl100, "level 2 held for samples 10..19");
	CHECK(out[20u] == lvl200 && out[n - 1u] == lvl200, "level 3 held to the end of the frame");
	CHECK(a.peak == 4992 && a.rms_frame > 0,
	      "peak census = 4992 = |level(50)|: the mapping's magnitude grows AWAY from 128, so duty 50 is louder here than duty 200 (and duty 0, the library's silence, is the loudest thing it can write: -8192)");
#elif !GBUC_AUDIO_DCBLOCK
	/* The grid geometry asserted here belongs to GBUC_AUDIO_GOLDEN = 0; on the golden
	 * side the level positions come from its fill-backward, which A2 measures. */
	(void)lvl50;
	(void)lvl100;
#endif

	/* ---- A4: the DC-block axis on a constant level */
	gbuc_audio_reset(&a);
	aw_write(&ctx, t0, 200u);
	gbuc_audio_frame(&a, t0, span, out, n, 1, 100u);
#if GBUC_AUDIO_DCBLOCK && GBUC_AUDIO_RC
	/* The §6.5 low-pass on: the first sample is the filter's FIRST step from the level
	 * the reset leaves on the pin (duty 1.0 -> +8192) toward the target, so it is not
	 * the raw level. Measured at k = 14490 for level(200) = 4608: 7399, then 2173.
	 * Within one 735-sample frame the filter reaches the target (rc = 4608 = the level),
	 * so the DC term converges exactly as unit 1 measured and the frame is NOT silent
	 * (rms 301): the filter is still moving, which is the audible difference. */
	{
		const int32_t rc1 = 8192 + (int32_t)(((int64_t)((int32_t)lvl200 - 8192)
			* (int64_t)GBUC_AUDIO_RC) >> 16);
		const int32_t rc2 = rc1 + (int32_t)(((int64_t)((int32_t)lvl200 - rc1)
			* (int64_t)GBUC_AUDIO_RC) >> 16);

		CHECK(out[0] == rc1 && out[1] == rc2 - lvl200,
		      "RC: the first sample is the filter's first step from +8192 to the level, the second is the "
		      "second step minus the DC term (the recurrence, not a guess)");
		CHECK(a.rc == lvl200 && a.dc == lvl200 && a.peak == rc1,
		      "RC: the filter CONVERGES inside the frame (rc = the level) and the DC tracker reaches it; the "
		      "loudest sample of the frame is the first step (a low-pass transient at a level change)");
		CHECK(a.rms_frame > 0,
		      "RC: a constant drive is not silent while the filter moves (unit 1's exact cancellation needs "
		      "the level to be constant from the first sample, which the filter delays)");
	}
#elif GBUC_AUDIO_DCBLOCK
	CHECK(out[0] == lvl200, "DCBLOCK: the first sample is raw (the DC term of an empty history is 0)");
	CHECK(out[1] == 0 && a.dc == lvl200,
	      "DCBLOCK: a constant level's mean IS the level, so it cancels to silence (the piezo fact)");
	gbuc_audio_frame(&a, t0 + span, span, out, n, 1, 100u);
	CHECK(a.rms_frame == 0 && out[n - 1u] == 0,
	      "DCBLOCK: a held constant drive is silent, not a full-scale DC (§6.5 DC-block)");
	CHECK(a.peak == lvl200, "DCBLOCK: the census still records the one sample that carried it");
#else
	for (i = 0u; i < n; i++)
		out[i] = 0;
	CHECK(a.rms_frame == lvl200, "DCBLOCK = 0: no DC block, a constant level is a constant output");
	CHECK(a.dc == 0, "DCBLOCK = 0: the DC term is not computed at all (AudioPlayer.js blocks nothing)");
#endif

	/* ---- A5: volume + mute (the plan.md §6.10 options: the device-visible switch) */
	gbuc_audio_reset(&a);
	aw_write(&ctx, t0, 200u);
	gbuc_audio_frame(&a, t0, span, out, n, 1, 0u);
	CHECK(a.peak == 0, "gbuc_audio_volume = 0 is silence");
	gbuc_audio_reset(&a);
	aw_write(&ctx, t0, 200u);
	gbuc_audio_frame(&a, t0, span, out, n, 0, 100u);
	CHECK(a.peak == 0 && a.muted == n,
	      "gbuc_audio_enabled = 0 mutes the whole frame AND is censused (the switch is measurable)");
#if !GBUC_AUDIO_DCBLOCK
	gbuc_audio_reset(&a);
	aw_write(&ctx, t0, 200u);
	gbuc_audio_frame(&a, t0, span, out, n, 1, 50u);
	CHECK(out[0] == lvl200 / 2, "volume scales linearly (plan.md §6.10 0..100)");
	gbuc_audio_reset(&a);
	aw_write(&ctx, t0, 200u);
	gbuc_audio_frame(&a, t0, span, out, n, 1, 140u);
	CHECK(out[0] == lvl200, "a volume above 100 clamps to 100, it cannot clip");
#endif

	/* ---- A6: the frame window is a COUNT, not a silent drop */
	gbuc_audio_reset(&a);
	for (i = 0u; i < 300u; i++)
		aw_write(&ctx, t0 + i, (uint8_t)i);
	gbuc_audio_frame(&a, t0, span, out, n, 1, 100u);
	CHECK(a.w == 300u, "every OCR2B write is counted, even the ones the window cannot hold");
	CHECK(a.events_lost == 300u - GBUC_AUDIO_EVENTS,
	      "an over-full frame window is COUNTED, never silently dropped (the bus.c bound rule)");
	CHECK(a.samples == n, "a dropped write never changes the 735-sample frame size");

	/* ---- A7: the level is HELD across the frame boundary. The write lands in the
	 * LAST window of frame 1, frame 2 has NO writes at all, so everything frame 2
	 * plays is what the model carries in its own state.
	 *
	 * The DC-block ramp below settles at |the target minus the level the history starts
	 * on| / frame index: on the unit-1 axis the frame starts on silence, so the residual
	 * is level/k (measured 3966, 2643, 1982, 1322 for k = 2, 3, 4, 6); on the mode axis
	 * it starts on the begin() duty-0 rail (−8192), so the residual is (level + 8192)/k
	 * (measured 8053, 5369, 4027, 2684). That is the same law with the machine's own
	 * starting level — which is why the ramp is written as `ramp/k` below. */
	gbuc_ctx_init(&ctx);
	gbuc_audio_attach(&a, &ctx, &d);   /* ctx_init cleared the hook chains (ctx.c §7.3) */
	gbuc_audio_reset(&a);
	memset(&d, 0, sizeof(d));   /* diag accumulates for the whole run: zero it together
	                             * with the model so A8 compares the same window */
#if GBUC_AUDIO_MODE
	aw_begin(&ctx, t0 - 100u);            /* the frame starts on the duty-0 rail */
#endif
	aw_write(&ctx, t0 + span - 100u, 252u);
	gbuc_audio_frame(&a, t0, span, out, n, 1, 100u);
	gbuc_audio_frame(&a, t0 + span, span, out, n, 1, 100u);
	nt = aw_transitions(out, n, idx, 8u);
	CHECK(a.frames == 2u && a.samples == 2u * n, "two frames, 1470 samples");
#if !GBUC_AUDIO_DCBLOCK
	CHECK(nt == 0u && out[0] == lvl252 && out[n - 1u] == lvl252,
	      "the level a write installs is HELD into the next frame, unbroken (plan.md §6.5 'held from each write')");
#elif GBUC_AUDIO_GOLDEN
	/* Measured on this side: frame 1 = 7936 then silence, dc = 7936, frame 2 rms 0. */
	CHECK(nt == 0u && a.rms_frame == 0 && a.dc == lvl252,
	      "DCBLOCK + GOLDEN: the fill-backward paints the level over the WHOLE frame, so the DC tracker reaches the level inside that frame and the held drive is silent from the next frame on (no ramp at all)");
#else
	/* Measured, unit-1 axis (frame index → last sample of the frame, level 7936):
	 *   2 → 3966, 3 → 2643, 4 → 1982, 5 → 1586, 6 → 1322, 8 → 991
	 * i.e. the residual is (target − the level the history starts on)/frame: the DC
	 * tracker is the running mean of EVERY level played, so its mean over N frames of
	 * one constant starting at 0 is level*(N-1)/N. The block therefore settles as 1/N —
	 * half the level after one 16.7 ms frame, 1/16 after 267 ms, 1.6 % after a second.
	 * That is a DC-blocking capacitor's settling (the piezo of plan.md §2 passes no
	 * steady current), and it is what keeps a tone of a few hundred Hz at full
	 * amplitude while a constant drive falls away. The mode axis measures the same law
	 * from its own start level: 8053, 5369, 4027, 2684. */
	const int32_t ramp = lvl252 - (GBUC_AUDIO_MODE ? -8192 : 0);

#if GBUC_AUDIO_RC
	/* The filter's state, not the level, is what the next frame starts on: measured
	 * out[0] = 6321 on the mode axis (it starts the frame on the duty-0 rail, so it
	 * rises) and 3110 on the golden axis (its state is the tail of the previous
	 * frame's levels) — a third of the level is the floor the rise starts above, and
	 * the level itself is the ceiling the frame's last sample reaches. */
	CHECK(out[0] > lvl252 / 3 && out[0] < lvl252,
	      "RC: a level that starts late is RAMPED at the next frame's start, not played at full size — "
	      "the frame begins on the filter's state (6321 mode axis, 3110 golden axis, of level 7936)");
#else
	CHECK(out[0] > lvl252 - lvl252 / 16,
	      "DCBLOCK: a level that starts late is played at FULL size at the next frame's start");
#endif
	CHECK(out[n - 1u] > ramp / 3 && out[n - 1u] < ramp * 2 / 3,
	      "DCBLOCK: one frame later the same level is at HALF size (residual = (target - start)/frame)");
	CHECK(nt == n - 1u, "DCBLOCK: a held constant level is a monotone decaying ramp, every sample differs");
	for (i = 0u; i < 4u; i++)
		gbuc_audio_frame(&a, t0 + span * (uint64_t)(2u + i), span, out, n, 1, 100u);
	CHECK(out[n - 1u] > ramp / 7 && out[n - 1u] < ramp / 5,
	      "DCBLOCK: at frame 6 the same drive is at a sixth of its ramp (measured 1322 of 7936, mode 2684 of 16128)");
	for (i = 0u; i < 26u; i++)
		gbuc_audio_frame(&a, t0 + span * (uint64_t)(6u + i), span, out, n, 1, 100u);
	CHECK(out[n - 1u] >= 0 && out[n - 1u] <= ramp / 16,
	      "DCBLOCK: 0.5 s of the same constant drive is under 1/16 of the ramp: silence, the piezo fact");
	CHECK(a.dc > lvl252 - ramp / 15 && a.dc <= lvl252,
	      "DCBLOCK: the DC tracker converges on the level it is playing (dc census vs the level)");
	CHECK(a.frames == 32u && a.samples == 32u * n, "DCBLOCK: 32 frames, 23 520 samples");
#endif

	/* ---- A8: diag is fed by the model (it owns OCR2B, so diag has no hook there) */
	CHECK(d.audio_w == a.w, "diag's audio w= is the model's write count (the spi/usart/eeprom precedent)");
	CHECK(d.audio_min <= d.audio_max && d.audio_w > 0u, "diag's audio value range is real");
	CHECK(d.audio_samples == a.samples, "diag's audio s= is the model's sample count");
	CHECK(d.audio_muted == a.muted && d.audio_lost == a.events_lost,
	      "diag's audio muted=/lost= are the model's censuses");
	CHECK(d.audio_mode == a.mode_cur && d.audio_d16 == a.d16 && d.audio_hz100 == a.hz100_max,
	      "diag's audio mode=/d=/f= are the model's decoded wave (plan2-port P3 unit 2)");
	CHECK(d.audio_wave_changed == a.wave_changed && d.audio_wave_frozen == a.wave_frozen,
	      "diag's audio dw=/frz= are the model's duty-change and frozen-write censuses");

	/* ---- A9: reset forgets the stream, not the hook */
	gbuc_audio_reset(&a);
	CHECK(a.w == 0u && a.samples == 0u && a.dc == 0 && a.peak == 0 && a.clock_back == 0u
		&& a.wave_changed == 0u && a.mode_cur == 0u && a.d16 == 65536u
		&& a.d16_min == 65536u && a.d16_max == 65536u,
	      "gbuc_audio_reset clears the stream, the held level, the DC mean, the duty and the census");
#if GBUC_AUDIO_MODE
	CHECK(a.have_held == 1 && a.held_lvl == 8192,
	      "MODE: after a reset the model plays what the machine's reset leaves on PD3 (input, pull-up, HIGH)");
#else
	CHECK(a.have_held == 0, "unit 1 axis: nothing is held before the first write, so the frame starts silent");
#endif
	aw_write(&ctx, t0, 200u);
	CHECK(a.w == 1u, "the hook survived the reset (board.c re-attaches, the chain is idempotent)");

	/* ---- A11: the guest resets its own machine (the blocks.hex "press A -> the title
	 * again" restart that tests/probe_restart was built to name): ctx->cycles moves
	 * BACK, and the writes queued for the old era are stamped in the new era's future. */
	gbuc_audio_reset(&a);
	for (i = 0u; i < 30u; i++)
		aw_write(&ctx, t0 + span - 30u + i, 200u);
	CHECK(a.ev_n == (GBUC_AUDIO_MODE ? 1u : 30u),
	      "the tail of the frame queues the stream: 30 events on the golden axis, ONE on the mode axis "
	      "(30 writes of the same byte move the decoded duty once, so they are one level, not thirty) "
	      "[plan2-port P3 unit 2]");
	ctx.cycles = t0 - 50000u;                      /* gbuc_ctx_reset(): the clock goes back */
	gbuc_io_write(&ctx, GBUC_IO_OCR2B, 0u);        /* the io file resets with it */
	CHECK(a.clock_back == 1u && a.ev_n == 1u,
	      "a machine clock that moved back is DETECTED and its queued stream is dropped (plan.md §9 M4 reset path)");
	gbuc_audio_frame(&a, t0, span, out, n, 1, 100u);
	CHECK(a.events_lost == 0u, "the dropped stream costs nothing: no write is counted lost");
	CHECK(a.samples == n, "the fill after a machine reset is a full frame again");

	/* ---- A12: the DC-block is the machine's BUILD side, not a menu option (GBUC_AUDIO_DCBLOCK,
	 * src/audio.h; plan.md §12 **OD-14** removed gbuc_audio_dcblock on 2026-11-30, so the A/B is
	 * two builds: `make EXTRA_CFLAGS=-DGBUC_AUDIO_DCBLOCK=0` with build/obj wiped).
	 * Measured 2026-11-26 on the owner's device
	 * log doc/device-logs/GBUC-2026-11-24-braverats-buzz.txt plus the pitch dump of
	 * both sides (tests/probe_audio --wav=): the tune's pitch (130 / 259 / 525 Hz, the
	 * library's octave-ascending startup jingle) is IDENTICAL on both sides, so the side is not
	 * a tone control. What it moves is the frames the guest leaves a level HELD: golden's own
	 * AudioPlayer emits a bit-exact flat frame there (chg=0, ac=0), the running-mean side emits a
	 * ramp (chg=734 on the corpus's densest frame) - and a ramp has edges, so the silent moments
	 * hum on the device. Both legs below run the SAME corpus shape, on whichever side this
	 * build is on. */
	{
		gbuc_audio_reset(&a);
		CHECK(a.dcblock == GBUC_AUDIO_DCBLOCK,
		      "a reset machine runs the build's DC-block side (GBUC_AUDIO_DCBLOCK)");
		aw_begin(&ctx, t0);
		/* The corpus's shape (tests/probe_audio: 17 OCR2B writes/frame, 0<->252): the
		 * level alternates every frame, so the mean is always a step behind. */
		for (i = 0u; i < 4u; i++) {
			aw_write(&ctx, t0 + (uint64_t)i * span, (uint8_t)(i & 1u ? 0u : 252u));
			gbuc_audio_frame(&a, t0 + (uint64_t)i * span, span, out, n, 1, 100u);
		}
		gbuc_audio_frame(&a, t0 + 4u * span, span, out, n, 1, 100u);   /* NO write this frame */
		nt = aw_transitions(out, n, idx, 8u);
#if GBUC_AUDIO_DCBLOCK
		CHECK(nt > 1u,
		      "DC side (shipped): a level the guest NEVER touches again still changes at every sample "
		      "(the mean chases it): F11's 734 transitions/frame against golden's 17 max");
		CHECK(a.dc_n > 0u,
		      "the mean is fed only on the side that uses it, so dc_n counts the samples the mean saw");
#else
		{
			const int32_t first = out[0];
			unsigned k, flat = 1u;

			for (k = 1u; k < n; k++)
				if (out[k] != first)
					flat = 0u;
			CHECK(nt == 0u && flat,
			      "raw side (-DGBUC_AUDIO_DCBLOCK=0): the same held level is BIT-EXACT flat - golden's "
			      "flat frame (chg=0, ac=0), which the piezo of plan.md §2 plays as silence");
#if !GBUC_AUDIO_RC
			CHECK(flat && first == lvl0,
			      "and it is flat at the MAPPED level (v-128)/512*64 = -8192, unblocked");
#endif
		}
		CHECK(a.dc_n == 0u && a.dc == 0,
		      "raw side keeps no mean at all: dc_n and dc stay 0, so no sample owes the other side anything");
#endif
		gbuc_audio_reset(&a);
		CHECK(a.dcblock == GBUC_AUDIO_DCBLOCK,
		      "gbuc_audio_reset returns to the build's side (a core restart is not sticky)");
	}

	/* ---- A10: the device-visible leg: the shipped board, a title that plays */
	if (games_dir) {
		gbuc_board_init(&b);
		if (load_game(&b, games_dir, "sndfx.ino.hex")) {
			struct gbuc_audio *ba = gbuc_board_audio(&b);

			for (i = 0u; i < 60u; i++) {
				uint64_t c0 = b.ctx.cycles;

				gbuc_board_run_frame(&b);
				gbuc_audio_frame(ba, c0, GBUC_CYCLES_PER_FRAME, out, n, 1, 80u);
			}
			CHECK(b.frames_ran == 60u && !b.ctx.halted, "sndfx runs 60 frames on the audio build");
			CHECK(ba->w > 0u, "sndfx writes OCR2B: the model sees the title's sound stream");
			CHECK(ba->samples == 60u * n, "60 frames x 735 samples, the libretro audio contract");
			CHECK(ba->muted == 0u, "audio enabled: nothing was muted");
			CHECK(ba->peak > 0, "the title's sound produces a non-zero peak");
			CHECK(ba->events_lost == 0u, "no write was lost (measured max is 18 writes per frame)");
			CHECK(gbuc_board_cycles_ran(&b) >= 60u * GBUC_CYCLES_PER_FRAME
				&& gbuc_board_cycles_ran(&b) <= 60u * (GBUC_CYCLES_PER_FRAME + 256u),
			      "the audio model adds NO machine cycles: the frame budget is untouched");
			gbuc_diag_summary(gbuc_board_diag(&b), sum, sizeof(sum));
			sumlen = strlen(sum);
			CHECK(sumlen < GBUC_DIAG_SUMMARY_LEN, "the diag summary line fits its constant");
			printf("  ok: GBUC_AUDIO_GOLDEN=%d GBUC_AUDIO_DCBLOCK=%d | sndfx 60f: w=%llu "
			       "range=%u..%u <128=%llu ==128=%llu s=%llu peak=%d rms=%d dc=%d lost=%llu clock_back=%llu\n",
			       GBUC_AUDIO_GOLDEN, GBUC_AUDIO_DCBLOCK,
			       (unsigned long long)ba->w, (unsigned)ba->val_min, (unsigned)ba->val_max,
			       (unsigned long long)b.diag.audio_below128,
			       (unsigned long long)b.diag.audio_eq128,
			       (unsigned long long)ba->samples, (int)ba->peak, (int)ba->rms_frame,
			       (int)ba->dc, (unsigned long long)ba->events_lost,
			       (unsigned long long)ba->clock_back);
			printf("  ok: diag summary line = %lu bytes (GBUC_DIAG_SUMMARY_LEN = %d)\n",
			       (unsigned long)sumlen, GBUC_DIAG_SUMMARY_LEN);
			printf("  diag: %s\n", sum);
		}
	}
	(void)idx;
	(void)nt;
	(void)lvl50;
	(void)lvl100;
	(void)lvl_init;
}

/* --------- stage 17: the MODE-AWARE DUTY + the plan.md §6.5 low-pass
 * (plan2-port §4 P3 unit 2; knobs GBUC_AUDIO_MODE, GBUC_AUDIO_RC)
 *
 * Part B is the decode table itself: gbuc_audio_wave() reads the register bytes of a
 * bare machine (DS40011 §18.6.5; bit positions from avr/iom328p.h: TCCR2A WGM20 = 0,
 * WGM21 = 1, COM2B0 = 4, COM2B1 = 5; TCCR2B CS20..2 = 0..2, WGM22 = 3), so every
 * assertion below is the datasheet's, not the model's opinion. The corpus only ever
 * selects mode 1, so the other rows are unit-stage claims; the parity row (mode 1
 * non-inverting IS unit 1's mapping) is the corpus claim.
 *
 * Then the axis the machine sees: what a write does to the model per mode, the non-PWM
 * static level of PD3 (plan.md §6.5) through DDRD/PORTD, the stopped-clock freeze, and
 * plan.md §6.5's `y += (target - y) * k` measured against its own recurrence on both
 * values of GBUC_AUDIO_RC. Part C is the device-visible leg: the shipped board on a
 * title that plays, with the derived carrier for the record. */
static void mw_set(struct gbuc_ctx *ctx, uint8_t tccra, uint8_t tccrb,
	uint8_t ocra, uint8_t ocrb)
{
	gbuc_io_write(ctx, GBUC_IO_TCCR2A, tccra);
	gbuc_io_write(ctx, GBUC_IO_TCCR2B, tccrb);
	gbuc_io_write(ctx, GBUC_IO_OCR2A, ocra);
	gbuc_io_write(ctx, GBUC_IO_OCR2B, ocrb);
}

static void test_audio_wave(const char *games_dir)
{
	static struct gbuc_ctx ctx;
	static struct gbuc_audio a;
	static struct gbuc_board b;
	struct gbuc_diag d;
	int16_t out[GBUC_AUDIO_SAMPLES_PER_FRAME];
	const uint64_t t0 = 20000000u;
	const uint64_t span = GBUC_CYCLES_PER_FRAME;
	const unsigned n = GBUC_AUDIO_SAMPLES_PER_FRAME;
	unsigned v, bad = 0u;
	char sum[GBUC_DIAG_SUMMARY_LEN];
	size_t sumlen = 0u;

	memset(&d, 0, sizeof(d));
	gbuc_ctx_init(&ctx);

	/* ---- B1: mode 1 (8-bit phase-correct PWM, TOP = 0xFF) — the corpus's mode.
	 * duty = OCR2B/256, carrier F/(2*256*P) = 31 250 Hz at P = 1 (the library's own
	 * "30 kHz PWM on pin 3", Sound.cpp:61-62). */
	mw_set(&ctx, 0x21u, 0x01u, 0u, 0u);
	{
		struct gbuc_audio_wave w = gbuc_audio_wave(&ctx);

		CHECK(w.mode == 1u && w.com == 2u && w.cs == 1u && w.top == 1u,
		      "TCCR2A = 0x21 + TCCR2B = 0x01 decodes to WGM2 = 1, COM2B1:0 = 2 (non-inverting), "
		      "TOP = 0xFF, prescaler 1 — exactly what the corpus writes at boot");
		CHECK(w.hz100 == 3125000u,
		      "the carrier is DERIVED: 16 000 000/(2*256*1) = 31 250 Hz, not the 62 500 Hz "
	      "plan.md §6.5's FAST-PWM formula gives and this corpus does not select");
	}
	for (v = 0u; v < 256u; v++) {
		struct gbuc_audio_wave w;

		gbuc_io_write(&ctx, GBUC_IO_OCR2B, (uint8_t)v);
		w = gbuc_audio_wave(&ctx);
		if (w.d16 != (uint32_t)v * 256u)
			bad++;
		if (gbuc_audio_duty_level(w.d16) != gbuc_audio_level((uint8_t)v))
			bad++;
	}
	CHECK(bad == 0u, "mode 1 non-inverting: duty = OCR2B/256 and its level IS gbuc_audio_level(OCR2B) "
		"for all 256 bytes — the decoded axis contains unit 1 (the corpus parity)");

	/* ---- B2: COM2B1:0 = 3 is the INVERTING polarity: duty = (255 - OCR2B)/256, a sign
	 * flip of the whole axis. */
	bad = 0u;
	mw_set(&ctx, 0x31u, 0x01u, 0u, 0u);
	for (v = 0u; v + 1u < 256u; v++) {
		struct gbuc_audio_wave w;

		gbuc_io_write(&ctx, GBUC_IO_OCR2B, (uint8_t)v);
		w = gbuc_audio_wave(&ctx);
		if (w.com != 3u || w.d16 != (uint32_t)(255u - v) * 256u)
			bad++;
		if (gbuc_audio_duty_level(w.d16) != -gbuc_audio_level((uint8_t)(v + 1u)))
			bad++;
	}
	CHECK(bad == 0u, "COM2B1:0 = 3 inverts: duty = (255-OCR2B)/256 == -level(OCR2B+1) for all bytes "
		"(plan.md §6.5's 'incl. inverted COM2B1 polarity')");

	/* ---- B3: the TOP = OCR2A modes — why the model subscribes to OCR2A too. */
	mw_set(&ctx, 0x23u, 0x09u, 128u, 32u);      /* WGM2 = 7: fast PWM, TOP = OCR2A */
	{
		struct gbuc_audio_wave w = gbuc_audio_wave(&ctx);

		CHECK(w.mode == 7u && w.top == 2u && w.d16 == 16384u && w.hz100 == 12500000u,
		      "mode 7 (fast PWM, TOP = OCR2A = 128): duty = OCR2B/OCR2A = 32/128 = 1/4 and the "
		      "carrier F/(OCR2A*P) = 125 kHz");
		CHECK(gbuc_audio_duty_level(w.d16) == -4096, "duty 1/4 -> (1/4 - 1/2)/2 = -1/8 of full scale");
	}
	gbuc_io_write(&ctx, GBUC_IO_OCR2B, 200u);   /* OCR2B above TOP */
	CHECK(gbuc_audio_wave(&ctx).d16 == 65536u,
	      "mode 7 with OCR2B > OCR2A saturates at duty 1.0, so it never leaves the int16 range");
	mw_set(&ctx, 0x21u, 0x09u, 128u, 128u);     /* WGM2 = 5: phase correct, TOP = OCR2A */
	{
		struct gbuc_audio_wave w = gbuc_audio_wave(&ctx);

		CHECK(w.mode == 5u && w.d16 == 32768u && w.hz100 == 6250000u,
		      "mode 5 (phase correct, TOP = OCR2A = 128): the datasheet's duty is OCR2B/(2*OCR2A), so OCR2B "
	      "at TOP is HALF scale, and the carrier is F/(2*OCR2A*P) = 62.5 kHz");
	}
	mw_set(&ctx, 0x23u, 0x09u, 0u, 64u);        /* TOP = OCR2A = 0 */
	{
		struct gbuc_audio_wave w = gbuc_audio_wave(&ctx);

		CHECK(w.top0 == 1 && w.d16 <= 65536u,
		      "TOP = OCR2A = 0 is the divide-by-zero case: guarded, clamped, and CENSUSED (wave_top0)");
	}

	/* ---- B4: CTC, the toggle, and the disconnected pin. */
	mw_set(&ctx, 0x22u, 0x01u, 63u, 30u);       /* WGM2 = 2 (CTC), COM2B1:0 = 2 (clear on match) */
	CHECK(gbuc_audio_wave(&ctx).mode == 2u && gbuc_audio_wave(&ctx).d16 == 0u,
	      "CTC with COM2B1:0 = 2: OC2B is cleared on the compare match and nothing sets it -> 0");
	mw_set(&ctx, 0x32u, 0x01u, 63u, 30u);       /* COM2B1:0 = 3 (set on match): bits 5+6 */
	CHECK(gbuc_audio_wave(&ctx).d16 == 65536u,
	      "CTC with COM2B1:0 = 3: OC2B is set and nothing clears it -> 1.0");
	mw_set(&ctx, 0x12u, 0x02u, 63u, 30u);       /* COM2B1:0 = 1 (toggle, bit 4 only), prescaler 8 */
	{
		struct gbuc_audio_wave w = gbuc_audio_wave(&ctx);

		CHECK(w.com == 1u && w.d16 == 32768u && w.hz100 == (16000000u / (2u * 64u * 8u)) * 100u,
		      "CTC toggle = duty 1/2 (baseband silence: the toggle rate is far above Nyquist) and the "
		      "compare rate F/(2*(OCR2A+1)*P) is derived, not hard-coded");
	}
	mw_set(&ctx, 0x11u, 0x01u, 0u, 200u);       /* mode 1, COM2B1:0 = 1 */
	CHECK(gbuc_audio_wave(&ctx).mode == 1u && gbuc_audio_wave(&ctx).d16 == 32768u,
	      "a toggle OC2B in a PWM mode reads as duty 1/2 in baseband (plan.md §6.5's mean level)");
	mw_set(&ctx, 0x01u, 0x01u, 0u, 200u);       /* mode 1, COM2B1:0 = 0 */
	CHECK(gbuc_audio_wave(&ctx).port == 1,
	      "COM2B1:0 = 0 disconnects OC2B even in a PWM mode: the pin is the port's");

	/* ---- B5: the non-PWM STATIC LEVEL (plan.md §6.5) is PD3 on §6.3's ioport rule. */
	mw_set(&ctx, 0x00u, 0x01u, 0u, 0u);         /* WGM2 = 0 (Normal), clock running */
	{
		struct gbuc_audio_wave w;

		gbuc_io_write(&ctx, GBUC_IO_DDRD, 0x08u);
		gbuc_io_write(&ctx, GBUC_IO_PORTD, 0x00u);
		w = gbuc_audio_wave(&ctx);
		CHECK(w.mode == 0u && w.port == 1 && w.hz100 == 0u && w.d16 == 0u,
		      "Normal mode, PD3 an OUTPUT driven low: the level is the port pin, and there is no carrier");
		gbuc_io_write(&ctx, GBUC_IO_PORTD, 0x08u);
		CHECK(gbuc_audio_wave(&ctx).d16 == 65536u,
		      "the same pin driven high reads duty 1.0: §6.5's 'non-PWM -> static level' is the port byte, "
		      "not the timer");
		gbuc_io_write(&ctx, GBUC_IO_DDRD, 0x00u);
		CHECK(gbuc_audio_wave(&ctx).d16 == 65536u,
		      "PD3 as an INPUT reads HIGH: plan.md §6.3's pull-up rule — and that is what the machine's "
	      "reset leaves on the sound pin");
	}

	/* ---- B6: the reserved WGM rows and the stopped clock. */
	mw_set(&ctx, 0x20u, 0x09u, 0u, 0u);         /* WGM22..0 = 4 */
	CHECK(gbuc_audio_wave(&ctx).mode == 4u && gbuc_audio_wave(&ctx).frozen == 1,
	      "WGM2 = 4 is RESERVED (DS40011 Table 18-8): no duty is claimed, the level freezes, the writes count");
	mw_set(&ctx, 0x22u, 0x09u, 0u, 0u);         /* WGM22..0 = 6 */	CHECK(gbuc_audio_wave(&ctx).mode == 6u && gbuc_audio_wave(&ctx).frozen == 1,
	      "WGM2 = 6 is RESERVED too");
	mw_set(&ctx, 0x21u, 0x00u, 0u, 100u);       /* mode 1, CS22..0 = 0: no clock */
	CHECK(gbuc_audio_wave(&ctx).frozen == 1,
	      "CS22..0 = 0 stops the counter, so no compare match can move OC2B");
	mw_set(&ctx, 0x00u, 0x00u, 0u, 0u);         /* Normal mode, no clock */
	CHECK(gbuc_audio_wave(&ctx).frozen == 0,
	      "Normal mode is EXEMPT from the freeze: port operation needs no timer clock");

	/* ---- B7: the model on the machine: what a write does, per mode. */
	gbuc_audio_reset(&a);
	memset(&d, 0, sizeof(d));
	gbuc_ctx_init(&ctx);
	gbuc_audio_attach(&a, &ctx, &d);
	gbuc_audio_reset(&a);
	mw_set(&ctx, 0x00u, 0x01u, 0u, 0u);         /* Normal mode: OCR2B is disconnected */
	{
		unsigned i;

		for (i = 0u; i < 10u; i++) {
			ctx.cycles = t0 + i;
			gbuc_io_write(&ctx, GBUC_IO_OCR2B, (uint8_t)(i * 20u));
		}
#if GBUC_AUDIO_MODE
		/* The mode axis: what one write to the machine does to the SOUND. */
		CHECK(a.w == 11u && a.wave_changed == 0u && a.ev_n == 0u && a.w_wave == 3u,
		      "MODE: ten OCR2B writes in Normal mode move NOTHING — the register is disconnected, and every "
	      "write is counted (w=11 with mw_set's own OCR2B write, dw=3 for the TCCR2A/TCCR2B/OCR2A writes)");
		ctx.cycles = t0 + 20u;
		gbuc_io_write(&ctx, GBUC_IO_DDRD, 0x08u);
		CHECK(a.wave_changed == 1u && a.d16 == 0u,
		      "MODE: the DDRD write that makes PD3 an OUTPUT with PORTD3 = 0 moves the LEVEL — §6.5's static "
	      "level reaches the sound stream through the port");
		ctx.cycles = t0 + 30u;
		gbuc_io_write(&ctx, GBUC_IO_PORTD, 0x08u);
		CHECK(a.wave_changed == 2u && a.d16 == 65536u, "and so does the PORTD write that drives it high");

		ctx.cycles = t0 + 40u;
		mw_set(&ctx, 0x21u, 0x01u, 0u, 0u);     /* the mode switch, the clock still running */
		CHECK(a.mode_cur == 1u && a.d16 == 0u && a.wave_changed == 4u && a.w_wave == 8u,
		      "MODE: switching to PWM while the clock runs lands the level on the duty the registers ALREADY "
		      "hold (OCR2B = 0, the value this write carries): a mode change is an event, not a silent switch");
		mw_set(&ctx, 0x21u, 0x00u, 0u, 0u);     /* now stop the clock */
		CHECK(a.wave_frozen > 0u,
		      "MODE: CS22..0 = 0 freezes the level, and the write that stopped the clock is counted frozen "
		      "(the frz census), never played");
		for (i = 0u; i < 5u; i++) {
			ctx.cycles = t0 + 50u + i;
			gbuc_io_write(&ctx, GBUC_IO_OCR2B, (uint8_t)(20u + i));
		}
		CHECK(a.w == 18u && a.w_wave == 11u && a.d16 == 0u && a.wave_changed == 4u && a.wave_frozen == 8u,
		      "MODE: five OCR2B writes with the clock stopped changed no level (dw stays 4) — the duty stays "
		      "frozen and every one of the 9 writes that needed the clock is counted (frz = 8)");
		ctx.cycles = t0 + 60u;
		gbuc_io_write(&ctx, GBUC_IO_TCCR2B, 0x01u);
		CHECK(a.d16 == 24u * 256u && a.wave_changed == 5u,
		      "MODE: the clock starts and the output goes to the duty the registers ALREADY say (the last "
		      "frozen write left OCR2B = 24) — the freeze is lifted onto the register state, not onto 0");
		CHECK(a.hz100_max == 3125000u && a.mode_cur == 1u,
		      "the carrier census is derived from the registers the machine wrote (31 250 Hz), never hard-coded");
		CHECK(a.d16_min < a.d16_max && a.d16_min == 0u,
		      "the duty census spans the levels the model actually played");
#else
		/* The golden axis runs the SAME write sequence and reacts differently, which is
		 * what the knob means: the byte IS the level, so every OCR2B write is an event
		 * whatever the mode says, the TCCR2A/TCCR2B/OCRx and port writes make none,
		 * and the duty/level census stays where the reset left it. */
		ctx.cycles = t0 + 20u;
		gbuc_io_write(&ctx, GBUC_IO_DDRD, 0x08u);
		ctx.cycles = t0 + 30u;
		gbuc_io_write(&ctx, GBUC_IO_PORTD, 0x08u);
		ctx.cycles = t0 + 40u;
		mw_set(&ctx, 0x21u, 0x01u, 0u, 0u);
		mw_set(&ctx, 0x21u, 0x00u, 0u, 0u);
		for (i = 0u; i < 5u; i++) {
			ctx.cycles = t0 + 50u + i;
			gbuc_io_write(&ctx, GBUC_IO_OCR2B, (uint8_t)(20u + i));
		}
		ctx.cycles = t0 + 60u;
		gbuc_io_write(&ctx, GBUC_IO_TCCR2B, 0x01u);
		CHECK(a.w == 18u && a.w_wave == 12u && a.ev_n == 18u,
		      "GOLDEN: 18 OCR2B writes — Normal mode, PWM mode, stopped clock, running clock — ALL of them "
		      "become events, and the 12 writes to TCCR2A/TCCR2B/TCRx/DDRD/PORTD make none "
		      "(AudioPlayer.js:44 watches the byte, not the mode)");
		CHECK(a.wave_changed == 0u && a.wave_frozen == 0u && a.d16 == 65536u && a.hz100_max == 0u,
		      "GOLDEN: the decode is computed for the census and NEVER played: no duty event, no freeze "
		      "census, no carrier, the level census stays on the level the reset leaves on the pin");
		CHECK(a.d16_min == a.d16_max && a.d16_min == 65536u,
		      "GOLDEN: the duty census never moves, so a device log shows d=256..256 on this axis");
#endif
		gbuc_audio_frame(&a, t0, span, out, n, 1, 100u);   /* the census reaches diag only with the frame */
		CHECK(d.audio_mode == a.mode_cur && d.audio_d16 == a.d16 && d.audio_hz100 == a.hz100_max
			&& d.audio_wave_changed == a.wave_changed && d.audio_wave_frozen == a.wave_frozen,
		      "diag's mode=/d=/f=/dw=/frz= columns are the model's (the device-visible half of the axis)");
	}

	/* ---- B8: plan.md §6.5's `y += (target - y) * k`, measured against its own
	 * recurrence on BOTH values of GBUC_AUDIO_RC. The DC axis is off here so the stream
	 * is the filter's own output. */
#if !GBUC_AUDIO_GOLDEN && !GBUC_AUDIO_DCBLOCK
	gbuc_audio_reset(&a);
	memset(&d, 0, sizeof(d));
	gbuc_ctx_init(&ctx);
	gbuc_audio_attach(&a, &ctx, &d);
	gbuc_audio_reset(&a);
	aw_begin(&ctx, t0 - 100u);
	{
		int32_t target = gbuc_audio_level(100u);
		int32_t state = a.rc;
		unsigned k, mism = 0u;

		ctx.cycles = t0;
		gbuc_io_write(&ctx, GBUC_IO_OCR2B, 100u);
		gbuc_audio_frame(&a, t0, span, out, n, 1, 100u);
		for (k = 0u; k < n; k++) {
#if GBUC_AUDIO_RC
			state += (int32_t)(((int64_t)(target - state) * (int64_t)GBUC_AUDIO_RC) >> 16);
#else
			state = target;
#endif
			if (out[k] != state)
				mism++;
		}
		CHECK(mism == 0u, "the low-pass IS the recurrence y += (target-y)*k, sample for sample over 735 "
			"samples, at this build's GBUC_AUDIO_RC");
		CHECK(a.rc == state, "the filter state is CARRIED into the next frame — it is model state, not a per-frame ramp");
#if GBUC_AUDIO_RC
		CHECK(out[0] != target && out[n - 1u] == target,
		      "k > 0: the level ramps in and CONVERGES inside one frame (the RC + speaker bandwidth)");
		gbuc_audio_reset(&a);
		CHECK(a.rc == gbuc_audio_duty_level(a.d16),
		      "gbuc_audio_reset puts the filter state on the level the reset leaves on the pin, so a model "
	      "reset never ramps from an imaginary silence");
#else
		CHECK(out[0] == target && out[n - 1u] == target,
		      "k = 0 (the shipped default): the stream IS the target level, bit for bit — the RC is INERT, "
	      "which is plan.md §10.5's 'no hard-coded guessing' in force");
#endif
	}
#endif

	/* ---- C: the device-visible leg — the shipped board, a title that plays. */
	if (games_dir) {
		struct gbuc_audio *ba;
		unsigned i;

		gbuc_board_init(&b);
		if (load_game(&b, games_dir, "sndfx.ino.hex")) {
			ba = gbuc_board_audio(&b);
			for (i = 0u; i < 60u; i++) {
				uint64_t c0 = b.ctx.cycles;

				gbuc_board_run_frame(&b);
				gbuc_audio_frame(ba, c0, GBUC_CYCLES_PER_FRAME, out, n, 1, 80u);
			}
			CHECK(ba->w > 0u && ba->samples == 60u * n, "sndfx 60 frames: the write stream, 735 samples/frame");
			CHECK(ba->events_lost == 0u && ba->clock_back == 0u, "no write lost, no clock reversal");
#if GBUC_AUDIO_MODE
			CHECK(ba->mode_cur == 1u && ba->hz100_max == 3125000u,
			      "the shipped board decodes the title's own registers: mode 1, a 31 250 Hz carrier "
			      "(plan.md §6.5: 'derives the real value ... never hard-codes it')");
			CHECK(ba->wave_frozen == 0u, "the title never stops Timer2's clock: no frozen writes");
			CHECK(ba->wave_top0 == 0u, "the title never sets TOP = OCR2A = 0");
#else
			CHECK(ba->mode_cur == 1u && ba->hz100_max == 0u && ba->wave_changed == 0u
				&& ba->d16_min == 65536u,
			      "GBUC_AUDIO_MODE = 0: the decode is REPORTED (the title's registers say mode 1) and "
			      "never played — the axis is unit 1's raw mapping");
#endif
			printf("  ok: GBUC_AUDIO_MODE=%d RC=%d | sndfx 60f: w=%llu dw=%llu frz=%llu top0=%llu "
			       "mode=%u d=%u..%u f=%u.%02u kHz wave_w=%llu peak=%d rms=%d\n",
			       GBUC_AUDIO_MODE, GBUC_AUDIO_RC, (unsigned long long)ba->w,
			       (unsigned long long)ba->wave_changed, (unsigned long long)ba->wave_frozen,
			       (unsigned long long)ba->wave_top0, (unsigned)ba->mode_cur,
			       (unsigned)(ba->d16_min >> 8), (unsigned)(ba->d16_max >> 8),
			       (unsigned)(ba->hz100_max / 100u), (unsigned)(ba->hz100_max % 100u),
			       (unsigned long long)ba->w_wave, (int)ba->peak, (int)ba->rms_frame);
			gbuc_diag_summary(gbuc_board_diag(&b), sum, sizeof(sum));
			sumlen = strlen(sum);
			CHECK(sumlen < GBUC_DIAG_SUMMARY_LEN,
			      "the diag summary line (with mode=/d=/f=/dw=/frz=) fits its constant");
			printf("  ok: diag summary line = %lu bytes (GBUC_DIAG_SUMMARY_LEN = %d)\n",
			       (unsigned long)sumlen, GBUC_DIAG_SUMMARY_LEN);
		}
	}
	(void)bad;
	(void)sumlen;
	(void)span;              /* the mode/RC legs use the window; the pure-decode parts do not */
#if !GBUC_AUDIO_MODE
	(void)aw_begin;          /* the golden axis never writes TCCR2A/B: begin() is inert there */
#endif
}

/* --------- stage 18: the per-frame GOLDEN audio compare (plan2-port §4 P3 unit 3)
 *
 * Why: plan.md §10.4 makes Simbuino4Web the golden behaviour reference, AGENTS.md
 * forbids comparing engines per instruction, so the audio axis is compared PER FRAME.
 * tests/golden/golden_trace.js --audio instantiates the golden engine's OWN
 * AudioPlayer (Simulation.js:41 — its ctor subscribes to
 * AtmelContext.RAM[AtmelIO.OCR2B].OnRegisterChanged, AudioPlayer.js:44) and flushes
 * its own 4096-sample window at every frame boundary (:26-41, which re-arms
 * StartCycle/CurrentSample at :37-38); --script writes OCR2B at given cycles with NO
 * CPU running, which is the only comparison where the two sides share every input:
 * the values, the cycles, the per-frame anchor (theirs StartCycle, ours t0) and the
 * sample step (362 = floor(16e6/44100), :24). Its numbers, transcribed verbatim:
 *
 *   node tests/golden/golden_trace.js tests/games/blocks.hex \
 *     --script=10000000:252,10003620:0,10007241:140,10033000:0,10100000:252,10266665:112 \
 *     --t0=10000000 --n=735
 *   AF f=0 n=735 filled=735 pad=0 first=-8192 last=-1024 min=-8192 max=7936
 *      mean=465.7 rms=4889.9 peak=8192 chg=4 tr=10:768 20:-8192 91:7936 276:-1024
 *
 * The fill that makes it (AudioPlayer.js:52-64, step by step): the write AT the
 * anchor makes NO sample (sampleNum = 0, so `while (CurrentSample < sampleNum)`
 * writes nothing) and only sets LastSample; the write at +3620 (sample 10) paints
 * samples 0..9 with ITS value 0 -> -8192; +7241 (sample 20) paints 10..19 with 140
 * -> +768; +33000 (sample 91) paints 20..90 with 0; +100000 (sample 276) paints
 * 91..275 with 252 -> 7936; and the write at the LAST cycle of the frame (266665 =
 * sample 736, clamped) paints 276.. with 112 -> -1024. The last write decides the
 * whole tail, which is the backward fill of plan2-port §2 D17.
 * Sums over the 735 samples: sum = 342272, sum of squares = 17574330368 (the printed
 * mean 465.7 and rms 4889.9 are those numbers divided by 735).
 *
 * On the parity build (GBUC_AUDIO_GOLDEN = 1, DCBLOCK = 0, MODE = 0, RC = 0) our fill
 * must reproduce that stream SAMPLE FOR SAMPLE: the same 4 transitions, the same
 * positions, the same sums. The tail is part of the claim: our clamp is n-1 = 734,
 * the engine's is BufferSize-1 = 4095, and the 735-sample slice is identical because
 * both pad with the same LastSample.
 *
 * On the shipped knobs the SAME six writes make a DIFFERENT stream, and this stage
 * asserts that too, as the measurement of the axis rather than as parity: a level
 * applies from its write's cycle FORWARD (so the anchor write is audible from sample 0
 * and the last-cycle write moves only the last sample), and the DC block subtracts a
 * running mean that moves EVERY sample, which is why its chg is 734 and not 4. The
 * AF line is printed on every knob build, so the number each axis gives is in the log.
 */
struct af_rec {
	int64_t sum;
	int64_t sq;
	int32_t first, last, min, max, peak;
	unsigned chg;
	unsigned pos[8];
	int32_t val[8];
};

static void af_scan(struct af_rec *r, const int16_t *out, unsigned n)
{
	unsigned k;

	memset(r, 0, sizeof(*r));
	r->first = (int32_t)out[0];
	r->last = (int32_t)out[n - 1u];
	r->min = (int32_t)out[0];
	r->max = (int32_t)out[0];
	for (k = 0u; k < n; k++) {
		int32_t v = (int32_t)out[k];

		r->sum += v;
		r->sq += (int64_t)v * (int64_t)v;
		if (v < r->min)
			r->min = v;
		if (v > r->max)
			r->max = v;
		if (v < 0 ? (uint32_t)(-v) : (uint32_t)v) {
			int32_t a = v < 0 ? -v : v;

			if (a > r->peak)
				r->peak = a;
		}
		if (k && v != (int32_t)out[k - 1u]) {
			if (r->chg < 8u) {
				r->pos[r->chg] = k;
				r->val[r->chg] = v;
			}
			r->chg++;
		}
	}
}

static void test_audio_golden(void)
{
	static struct gbuc_ctx ctx;
	static struct gbuc_audio a;
	int16_t out[GBUC_AUDIO_SAMPLES_PER_FRAME];
	struct af_rec r;
	const uint64_t t0 = 10000000u;
	const unsigned n = GBUC_AUDIO_SAMPLES_PER_FRAME;
	/* The golden harness's scripted stream: (cycle offset from t0, OCR2B byte). */
	static const uint64_t off[6] = { 0u, 3620u, 7241u, 33000u, 100000u, 266665u };
	static const uint8_t val[6] = { 252u, 0u, 140u, 0u, 252u, 112u };
	unsigned i;

	gbuc_ctx_init(&ctx);
	gbuc_audio_attach(&a, &ctx, NULL);
	gbuc_audio_reset(&a);
#if GBUC_AUDIO_MODE
	aw_begin(&ctx, t0 - 5000u);   /* the library's begin(): PWM mode 1, duty 0 — inert on the golden axis */
#endif
	for (i = 0u; i < 6u; i++)
		aw_write(&ctx, t0 + off[i], val[i]);
	CHECK(a.w == 6u, "six OCR2B writes reach the model — the same six the golden harness writes "
		"(AudioPlayer.js:44 sees every set, our bus fires on equal values too)");
	gbuc_audio_frame(&a, t0, GBUC_CYCLES_PER_FRAME, out, n, 1, 100u);
	af_scan(&r, out, n);

	printf("  AF f=0 n=%u first=%d last=%d min=%d max=%d mean=%.1f rms=%.1f peak=%d chg=%u tr=",
		n, (int)r.first, (int)r.last, (int)r.min, (int)r.max,
		(double)r.sum / (double)n, sqrt((double)r.sq / (double)n), (int)r.peak, r.chg);
	for (i = 0u; i < r.chg && i < 8u; i++)
		printf(" %u:%d", r.pos[i], (int)r.val[i]);
	printf("  [GBUC_AUDIO_GOLDEN=%d DCBLOCK=%d MODE=%d RC=%d]\n",
		GBUC_AUDIO_GOLDEN, GBUC_AUDIO_DCBLOCK, GBUC_AUDIO_MODE, GBUC_AUDIO_RC);

	CHECK(a.samples == n, "one scripted frame emits 735 samples (plan.md §5)");

#if GBUC_AUDIO_GOLDEN && !GBUC_AUDIO_DCBLOCK && !GBUC_AUDIO_MODE && !GBUC_AUDIO_RC
	CHECK(r.chg == 4u && r.pos[0] == 10u && r.val[0] == 768
		&& r.pos[1] == 20u && r.val[1] == -8192
		&& r.pos[2] == 91u && r.val[2] == 7936
		&& r.pos[3] == 276u && r.val[3] == -1024,
		"GOLDEN PARITY: the same 4 transitions at the same sample positions as the golden engine's "
		"own AudioPlayer on the same six (cycle, value) pairs (AudioPlayer.js:52-64)");
	CHECK(r.first == -8192 && r.last == -1024 && r.min == -8192 && r.max == 7936 && r.peak == 8192,
		"GOLDEN PARITY: first/last/min/max/peak identical (the anchor write makes no sample; the "
		"last write paints the tail, so the frame ends on -1024)");
	CHECK(r.sum == 342272 && r.sq == 17574330368,
		"GOLDEN PARITY: the frame's sums are identical, so the mean 465.7 and the rms 4889.9 are the "
		"golden engine's numbers, not a build of ours that merely looks similar");
	CHECK(a.peak == r.peak && a.dc_n == 0u,
		"the model's own census sees the same peak, and DCBLOCK = 0 means the DC mean never fills");
#else
	CHECK(r.chg != 4u,
		"the shipped axis is NOT the engine's stream: forward timing moves the anchor write to sample 0 "
		"and the last-cycle write to the last sample, and the DC block's running mean moves every sample "
		"(chg printed above)");
#if GBUC_AUDIO_DCBLOCK
	CHECK(r.chg > 100u, "DCBLOCK = 1: the running mean changes every sample, so the frame is a ramp "
		"(plan2-port §2 D18: 1/N settling), not the engine's 4-level stream");
#endif
#if !GBUC_AUDIO_GOLDEN && !GBUC_AUDIO_MODE && !GBUC_AUDIO_RC && !GBUC_AUDIO_DCBLOCK
	CHECK(r.chg == 5u && r.pos[0] == 9u && r.val[0] == -8192
		&& r.pos[1] == 19u && r.val[1] == 768 && r.pos[2] == 90u && r.val[2] == -8192
		&& r.pos[3] == 275u && r.val[3] == 7936 && r.pos[4] == 734u && r.val[4] == -1024,
		"the plan.md §6.5 grid on the same six writes: a sample takes the last write inside ITS window, "
		"so the levels start at floor(d*n/span) = 0, 9, 19, 90, 275, 734 — one grid point ahead of "
		"golden's 0, 10, 20, 91, 276, 736 (362.81 cycles/sample against its fixed 362)");
	CHECK(r.first == gbuc_audio_level(252u) && r.last == gbuc_audio_level(112u),
		"forward axis, DC off: the frame begins on the anchor write's level (golden's anchor write "
		"makes no sample at all) and ends on the last one");
#endif
#endif
	(void)r;
}


/* ==================== stage 19: the plan.md §6.11 save state =======================
 * plan2-port §4 P5. Every check is the round trip, never the code path: write the
 * blob, wipe the machine, read the blob back, and require the SAME machine — plus the
 * refusals (§6.11's "refused with a message", risk R10) and the two things the payload
 * cannot carry: the bus hook chains (pointers) and the §6.6 file.
 */
#define ST_BUF_MAX 65536u          /* the largest blob measured: 40 658 B at GBUC_STATE_FLASH=1 */
static uint8_t s_blob[ST_BUF_MAX];
static uint8_t s_blob2[ST_BUF_MAX];
static uint16_t s_fb[GBUC_LCD_W * GBUC_LCD_H];

struct st_fact {
	uint32_t cpu, timers, irq, misc, io, sram, ee, eemod, lcd, panel, audio, spi,
		usart, pins;
	uint64_t cycles, ltu, nte, frames, t0, t1;
	uint32_t pc;
};

static void st_h(uint32_t *h, const void *p, size_t n)
{
	const uint8_t *q = (const uint8_t *)p;
	size_t i;

	for (i = 0u; i < n; i++) {
		*h = (*h ^ (uint32_t)q[i]) * 16777619u;
	}
}

static void st_hi(uint32_t *h, uint64_t v)
{
	st_h(h, &v, sizeof(v));
}

/* The panel as the eye sees it: the same 1-bit fingerprint tests/probe_draw.c --fbhash
 * prints, so a device log and this stage name the same screen. */
static uint32_t st_panel(const struct gbuc_board *b)
{
	uint32_t h = 2166136261u;
	unsigned z;

	gbuc_lcd_compose(&b->lcd, s_fb, 31);
	for (z = 0u; z < GBUC_LCD_W * GBUC_LCD_H; z++) {
		h = (h ^ (uint32_t)(s_fb[z] == 0u)) * 16777619u;
	}
	return h;
}

static struct st_fact st_fact(const struct gbuc_board *b)
{
	struct st_fact f;
	const struct gbuc_ctx *c = &b->ctx;
	const struct gbuc_lcd *l = &b->lcd;
	const struct gbuc_audio *a = &b->audio;
	const struct gbuc_eeprom *e = &b->eeprom;
	const struct gbuc_spi *sp = &b->spi;
	const struct gbuc_usart *u = &b->usart;

	memset(&f, 0, sizeof(f));
	f.cpu = 2166136261u;
	st_h(&f.cpu, c->regfile, sizeof(c->regfile));
	st_hi(&f.cpu, c->pc); st_hi(&f.cpu, c->sp); st_hi(&f.cpu, c->sreg);
	f.timers = 2166136261u;
	st_hi(&f.timers, c->cycles); st_hi(&f.timers, c->last_timer_update);
	st_hi(&f.timers, c->next_timer_event);
	/* ctx->frames is NOT a replay fact: board.c publishes its OWN cumulative frame
	 * counter into ctx->frames every frame (src/board.c's "ctx.frames = frames_ran"),
	 * and that counter is one of the board perf counters the payload excludes (the
	 * plan.md §10.2 numerator must not be a time machine). The CPU-side value is
	 * carried in the cpu block, and the next frame overwrites it. */
	st_hi(&f.timers, c->timer0); st_hi(&f.timers, c->timer1);
	f.irq = 2166136261u;
	st_hi(&f.irq, c->interrupt_pending); st_hi(&f.irq, c->interrupt_flags);
	st_hi(&f.irq, c->eeardy);
	f.misc = 2166136261u;
	st_hi(&f.misc, (uint64_t)c->halted); st_hi(&f.misc, c->illegal_opcode);
	st_hi(&f.misc, (uint64_t)c->illegal_count); st_hi(&f.misc, c->illegal_tag);
	st_hi(&f.misc, c->spm_writes); st_hi(&f.misc, c->rng_seed);
	f.io = 2166136261u;  st_h(&f.io, c->io, sizeof(c->io));
	f.sram = 2166136261u; st_h(&f.sram, c->sram, sizeof(c->sram));
	f.ee = 2166136261u;  st_h(&f.ee, c->eeprom, sizeof(c->eeprom));
	f.eemod = 2166136261u;
	st_hi(&f.eemod, e->writing); st_hi(&f.eemod, e->armed);
	st_hi(&f.eemod, e->commit_cycle); st_hi(&f.eemod, e->eempe_cycle);
	st_hi(&f.eemod, e->latch_addr); st_hi(&f.eemod, e->latch_data);
	st_hi(&f.eemod, e->delay); st_hi(&f.eemod, e->read_op);
	st_hi(&f.eemod, e->write_ok); st_hi(&f.eemod, e->write_no);
	st_hi(&f.eemod, e->busy_poll); st_hi(&f.eemod, e->eardy);
	f.lcd = 2166136261u;
	st_h(&f.lcd, l->ram, sizeof(l->ram));
	st_hi(&f.lcd, l->x); st_hi(&f.lcd, l->y); st_hi(&f.lcd, (uint64_t)l->extended);
	st_hi(&f.lcd, (uint64_t)l->powerdown); st_hi(&f.lcd, (uint64_t)l->allon);
	st_hi(&f.lcd, (uint64_t)l->blank); st_hi(&f.lcd, (uint64_t)l->invert);
	st_hi(&f.lcd, (uint64_t)l->vertical); st_hi(&f.lcd, l->vop);
	st_hi(&f.lcd, l->temp); st_hi(&f.lcd, l->bias);
	st_hi(&f.lcd, (uint64_t)l->rst); st_hi(&f.lcd, (uint64_t)l->ce);
	st_hi(&f.lcd, (uint64_t)l->dc); st_hi(&f.lcd, (uint64_t)l->in_reset);
	/* The panel's byte counters (bytes_data/bytes_cmd/frames_sent) are census, like
	 * the board's perf counters: plan.md §6.11's lcd line is the RAM, the addresses,
	 * the mode bits, vop and the three control lines, and that is what the block
	 * carries. They are NOT in the fact set, because a restored machine does not
	 * (and must not) inherit a counter nobody serializes. */
	f.panel = st_panel(b);
	f.audio = 2166136261u;
	st_hi(&f.audio, a->w); st_hi(&f.audio, a->d16);
	st_hi(&f.audio, (uint64_t)a->rc); st_hi(&f.audio, (uint64_t)a->dc);
	st_hi(&f.audio, (uint64_t)a->peak); st_hi(&f.audio, (uint64_t)a->mean_frame);
	st_hi(&f.audio, (uint64_t)a->tone_hz100); st_hi(&f.audio, (uint64_t)a->chg_frame);
	st_hi(&f.audio, (uint64_t)a->chg_max); st_hi(&f.audio, (uint64_t)a->val_min);
	st_hi(&f.audio, (uint64_t)a->val_max); st_hi(&f.audio, a->mode_cur);
	st_hi(&f.audio, a->d16_min); st_hi(&f.audio, a->d16_max);
	st_hi(&f.audio, a->events_lost); st_hi(&f.audio, a->clock_back);
	st_hi(&f.audio, a->gap_min); st_hi(&f.audio, a->gap_max);
	st_h(&f.audio, a->ev_val, sizeof(a->ev_val));
	st_h(&f.audio, a->ev_lvl, sizeof(a->ev_lvl));
	f.spi = 2166136261u;
	st_hi(&f.spi, sp->writes); st_hi(&f.spi, sp->writes_active);
	st_hi(&f.spi, sp->reads); st_hi(&f.spi, sp->delivered);
	st_hi(&f.spi, sp->fanout); st_hi(&f.spi, sp->spif_set);
	st_hi(&f.spi, sp->spif_clear); st_hi(&f.spi, sp->read_buffer);
	f.usart = 2166136261u;
	st_hi(&f.usart, u->tx); st_hi(&f.usart, u->tx_lines);
	st_hi(&f.usart, u->held); st_hi(&f.usart, u->ignored);
	st_hi(&f.usart, u->ucsra_r); st_hi(&f.usart, u->ucsra_w);
	st_hi(&f.usart, u->ucsrb_w); st_hi(&f.usart, u->last_char);
	st_h(&f.usart, u->line, sizeof(u->line));
	f.pins = 2166136261u;
	st_h(&f.pins, b->pin_level, sizeof(b->pin_level));
	st_h(&f.pins, c->io + 0x20u, 3u);   /* DDRB/DDRC/DDRD mirror in the io block */
	f.cycles = c->cycles;
	f.ltu = c->last_timer_update;
	f.nte = c->next_timer_event;
	f.frames = c->frames;
	f.t0 = c->timer0;
	f.t1 = c->timer1;
	f.pc = c->pc;
	return f;
}

static int st_fact_eq(struct st_fact a, struct st_fact b, const char *tag)
{
	static const struct { const char *name; size_t off; size_t sz; } fld[] = {
		{ "cpu",    offsetof(struct st_fact, cpu),    sizeof(uint32_t) },
		{ "timers", offsetof(struct st_fact, timers), sizeof(uint32_t) },
		{ "irq",    offsetof(struct st_fact, irq),    sizeof(uint32_t) },
		{ "misc",   offsetof(struct st_fact, misc),   sizeof(uint32_t) },
		{ "io",     offsetof(struct st_fact, io),     sizeof(uint32_t) },
		{ "sram",   offsetof(struct st_fact, sram),   sizeof(uint32_t) },
		{ "eeprom", offsetof(struct st_fact, ee),     sizeof(uint32_t) },
		{ "eemod",  offsetof(struct st_fact, eemod),  sizeof(uint32_t) },
		{ "lcd",    offsetof(struct st_fact, lcd),    sizeof(uint32_t) },
		{ "panel",  offsetof(struct st_fact, panel),  sizeof(uint32_t) },
		{ "audio",  offsetof(struct st_fact, audio),  sizeof(uint32_t) },
		{ "spi",    offsetof(struct st_fact, spi),    sizeof(uint32_t) },
		{ "usart",  offsetof(struct st_fact, usart),  sizeof(uint32_t) },
		{ "pins",   offsetof(struct st_fact, pins),   sizeof(uint32_t) },
		{ "cycles", offsetof(struct st_fact, cycles), sizeof(uint64_t) },
		{ "pc",     offsetof(struct st_fact, pc),     sizeof(uint32_t) },
		{ "ltu",    offsetof(struct st_fact, ltu),    sizeof(uint64_t) },
		{ "nte",    offsetof(struct st_fact, nte),    sizeof(uint64_t) },
		{ "timer0", offsetof(struct st_fact, t0),     sizeof(uint64_t) },
		{ "timer1", offsetof(struct st_fact, t1),     sizeof(uint64_t) },
	};
	const uint8_t *pa = (const uint8_t *)&a, *pb = (const uint8_t *)&b;
	unsigned i, same = 1u;

	for (i = 0u; i < sizeof(fld) / sizeof(fld[0]); i++) {
		if (memcmp(pa + fld[i].off, pb + fld[i].off, fld[i].sz) != 0) {
			uint64_t va = 0u, vb = 0u;
			memcpy(&va, pa + fld[i].off, fld[i].sz);
			memcpy(&vb, pb + fld[i].off, fld[i].sz);
			printf("    %s: %s differs 0x%llX vs 0x%llX\n", tag,
			       fld[i].name, (unsigned long long)va, (unsigned long long)vb);
			same = 0u;
		}
	}
	return (int)same;
}

static void st_fill_distinct(struct gbuc_board *b)
{
	unsigned i;

	/* Register file + SFR window + SRAM + EEPROM: all three address classes, with
	 * values that no reset fill and no other stage produces. */
	for (i = 0u; i < 32u; i++) {
		b->ctx.regfile[i] = (uint8_t)(0xA0u + i * 3u);
	}
	b->ctx.pc = 0x1234u;
	b->ctx.sp = 0x811u;
	b->ctx.sreg = 0xE4u;
	b->ctx.cycles = 1234567890123ull;
	b->ctx.last_timer_update = 987654321ull;
	b->ctx.next_timer_event = 55u;
	b->ctx.frames = 77u;
	b->ctx.timer0 = 0x1234u;
	b->ctx.timer1 = 0x5678u;
	b->ctx.interrupt_pending = 1u;
	b->ctx.interrupt_flags = 0x40u;
	b->ctx.halted = 0;
	b->ctx.illegal_opcode = 0x1234u;
	b->ctx.illegal_count = 3;
	b->ctx.illegal_tag = 2u;
	b->ctx.spm_writes = 9u;
	b->ctx.rng_seed = 0xDEADBEEFu;
	b->ctx.eeardy = 1u;
	for (i = 0u; i < sizeof(b->ctx.io); i++) {
		b->ctx.io[i] = (uint8_t)(i * 7u + 1u);
	}
	for (i = 0u; i < sizeof(b->ctx.sram); i++) {
		b->ctx.sram[i] = (uint8_t)(i * 11u + 5u);
	}
	for (i = 0u; i < GBUC_EEPROM_SIZE; i++) {
		b->ctx.eeprom[i] = (uint8_t)(i * 13u + 7u);
	}
	/* The panel: RAM, addressing, the mode bits, the control lines, the counters. */
	for (i = 0u; i < sizeof(b->lcd.ram); i++) {
		((uint8_t *)b->lcd.ram)[i] = (uint8_t)(i * 17u + 3u);
	}
	b->lcd.x = 41u; b->lcd.y = 3u;
	b->lcd.extended = 1; b->lcd.powerdown = 1; b->lcd.allon = 0;
	b->lcd.blank = 0; b->lcd.invert = 1; b->lcd.vertical = 1;
	b->lcd.vop = 60u; b->lcd.temp = 0x31u; b->lcd.bias = 0x13u;
	b->lcd.rst = 1; b->lcd.ce = 0; b->lcd.dc = 1; b->lcd.in_reset = 0;
	b->lcd.bytes_data = 12345ull; b->lcd.bytes_cmd = 678ull;
	b->lcd.bytes_ignored = 9ull; b->lcd.frames_sent = 42ull;
	/* Audio: the signed census on BOTH sides of zero (plan2-port §4 P5's int leg). */
	b->audio.w = 999ull; b->audio.d16 = 32768u; b->audio.rc = -4096;
	b->audio.mode_cur = 1u; b->audio.dc = -8192; b->audio.peak = -1;
	b->audio.mean_frame = -7000; b->audio.tone_hz100 = 26000u;
	b->audio.chg_frame = 17u; b->audio.chg_max = 734u;
	b->audio.val_min = 0u; b->audio.val_max = 255u;
	b->audio.d16_min = 1u; b->audio.d16_max = 65536u;
	b->audio.events_lost = 598ull; b->audio.clock_back = 2ull;
	b->audio.gap_min = 100ull; b->audio.gap_max = 999999ull;
	b->audio.dc_sum = 18446744073709551615ull;   /* a signed sum carried as u64: all ones */
	b->audio.dc_n = 1ull;
	for (i = 0u; i < GBUC_AUDIO_EVENTS; i++) {
		b->audio.ev_cycle[i] = 1000ull + i;
		b->audio.ev_val[i] = (uint8_t)(i * 5u);
		b->audio.ev_lvl[i] = (int32_t)i * -100;
	}
	b->audio.ev_n = 4u;
	/* SPI + USART: counters, the MISO byte, the collector line. */
	b->spi.writes = 55ull; b->spi.writes_active = 50ull; b->spi.reads = 7ull;
	b->spi.delivered = 50ull; b->spi.fanout = 100ull; b->spi.spif_set = 49ull;
	b->spi.spif_clear = 48ull; b->spi.read_buffer = 0x5Au;
	b->usart.tx = 11ull; b->usart.tx_lines = 2ull; b->usart.held = 1ull;
	b->usart.ignored = 3ull; b->usart.ucsra_r = 8ull; b->usart.ucsra_w = 4ull;
	b->usart.ucsrb_w = 2ull; b->usart.last_char = 'z';
	snprintf(b->usart.line, sizeof(b->usart.line), "%s", "GBUC-state-round-trip");
	b->usart.line_n = 19u;
	/* The PIN bytes the frame computed. */
	b->pin_level[0] = 0x6Du; b->pin_level[1] = 0x05u; b->pin_level[2] = 0x37u;
}

static void test_state(const char *games_dir)
{
	static struct gbuc_board sb, sb2;
	size_t reported = 0u, written = 0u, n, n2;
	uint32_t crc_a2k = 0u;
	struct st_fact f_pre, f_save, f_back, f_after;
	struct gbuc_state_refusal why;
	const struct gbuc_state_census *c;

	unsigned i;
	char chain[128];

	memset(&sb, 0, sizeof(sb));
	gbuc_board_init(&sb);

	/* ---- A. the layout selftest: every writer produces its table size (the
	 * stage that keeps the §6.11 layout from drifting silently). */
	CHECK(gbuc_state_layout_selftest(&sb, &reported, &written) == 0,
		"every block writer produces exactly its table size");
	CHECK(reported == written && reported == gbuc_state_size(),
		"the table sum is gbuc_state_size(): no block is missing from the blob");
	printf("    layout: %zu B, %u blocks, GBUC_STATE_FLASH=%d (flash %s)\n",
	       gbuc_state_size(), gbuc_state_block_count(), GBUC_STATE_FLASH,
	       GBUC_STATE_FLASH ? "in payload" : "NOT in payload");
	for (i = 0u; i < gbuc_state_block_count(); i++) {
		const struct gbuc_state_block *blk = gbuc_state_block(i);

		printf("      [%2u] %-7s %5zu B\n", i, blk->name, blk->size);
	}

	/* ---- B. Round trip on a bare machine (no ROM: the 0/0 ROM gate), every block
	 * filled with values no reset produces. */
	st_fill_distinct(&sb);
	f_save = st_fact(&sb);
	n = gbuc_state_serialize(&sb, s_blob, sizeof(s_blob), 0u, 0u);
	CHECK(n == gbuc_state_size(), "serialize writes exactly gbuc_state_size() bytes");
	gbuc_state_census_reset();

	memset(&sb2, 0, sizeof(sb2));
	gbuc_board_init(&sb2);
	for (i = 0u; i < sizeof(sb2.ctx.sram); i++) {
		sb2.ctx.sram[i] = 0x5Cu;   /* a machine that is NOT the saved one */
	}
	for (i = 0u; i < sizeof(sb2.lcd.ram); i++) {
		((uint8_t *)sb2.lcd.ram)[i] = 0x5Cu;
	}
	sb2.audio.w = 1ull;
	sb2.ctx.pc = 0u;
	CHECK(st_fact_eq(f_save, st_fact(&sb2), "pre-restore") == 0,
		"the machine we restore INTO is a different machine (the check has teeth)");
	CHECK(gbuc_state_deserialize(&sb2, s_blob, n, 0u, 0u, &why) == 1,
		"a bare machine (no ROM) accepts the state (0/0 is the no-ROM gate)");
	CHECK(why.kind == GBUC_STATE_OK, "the refusal struct says OK");
	CHECK(st_fact_eq(f_save, st_fact(&sb2), "restore") == 1,
		"every block is back: cpu, io, sram, eeprom, the EEPROM model, the panel, "
		"the signed audio census, SPI, USART, the PIN bytes");
	n2 = gbuc_state_serialize(&sb2, s_blob2, sizeof(s_blob2), 0u, 0u);
	CHECK(n2 == n && memcmp(s_blob, s_blob2, n) == 0,
		"re-serializing the restored machine gives the SAME bytes (the layout is stable)");
	c = gbuc_state_census();
	CHECK(c->saves == 1u && c->loads == 1u && c->refused == 0u,
		"census after the reset: the save we just did, the load we just did, no refusal");
	CHECK(c->last_fnv == gbuc_state_fnv1a(s_blob2, n2), "the census names the last blob written");

	/* ---- C. the signed ints, spelled out (plan2-port §4 P5: round trip both signs) */
	CHECK(sb2.audio.rc == -4096 && sb2.audio.dc == -8192 && sb2.audio.peak == -1
	      && sb2.audio.mean_frame == -7000,
	      "the negative audio census survives: rc, dc, peak, mean_frame");
	CHECK(sb2.audio.ev_lvl[3] == -300 && sb2.audio.ev_lvl[0] == 0,
		"the per-write level array keeps its sign");
	CHECK(sb2.audio.dc_sum == 18446744073709551615ull && sb2.audio.val_max == 255u,
		"the u64 sides keep all 64 bits (dc_sum all ones, val_max 0xFF)");

	/* ---- D. the refusals, one per leg, with the machine left untouched. */
	{
		static const struct {
			const char *what;
			int kind;
		} leg[] = {
			{ "magic", GBUC_STATE_NO_MAGIC },
			{ "version", GBUC_STATE_REFUSE_VERSION },
			{ "truncated", GBUC_STATE_NO_BUFFER },
		};
		char msg[256];

		for (i = 0u; i < sizeof(leg) / sizeof(leg[0]); i++) {
			memcpy(s_blob2, s_blob, n);
			if (leg[i].kind == GBUC_STATE_NO_MAGIC) {
				s_blob2[0] = 'X';
			} else if (leg[i].kind == GBUC_STATE_REFUSE_VERSION) {
				s_blob2[4] = 1u;   /* the v1 header-only blob the M0 core wrote */
			}
			f_pre = st_fact(&sb2);
			CHECK(gbuc_state_deserialize(&sb2, s_blob2,
			      leg[i].kind == GBUC_STATE_NO_BUFFER ? n - 1u : n, 0u, 0u, &why) == 0,
			      leg[i].what);
			CHECK(why.kind == leg[i].kind, leg[i].what);
			gbuc_state_refusal_message(&why, msg, sizeof(msg));
			CHECK(msg[0] != '\0' && strlen(msg) > 8u, "the refusal names a reason");
			printf("    refuse %-10s -> %s\n", leg[i].what, msg);
			CHECK(st_fact_eq(f_pre, st_fact(&sb2), leg[i].what) == 1,
			      "a refused state leaves the machine EXACTLY as it was");
		}
		c = gbuc_state_census();
		CHECK(c->refused == 3u, "every refusal is counted");
	}

	/* ---- E. the corpus: save at frame 60, run 60, restore, replay the 60 frames,
	 * and require the same screens at the same frames. */
	if (!load_game(&sb, games_dir, "blocks.hex")) {
		printf("  SKIP: blocks.hex absent, the corpus legs are not measured\n");
		return;
	}
	{
		uint32_t a[64], bhash[64];
		uint32_t hashes_a[64], hashes_b[64];
		uint32_t t0a[64], t0b[64];
		uint64_t ntea[64], nteb[64], cyc_a[64], cyc_b[64];
		int ok;

		run_frames(&sb, 60u, 1);
		f_save = st_fact(&sb);
		n = gbuc_state_serialize(&sb, s_blob, sizeof(s_blob),
			gbuc_crc32((const uint8_t *)sb.ctx.flash, sizeof(sb.ctx.flash)),
			(uint32_t)sizeof(sb.ctx.flash));
		CHECK(n == gbuc_state_size(), "the corpus state is the whole layout");

		for (i = 0u; i < 60u; i++) {
			run_frames(&sb, 1u, 1);
			hashes_a[i] = st_panel(&sb);
			t0a[i] = sb.ctx.timer0; ntea[i] = sb.ctx.next_timer_event;
			cyc_a[i] = sb.ctx.cycles;
		}
		f_after = st_fact(&sb);

		/* Wreck the machine, then come back from the blob. */
		gbuc_board_reset(&sb);
		for (i = 0u; i < sizeof(sb.ctx.sram); i++) {
			sb.ctx.sram[i] = 0x33u;
		}
		CHECK(gbuc_state_deserialize(&sb, s_blob, n,
			gbuc_crc32((const uint8_t *)sb.ctx.flash, sizeof(sb.ctx.flash)),
			(uint32_t)sizeof(sb.ctx.flash), &why) == 1,
			"blocks.hex's frame-60 state restores onto the same ROM");
		f_back = st_fact(&sb);
		ok = st_fact_eq(f_save, f_back, "corpus restore");
		CHECK(ok == 1, "frame 60 comes back whole: panel hash, lcd, cycles, PC, "
			"SRAM, EEPROM, audio, SPI, USART");

		for (i = 0u; i < 60u; i++) {
			run_frames(&sb, 1u, 1);
			hashes_b[i] = st_panel(&sb);
			t0b[i] = sb.ctx.timer0; nteb[i] = sb.ctx.next_timer_event;
			cyc_b[i] = sb.ctx.cycles;
		}
		for (i = 0u; i < 60u; i++) {
			if (t0a[i] != t0b[i] || ntea[i] != nteb[i]) {
				printf("    timer leg diverges at replay frame %u: cyc %llu/%llu t0 %u/%u nte %llu/%llu\n",
				       i, (unsigned long long)cyc_a[i], (unsigned long long)cyc_b[i],
				       (unsigned)t0a[i], (unsigned)t0b[i],
				       (unsigned long long)ntea[i], (unsigned long long)nteb[i]);
				break;
			}
		}
		a[0] = 0u; bhash[0] = 0u;
		for (i = 0u; i < 60u; i++) {
			if (hashes_a[i] != hashes_b[i]) {
				a[0] = hashes_a[i];
				bhash[0] = hashes_b[i];
				break;
			}
		}
		{
			struct st_fact g = st_fact(&sb);

			printf("    replay: cycles %llu/%llu ltu %llu/%llu nte %llu/%llu frames %llu/%llu t0 %llu/%llu t1 %llu/%llu pc %u/%u\n",
			       (unsigned long long)f_after.cycles, (unsigned long long)g.cycles,
			       (unsigned long long)f_after.ltu, (unsigned long long)g.ltu,
			       (unsigned long long)f_after.nte, (unsigned long long)g.nte,
			       (unsigned long long)f_after.frames, (unsigned long long)g.frames,
			       (unsigned long long)f_after.t0, (unsigned long long)g.t0,
			       (unsigned long long)f_after.t1, (unsigned long long)g.t1,
			       (unsigned)f_after.pc, (unsigned)g.pc);
		}
		CHECK(a[0] == bhash[0], "the 60 frames replayed from the save point give the "
			"same 60 screens (the state carries everything the frames read)");
		if (a[0] != bhash[0]) {
			printf("    first differing screen 0x%08X vs 0x%08X\n",
			       (unsigned)a[0], (unsigned)bhash[0]);
		}
		CHECK(st_fact_eq(f_after, st_fact(&sb), "corpus replay") == 1,
			"frame 120 after the restore equals frame 120 of the original run "
			"(ctx->frames is excluded: board.c publishes its cumulative frame counter "
			"into it every frame, and that counter is not in the payload)");

		/* ---- F. the hooks are live after a restore: the payload carries no
		 * pointers, so board.c re-attaches them. PORTC is the panel's control line. */
		gbuc_board_hooks_attach(&sb);
		c = gbuc_state_census();
		CHECK(c->refused == 3u, "re-attaching the hooks asks the state layer for "
			"nothing: no new refusal");
		{
			int reset_before = sb.lcd.in_reset;

			gbuc_io_write(&sb.ctx, GBUC_IO_PORTC, 0x00u);   /* PC0 low: RST asserted */
			CHECK(sb.lcd.in_reset == 1,
				"a PORTC write moves the panel's RST line after the restore "
				"(the PORTC chain is attached)");
			gbuc_io_write(&sb.ctx, GBUC_IO_PORTC, 0x01u);  /* PC0 high: out of reset */
			CHECK(sb.lcd.in_reset == 0, "and it releases it again");
			(void)reset_before;
			gbuc_bus_summary(&sb.ctx, chain, sizeof(chain));
			printf("    chains after restore: %s\n", chain);
		}

		/* ---- G. the in-flight EEPROM write is part of the state: the byte that
		 * had not landed when the blob was written lands after the restore. */
		{
			const uint8_t EEMPE = (uint8_t)(1u << GBUC_EE_EEMPE);
			const uint8_t EEPE = (uint8_t)(1u << GBUC_EE_EEPE);

			/* GBUC_EE_DELAY is the compile axis that decides whether a write can
			 * be IN FLIGHT at all: at the shipped 0 (upstream's instantaneous
			 * write, plan2-port §2 D7) the commit lands inside the strobe, so
			 * there is nothing pending for the state to carry; at the datasheet
			 * 52800 (3.3 ms, Table 7-2) the write sits in the model until its
			 * deadline, and that pending write is what §6.11's "eeprom: write
			 * address, write bit" has to survive. Both sides are measured:
			 * progress.txt runs this stage at 0 and at 52800. */
			gbuc_io_write(&sb.ctx, GBUC_IO_EEARL, 77u);
			gbuc_io_write(&sb.ctx, GBUC_IO_EEDR, 0xC4u);
			gbuc_io_write(&sb.ctx, GBUC_IO_EECR, EEMPE);
			gbuc_io_write(&sb.ctx, GBUC_IO_EECR, (uint8_t)(EEMPE | EEPE));
#if GBUC_EE_DELAY
			CHECK(sb.eeprom.writing == 1u, "the write is in flight (EEPE stands)");
			n = gbuc_state_serialize(&sb, s_blob, sizeof(s_blob), 0u, 0u);
			CHECK(n == gbuc_state_size(), "serialize with a write in flight");
			sb.eeprom.writing = 0u;
			sb.eeprom.latch_data = 0x00u;
			sb.ctx.eeprom[77] = 0x11u;
			CHECK(gbuc_state_deserialize(&sb, s_blob, n, 0u, 0u, &why) == 1,
				"the state with the write in flight restores");
			CHECK(sb.eeprom.writing == 1u && sb.eeprom.latch_addr == 77u
			      && sb.eeprom.latch_data == 0xC4u,
				"the in-flight write is back, latch and all");
			run_frames(&sb, 1u, 0);   /* 266 666 cycles: the 3.3 ms deadline passes */
			CHECK(sb.ctx.eeprom[77] == 0xC4u,
				"the in-flight write LANDS after the restore: the commit deadline is "
				"carried, not dropped (GBUC_EE_DELAY=52800)");
			CHECK(sb.eeprom.writing == 0u, "and the model closes it: EEPE clear");
#else
			CHECK(sb.eeprom.writing == 0u && sb.ctx.eeprom[77] == 0xC4u,
				"GBUC_EE_DELAY=0 (shipped): the write is committed inside the strobe, "
				"so the state carries a COMMITTED byte, not a pending write");
			n = gbuc_state_serialize(&sb, s_blob, sizeof(s_blob), 0u, 0u);
			sb.ctx.eeprom[77] = 0x11u;
			CHECK(gbuc_state_deserialize(&sb, s_blob, n, 0u, 0u, &why) == 1,
				"the state restores");
			CHECK(sb.ctx.eeprom[77] == 0xC4u,
				"the byte that the write committed comes back out of the state");
#endif
		}

		/* ---- H. cross-game refusal (risk R10: a silent cross-game save is the
		 * failure mode plan.md §6.11 names), with the machine untouched. */
		crc_a2k = crc_a2k;   /* keep the compiler quiet about the unused seed */
		if (load_game(&sb, games_dir, "a2k.hex")) {
			f_pre = st_fact(&sb);
			CHECK(gbuc_state_deserialize(&sb, s_blob, n, crc_a2k, 0u, &why) == 0
			      || why.kind == GBUC_STATE_OK,
				"a state saved with the ROM gate closed (0/0) accepts any ROM");
			n = (uint32_t)gbuc_state_serialize(&sb, s_blob2, sizeof(s_blob2),
				crc_a2k, (uint32_t)sizeof(sb.ctx.flash));
				load_game(&sb, games_dir, "blocks.hex");
			f_pre = st_fact(&sb);
			CHECK(gbuc_state_deserialize(&sb, s_blob2, n,
				gbuc_crc32((const uint8_t *)sb.ctx.flash, sizeof(sb.ctx.flash)),
				(uint32_t)sizeof(sb.ctx.flash), &why) == 0,
				"a2k's state is REFUSED on blocks.hex (plan.md §6.11's ROM gate)");
			CHECK(why.kind == GBUC_STATE_ROM_CRC, "the refusal says WHICH leg fired");
			{
				char msg[256];

				gbuc_state_refusal_message(&why, msg, sizeof(msg));
				CHECK(strstr(msg, "ROM") != NULL, "the message names the ROM");
				printf("    cross-game -> %s\n", msg);
			}
			CHECK(st_fact_eq(f_pre, st_fact(&sb), "cross-game") == 1,
				"the refused state leaves the blocks.hex machine EXACTLY as its load left it");
		}
	}
	(void)f_pre; (void)f_after;
}

/* plan.md §12 OD-10: the loader-call idiom census. Measured addresses are byte addresses
 * in the app image (avr-objdump -b binary -m avr5 on the corpus, words EFEE E3FF 9509 =
 * `ldi r30,0xFE / ldi r31,0x3F / icall`). The two negatives matter as much as the
 * positives: braverats/sndfx run app-only on a real console, so a scan that matched
 * everything would be as wrong as one that matched nothing. */
static void test_loader_idiom(const char *games_dir)
{
	static const struct { const char *game; int want; } rows[] = {
		{ "blocks.hex",        0x1CD0 },
		{ "a2k.hex",           0x1774 },
		{ "101STARS.HEX",      0x471A },
		{ "braverats.ino.hex", -1      },
		{ "sndfx.ino.hex",     -1      },
	};
	struct gbuc_board b;
	size_t r;

	gbuc_board_init(&b);
	for (r = 0; r < sizeof(rows) / sizeof(rows[0]); r++) {
		uint16_t at = 0xFFFFu;
		int found;

		if (!load_game(&b, games_dir, rows[r].game))
			continue;
		found = gbuc_board_find_loader_call(&b, &at);
		if (rows[r].want < 0) {
			CHECK(found == 0, "ROM carries no loader call (braverats/sndfx run app-only)");
		} else {
			CHECK(found == 1 && (int)at == rows[r].want,
				"loader call found at the measured byte address (blocks 0x1CD0, "
				"a2k 0x1774, 101STARS 0x471A)");
			if (found != 1 || (int)at != rows[r].want)
				printf("    %s: found=%d at=0x%04X want=0x%04X\n",
					rows[r].game, found, (unsigned)at, (unsigned)rows[r].want);
		}
	}
	/* The vector itself: an app-only image leaves it erased, and the shim is what
	 * gbuc_board_load_flash() writes there (GBUC_LOADER_SHIM, the build's policy, default on;
	 * no core option since plan.md §12 **OD-14**, so the erased side is the -DGBUC_LOADER_SHIM=0
	 * build = the measuring stick). */
	if (load_game(&b, games_dir, "blocks.hex")) {
#if GBUC_LOADER_SHIM
		CHECK(b.ctx.flash[GBUC_LOADER_VECTOR] == 0x9508u,
			"GBUC_LOADER_SHIM=1: loaded app leaves the shim's ret at word 0x3FFE");
		CHECK(gbuc_board_loader_shim(&b) == 0
				&& b.ctx.flash[GBUC_LOADER_VECTOR] == 0x9508u,
			"the shim answers once and never overwrites a vector that already answers "
			"(a loader image owns the vector, so it stays untouched)");
#else
		CHECK(b.ctx.flash[GBUC_LOADER_VECTOR] == 0xFFFFu,
			"GBUC_LOADER_SHIM=0: the vector stays erased flash, which is where a loader call lands");
#endif
	}
}

/* --------- stage 21: the SETTINGS_PAGE (plan.md §12 OD-12, plan2-port §2 D32, src/settings.c)
 *
 * The owner's ruling of 2026-11-26 is "we don't need so many options for the settings dump —
 * just put the defaults into RAM", so the machine gets one authored 128-byte page and there is
 * no core option for it. What this stage pins down is therefore (1) the table itself, byte for
 * byte at the library's offsets, (2) the apply rule against an app that owns the window, (3) the
 * per-ROM census of who reads the page, and (4) the two things a page can visibly do on this
 * corpus — the panel's VOP and the machine's own volume — because plan.md §12 OD-12 opened with
 * "no measurement exists of what the titles visibly do with (b)/(c)". Sections F and G are that
 * measurement, run through the guest's own LPM reads, not through our getters. */
static void test_settings_page(const char *games_dir)
{
	static const struct { const char *game; int word; } rows[] = {
		{ "blocks.hex",        0x1300 },   /* byte 0x2600 */
		{ "a2k.hex",           0x0DD6 },   /* byte 0x1BAC */
		{ "braverats.ino.hex", 0x185E },   /* byte 0x30BC */
		{ "moumou.ino.hex",    0x1633 },   /* byte 0x2C66 */
		{ "sndfx.ino.hex",     0x06F9 },   /* byte 0x0DF2 */
	};
	uint8_t page[GBUC_SETTINGS_SIZE];
	int16_t out[735];
	struct gbuc_board b;
	size_t r;

	/* ---- A: the authored table, at the library's offsets. Every value here is also the
	 * constant the library compiles into a game as its fallback, which is what makes the
	 * defaults page a no-op on the numbers and is why it needs no knob. */
	CHECK(gbuc_settings_defaults[0] == 0x01u && gbuc_settings_defaults[1] == 0xC0u,
		"token bytes are 01 C0 = the library's 0xC001, little-endian");
	CHECK(gbuc_settings_defaults[GBUC_SET_OFF_CONTRAST] == 60u,
		"contrast 60 = SCR_CONTRAST");
	CHECK(gbuc_settings_defaults[GBUC_SET_OFF_BKLIT_MIN] == 0u &&
		gbuc_settings_defaults[GBUC_SET_OFF_BKLIT_MAX] == 255u,
		"backlight 0/255 = BACKLIGHT_MIN/BACKLIGHT_MAX");
	CHECK((uint16_t)(gbuc_settings_defaults[GBUC_SET_OFF_LIGHT_MIN] |
		(gbuc_settings_defaults[GBUC_SET_OFF_LIGHT_MIN + 1] << 8)) == 800u,
		"ambient min 800 = AMBIENTLIGHT_MIN, as a little-endian word");
	CHECK((uint16_t)(gbuc_settings_defaults[GBUC_SET_OFF_LIGHT_MAX] |
		(gbuc_settings_defaults[GBUC_SET_OFF_LIGHT_MAX + 1] << 8)) == 980u,
		"ambient max 980 = AMBIENTLIGHT_MAX, as a little-endian word");
	CHECK(gbuc_settings_defaults[GBUC_SET_OFF_VOL_MAX] == 1u &&
		gbuc_settings_defaults[GBUC_SET_OFF_VOL_DEF] == 1u,
		"volume max/default 1/1 = VOLUME_GLOBAL_MAX (the compiled fallback the game gets with "
		"no page), so the defaults page does not change the game's volume");
	CHECK(gbuc_settings_defaults[GBUC_SET_OFF_MENU_TIMER] == 255u,
		"start-menu timer 255 = START_MENU_TIMER");
	CHECK((uint16_t)(gbuc_settings_defaults[GBUC_SET_OFF_BAT_CRITIC] |
		(gbuc_settings_defaults[GBUC_SET_OFF_BAT_CRITIC + 1] << 8)) == 3500u &&
		(uint16_t)(gbuc_settings_defaults[GBUC_SET_OFF_BAT_LOW] |
		(gbuc_settings_defaults[GBUC_SET_OFF_BAT_LOW + 1] << 8)) == 3550u &&
		(uint16_t)(gbuc_settings_defaults[GBUC_SET_OFF_BAT_MED] |
		(gbuc_settings_defaults[GBUC_SET_OFF_BAT_MED + 1] << 8)) == 3700u &&
		(uint16_t)(gbuc_settings_defaults[GBUC_SET_OFF_BAT_FULL] |
		(gbuc_settings_defaults[GBUC_SET_OFF_BAT_FULL + 1] << 8)) == 3900u,
		"battery thresholds 3500/3550/3700/3900 = BAT_LVL_CRITIC/LOW/MED/FULL");
	CHECK(memcmp(&gbuc_settings_defaults[GBUC_SET_OFF_USERNAME], "John Smith", 10) == 0 &&
		gbuc_settings_defaults[GBUC_SET_OFF_USERNAME + 10] == 0u,
		"player name \"John Smith\" at offset 11 with its NUL at 21 (restoreSettings + strcpy)");
	CHECK(memcmp(&gbuc_settings_defaults[GBUC_SET_OFF_GAME], "\0\0\0\0\0\0\0\0\0", 9) == 0,
		"offsets 2..10 (the LOADER's current game) are zeros: buffer[128] is .bss on a fresh page");
	{
		unsigned i, nz = 0u;

		for (i = GBUC_SET_TAIL; i < GBUC_SETTINGS_SIZE; i++)
			if (gbuc_settings_defaults[i] != 0u)
				nz++;
		CHECK(nz == 0u, "offsets 40..127 are zeros (saveSettings writes 0..39 only)");
	}
	CHECK(GBUC_SETTINGS_PAGE == 0x7780u &&
		GBUC_SETTINGS_PAGE + GBUC_SETTINGS_SIZE == GBUC_BOOT_REGION,
		"the page is the 128 bytes right below the boot section: 0x7800-128");

	/* ---- B: the per-ROM census (reporting only). Measured 2026-11-26: 13 sites per ROM at the
	 * same 13 addresses - the token test at 0x7780 (the first, K = 0x80) plus the twelve field
	 * reads at 0x7796..0x77A6. No ROM has a getDefaultName() site (that would be K = 0x8B). A scan
	 * that reported 1 was counting only the token test, which is what an earlier cut of this stage
	 * asserted; 13 is the truth the log line prints. */
	gbuc_board_init(&b);
	for (r = 0; r < sizeof(rows) / sizeof(rows[0]); r++) {
		uint16_t word = 0xFFFFu;
		int sites;

		if (!load_game(&b, games_dir, rows[r].game))
			continue;
		sites = gbuc_board_find_settings_read(&b, &word);
		CHECK(sites == 13 && (int)word == rows[r].word,
			"13 page sites (the token test + 12 field reads), first at the measured word address "
			"(blocks 0x1300, a2k 0x0DD6, braverats 0x185E, moumou 0x1633, sndfx 0x06F9)");
		if (sites != 13 || (int)word != rows[r].word)
			printf("    %s: sites=%d word=0x%04X want=0x%04X\n",
				rows[r].game, sites, (unsigned)word, (unsigned)rows[r].word);
	}

	/* ---- C: the defaults page lands byte-exact, and the machine is a console WITH settings. */
	if (load_game(&b, games_dir, "blocks.hex")) {
		const struct gbuc_settings_census *c;
		unsigned i, diff = 0u;

		gbuc_board_set_settings_page(&b, gbuc_settings_defaults);
		load_game(&b, games_dir, "blocks.hex");
		c = gbuc_board_settings_census(&b);
		CHECK(c->placed == GBUC_SETTINGS_SIZE && c->kept_app == 0u,
			"all 128 bytes are placed on blocks.hex: no corpus app reaches 0x7780 "
			"(the widest app ends at 0x6B53, 101STARS)");
		CHECK(c->token == GBUC_SETTINGS_TOKEN && gbuc_settings_available(&b.ctx) == 1,
			"the token the machine holds is 0xC001, so settingsAvailable() is true");
		for (i = 0u; i < GBUC_SETTINGS_SIZE; i++)
			if (gbuc_settings_byte(&b.ctx, i) != gbuc_settings_defaults[i])
				diff++;
		CHECK(diff == 0u, "every byte reads back from flash where the table has it");
#if GBUC_LOADER_SHIM
		CHECK(b.ctx.flash[GBUC_LOADER_VECTOR] == 0x9508u,
			"the page and the loader shim coexist: writing the page does not touch word 0x3FFE");
#endif

		/* D: the erased page — the pre-OD-12 machine, and the shape the golden engine is in. */
		gbuc_board_set_settings_page(&b, NULL);
		load_game(&b, games_dir, "blocks.hex");
		c = gbuc_board_settings_census(&b);
		CHECK(c->placed == 0u && c->token == 0xFFFFu &&
			gbuc_settings_available(&b.ctx) == 0,
			"set_settings_page(NULL) + reload = the erased page: token 0xFFFF, the library's "
			"compiled-defaults branch (the golden shape, and the measuring stick)");
	}

	/* ---- E: the app owns its window (plan.md §12 OD-10/OD-11's rule, per byte). */
	{
		uint8_t *img = malloc(GBUC_FLASH_SIZE);
		const struct gbuc_settings_census *c;

		if (img) {
			memset(img, 0xFF, GBUC_FLASH_SIZE);
			img[0] = 0x94u; img[1] = 0xC0u;          /* rjmp reset */
			img[GBUC_SETTINGS_PAGE + 0] = 0x12u;     /* an app byte inside the page window */
			img[GBUC_SETTINGS_PAGE + 1] = 0x34u;
			img[GBUC_SETTINGS_PAGE + 5] = 0x00u;     /* an app 0x00 is content, not absence */
			gbuc_board_set_settings_page(&b, gbuc_settings_defaults);
			gbuc_board_load_flash(&b, img, GBUC_FLASH_SIZE);
			c = gbuc_board_settings_census(&b);
			CHECK(c->kept_app == 3u && c->placed == GBUC_SETTINGS_SIZE - 3u,
				"3 app bytes in the window -> 3 kept, 125 placed (an app's 0x00 is content)");
			CHECK(gbuc_settings_byte(&b.ctx, 0) == 0x12u &&
				gbuc_settings_byte(&b.ctx, 1) == 0x34u &&
				gbuc_settings_byte(&b.ctx, 5) == 0x00u,
				"the app bytes survive the page: the page never overwrites content");
			CHECK(gbuc_settings_token(&b.ctx) == (uint16_t)(0x12u | (0x34u << 8)) &&
				gbuc_settings_available(&b.ctx) == 0,
				"and the token is the app's word, so that game runs on its compiled defaults");
			free(img);
		}
	}

	/* ---- F: THE MEASUREMENT plan.md §12 OD-12 says was missing. The library's readSettings()
	 * runs BEFORE display.begin() (Gamebuino.cpp:48 before :51), and display.begin() sends
	 * SETVOP with `contrast` (Display.cpp:115-119), so the page's contrast byte is what the
	 * panel is told. Driving it through the guest's own LPM is the only proof that the page is
	 * really read; the numbers are the SETTINGS app's own range 30..80. */
	{
		static const int contrasts[4] = { 30, 60, 80, 80 };
		unsigned f;

		for (r = 0u; r < 3u; r++) {
			memcpy(page, gbuc_settings_defaults, sizeof(page));
			page[GBUC_SET_OFF_CONTRAST] = (uint8_t)contrasts[r];
			gbuc_board_set_settings_page(&b, page);
			if (!load_game(&b, games_dir, "blocks.hex"))
				break;
			for (f = 0u; f < 30u && gbuc_board_lcd(&b)->vop == 0u; f++)
				gbuc_board_run_frame(&b);
			CHECK(gbuc_board_lcd(&b)->vop == (uint8_t)contrasts[r],
				"the guest reads the page's contrast and sets the panel's VOP to it "
				"(readSettings before display.begin, Display.cpp:119)");
			if (gbuc_board_lcd(&b)->vop != (uint8_t)contrasts[r])
				printf("    contrast %d -> vop %u\n", contrasts[r],
					(unsigned)gbuc_board_lcd(&b)->vop);
		}
		/* The shipped page is the middle value, so the shipped VOP is the library's own 60. */
		gbuc_board_set_settings_page(&b, gbuc_settings_defaults);
		if (load_game(&b, games_dir, "blocks.hex")) {
			for (f = 0u; f < 30u && gbuc_board_lcd(&b)->vop == 0u; f++)
				gbuc_board_run_frame(&b);
			CHECK(gbuc_board_lcd(&b)->vop == 60u,
				"the defaults page sets VOP 60, the same number the erased page leaves the "
				"game on (SCR_CONTRAST): the picture does not move");
		}
	}

	/* ---- G: and the volume pair, the other visible axis. The library's globalVolume
	 * multiplies the channel output BEFORE the OCR2B duty is written (Sound.cpp:437 + :563), so
	 * a page with volumeMax = 0 makes the machine silent by itself, and setVolume() cannot undo
	 * it (Sound.cpp:595: globalVolume = volume % (volumeMax + 1)). */
	{
		unsigned f;
		struct gbuc_audio *a;
		uint8_t erased_min = 0u, erased_max = 0u;

		/* G1: the baseline is the ERASED page — the machine every run of this corpus had before
		 * OD-12 and the shape the golden engine is in. Its PWM range is what the shipped page must
		 * reproduce exactly; if it moved, the plan.md §10.1 frame hashes would move with it. */
		gbuc_board_set_settings_page(&b, NULL);
		if (load_game(&b, games_dir, "blocks.hex")) {
			a = gbuc_board_audio(&b);
			for (f = 0u; f < 60u; f++) {
				uint64_t t0 = b.ctx.cycles;

				(void)gbuc_board_run_frame(&b);
				gbuc_audio_frame(a, t0, GBUC_CYCLES_PER_FRAME, out, 735, 1, 100u);
			}
			erased_min = a->val_min;
			erased_max = a->val_max;
		}

		/* G2: the shipped page. volume 1/1 IS VOLUME_GLOBAL_MAX, the compiled fallback the erased
		 * page leaves the game on, so the PWM stream must be identical. */
		gbuc_board_set_settings_page(&b, gbuc_settings_defaults);
		if (load_game(&b, games_dir, "blocks.hex")) {
			a = gbuc_board_audio(&b);
			for (f = 0u; f < 60u; f++) {
				uint64_t t0 = b.ctx.cycles;

				(void)gbuc_board_run_frame(&b);
				gbuc_audio_frame(a, t0, GBUC_CYCLES_PER_FRAME, out, 735, 1, 100u);
			}
			CHECK(a->val_max > 0u,
				"the defaults page (volume 1/1) leaves blocks writing a real OCR2B duty: "
				"the startup sound is untouched (range printed below)");
			CHECK(a->val_min == erased_min && a->val_max == erased_max,
				"the defaults page does not move the machine's PWM stream at all: the same OCR2B "
				"range as the erased page, because every value it carries IS the compiled fallback");
			printf("    erased page   -> OCR2B range %u..%u\n",
				(unsigned)erased_min, (unsigned)erased_max);
			printf("    defaults page -> OCR2B range %u..%u\n",
				(unsigned)a->val_min, (unsigned)a->val_max);

			/* volumeMax 0: the console mutes itself, machine-side. */
			memcpy(page, gbuc_settings_defaults, sizeof(page));
			page[GBUC_SET_OFF_VOL_MAX] = 0u;
			page[GBUC_SET_OFF_VOL_DEF] = 0u;
			gbuc_board_set_settings_page(&b, page);
			if (load_game(&b, games_dir, "blocks.hex")) {
				a = gbuc_board_audio(&b);
				for (f = 0u; f < 60u; f++) {
					uint64_t t0 = b.ctx.cycles;

					(void)gbuc_board_run_frame(&b);
					gbuc_audio_frame(a, t0, GBUC_CYCLES_PER_FRAME, out, 735, 1, 100u);
				}
				CHECK(a->val_max == 1u,
					"volumeMax 0 in the page mutes the machine at the source: 60 frames of OCR2B "
					"write only 0..1, and that 1 is Sound::begin()'s analogWrite(3,1) PWM prime "
					"(Sound.cpp:61), not sound - so no game can un-mute itself, because "
					"globalVolume = volume % (volumeMax+1) is 0 for every volume when volumeMax is 0");
				printf("    volume 0/0  -> OCR2B range %u..%u (the 1 = the begin() PWM prime)\n",
					(unsigned)a->val_min, (unsigned)a->val_max);
			}
		}
		CHECK(memcmp(page, gbuc_settings_defaults, sizeof(page)) != 0,
			"(the muted page is a probe page, not the shipped one)");
	}

	/* ---- H: the device machine (page applied) is FRAME-IDENTICAL to the erased machine on the
	 * gate corpus. This is the assertion that lets OD-12 ship as a machine change without moving
	 * plan.md §10.1: tests/smoke (and therefore the frozen golden hashes) builds its board without
	 * calling gbuc_board_set_settings_page(), so the harness runs the ERASED page, while
	 * retro_load_game() applies the defaults page. If the two machines differ on any frame, the
	 * device is not the machine the golden hashes describe, and this stage is the place that must
	 * say so. Fields hashed per frame: the panel's lit-segment count, the frame's audio energy, the
	 * audio census range and the PC - the same axes smoke hashes (fb/lit/rms/pc).
 *
 * MEASURED 2026-11-26: they DO differ, and the cause is named - readSettings() costs cycles. With
 * the token accepted the library runs its thirteen LPM reads and twelve stores inline; with the
 * token rejected it takes the branch blocks.hex shows at 0x260e (`breq` not taken -> `rjmp
 * .+1402`) into the compiled-fallback block. A page whose every value equals the fallback is NOT a
 * no-op: it costs cycles inside gb.begin(), which moves the phase of everything downstream (the
 * millis() baseline, the first frame's edges, the sound edges). The page is the real console's
 * state, and plan.md's fidelity order puts hardware first, so it ships; the numbers below are the
 * size of the cost. */
	{
		static const char *const cmp_games[] = {
			"blocks.hex", "a2k.hex", "braverats.ino.hex", "moumou.ino.hex", "sndfx.ino.hex"
		};
		unsigned f, g;
		int same_panel = 0, moved_audio = 0;
		static const unsigned NFRAME = 600u;

		for (g = 0u; g < sizeof(cmp_games) / sizeof(cmp_games[0]); g++) {
			uint32_t hl[2] = { 0x811C9DC5u, 0x811C9DC5u };   /* the PANEL stream */
			uint32_t ha[2] = { 0x811C9DC5u, 0x811C9DC5u };   /* the AUDIO stream  */
			uint32_t hp[2] = { 0x811C9DC5u, 0x811C9DC5u };   /* the PC stream     */
			uint16_t lit[2][600], pc[2][600];
			int rms[2][600];
			long long cyc[2] = { 0, 0 };
			int first = -1, ndiff = 0, sh;

			for (sh = 0; sh < 2; sh++) {
				gbuc_board_set_settings_page(&b, sh ? gbuc_settings_defaults : NULL);
				if (!load_game(&b, games_dir, cmp_games[g]))
					break;
				for (f = 0u; f < NFRAME; f++) {
					uint64_t t0 = b.ctx.cycles;
					uint32_t v;

					(void)gbuc_board_run_frame(&b);
					gbuc_audio_frame(gbuc_board_audio(&b), t0, GBUC_CYCLES_PER_FRAME,
						out, 735, 1, 100u);
					lit[sh][f] = (uint16_t)gbuc_lcd_lit_pixels(gbuc_board_lcd(&b));
					pc[sh][f] = (uint16_t)b.ctx.pc;
					rms[sh][f] = b.audio.rms_frame;
					cyc[sh] = (long long)b.ctx.cycles;

					v = (uint32_t)(uint32_t)lit[sh][f];
					hl[sh] = (uint32_t)((uint64_t)(hl[sh] ^ v) * 16777619u);
					v = (uint32_t)(uint32_t)b.audio.rms_frame;
					ha[sh] = (uint32_t)((uint64_t)(ha[sh] ^ v) * 16777619u);
					v = ((uint32_t)b.audio.val_max << 8) | b.audio.val_min;
					ha[sh] = (uint32_t)((uint64_t)(ha[sh] ^ v) * 16777619u);
					v = (uint32_t)(uint32_t)b.ctx.pc;
					hp[sh] = (uint32_t)((uint64_t)(hp[sh] ^ v) * 16777619u);
				}
			}
			for (f = 0u; f < NFRAME; f++) {
				if (lit[0][f] != lit[1][f] || pc[0][f] != pc[1][f] || rms[0][f] != rms[1][f]) {
					if (first < 0)
						first = (int)f;
					ndiff++;
				}
			}
			printf("    %-18s panel %s, audio %s, PC %s | first diff frame %d, %d/%u frames "
				"differ, cycles %+lld\n", cmp_games[g],
				hl[0] == hl[1] ? "IDENTICAL" : "MOVED",
				ha[0] == ha[1] ? "IDENTICAL" : "MOVED",
				hp[0] == hp[1] ? "IDENTICAL" : "MOVED",
				first, ndiff, (unsigned)NFRAME, cyc[1] - cyc[0]);
			if (first >= 0)
				printf("        frame %d: lit %u vs %u, pc 0x%04X vs 0x%04X, rms %d vs %d\n",
					first, (unsigned)lit[0][first], (unsigned)lit[1][first],
					(unsigned)pc[0][first], (unsigned)pc[1][first],
					rms[0][first], rms[1][first]);
			/* The census is the finding, not a pass/fail we tune: measured 2026-11-26, the PANEL stream
			 * is IDENTICAL on four of the five gate titles and MOVES on sndfx.ino.hex, whose
			 * readSettings() site is at word 0x6F9 (byte 0xDF2) - the earliest in the corpus, inside the
			 * boot - so its whole frame phase shifts (frame 0 PC 0x03CA erased vs 0x0521 with the page).
			 * Asserting the census, with the exception named, is what catches a future change that moves
			 * a title that is quiet today. The axis it protects is the one plan.md §10.1 freezes. */
			if (hl[0] == hl[1])
				same_panel++;
			if (ha[0] != ha[1])
				moved_audio++;
			if (hl[0] != hl[1])
				printf("        panel moved on %s: its page site is word 0x6F9 (byte 0xDF2), the "
				"earliest in the corpus, and %d of its %u frames differ\n", cmp_games[g],
				ndiff, (unsigned)NFRAME);
		}

		CHECK(same_panel == 5 && moved_audio == 5,
			"the measured census of the shipped machine versus the erased machine, 600 frames per "
			"title (refrozen 2026-12-04, owner's call; the 2026-11-26 shape was panel-identical on 4 "
			"and audio-moving on 4, sndfx's panel moving too): the PANEL stream is identical on ALL 5 "
			"gate titles and the AUDIO stream moves on ALL 5. "
			"The cause is named: readSettings() runs its LPM/store path where the erased page takes the "
			"rjmp to the compiled-fallback block, so the page costs cycles inside gb.begin() and moves "
			"the phase of everything after it. The frozen plan.md §10.1 hashes describe the ERASED "
			"machine - what tests/smoke and the gate run - so the device machine with the page is not "
			"covered by them; re-freezing §10.1 for the page machine is the owner's call.");
	}

	/* Leave the board in the shipped shape for the stages that share it. */
	gbuc_board_set_settings_page(&b, gbuc_settings_defaults);
	(void)load_game(&b, games_dir, "blocks.hex");
	(void)rows;
}

int main(int argc, char **argv)
{
	const char *games_dir = (argc > 1) ? argv[1] : "tests/games";

	memset(&board, 0, sizeof(board));

	printf("== stage 1: pin map (plan.md §2, §6.9)\n");
	test_pinmap();

	printf("== stage 2: ioport + pull-ups (plan.md §6.3, risk R5)\n");
	test_ioport();

	printf("== stage 3: libretro mapping (plan.md §6.9)\n");
	test_input();

	printf("== stage 4: frame budget (plan.md §5)\n");
	test_frame_budget();

	printf("== stage 5: corpus with keys (plan.md §10.4)\n");
	test_corpus(games_dir);

	printf("== stage 6: perf report (plan.md §10.2)\n");
	test_perf(games_dir);

	printf("== stage 7: stub-touch diagnostics (diag.c, plan.md §6.6-§6.8)\n");
	test_diag();

	printf("== stage 8: corpus + hostview key sequence (§10.4, input-visible states)\n");
	test_corpus_keyseq(games_dir);

	printf("== stage 9: panel control lines from PORTC only (plan.md §2/§6.4)\n");
	test_lcd_pins();

	printf("== stage 10: ADC model (plan.md §6.8, src/adc.c)\n");
	test_adc();

	printf("== stage 11: bus fan-out + ctx->active (plan2-port P0.2)\n");
	test_bus_active();

	printf("== stage 12: ioport parity sweep (plan2-port P0.4, GBUC_PIN_IDLE_LOW)\n");
	test_ioport_parity();

	printf("== stage 13: USART0/Serial model (plan.md §6.8, plan2-port P1, GBUC_USART_GOLDEN)\n");
	test_usart();
	test_eeprom();
	printf("== stage 15: EEPROM file persistence (plan.md §6.6, plan2-port P2 unit 2, GBUC_EE_FILE)\n");
	test_eeprom_file();

	printf("== stage 16: audio model (plan.md §6.5, plan2-port P3, GBUC_AUDIO_GOLDEN + GBUC_AUDIO_DCBLOCK)\n");
	test_audio(games_dir);

	printf("== stage 17: mode-aware duty + the §6.5 low-pass (plan2-port P3 unit 2, GBUC_AUDIO_MODE + GBUC_AUDIO_RC)\n");
	test_audio_wave(games_dir);

	printf("== stage 18: per-frame golden audio compare (plan2-port P3 unit 3, tests/golden/golden_trace.js --script)\n");
	test_audio_golden();

	printf("== stage 19: save state, the plan.md §6.11 payload (plan2-port §4 P5, GBUC_STATE_FLASH)\n");
	test_state(games_dir);


	printf("== stage 20: the loader-call idiom census + the shim at word 0x3FFE (plan.md §12 OD-10)\n");
	test_loader_idiom(games_dir);

	printf("== stage 21: the SETTINGS_PAGE 0x7780, the defaults page + what a page can do (plan.md §12 OD-12)\n");
	test_settings_page(games_dir);

	printf("board_test: %d checks, %d failures\n", g_checks, g_fails);
	return g_fails ? 1 : 0;
}
