/* GBUC — board implementation: pin map + ioport model + frame budget
 * (plan.md §6.3, §5, §2; risk R5)
 *
 * MIT — Gamebuino Classic (GBUC) libretro core, Copyright (c) 2026 Andrii Ivushkin.
 * See LICENSE (MIT), NOTICE and THIRD-PARTY.md.
 *
 * Derived work (plan.md §4, OD-1 Option A): the keypad -> (port, pin) map is
 * Myndale/Simbuino's Buttons.cs (MIT, Copyright (c) 2014-2015 Mark Feldman) and
 * the plan.md §2 pin map from the Gamebuino R2 schematics. The ioport rule
 * below is ours (plan.md §6.3), re-derived from the ATmega328P datasheet's
 * port description; no GPL source is involved (plan.md §4).
 */
#include "board.h"

#include "adc.h"
#include "bus.h"
#include "cpu.h"
#include "eeprom.h"
#include "log.h"
#include "spi.h"
#include "timer.h"

#include <stddef.h>
#include <string.h>

/* §F17 experiment (plan.md §12 OD-11 boundary): the state an app inherits from its loader.
 * A real console boots the loader first, and the app starts inside it: measured in golden, data
 * 0x081 (TCCR1B) reads 0x09 ALREADY AT FRAME 0 (`node tests/golden/golden_trace.js
 * tests/games/101STARS.HEX -1 -1 3 --peek=0x81` -> peek0x81=0x08000009), while our core, which
 * ships no bootloader and no loader, starts with 0x00 there.
 * 0 = shipped (cold boot, nothing inherited; the gate is measured with this).
 * 1 = seed the named bytes after every image load, using GBUC_SFR_SEED_PAIRS.
 * Experiment build line (host):  rm -rf build/obj && make -j8 OBJDIR=/tmp/seed OBJDIR=/tmp/seed/obj \
 *     EXTRA_CFLAGS='-DGBUC_INHERIT_SEED=1 -DGBUC_SFR_SEED_PAIRS=0x81u,9u' tests/probe_panelstream
 * (the pairs are (addr, value) pairs; wipe build/obj before AND after: flags do not trigger rebuilds). */
#ifndef GBUC_INHERIT_SEED
#define GBUC_INHERIT_SEED 0
#endif
#ifndef GBUC_SFR_SEED_PAIRS
#define GBUC_SFR_SEED_PAIRS
#endif

/* plan.md §2 pin map, ctx.h data addresses (I/O address + 0x20). Port index
 * space is input.h's GBUC_PORT_B/C/D. */
static const uint8_t addr_pin[3]  = { GBUC_IO_PINB, GBUC_IO_PINC, GBUC_IO_PIND };
static const uint8_t addr_ddr[3]  = { GBUC_IO_DDRB, GBUC_IO_DDRC, GBUC_IO_DDRD };
static const uint8_t addr_port[3] = { GBUC_IO_PORTB, GBUC_IO_PORTC, GBUC_IO_PORTD };

static int port_of_addr(unsigned addr)
{
	int p;

	for (p = 0; p < 3; p++) {
		if (addr == addr_pin[p] || addr == addr_ddr[p] || addr == addr_port[p]) {
			return p;
		}
	}
	return -1;
}

/* THE plan.md §6.3 RULE (risk R5), per bit:
 *
 *   DDR=1 (output)      -> PIN mirrors PORT. A pressed key never forces a level
 *                          into an output pin ("Never force a level into an
 *                          output pin", §6.3).
 *   DDR=0, PORT=1       -> internal pull-up, switch to GND: released = 1,
 *                          pressed = 0.
 *   DDR=0, PORT=0       -> input, pull-up off. The Gamebuino keypad is wired
 *                          for pull-ups, so a floating input is not a state a
 *                          real game polls; we model the released level as high
 *                          and a closed switch as 0, i.e. the §6.3 formula
 *                          PIN = DDR ? OUT : (PORT ? (pull && !key) : !key)
 *                          with pull modelled present. Documented simplification
 *                          of the (unused) floating case.
 *
 * plan2-port §3 P0.4 adds the second class of input bit and the knob that names it.
 * A port byte holds the seven keypad bits (input.c's gbuc_key_mask(): 0x03 / 0x08 /
 * 0xD4) and the IDLE bits. For a keypad bit both models agree (released 1, pressed 0:
 * Buttons.cs:44-84 writes 1 released / 0 pressed, which is the closed-switch rule).
 * For an idle bit the models differ, and GBUC_PIN_IDLE_LOW selects which one:
 *   0 (default, hardware): released -> 1, as above (plan.md §6.3's pull-up rule).
 *   1 (golden parity): released -> 0, which is upstream's zeroed register file -
 *     AtmelRegisters.cs starts every PINx at 0, Buttons.Reset() (Buttons.cs:33-42)
 *     sets only the seven key bits, and a PORT write mirrors only the output bits
 *     (AtmelRegisters.cs:41-42), so nothing ever writes an idle input.
 * The sweep that measures both is tests/board_test stage 12; the level axis is
 * flaws F3. See THIRD-PARTY.md.
 *
 * The switch mask (b->keys) is the closed-switch set from input.c; the result is
 * the PIN byte the game reads with IN, LDS, SBIC/SBIS. */
static uint8_t pin_compute(const struct gbuc_board *b, int port)
{
	uint8_t ddr = b->ctx.io[addr_ddr[port]];
	uint8_t out = b->ctx.io[addr_port[port]];
	uint8_t key = b->keys.pressed[port];
	uint8_t keymask = gbuc_key_mask(port);
	uint8_t pin = 0u;
	unsigned bit;

	for (bit = 0u; bit < 8u; bit++) {
		uint8_t m = (uint8_t)(1u << bit);

		if (ddr & m) {
			pin |= (uint8_t)(out & m);          /* output mode: PIN == PORT */
		} else if (key & m) {
			/* input + closed switch -> 0 (bit stays clear), both models */
		} else if (keymask & m) {
			pin |= m;                            /* released keypad bit -> high */
		} else if (!GBUC_PIN_IDLE_LOW) {
			pin |= m;   /* idle input: pull-up modelled present (default side) */
		}
	}
	return pin;
}

/* Recompute and publish one PIN byte.
 *
 * The store goes straight into ctx->io[] and NOT through gbuc_io_write(): the
 * bus hook for a PINx address is this model itself, and src/ctx.c documents
 * that a hook must not re-enter the bus with a veto (depth-1 fan-out). Direct
 * storage is also what makes the SBIC/SBIS path correct: src/cpu.c reads
 * ctx->io[] directly for those two opcodes, so io[PINx] must already carry the
 * computed level, not just the hook's return value. */
static uint8_t pin_publish(struct gbuc_board *b, int port)
{
	uint8_t v = pin_compute(b, port);

	b->pin_level[port] = v;
	b->ctx.io[addr_pin[port]] = v;
	return v;
}

/* PORTx / DDRx / PINx writes. Values are already stored by gbuc_io_write when
 * the hook runs (src/ctx.c, Simbuino's WriteRegister order), so recomputing
 * from io[] sees the guest's new setting. A guest write to PINx is deliberately
 * discarded: on the ATmega328P a PINx write only affects the pin-change interrupt
 * flag, the readable value is the computed pin level.
 *
 * This hook is a SUBSCRIBER, not a dispatcher (plan2-port P0.2): src/bus.c is a
 * chain per address now, so the panel (lcd.c's own PORTC hook), the SPI model
 * (spi.c's own PORTB hook, SPI.cs:32) and diag's counters each subscribe to the
 * port bytes they need. Upstream is the same shape: AtmelRegisters.cs:33 is the
 * PORT->PIN mirror's own subscription, next to SPI.cs:32 and LcdDevice.cs:110.
 * The mirror runs first here because board.c attaches first in models_attach(),
 * which reproduces upstream's order (PortRegister objects exist before the
 * device constructors run). */
static void iop_write(void *user, struct gbuc_ctx *ctx, unsigned addr,
	uint8_t oldv, uint8_t newv)
{
	struct gbuc_board *b = (struct gbuc_board *)user;
	int port = port_of_addr(addr);

	(void)ctx;
	(void)oldv;

	if (port < 0) {
		return;
	}
	(void)newv;
	pin_publish(b, port);
}

/* PINx reads: recompute, so a key press that happened after the last PORT/DDR
 * write is reflected immediately. */
static uint8_t pin_read(void *user, struct gbuc_ctx *ctx, unsigned addr,
	uint8_t cur)
{
	struct gbuc_board *b = (struct gbuc_board *)user;
	int port = port_of_addr(addr);

	(void)ctx;

	if (port < 0) {
		return cur;
	}
	return pin_publish(b, port);
}

/* The panel is a SPI subscriber: SPI.cs:68-69 broadcasts every SPE=1 SPDR write
 * to each OnReceivedByte listener, and LcdDevice is one of them. The adapter
 * exists because a subscriber callback carries the instance pointer (bus.h's
 * `user` rule, handoff §7.1) while gbuc_lcd_mosi() is typed for the panel. */
static void board_spi_lcd_sink(void *user, uint8_t byte)
{
	gbuc_lcd_mosi((struct gbuc_lcd *)user, byte);
}

/* The card is the second SPI subscriber (SdDevice.cs:34 `spi.OnReceivedByte +=`):
 * one MOSI byte goes to the panel AND to the card, and each device gates itself —
 * the panel on CE/RST/DC (plan.md §6.4), the card on PB2 CS (plan.md §6.7, sd.h). */
static void board_spi_sd_sink(void *user, uint8_t byte)
{
	gbuc_sd_mosi(user, byte);
}

/* Attach the ioport model to the three ports (9 write hooks, 3 read hooks), the
 * SPI model to SPDR (plan2-port P0.1) with the panel on its subscriber list, the
 * panel to the PORTC control-line chain entry (gbuc_lcd_attach, P0.2) and the
 * counters last. Order: after gbuc_ctx_init(), which clears the hook tables; it
 * is also the firing order (bus.h), and it matches upstream's subscription order
 * (AtmelContext's constructor builds the port mirrors, then devices subscribe).
 * The chain limit is GBUC_BUS_HOOKS = 4 per address and direction (bus.h); the
 * widest chain this board builds is 3 (PORTC, and PORTD since plan2-port §4 P3 unit 2
 * put the audio model's static-level hook next to the ioport mirror + diag's counter).
 * plan2-port §4 P1 adds the USART model
 * at UCSR0A (model read+write, diag counter: 2 per direction), UCSR0B (model write,
 * diag counter: 2) and UDR0 (the model alone — diag is fed by it, diag.h).
 *
 * plan2-port §4 P5 made this list PUBLIC (gbuc_board_hooks_attach): the hook chains are
 * pointers and pointers are never serialized (ctx.h's save-state note), so a state
 * restore must rebuild them WITHOUT resetting any model. Attaching a (hook, user) pair
 * already in the chain is a NO-OP (plan2-port P0.2, measured on every reset), so
 * calling it on a live machine is safe and is what retro_unserialize does.
 * models_attach() below is the from-scratch call: the panel + the sound stream get
 * their reset, then the same hook list runs. */
void gbuc_board_hooks_attach(struct gbuc_board *b)
{
	int p;

	if (b == NULL) {
		return;
	}
	gbuc_timer_init(&b->ctx);            /* CLKPR + the TCCR/TCNT1 invalidators */
	for (p = 0; p < 3; p++) {
		gbuc_bus_attach_write(&b->ctx, addr_pin[p], iop_write, b);
		gbuc_bus_attach_write(&b->ctx, addr_ddr[p], iop_write, b);
		gbuc_bus_attach_write(&b->ctx, addr_port[p], iop_write, b);
		gbuc_bus_attach_read(&b->ctx, addr_pin[p], pin_read, b);
	}
	gbuc_lcd_attach(&b->lcd, &b->ctx);   /* PC0/PC1/PC2 (plan.md §2, §6.4) */
	gbuc_spi_attach(&b->spi, &b->ctx, &b->diag);
	if (gbuc_spi_subscribe(&b->spi, board_spi_lcd_sink, &b->lcd) != 0) {
		LOGE("spi: the panel subscriber was refused — the subscriber list is full");
	}
	gbuc_sd_attach(&b->sd, &b->ctx, &b->spi, &b->diag);   /* PB2/DDRB (sd.h) */
	if (gbuc_spi_subscribe(&b->spi, board_spi_sd_sink, &b->sd) != 0) {
		LOGE("spi: the SD subscriber was refused — the subscriber list is full");
	}
	gbuc_adc_attach(&b->ctx, &b->diag);     /* §6.8: ADCSRA + ADCL/ADCH */
	gbuc_usart_attach(&b->usart, &b->ctx, &b->diag);   /* §6.8 + plan2-port P1:
	                                     * UCSR0A read+write, UCSR0B, UDR0 */
	gbuc_eeprom_attach(&b->eeprom, &b->ctx, &b->diag); /* §6.6 + plan2-port P2:
	                                     * EECR read+write (+ EEDR read at
	                                     * GBUC_EE_GOLDEN); diag is fed by it */
	gbuc_audio_attach(&b->audio, &b->ctx, &b->diag);  /* §6.5 + plan2-port §4 P3 units 1-2:
	                                     * the Timer2 group via gbuc_timer_attach_ocr2
	                                     * (TCCR2A/B, TCNT2, OCR2A/B — OCR2B is the one
	                                     * AudioPlayer.js:44 subscribes to) + DDRD/PORTD
	                                     * for §6.5's non-PWM static level */
	gbuc_diag_attach(&b->diag, &b->ctx);   /* counters, last in every chain */
	for (p = 0; p < 3; p++) {
		pin_publish(b, p);
	}
}

/* From scratch: reset the panel, the sound stream and the card session, then the hook
 * list. Called by gbuc_board_init()/gbuc_board_load_flash()/gbuc_board_reset(). */
static void models_attach(struct gbuc_board *b)
{
	gbuc_lcd_init(&b->lcd);
	gbuc_audio_reset(&b->audio);
	gbuc_sd_init(&b->sd);   /* plan2-port §4 P4b: from scratch only — a state restore
	                     * calls gbuc_board_hooks_attach() directly, and the card session
	                     * (command index, queued response, the open fd) is restored
	                     * from the blob, not reset here. */
	gbuc_board_hooks_attach(b);
}

void gbuc_board_init(struct gbuc_board *b)
{
	if (b == NULL) {
		return;
	}
	memset(b, 0, sizeof(*b));
	b->loader_shim = GBUC_LOADER_SHIM;   /* plan.md §12 OD-10 (memset zeroes it) */

	/* Startup breadcrumbs: src/log.c mirrors these to stderr flushed, so a device
	 * crash inside engine init names the stage that was running (see the TRACE
	 * macro comment in src/libretro.c). */
	LOGI("trace: gbuc_board_init: enter");

	/* Order matters: gbuc_ctx_init() memsets the machine, which clears the bus
	 * hook tables, so every model attaches after it (src/ctx.c §7.3 note). */
	gbuc_ctx_init(&b->ctx);
	LOGI("trace: gbuc_board_init: ctx_init done");
	gbuc_cpu_init();
	LOGI("trace: gbuc_board_init: cpu_init done (opcode table built)");
	gbuc_timer_init(&b->ctx);
	LOGI("trace: gbuc_board_init: timer_init done");
	models_attach(b);
	LOGI("trace: gbuc_board_init: models_attach done");
}

void gbuc_board_load_flash(struct gbuc_board *b, const uint8_t *image,
	uint32_t count)
{
	if (b == NULL) {
		return;
	}
	LOGI("trace: gbuc_board_load_flash: enter (%u bytes)", (unsigned)count);
	gbuc_ctx_load_flash(&b->ctx, image, count);   /* ends in gbuc_ctx_reset */
	if (b->loader_shim)                       /* GBUC_LOADER_SHIM, the build's policy */
		(void)gbuc_board_loader_shim(b);     /* plan.md §12 OD-10, per image */
	/* plan.md §12 OD-12: the settings-page policy, applied to every image for the same
	 * reason as the shim (probes and device must run one machine). An empty census is the
	 * erased page. gbuc_ctx_reset() does not touch flash[], so a later gbuc_board_reset()
	 * keeps the page exactly like a real console keeps it across a reboot. */
	memset(&b->settings_census, 0, sizeof(b->settings_census));
	b->settings_census.token = gbuc_settings_token(&b->ctx);
	if (b->settings_valid)
		(void)gbuc_settings_apply(&b->ctx, b->settings_page, &b->settings_census);
#if GBUC_INHERIT_SEED
	{   /* §F17: the loader-inherited state, applied to the register file after the image is loaded. */
		static const uint16_t seed[] = { GBUC_SFR_SEED_PAIRS };
		size_t si;
		for (si = 0; si + 1u < sizeof(seed) / sizeof(seed[0]); si += 2u)
			gbuc_mem_write(&b->ctx, seed[si], (uint8_t)seed[si + 1u]);
		LOGI("inherit seed: %u SFR byte(s) applied (GBUC_INHERIT_SEED=%d, plan.md §12 OD-11)",
		     (unsigned)(sizeof(seed) / sizeof(seed[0]) / 2u), (int)GBUC_INHERIT_SEED);
	}
#endif
	gbuc_timer_init(&b->ctx);                     /* hooks survive resets anyway */
	gbuc_keys_zero(&b->keys);
	models_attach(b);
	b->stall_logged = 0;
	LOGI("trace: gbuc_board_load_flash: done (pc=0x%X sp=0x%X)",
		(unsigned)b->ctx.pc, (unsigned)b->ctx.sp);
}

int gbuc_board_find_loader_call(const struct gbuc_board *b, uint16_t *at_byte)
{
	const uint16_t *f;
	uint32_t i;

	if (b == NULL)
		return 0;
	f = b->ctx.flash;
	for (i = 0; i + 2 < GBUC_FLASH_WORDS; i++) {
		/* ldi r30,0xFE = 0xEFEE, ldi r31,0x3F = 0xE3FF, icall = 0x9509:
		 * the library's `void (*func_ptr)(const char*) = (void*)0x3FFE;` shape.
		 * icall is 0x9509, NOT 0x9500 - measured 2026-11-28: the corpus bytes at the call
		 * site are `09 95` and avr-objdump -b binary -m avr5 decodes them as `icall`.
		 * The first version of this scan asked for 0x9500 and matched NOTHING, which is
		 * why no "this ROM calls the LOADER vector" line appeared in
		 * doc/device-logs/GBUC-2026-11-25-101stars-notitle-new-emu.txt; stage 20 below is
		 * the gate that catches a constant like that. */
		if (f[i] == 0xEFEEu && f[i + 1] == 0xE3FFu && f[i + 2] == 0x9509u) {
			if (at_byte)
				*at_byte = (uint16_t)(2u * i);
			return 1;
		}
	}
	return 0;
}

int gbuc_board_loader_shim(struct gbuc_board *b)
{
	if (b == NULL)
		return 0;
	if (b->ctx.flash[GBUC_LOADER_VECTOR] != 0xFFFFu)
		return 0;                      /* a loader image owns the vector: leave it be */
	b->ctx.flash[GBUC_LOADER_VECTOR] = 0x9508u;   /* ret = "no LOADER present" */
	return 1;
}

/* ------------------------------------------------- plan.md §12 OD-12: SETTINGS_PAGE */

void gbuc_board_set_settings_page(struct gbuc_board *b, const uint8_t *page)
{
	if (b == NULL)
		return;
	if (page == NULL) {
		b->settings_valid = 0;
		memset(b->settings_page, 0, sizeof(b->settings_page));
		return;   /* erased page: the next load leaves 0x7780..0x77FF as the image left it */
	}
	memcpy(b->settings_page, page, GBUC_SETTINGS_SIZE);
	b->settings_valid = 1;
}

const struct gbuc_settings_census *gbuc_board_settings_census(const struct gbuc_board *b)
{
	if (b == NULL)
		return NULL;
	return &b->settings_census;
}

int gbuc_board_find_settings_read(const struct gbuc_board *b, uint16_t *first_word)
{
	if (b == NULL)
		return 0;
	return gbuc_settings_find_read(&b->ctx, first_word);
}

void gbuc_board_reset(struct gbuc_board *b)
{
	if (b == NULL) {
		return;
	}
	gbuc_ctx_reset(&b->ctx);          /* keeps the hook tables (src/ctx.c) */
	gbuc_timer_init(&b->ctx);
	gbuc_keys_zero(&b->keys);
	/* The sound stream is frame state: a reset forgets the in-flight write window,
	 * the held level and the DC mean (plan2-port §4 P3). */
	gbuc_audio_reset(&b->audio);
	models_attach(b);
	b->stall_logged = 0;
	/* Counters (cycles_ran/frames_ran/slices_ran) are deliberately cumulative:
	 * they are the plan.md §10.2 perf numerator, not machine state, and a
	 * savestate restore / retro_reset must not make the perf report lie. */
}

void gbuc_board_set_keys(struct gbuc_board *b, const struct gbuc_keys *keys)
{
	int p;

	if (b == NULL || keys == NULL) {
		return;
	}
	b->keys = *keys;
	for (p = 0; p < 3; p++) {
		pin_publish(b, p);
	}
	LOGD("keys: B=%02X C=%02X D=%02X -> PINB=%02X PINC=%02X PIND=%02X",
		b->keys.pressed[GBUC_PORT_B], b->keys.pressed[GBUC_PORT_C],
		b->keys.pressed[GBUC_PORT_D],
		b->pin_level[GBUC_PORT_B], b->pin_level[GBUC_PORT_C],
		b->pin_level[GBUC_PORT_D]);
}

/* plan.md §5 frame loop.
 *
 *   budget = 266666;                       (no turbo in v1, turn #51 unspent)
 *   while (budget > 0) { n = min(budget, 4096); cpu_run(n); }
 *
 * src/cpu.c's step() returns 0 when an interrupt was serviced (cycles are
 * charged inside step()) and when the machine halted, so a slice can return
 * fewer cycles than asked; a slice that returns 0 ends the frame, which is the
 * "graceful handling of reset/halt loops" path of plan.md §9 M4: the core keeps
 * running, keeps producing video/audio frames and logs once.
 *
 * The drained cycle count is taken from ctx->cycles (the machine clock, the
 * authoritative counter: step() charges every instruction, interrupt latency and
 * timer event into it), because a slice overshoots by up to a few cycles when
 * the last instruction crosses the slice boundary. */
uint64_t gbuc_board_run_frame(struct gbuc_board *b)
{
	uint64_t frame_start;
	unsigned zero_streak = 0u;

	if (b == NULL) {
		return 0u;
	}
	frame_start = b->ctx.cycles;

	/* plan.md §5: exactly one frame's budget, sliced. The loop is driven by the
	 * machine clock, not by what gbuc_cpu_run() reports: src/cpu.c follows
	 * Simbuino's Step() convention (servicing an interrupt charges the 4-cycle
	 * latency into ctx->cycles inside step() and returns 0, and gbuc_cpu_run()
	 * breaks its loop there), so the returned count omits the latency it charged.
	 * T16 measured the consequence: with the Gamebuino's Timer1 tick every 281
	 * cycles and Timer0 overflow every 2048, a frame accumulated 270 594 cycles
	 * against a 266 666 budget - 1.4 % too fast, because ~950 latencies per frame
	 * were never subtracted. ctx->cycles is the only complete account.
	 *
	 * Only ctx->halted means halted (plan.md §9 M4), and a halted core keeps
	 * producing frames. See stalls. */
	while ((b->ctx.cycles - frame_start) < GBUC_CYCLES_PER_FRAME) {
		uint64_t remaining = GBUC_CYCLES_PER_FRAME - (b->ctx.cycles - frame_start);
		uint64_t slice = (remaining < GBUC_SLICE_CYCLES) ? remaining
		                                                 : GBUC_SLICE_CYCLES;
		uint64_t used = gbuc_cpu_run(&b->ctx, slice);

		if (used == 0u) {
			/* A slice can legitimately return 0 with a healthy machine: the
			 * slice ended on an interrupt vector. The next slice starts after it. */
			if (b->ctx.halted) {
				break;
			}
			if (++zero_streak > 4096u) {
				break;   /* spin guard: a machine making no progress at all */
			}
			continue;
		}
		zero_streak = 0u;
		b->slices_ran++;

		/* plan2-port §4 P2: an EEPROM write in flight is committed by the machine
		 * clock, not by EEPROM traffic - a guest that strobes EEPE and then runs an
		 * idle loop must still see the write land. Slice granularity is
		 * GBUC_SLICE_CYCLES = 4096 cycles = 256 us of the 3.3 ms window at 16 MHz
		 * (0.7 %), and it costs nothing when no write is in flight (the model's
		 * flush returns on the first test). */
		gbuc_eeprom_flush(&b->eeprom, &b->ctx);
	}

	gbuc_eeprom_flush(&b->eeprom, &b->ctx);   /* the frame end catches a halted CPU */

	b->frames_ran++;
	b->ctx.frames = b->frames_ran;
	b->cycles_ran += b->ctx.cycles - frame_start;

	if (b->ctx.halted) {
		b->stalls++;
		if (!b->stall_logged) {
			b->stall_logged = 1;
			LOGW("CPU halted after %llu frames: PC=0x%X opcode 0x%04X "
				"illegal_count=%d legality=%s — frames continue (plan.md §9 M4)",
				(unsigned long long)b->frames_ran, (unsigned)b->ctx.pc,
				(unsigned)b->ctx.illegal_opcode, b->ctx.illegal_count,
				b->ctx.illegal_tag ? "golden-throw" : "328p");
		}
	}
	LOGD("frame %llu: %llu AVR cycles (budget %u), PC=0x%X",
		(unsigned long long)b->frames_ran,
		(unsigned long long)(b->ctx.cycles - frame_start),
		GBUC_CYCLES_PER_FRAME, (unsigned)b->ctx.pc);

	return b->ctx.cycles - frame_start;
}

struct gbuc_ctx *gbuc_board_ctx(struct gbuc_board *b)
{
	return b ? &b->ctx : NULL;
}

uint8_t gbuc_board_pin_level(struct gbuc_board *b, int port)
{
	if (b == NULL || port < 0 || port > 2) {
		return 0u;
	}
	return b->pin_level[port];
}

uint64_t gbuc_board_cycles_ran(const struct gbuc_board *b)
{
	return b ? b->cycles_ran : 0u;
}

struct gbuc_lcd *gbuc_board_lcd(struct gbuc_board *b)
{
	return b ? &b->lcd : NULL;
}

struct gbuc_diag *gbuc_board_diag(struct gbuc_board *b)
{
	return b ? &b->diag : NULL;
}

struct gbuc_usart *gbuc_board_usart(struct gbuc_board *b)
{
	return b ? &b->usart : NULL;
}

struct gbuc_eeprom *gbuc_board_eeprom(struct gbuc_board *b)
{
	return b ? &b->eeprom : NULL;
}

struct gbuc_sd *gbuc_board_sd(struct gbuc_board *b)
{
	return b ? &b->sd : NULL;   /* plan2-port §4 P4b: the read-only card */
}

struct gbuc_audio *gbuc_board_audio(struct gbuc_board *b)
{
	return b ? &b->audio : NULL;
}

/* plan.md §6.4: paint the panel. The 1-bit stream is composed every libretro
 * frame, which is that section's wall-clock fallback for games that stream
 * custom data; the §6.4 temporal blend is the M2 unit. */
void gbuc_board_compose(struct gbuc_board *b, uint16_t *fb, int white)
{
	if (b == NULL) {
		return;
	}
	gbuc_lcd_compose(&b->lcd, fb, white);
}
