/* GBUC — CPU engine self-check test (plan.md §6.2, task T12)
 *
 * MIT — Gamebuino Classic (GBUC) libretro core, Copyright (c) 2026 Andrii Ivushkin.
 * See LICENSE (MIT), NOTICE and THIRD-PARTY.md.
 *
 * Not a derived work of Simbuino: the expectations here are the plan.md §6.2
 * conventions and the ATmega328P datasheet numbers, expressed as a host test.
 *
 * Usage: tests/cpu_test [games-dir]        (default: tests/games)
 *
 * stage 1  decode table: gbuc_cpu_init() idempotent; the §3 probe encodings
 *          decode to the right id, size and cycles.
 *          (plan2-port §3 P0.5: this stage is deliberately NOT knob-aware - it is
 *          the shipped model's table. A -DGBUC_LEGALITY_GOLDEN=1 build shows
 *          exactly 3 deltas in it, spm/sleep/xch, and stage 8 asserts the golden
 *          side of those rows.)
 * stage 2  the §10.4 corpus through the real engine: blocks.hex + a2k.hex load
 *          via the §6.1 loader, reset vector is the 2-word JMP (0x940C) to a
 *          target inside flash, 10000 steps with illegal_count == 0, cycles
 *          advancing, no halt.
 * stage 3  timer scheduler: 1 s horizon after reset, the prescaler table via
 *          a timer-0 run, and the timer-1 CTC millis tick firing at
 *          OCR1A == 280 (the Gamebuino 60 fps tick, plan.md §6.2).
 * stage 4  bus fan-out chain (plan2-port P0.2): order, read pipeline, detach, bound,
 *          duplicate attach.
 * stage 5  SP width + the data space above RAMEND (plan2-port §3 P0.3, flaws F4/F5):
 *          the reset SP, the non-atomic SPL/SPH pair, push/pop across RAMEND, the
 *          width mask arithmetic and the SPL high-bit preservation - all parameterized
 *          by GBUC_SP_MASK/GBUC_SPH_MASK and GBUC_SRAM_WRAP, so it gates the default,
 *          -DGBUC_SP_11BIT, -DGBUC_SP_16BIT and -DGBUC_SRAM_WRAP=1 builds.
 * stage 6  register file vs the SFR window (the a2k Y-aliases-PORTC finding).
 * stage 7  illegal-opcode path: BREAK (0x9598) halts once with
 *          illegal_opcode/illegal_count and step() returns 0 afterwards.
 * stage 8  opcode legality, both sides of the axis (plan2-port §3 P0.5, handoff §4):
 *          the 14 live upstream throws, the delta rows the GBUC_LEGALITY_GOLDEN map
 *          applies (SLEEP/SPM become the golden crash path, XCH executes upstream's
 *          body), the halt tag, and — when built with GBUC_EXEC_CENSUS=1 — the
 *          per-family execution census of the corpus words on that axis.
 * stage 9  interrupt re-arm + queue gate (plan2-port §3 P0.7): the port of
 *          AtmelContext.UpdateInterruptFlags() (AtmelContext.cs:118-141), its call
 *          sites (SPI.cs:58, :73 and Step()'s post-vector call, AtmelProcessor.cs:132)
 *          and the queue gate knob GBUC_IRQ_QUEUE (AtmelProcessor.cs:130). The bar
 *          plan2 §3 P0.7 sets — "SPIF + SPIE + SREG.I -> vector at the next step,
 *          SPIE off -> no vector" — is asserted on BOTH knob values, and the cases
 *          where the two sides differ are asserted knob-aware.
 * stage 10 the flag registers as the GUEST writes them (flaws F13): write-1-to-
 *          clear on TIFR0/1/2, PCIFR, EIFR, ADCSRA.ADIF; hardware-only SPSR.SPIF/
 *          WCOL; every other bit takes the written byte — measured through OUT, SBI,
 *          CBI and STS, and on the interrupt the rule protects (TOV2 + TOIE2 ->
 *          __vector_9, once, never armed by a guest write).
 *
 * stage 11 the step batch (plan.md §12 OD-9 (b) / plan2-port §2 D30): the knob's shape, the
 *          n = 1 parity (batched path == per-instruction path on the same program and
 *          budget), the exact frame-slice budget (overshoot <= 3 at every n, with the
 *          table's 4-cycle maximum pinned as the cap's divisor), the batch's early ends
 *          observed through an armed vector (a hook-attached PORTC write and an SREG write
 *          end the batch, so the vector is taken AT that instruction), and - on the census
 *          build - that the timer+interrupt pair runs once per batch.
 *
 * NOT in this test: frame hashes / smoke (plan.md §10.1) — that is M1-c and
 * tests/run-tests.sh stage 4 stays SKIP until then.
 *
 * Exit code: 0 = all good, 1 = any failure.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../src/cpu.h"
#include "../src/ctx.h"
#include "../src/timer.h"
#include "../src/ihex.h"
#include "../src/bus.h"
#include "../src/spi.h"

static int g_fails;
static int g_checks;

#define CHECK(cond, msg) do {                                                   \
	g_checks++;                                                                \
	if (!(cond)) {                                                             \
		g_fails++;                                                          \
		printf("  FAIL: %s (%s:%d)\n", (msg), __FILE__, __LINE__);        \
	}                                                                        \
} while (0)

#define GBUC_GAME_BYTES GBUC_FLASH_SIZE

/* --------------------------------- stage 1: decode table spot checks */
static void test_table(void)
{
	static const struct {
		uint16_t w;
		uint8_t id;
		uint8_t size;
		uint8_t cycles;
		const char *name;
	} spots[] = {
		{ 0x0000, GBUC_OP_NOP,    1, 1, "nop" },
		{ 0x0C94, GBUC_OP_ADD,    1, 1, "add r20,r22" },
		{ 0x1F45, GBUC_OP_ADC,    1, 1, "adc r20,r21" },
		{ 0xE080, GBUC_OP_LDI,    1, 1, "ldi r24" },
		{ 0x0100, GBUC_OP_MOVW,   1, 1, "movw" },
		{ 0x9540, GBUC_OP_COM,    1, 1, "com r20" },
		{ 0x9541, GBUC_OP_NEG,    1, 1, "neg r20" },
		{ 0x9542, GBUC_OP_SWAP,   1, 1, "swap r20" },
		{ 0x9543, GBUC_OP_INC,    1, 1, "inc r20" },
		{ 0x9545, GBUC_OP_ASR,    1, 1, "asr r20" },
		{ 0x9546, GBUC_OP_LSR,    1, 1, "lsr r20" },
		{ 0x9547, GBUC_OP_ROR,    1, 1, "ror r20" },
		{ 0x954A, GBUC_OP_DEC,    1, 1, "dec r20" },
		{ 0x2344, GBUC_OP_AND,    1, 1, "tst r20 = and r20,r20" },
		{ 0x2744, GBUC_OP_EOR,    1, 1, "clr r20 = eor r20,r20" },
		{ 0x9180, GBUC_OP_LDS,    2, 2, "lds r24,k" },
		{ 0x9240, GBUC_OP_STS,    2, 2, "sts k,r20" },
		{ 0x95C8, GBUC_OP_LPM,    1, 3, "lpm" },
		{ 0x914D, GBUC_OP_LDR,    1, 2, "ld r20,X+" },
		{ 0x8140, GBUC_OP_LDR,    1, 2, "ld r20,Z" },
		{ 0x8349, GBUC_OP_STR,    1, 2, "st Y+,r20" },
		{ 0x814D, GBUC_OP_LDR,    1, 2, "ldd r20,Y+5" },
		{ 0xB584, GBUC_OP_IN,     1, 1, "in r24,0x24" },
		{ 0xBD44, GBUC_OP_OUT,    1, 1, "out 0x24,r20" },
		{ 0xB78D, GBUC_OP_IN,     1, 1, "in r24,0x3D (SPL)" },
		{ 0x95E8, GBUC_OP_SPM,    1, 2, "spm" },
		{ 0x9601, GBUC_OP_ADIW,   1, 2, "adiw r24,1" },
		{ 0x9701, GBUC_OP_SBIW,   1, 2, "sbiw r24,1" },
		{ 0x9F45, GBUC_OP_MUL,    1, 2, "mul r20,r21" },
		{ 0x0245, GBUC_OP_MULS,   1, 2, "muls r20,r21" },
		{ 0x0345, GBUC_OP_MULSU,  1, 2, "mulsu r20,r21" },
		{ 0x93FF, GBUC_OP_PUSH,   1, 2, "push r31" },
		{ 0x91FF, GBUC_OP_POP,    1, 2, "pop r31" },
		{ 0xC000, GBUC_OP_RJMP,   1, 2, "rjmp" },
		{ 0xD000, GBUC_OP_RCALL,  1, 3, "rcall" },
		{ 0xF001, GBUC_OP_BRBS,   1, 2, "breq (table carries the taken cost)" },
		{ 0xF401, GBUC_OP_BRBC,   1, 2, "brne (table carries the taken cost)" },
		{ 0x940E, GBUC_OP_CALL,   2, 4, "call" },
		{ 0x940C, GBUC_OP_JMP,    2, 3, "jmp" },
		{ 0x9409, GBUC_OP_IJMP,   1, 2, "ijmp" },
		{ 0x9509, GBUC_OP_ICALL,  1, 3, "icall" },
		{ 0x9508, GBUC_OP_RET,    1, 4, "ret" },
		{ 0x9518, GBUC_OP_RETI,   1, 4, "reti" },
		{ 0x9588, GBUC_OP_SLEEP,  1, 1, "sleep" },
		{ 0x95A8, GBUC_OP_WDR,    1, 1, "wdr" },
		/* handoff §4 legality: decoded by binutils, not a 328P instruction */
		{ 0x95F8, GBUC_OP_ILLEGAL, 1, 1, "spm Z+" },
		{ 0x9598, GBUC_OP_ILLEGAL, 1, 1, "break" },
		{ 0x940B, GBUC_OP_ILLEGAL, 2, 1, "des (2-word)" },
		{ 0x0308, GBUC_OP_ILLEGAL, 1, 1, "fmul" },
		{ 0x9146, GBUC_OP_ILLEGAL, 1, 3, "elpm r20,Z" },
		{ 0x9204, GBUC_OP_ILLEGAL, 1, 1, "xch Z,r0" },
	};
	size_t i;

	gbuc_cpu_init();
	gbuc_cpu_init();                        /* idempotent: second call no-ops */

	for (i = 0; i < sizeof(spots) / sizeof(spots[0]); i++) {
		uint8_t id = 0, size = 0, cycles = 0;
		int ok = gbuc_cpu_table_get(spots[i].w, &id, &size, &cycles);

		CHECK(ok, spots[i].name);
		if (!ok)
			continue;
		if (id != spots[i].id || size != spots[i].size ||
		    cycles != spots[i].cycles) {
			g_fails++;
			g_checks++;
			printf("  FAIL: %s (w=0x%04X: id %u/%u size %u/%u cyc %u/%u)\n",
			       spots[i].name, spots[i].w,
			       id, spots[i].id, size, spots[i].size,
			       cycles, spots[i].cycles);
		} else {
			g_checks++;
		}
	}
	printf("  ok: %zu decode spots + init idempotence\n",
	       sizeof(spots) / sizeof(spots[0]));
}

/* --------------------------------------- stage 2: corpus through the engine */
static void test_corpus(const char *games_dir)
{
	static const char *games[] = { "blocks.hex", "a2k.hex" };
	static struct gbuc_ctx ctx;
	size_t g;

	if (!games_dir)
		games_dir = "tests/games";

	for (g = 0; g < sizeof(games) / sizeof(games[0]); g++) {
		char path[512];
		FILE *f;
		long flen;
		size_t got;
		uint8_t *bytes, *image = malloc(GBUC_GAME_BYTES);
		struct ihex_stats st;
		int i;

		snprintf(path, sizeof(path), "%s/%s", games_dir, games[g]);
		f = fopen(path, "rb");
		CHECK(image != NULL, "malloc flash image");
		if (!f) {
			printf("  SKIP: %s not present (%s)\n", games[g], path);
			free(image);
			continue;
		}
		/* The .hex TEXT can exceed the flash image (bootloader records at
		 * the tail); size the text buffer to the FILE like ihex_test
		 * does. Text and image stay separate: ihex_load 0xFF-fills the
		 * destination before parsing, so text == destination eats
		 * itself. */
		fseek(f, 0, SEEK_END);
		flen = ftell(f);
		fseek(f, 0, SEEK_SET);
		bytes = malloc((size_t)flen + 1u);
		CHECK(bytes != NULL, "malloc .hex text");
		if (!bytes) {
			fclose(f);
			free(image);
			continue;
		}
		got = fread(bytes, 1, (size_t)flen, f);
		fclose(f);
		bytes[got] = '\0';

		gbuc_ctx_init(&ctx);
		CHECK(ihex_load((const char *)bytes, got, image, GBUC_GAME_BYTES,
		                &st) == 0,
		      games[g]);
		gbuc_ctx_load_flash(&ctx, image, GBUC_GAME_BYTES);
		free(bytes);

		/* reset vector: the 2-word JMP (handoff §11: corpus games start
		 * with "0C 94"); target lands inside the 16 K word flash. */
		{
			uint8_t jid = 0, jsize = 0, jcy = 0;

			CHECK(ctx.flash[0] == 0x940Cu, "reset vector is JMP");
			CHECK(gbuc_cpu_table_get(0x940C, &jid, &jsize, &jcy) &&
			      jsize == 2, "JMP is 2 words");
			CHECK(ctx.flash[1] < GBUC_FLASH_WORDS,
			      "vector target in flash");
		}

		for (i = 0; i < 10000; i++) {
			int c = gbuc_cpu_step(&ctx);

			if (c <= 0)
				break;
		}
		CHECK(!ctx.halted, "10000 steps without a halt");
		CHECK(ctx.illegal_count == 0, "10000 steps without an illegal");
		CHECK(ctx.cycles >= 10000u, "cycles advanced past 10000");
		CHECK(ctx.pc < GBUC_FLASH_WORDS, "PC stayed inside flash");
		printf("  ok: %s: 10000 steps, PC=%04X, cycles=%llu, illegal=%u\n",
		       games[g], ctx.pc, (unsigned long long)ctx.cycles,
		       ctx.illegal_count);
		free(image);
	}
}

/* ----------------------------------------------- stage 3: timer scheduler */
static void test_timers(void)
{
	static struct gbuc_ctx ctx;

	gbuc_ctx_init(&ctx);
	gbuc_ctx_reset(&ctx);
	gbuc_timer_init(&ctx);
	CHECK(ctx.next_timer_event == GBUC_CLOCK_HZ,
	      "reset: 1 s minimum horizon (16 M cycles)");

	/* flash is zeroed = a NOP slide; step through real cycles with the
	 * timer-1 CTC millis tick armed: TCCR1B = 0x09 (WGM12 + prescale 1),
	 * OCR1A = 280 (the Gamebuino 60 fps tick, plan.md §6.2). */
	gbuc_io_write(&ctx, GBUC_IO_TCCR1A, 0x00);
	gbuc_io_write(&ctx, GBUC_IO_TCCR1B, 0x09);
	gbuc_io_write(&ctx, GBUC_IO_OCR1AL, 0x18);      /* 280 = 0x0118 */
	gbuc_io_write(&ctx, GBUC_IO_OCR1AH, 0x01);
	gbuc_io_write(&ctx, GBUC_IO_TCNT1L, 0x00);
	gbuc_io_write(&ctx, GBUC_IO_TCNT1H, 0x00);
	gbuc_timer_invalidate(&ctx);

	gbuc_cpu_run(&ctx, 400);

	CHECK(ctx.t1_ocf == 1, "timer-1 CTC millis tick fired at OCR1A == 280");
	CHECK((ctx.io[GBUC_IO_TIFR1] & 0x02u) != 0,
	      "TIFR1 OCF1A bit set by the millis tick");
	printf("  ok: OCR1A=280 CTC fired after %llu cycles\n",
	       (unsigned long long)ctx.cycles);

	/* prescaler table via timer 0: select = 3 -> prescale 64. Upstream's
	 * horizon is the 0x100 overflow (a kept quirk: timer 0 ticks lazily,
	 * once per 64*256 = 16384 cycles, in a 256-count chunk), so the run
	 * goes past the horizon and the chunk lands: TCNT0 wraps to 0 and the
	 * overflow flags fire. */
	gbuc_ctx_reset(&ctx);
	gbuc_timer_init(&ctx);
	gbuc_io_write(&ctx, GBUC_IO_TCCR0B, 0x03);
	gbuc_io_write(&ctx, GBUC_IO_TCNT0, 0x00);
	gbuc_timer_invalidate(&ctx);
	gbuc_cpu_run(&ctx, 16500);
	CHECK(ctx.t0_ocf == 1, "prescale 64: 16384 cycles fire the overflow tick");
	CHECK(ctx.io[GBUC_IO_TCNT0] == 0, "TCNT0 wrapped modulo 0x100");
	CHECK(ctx.next_timer_event > ctx.cycles, "horizon re-armed ahead");
	printf("  ok: prescale 64 -> TCNT0=%u after the overflow tick\n",
	       ctx.io[GBUC_IO_TCNT0]);
}

/* ------------------------------------------- stage 4: illegal opcode path */
/* Gate for the register-file / I/O-window partitioning (src/ctx.h): r26..r31 are the
 * X, Y and Z pointers, and on the ATmega328P they live in data 0x00..0x1F while the
 * ports live in 0x20..0x5F (PORTC = data 0x28 = I/O 0x08 + 0x20, iom328p.h). A union
 * over io[] for regfile put r28 on PORTC; a2k.hex then painted its frame buffer
 * addresses onto the panel's RST/CE/DC lines and nothing drew. Words assembled by
 * avr-as -mmcu=atmega328p (tools/enc/probes/union-collision.s, binutils as the
 * encoding oracle). */
static int g_reg_portc_writes;

static void note_portc_write(void *user, struct gbuc_ctx *c, unsigned addr,
	uint8_t oldv, uint8_t newv)
{
	(void)user; (void)c; (void)addr; (void)oldv; (void)newv;
	g_reg_portc_writes++;
}

/* ============================ plan2-port P0.2: the bus fan-out chain ======
 * Upstream's ObservableRegister keeps event LISTS (MemoryMappedRegister.cs:71-72),
 * so one register has several listeners: the PORT->PIN mirror (AtmelRegisters.cs:33)
 * sits next to SPI's clock listener (SPI.cs:32) and LcdDevice's reset-port listener
 * (LcdDevice.cs:110) on the same address. These checks pin the C chain's contract:
 * firing order, one (old,new) pair per listener, the read pipeline (`ref int val`),
 * detach by user pointer, and the bound with its census counter.
 */

#define CHAIN_USER_A ((void *)"A")
#define CHAIN_USER_B ((void *)"B")
#define CHAIN_USER_C ((void *)"C")
#define CHAIN_USER_D ((void *)"D")
#define CHAIN_USER_E ((void *)"E")
#define CHAIN_USER_Z ((void *)"Z")

static char g_chain_order[32];
static unsigned g_chain_len;
static uint8_t g_chain_old[4], g_chain_new[4];
static unsigned g_chain_n;

#define CHAIN_HIT(c) do { \
	if (g_chain_len < sizeof(g_chain_order) - 1u) { \
		g_chain_order[g_chain_len] = (c); \
		g_chain_order[g_chain_len + 1u] = '\0'; \
	} \
	g_chain_len++; \
} while (0)

static void w_a(void *u, struct gbuc_ctx *c, unsigned a, uint8_t o, uint8_t n)
{
	(void)u; (void)c; (void)a;
	g_chain_old[g_chain_n] = o; g_chain_new[g_chain_n] = n; g_chain_n++;
	CHAIN_HIT('A');
}
static void w_b(void *u, struct gbuc_ctx *c, unsigned a, uint8_t o, uint8_t n)
{
	(void)u; (void)c; (void)a; (void)o; (void)n;
	CHAIN_HIT('B');
}
static void w_c(void *u, struct gbuc_ctx *c, unsigned a, uint8_t o, uint8_t n)
{
	(void)u; (void)c; (void)a; (void)o; (void)n;
	CHAIN_HIT('C');
}
static void w_d(void *u, struct gbuc_ctx *c, unsigned a, uint8_t o, uint8_t n)
{
	(void)u; (void)c; (void)a; (void)o; (void)n;
	CHAIN_HIT('D');
}
static void w_e(void *u, struct gbuc_ctx *c, unsigned a, uint8_t o, uint8_t n)
{
	(void)u; (void)c; (void)a; (void)o; (void)n;
	CHAIN_HIT('E');
}

/* The read chain is upstream's `ref int val` pipeline: each listener sees the
 * value the previous one left and may replace it; the last one's answer is the
 * reader's. */
static uint8_t r_a(void *u, struct gbuc_ctx *c, unsigned a, uint8_t cur)
{
	(void)u; (void)c; (void)a;
	CHAIN_HIT('a');
	return (uint8_t)(cur + 1u);
}
static uint8_t r_b(void *u, struct gbuc_ctx *c, unsigned a, uint8_t cur)
{
	(void)u; (void)c; (void)a;
	CHAIN_HIT('b');
	return (uint8_t)(cur * 2u);
}
static uint8_t r_c(void *u, struct gbuc_ctx *c, unsigned a, uint8_t cur)
{
	(void)u; (void)c; (void)a;
	CHAIN_HIT('c');
	return (uint8_t)(cur | 0x80u);
}

static void test_bus_chain(void)
{
	static struct gbuc_ctx ctx;
	const unsigned addr = GBUC_IO_PORTC;

	gbuc_ctx_init(&ctx);

	/* 1. Three write listeners: attach order is firing order, and every listener
	 *    gets the same (old, new) pair - upstream's multicast shape. */
	gbuc_bus_attach_write(&ctx, addr, w_a, CHAIN_USER_A);
	gbuc_bus_attach_write(&ctx, addr, w_b, CHAIN_USER_B);
	gbuc_bus_attach_write(&ctx, addr, w_c, CHAIN_USER_C);
	g_chain_len = 0u; g_chain_n = 0u; g_chain_order[0] = '\0';
	gbuc_io_write(&ctx, (uint8_t)addr, 0x2Au);
	CHECK(g_chain_len == 3u, "all three write listeners fired for one write");
	CHECK(strcmp(g_chain_order, "ABC") == 0, "firing order == attach order");
	CHECK(g_chain_n == 1u && g_chain_old[0] == 0u && g_chain_new[0] == 0x2Au,
	      "each listener sees the same (old, new) pair");
	CHECK(ctx.io[addr] == 0x2Au, "the chain never replaces the stored byte");

	/* 2. The read pipeline. io == 0x2A: a: +1 = 2B, b: x2 = 56, c: |0x80 = D6. */
	gbuc_bus_attach_read(&ctx, addr, r_a, CHAIN_USER_A);
	gbuc_bus_attach_read(&ctx, addr, r_b, CHAIN_USER_B);
	gbuc_bus_attach_read(&ctx, addr, r_c, CHAIN_USER_C);
	g_chain_len = 0u; g_chain_order[0] = '\0';
	CHECK(gbuc_io_read(&ctx, (uint8_t)addr) == 0xD6u,
	      "the read chain pipelines the value, last listener wins");
	CHECK(strcmp(g_chain_order, "abc") == 0, "read listeners run in attach order");
	CHECK(ctx.io[addr] == 0x2Au, "a read hook does not store anything");

	/* 3. Detach by user pointer: the survivors keep their relative order. */
	CHECK(gbuc_bus_detach_write(&ctx, addr, CHAIN_USER_B) == 1,
	      "detach removes the listener that carries this user pointer");
	g_chain_len = 0u; g_chain_order[0] = '\0';
	gbuc_io_write(&ctx, (uint8_t)addr, 0x3Cu);
	CHECK(strcmp(g_chain_order, "AC") == 0, "survivors keep their order after a detach");
	CHECK(gbuc_bus_detach_write(&ctx, addr, CHAIN_USER_Z) == 0,
	      "detaching a user with no slot there removes nothing");

	/* 4. The bound + its census: 4 slots, the 5th is refused, never silent. */
	gbuc_ctx_init(&ctx);
	gbuc_bus_attach_write(&ctx, addr, w_a, CHAIN_USER_A);
	gbuc_bus_attach_write(&ctx, addr, w_b, CHAIN_USER_B);
	gbuc_bus_attach_write(&ctx, addr, w_c, CHAIN_USER_C);
	gbuc_bus_attach_write(&ctx, addr, w_d, CHAIN_USER_D);
	gbuc_bus_attach_write(&ctx, addr, w_e, CHAIN_USER_E);
	CHECK(ctx.bus_w_max == GBUC_BUS_HOOKS, "the chain is capped at GBUC_BUS_HOOKS");
	CHECK(ctx.bus_attach_refused == 1u, "the 5th write listener is refused and counted");
	g_chain_len = 0u; g_chain_order[0] = '\0';
	gbuc_io_write(&ctx, (uint8_t)addr, 0x01u);
	CHECK(strcmp(g_chain_order, "ABCD") == 0, "a full chain fires its 4 listeners");

	/* 5. A duplicate (fn, user) attach is a NO-OP, not a refusal: a model that
	 *    re-subscribes on a reset (board.c re-runs gbuc_timer_init) must not eat a
	 *    chain slot twice, and it must not fire twice. Upstream's `+=` on the same
	 *    handler fires twice; our one attach call means one subscription. */
	gbuc_bus_attach_write(&ctx, addr, w_a, CHAIN_USER_A);
	CHECK(ctx.bus_attach_refused == 1u, "a duplicate attach spends no chain slot");
	g_chain_len = 0u; g_chain_order[0] = '\0';
	gbuc_io_write(&ctx, (uint8_t)addr, 0x02u);
	CHECK(g_chain_len == 4u, "the duplicate fires once, not twice");
	CHECK(ctx.bus_w_max == GBUC_BUS_HOOKS, "and the width census is unchanged by it");

	/* 6. Outside the I/O window: no observable register (as in Simbuino), and
	 *    attach(fn == NULL) is the documented clear. */
	gbuc_bus_attach_write(&ctx, 0x100u, w_a, CHAIN_USER_A);
	gbuc_bus_attach_read(&ctx, 0x100u, r_a, CHAIN_USER_A);
	CHECK(ctx.bus_attach_refused == 1u, "attaching outside 0x00..0xFF is ignored");
	gbuc_bus_attach_write(&ctx, addr, NULL, CHAIN_USER_A);
	g_chain_len = 0u; g_chain_order[0] = '\0';
	gbuc_io_write(&ctx, (uint8_t)addr, 0x03u);
	CHECK(strcmp(g_chain_order, "BCD") == 0, "attach(fn == NULL) clears that listener");

	printf("  ok: bus chain order/pipeline/detach/bound green (plan2-port P0.2)\n");
}

/* --------------------------------- stage 5: SP width + the data space above RAMEND
 *
 * plan2-port §3 P0.3 (flaws F4 + F5). Every expectation is parameterized by the modelled
 * width (GBUC_SP_MASK / GBUC_SPH_MASK) and by GBUC_SRAM_WRAP, so the same stage is the
 * unit gate for all four variants:
 *   default              12-bit SP (SPH = SP11..SP8), unwired above RAMEND
 *   -DGBUC_SP_11BIT      the datasheet Register Summary width (SPH = SP10..SP8, note 5)
 *   -DGBUC_SP_16BIT      golden's unmasked register pair
 *   -DGBUC_SRAM_WRAP=1   the old 2 KB mirror above RAMEND
 * Numbers per variant on the corpus: plan.md §13 / progress.txt.
 */
#ifndef GBUC_SRAM_WRAP
#define GBUC_SRAM_WRAP 0
#endif

static void test_sp_width(void)
{
	static struct gbuc_ctx ctx;
	/* avr-as -mmcu=atmega328p + avr-objdump -D -m avr5 (tools/enc), as flash words:
	 *   e384 e099 8dbf 9ebf 8f93 8f91 8f91 8f91 */
	static const uint16_t words[] = {
		0xE384, /* ldi r24, 0x34 */
		0xE099, /* ldi r25, 0x09 */
		0xBF8D, /* out 0x3D, r24 : SPL  (data 0x5D) */
		0xBF9E, /* out 0x3E, r25 : SPH  (data 0x5E) */
		0x938F, /* push r24 */
		0x918F, /* pop r24  : SP back to the written value */
		0x918F, /* pop r24  : the F1 shape - a return address popped from above RAMEND */
		0x918F  /* pop r24  : at SP == GBUC_SP_MASK, the mask arithmetic wraps */
	};
	const uint32_t sp_reset = GBUC_SP_RESET & GBUC_SP_MASK;
	uint32_t exp, addr;
	unsigned i, all_zero = 1u;

	gbuc_ctx_init(&ctx);
	for (i = 0u; i < sizeof(words) / sizeof(words[0]); i++)
		ctx.flash[i] = words[i];

	/* 1. Reset: SP = RAMEND as the modelled width can express it (datasheet §6.5
	 *    "Initial Stack Pointer value equals the last address of the internal SRAM",
	 *    SRAM top 0x08FF per §7.3 fig. 7-3). An 11-bit mask cannot hold 0x08FF. */
	CHECK(ctx.sp == sp_reset, "reset SP = RAMEND truncated to the modelled width");
	CHECK(ctx.io[GBUC_SPL] == (uint8_t)(ctx.sp & 0xFFu) &&
	      ctx.io[GBUC_SPH] == (uint8_t)((ctx.sp >> 8) & GBUC_SPH_MASK),
	      "SPL/SPH are mirrors of the single SP value");
	CHECK(gbuc_mem_read(&ctx, GBUC_SPL) == (uint8_t)(ctx.sp & 0xFFu),
	      "LDS/STS of SPL answer the low byte of SP");
#if GBUC_SP_MASK == 0x7FFu
	CHECK(ctx.sp == 0x0FFu,
	      "GBUC_SP_11BIT cannot hold RAMEND: SP = 0x0FF, the top of the EXTENDED I/O window (F4)");
#endif

	/* 2. The pair is non-atomic: out SPL, then out SPH (the avr-libc start-up order),
	 *    each write keeping the other byte's implemented bits. */
	gbuc_cpu_step(&ctx);   /* ldi r24, 0x34 */
	gbuc_cpu_step(&ctx);   /* ldi r25, 0x09 */
	gbuc_cpu_step(&ctx);   /* out SPL, r24 */
	CHECK((ctx.sp == (((sp_reset >> 8) << 8) | 0x34u)),
	      "out SPL replaces SP7:SP0 only (non-atomic SPL/SPH)");
	gbuc_cpu_step(&ctx);   /* out SPH, r25 */
	exp = (((uint32_t)0x09u & GBUC_SPH_MASK) << 8) | 0x34u;
	CHECK(ctx.sp == exp, "out SPH keeps SP7:SP0 and truncates to the implemented SPH bits");

	/* 3. push/pop at that SP: the byte goes to SP-1, which is 0x933 on the 12-bit and
	 *    16-bit models - above RAMEND, so the stack byte is unwired there (F5). */
	gbuc_cpu_step(&ctx);   /* push r24 */
	CHECK(ctx.sp == exp - 1u, "push decrements SP by 1");
	addr = (exp - 1u) & GBUC_SP_MASK;
	if (addr >= GBUC_SRAM_BASE && addr <= GBUC_SRAM_TOP) {
		CHECK(ctx.sram[addr - GBUC_SRAM_BASE] == 0x34u,
		      "push stored the byte at the decremented SP inside SRAM");
	} else if (addr > GBUC_SRAM_TOP) {
#if GBUC_SRAM_WRAP
		CHECK(ctx.sram[((addr - GBUC_SRAM_BASE) & (GBUC_SRAM_SIZE - 1u))] == 0x34u,
		      "GBUC_SRAM_WRAP=1: the stack byte lands on its 2 KB mirror");
#else
		CHECK(gbuc_mem_read(&ctx, (uint16_t)addr) == 0x00u,
		      "push above RAMEND stores nothing: the read answers 0x00 (F5)");
#endif
	} else {
		CHECK(ctx.io[addr] == 0x34u,
		      "GBUC_SP_11BIT: SP = 0x033 is the I/O window, so PUSH overwrites a register byte (F4)");
	}

	/* 4. The window above RAMEND as the decode leaves it (plan.md §2, flaws F5): reads
	 *    are 0x00, writes are lost, and the .data mirror is the knob that changes that. */
	gbuc_mem_write(&ctx, 0x0900u, 0xA5u);
#if GBUC_SRAM_WRAP
	CHECK(gbuc_mem_read(&ctx, 0x0900u) == 0xA5u,
	      "GBUC_SRAM_WRAP=1: the write lands on the 2 KB mirror and reads back");
	CHECK(gbuc_mem_read(&ctx, GBUC_SRAM_BASE) == 0xA5u,
	      "and it is the byte at 0x0100 (0x0900 - 0x100 wraps to 0)");
#else
	CHECK(gbuc_mem_read(&ctx, 0x0900u) == 0x00u,
	      "above RAMEND a write lands nowhere and the read answers 0x00");
	CHECK(gbuc_mem_read(&ctx, GBUC_SRAM_BASE) == 0x00u,
	      "no wrap: 0x0100 is untouched by an out-of-SRAM write");
#endif
	for (i = 0u; i < 18u; i++) {
		if (gbuc_mem_read(&ctx, (uint16_t)(0x09400u + i)) != 0x00u)
			all_zero = 0u;
	}
	CHECK(all_zero == 1u,
	      "an __epilogue_restores__ area above RAMEND reads 18 zeros, not .data (F1)");

	/* 5. pop back up, then the F1 shape: a return address popped from above RAMEND.
	 *    The byte the guest gets is the whole question: unwired = 0x00 (the ret lands at
	 *    PC 0), the wrap = a byte of its own .data, picked by the mirror. */
	gbuc_mem_write(&ctx, 0x0134u, 0x5Cu);   /* SRAM[0x0134]: the mirror of exp = 0x0934 */
	gbuc_cpu_step(&ctx);   /* pop r24 */
	CHECK(ctx.sp == exp, "pop increments SP by 1");
	gbuc_cpu_step(&ctx);   /* pop r24 at the written SP */
	CHECK(ctx.sp == exp + 1u, "the wild pop still increments SP");
	if (exp > GBUC_SRAM_TOP) {
#if GBUC_SRAM_WRAP
		CHECK(ctx.regfile[24] == 0x5Cu,
		      "GBUC_SRAM_WRAP=1: a wild SP pops the guest's own .data (0x0934 == 0x0134)");
#else
		CHECK(ctx.regfile[24] == 0x00u,
		      "a pop above RAMEND reads 0x00: ret lands at PC 0 (F1's last step)");
#endif
	} else {
		CHECK(ctx.regfile[24] == gbuc_mem_read(&ctx, (uint16_t)exp),
		      "GBUC_SP_11BIT: the pop reads an I/O register byte, not a stack byte (F4)");
	}

	/* 6. The width is arithmetic, not a clamp: SP + 1 at the mask top wraps to 0. */
	gbuc_sp_set(&ctx, GBUC_SP_MASK);
	gbuc_cpu_step(&ctx);   /* pop r24 */
	CHECK(ctx.sp == 0u, "the width mask is arithmetic: SP + 1 at the mask top wraps to 0");

	/* 7. The SPL write keeps every SPH bit the model implements. With GBUC_SP_16BIT
	 *    SP lives above 0x0FFF, and a literal 0x0F00 in the SPL path dropped SP bits
	 *    12..15 - the exact bits that variant exists to keep (src/ctx.c). */
	gbuc_sp_set(&ctx, 0x1234u);
	gbuc_io_write(&ctx, GBUC_SPL, 0x10u);
	CHECK((ctx.sp == (((((0x1234u & GBUC_SP_MASK) >> 8) & GBUC_SPH_MASK) << 8) | 0x10u)),
	      "out SPL preserves the implemented SPH bits at any modelled width");

	printf("  ok: SP width %04X/%02X + above-RAMEND %s green (plan2-port P0.3)\n",
	       GBUC_SP_MASK, GBUC_SPH_MASK, GBUC_SRAM_WRAP ? "wrapped" : "unwired");
}

static void test_regfile_alias(void)
{
	static struct gbuc_ctx ctx;
	/* tools/enc/probes/regfile-alias.s, assembled by avr-as -mmcu=atmega328p
	 * (tools/enc/asmwords.py --list); the STS's address is the word after it. */
	static const uint16_t words[] = {
		0xE188, /* ldi r24, 0x18 */
		0x01EC, /* movw r28, r24 : Y = r24:r25 = 0x0018 */
		0xE0D1, /* ldi r29, 0x01 : Y = 0x0118, in SRAM */
		0x9380, 0x0028, /* sts 0x0028, r24 : PORTC, the real write */
		0xE082, /* ldi r24, 0x02 */
		0xB988, /* out 0x08, r24 : PORTC through IN/OUT (+0x20) */
		0x8388, /* st  Y, r24   : SRAM[0x0118] = 0x02 */
		0x9A40, /* sbi 0x08, 0 : PORTC bit0 (the panel's RST line) */
		0x9841, /* cbi 0x08, 1 : PORTC bit1 (CE) */
		0x9A42, /* sbi 0x08, 2 : PORTC bit2 (DC) */
		0xC000  /* rjmp .+0 */
	};
	unsigned i;

	g_reg_portc_writes = 0;
	gbuc_ctx_init(&ctx);
	gbuc_ctx_reset(&ctx);
	gbuc_bus_attach_write(&ctx, GBUC_IO_PORTC, note_portc_write, NULL);
	for (i = 0u; i < sizeof(words) / sizeof(words[0]); i++)
		ctx.flash[i] = words[i];
	ctx.pc = 0u;

	for (i = 0u; i < 2u; i++)
		gbuc_cpu_step(&ctx);                 /* ldi r24, movw r28:r29 */

	CHECK(ctx.regfile[28] == 0x18 && ctx.regfile[29] == 0x00,
	      "movw loads the Y pointer into the register file");
	CHECK(ctx.io[GBUC_IO_PORTC] == 0u,
	      "a Y-pointer write must not touch PORTC");
	CHECK(g_reg_portc_writes == 0,
	      "a Y-pointer write raises no PORTC bus event (the panel never sees it)");

	gbuc_cpu_step(&ctx);                       /* ldi r29, 0x01 -> Y = 0x0118 */
	gbuc_cpu_step(&ctx);                       /* sts 0x0028, r24 (2 words, 1 step) */

	CHECK(ctx.io[GBUC_IO_PORTC] == 0x18u,
	      "STS to data 0x28 writes PORTC (iom328p.h: _SFR_MEM8(0x28))");
	CHECK(g_reg_portc_writes == 1, "the STS reaches the PORTC hook exactly once");

	gbuc_cpu_step(&ctx);                       /* ldi r24, 0x02 */
	gbuc_cpu_step(&ctx);                       /* out 0x08, r24 */
	gbuc_cpu_step(&ctx);                       /* st Y, r24 : SRAM[0x0118] */

	CHECK(ctx.io[GBUC_IO_PORTC] == 0x02u, "OUT 0x08 = data 0x28 = PORTC");
	CHECK(ctx.regfile[28] == 0x18u,
	      "a PORTC write must not reach into the game's Y pointer");
	CHECK(ctx.sram[0x18] == 0x02u, "st Y writes SRAM at the Y address");

	/* SBI/CBI are the shape Arduino's digitalWrite() fast path compiles to
	 * ("*port |= mask" / "*port &= ~mask"), i.e. how a Gamebuino program drives the
	 * panel's RST/CE/DC lines. They are I/O-register RMWs, so they must reach the
	 * bus hooks like OUT does - src/board.c's PORTC hook is what feeds
	 * gbuc_lcd_port_write, and the pre-fix direct store in src/cpu.c skipped it. */
	gbuc_cpu_step(&ctx);                       /* sbi 0x08, 0 */
	CHECK(ctx.io[GBUC_IO_PORTC] == 0x03u, "SBI sets its bit in PORTC");
	gbuc_cpu_step(&ctx);                       /* cbi 0x08, 1 */
	CHECK(ctx.io[GBUC_IO_PORTC] == 0x01u, "CBI clears its bit in PORTC");
	gbuc_cpu_step(&ctx);                       /* sbi 0x08, 2 */
	CHECK(ctx.io[GBUC_IO_PORTC] == 0x05u, "SBI sets its bit in PORTC (DC)");
	CHECK(g_reg_portc_writes == 5,
	      "SBI/CBI raise PORTC bus events, so the LCD's control-line hook sees them");
	CHECK(ctx.regfile[28] == 0x18u,
	      "and they still leave the game's Y pointer alone");

	/* Data 0x00..0x1F is the register file on this part: LDS/STS there must hit the
	 * GPRs, and must not be a way to reach the SFR window. */
	gbuc_mem_write(&ctx, 0x0018u, 0x5Au);
	CHECK(ctx.regfile[24] == 0x5Au, "STS to data 0x18 writes r24 (register file)");
	gbuc_io_write(&ctx, GBUC_IO_PORTC, 0x3Fu);
	CHECK(ctx.regfile[24] == 0x5Au, "PORTC stays out of the register file");
	CHECK(gbuc_mem_read(&ctx, GBUC_IO_PORTC) == 0x3Fu,
	      "data 0x28 reads the SFR window, not the register file");

	printf("  ok: register file and SFR window are separate (r26..r31 do not alias "
	       "the ports)\n");
}

static void test_illegal(void)
{
	static struct gbuc_ctx ctx;

	gbuc_ctx_init(&ctx);
	gbuc_ctx_reset(&ctx);
	ctx.flash[0] = 0x9598;                  /* BREAK: binutils decodes it,
	                                        * the 328P does not execute it */

	CHECK(gbuc_cpu_step(&ctx) > 0, "first step charges the illegal word");
	CHECK(ctx.halted == 1, "illegal word halts (handoff §8.6)");
	CHECK(ctx.illegal_opcode == 0x9598, "illegal_opcode records the word");
	CHECK(ctx.illegal_count == 1, "illegal_count counts once");
	CHECK(ctx.illegal_tag == (uint8_t)GBUC_LEGALITY_GOLDEN,
	      "the halt tag is the legality side this build is on (plan2-port P0.5)");
	CHECK(gbuc_cpu_step(&ctx) == 0, "step() returns 0 while halted");
	CHECK(ctx.illegal_count == 1, "no double count while halted");
	printf("  ok: BREAK halts once, step() idle afterwards\n");
}

/* ---- stage 8: opcode legality, both sides (plan2-port §3 P0.5, handoff §4) ----
 *
 * The upstream set is measured, not assumed: comment-stripped census of
 * vendor/simbuino/src/Simbuino.Emulator/AtmelProcessor.cs -> 14 live
 * `throw new NotImplementedException()` (405 594 600 606 612 618 624 644 650 715
 * 721 727 1271 1277). The two extra hits a raw grep reports (841, 1382) are the
 * commented-out OpCode_LDS16/OpCode_STS16 stubs, so upstream implements lds/sts:
 * LDS/STS must stay legal on BOTH sides of the axis (checked below). */
static uint8_t decode_id(uint16_t w)
{
	uint8_t id = 0, sz = 0, cy = 0;

	if (!gbuc_cpu_table_get(w, &id, &sz, &cy))
		return 0xFFu;
	return id;
}

static void test_legality(const char *games_dir)
{
	static struct gbuc_ctx ctx;
	const int golden = gbuc_cpu_legality_golden();
	struct row {
		uint16_t w;
		const char *mn;
		int upstream_throws;   /* 1 = live throw, 0 = no handler / has a body */
		uint8_t id_328p;       /* the shipped (default) decode */
	};
	static const struct row rows[] = {
		{ 0x9598, "break",  1, GBUC_OP_ILLEGAL },  /* AtmelProcessor.cs:405 */
		{ 0x940b, "des",    1, GBUC_OP_ILLEGAL },  /* :594 */
		{ 0x9519, "eicall", 1, GBUC_OP_ILLEGAL },  /* :600 */
		{ 0x9419, "eijmp",  1, GBUC_OP_ILLEGAL },  /* :606 */
		{ 0x95d8, "elpm",   1, GBUC_OP_ILLEGAL },  /* :612 (plain, R0) */
		{ 0x9006, "elpmZ",  1, GBUC_OP_ILLEGAL },  /* :618 */
		{ 0x9007, "elpmZ+", 1, GBUC_OP_ILLEGAL },  /* :624 */
		{ 0x0308, "fmul",   1, GBUC_OP_ILLEGAL },  /* :644 */
		{ 0x0380, "fmuls",  1, GBUC_OP_ILLEGAL },  /* :650 */
		{ 0x9205, "las",    1, GBUC_OP_ILLEGAL },  /* :721 */
		{ 0x9206, "lac",    1, GBUC_OP_ILLEGAL },  /* :715 */
		{ 0x9207, "lat",    1, GBUC_OP_ILLEGAL },  /* :727 */
		{ 0x9588, "sleep",  1, GBUC_OP_SLEEP },    /* :1271; 328P-true: NOP */
		{ 0x95e8, "spm",    1, GBUC_OP_SPM },      /* :1277; 328P-true: accepted */
		{ 0x95f8, "spm Z+", 1, GBUC_OP_ILLEGAL },  /* :1277; illegal on both sides */
		{ 0x0388, "fmulsu", 0, GBUC_OP_ILLEGAL },  /* no handler at all: OpCodeMap[] */
		{ 0xffff, ".word",  0, GBUC_OP_ILLEGAL },  /* the erased-flash tail */
		{ 0x9204, "xch",    0, GBUC_OP_ILLEGAL },  /* upstream HAS a body: 1460-1468 */
	};
	size_t i;

	printf("stage 8: opcode legality (GBUC_LEGALITY_GOLDEN=%d, GBUC_EXEC_CENSUS=%d)\n",
	       golden, GBUC_EXEC_CENSUS);

	/* 1. the decode table on this axis */
	for (i = 0u; i < sizeof(rows) / sizeof(rows[0]); i++) {
		uint8_t want = rows[i].id_328p;
		uint8_t got = decode_id(rows[i].w);

		if (golden && rows[i].w != 0x9204u)
			want = (uint8_t)GBUC_OP_ILLEGAL;   /* upstream cannot run it */
		if (golden && rows[i].w == 0x9204u)
			want = (uint8_t)GBUC_OP_XCH;      /* upstream's body */
		CHECK(got == want, rows[i].mn);
		if (got != want)
			printf("    0x%04X %s: id %u, want %u\n", rows[i].w, rows[i].mn,
			       (unsigned)got, (unsigned)want);
	}
	CHECK(decode_id(0x9000u) == GBUC_OP_LDS && decode_id(0x9200u) == GBUC_OP_STS,
	      "LDS/STS stay legal on BOTH sides: upstream implements them (828-834/1367-1376), "
	      "its 841/1382 throws are commented-out 16-bit-displacement stubs");
	CHECK(decode_id(0x9F45u) == GBUC_OP_MUL && decode_id(0x95c8u) == GBUC_OP_LPM,
	      "the MUL / plain-LPM rows are untouched by the map");
	printf("  ok: %zu legality rows + the LDS/STS measured correction\n",
	       sizeof(rows) / sizeof(rows[0]));

	/* 2. the two halt tags + XCH's body */
	{
		uint8_t sreg_before;
		int cyc;

		gbuc_ctx_init(&ctx);
		gbuc_ctx_reset(&ctx);
		ctx.flash[0] = 0x9588u;             /* SLEEP */
		sreg_before = ctx.sreg;
		cyc = gbuc_cpu_step(&ctx);
#if GBUC_LEGALITY_GOLDEN
		CHECK(ctx.halted == 1, "golden side: SLEEP is the golden crash path");
		CHECK(ctx.illegal_tag == 1, "the SLEEP halt carries the golden-throw tag");
		CHECK(ctx.illegal_count == 1, "golden-throw counts once");
		CHECK(cyc == 1, "the golden-throw halt charges the row's 1 cycle");
		CHECK(ctx.sreg == sreg_before, "the golden-throw halt leaves SREG alone");
#else
		CHECK(ctx.halted == 0, "328P side: SLEEP executes as a NOP (plan.md §6.2)");
		CHECK(ctx.illegal_count == 0, "328P side: SLEEP is not an illegal opcode");
		CHECK(ctx.sreg == sreg_before, "SLEEP leaves SREG alone");
		CHECK(cyc == 1, "SLEEP charges 1 cycle");
#endif

		gbuc_ctx_reset(&ctx);
		ctx.flash[0] = 0x9204u;             /* xch r0,Z (R_D = bits 10..4 = r0) */
		GBUC_R(&ctx, 0) = 0xA5u;
		GBUC_R(&ctx, 5) = 0x3Cu;
		ctx.regfile[30] = 0x00u;            /* Z = 0x0100 = SRAM base */
		ctx.regfile[31] = 0x01u;
		gbuc_mem_write(&ctx, 0x0100u, 0x5Cu);
		sreg_before = ctx.sreg;
		cyc = gbuc_cpu_step(&ctx);
#if GBUC_LEGALITY_GOLDEN
		CHECK(ctx.halted == 0, "golden side: XCH executes (AtmelProcessor.cs:1460-1468)");
		CHECK(GBUC_R(&ctx, 0) == 0x5Cu, "xch: Rd gets the byte that was at Z");
		CHECK(gbuc_mem_read(&ctx, 0x0100u) == 0xA5u, "xch: [Z] gets Rd's old value");
		CHECK(cyc == 1, "xch charges upstream's 1 cycle");
		CHECK(ctx.pc == 1u, "xch advances PC by one word (it is not PC-modifying)");
		CHECK(GBUC_R(&ctx, 5) == 0x3Cu, "xch touches no other register");
		CHECK(ctx.sreg == sreg_before, "xch touches no flag (upstream's body touches none)");
		CHECK(ctx.illegal_count == 0, "xch is not the illegal path on the golden side");
#else
		CHECK(ctx.halted == 1, "328P side: XCH halts (handoff §4, the 328P has no XCH)");
		CHECK(ctx.illegal_tag == 0, "the XCH halt is tagged 328p");
		CHECK(cyc == 1, "the XCH halt charges the row's 1 cycle");
		CHECK(ctx.illegal_opcode == 0x9204u, "the XCH halt records the word");
		CHECK(gbuc_mem_read(&ctx, 0x0100u) == 0x5Cu, "the halt wrote nothing to [Z]");
		CHECK(GBUC_R(&ctx, 0) == 0xA5u, "the halt wrote no register");
#endif
	}
	printf("  ok: SLEEP + XCH measured on the %s side (XCH %s, halt tag %u)\n",
	       golden ? "golden" : "328P-true",
#if GBUC_LEGALITY_GOLDEN
	       "executes", (unsigned)ctx.illegal_tag
#else
	       "halts", (unsigned)ctx.illegal_tag
#endif
	       );

	/* 3. the corpus census on this axis (only in a census build) */
#if GBUC_EXEC_CENSUS
	{
		static const char *games[] = { "blocks.hex", "a2k.hex", "braverats.ino.hex",
		                               "moumou.ino.hex", "sndfx.ino.hex" };
		size_t gi;

		if (!games_dir)
			games_dir = "tests/games";

		for (gi = 0u; gi < sizeof(games) / sizeof(games[0]); gi++) {
			char path[512];
			FILE *f;
			long flen;
			size_t got;
			uint8_t *bytes, *image = malloc(GBUC_GAME_BYTES);
			struct ihex_stats st;
			uint64_t steps = 0u, illegal_total = 0u;
			int row;

			snprintf(path, sizeof(path), "%s/%s", games_dir, games[gi]);
			f = fopen(path, "rb");
			if (!f || !image) {
				printf("  SKIP: %s not present\n", games[gi]);
				free(image);
				continue;
			}
			fseek(f, 0, SEEK_END);
			flen = ftell(f);
			fseek(f, 0, SEEK_SET);
			bytes = malloc((size_t)flen + 1u);
			got = fread(bytes, 1, (size_t)flen, f);
			fclose(f);
			bytes[got] = '\0';

			gbuc_ctx_init(&ctx);
			CHECK(ihex_load((const char *)bytes, got, image, GBUC_GAME_BYTES, &st) == 0,
			      games[gi]);
			gbuc_ctx_load_flash(&ctx, image, GBUC_GAME_BYTES);
			free(bytes);
			free(image);

			gbuc_cpu_census_reset();
			while (!ctx.halted && steps < 200000u) {
				if (gbuc_cpu_step(&ctx) <= 0)
					break;
				steps++;
			}

			printf("  census %s (%s, legality=%s): steps=%llu halted=%d PC=0x%04X "
			       "word=0x%04X tag=%u\n", games[gi],
			       GBUC_EXEC_CENSUS ? "census build" : "", golden ? "golden" : "328p",
			       (unsigned long long)steps, ctx.halted, (unsigned)ctx.pc,
			       (unsigned)ctx.illegal_opcode, (unsigned)ctx.illegal_tag);

			for (i = 0u; i < sizeof(rows) / sizeof(rows[0]); i++) {
				int f2 = gbuc_cpu_family_of(rows[i].w);
				uint64_t e = gbuc_cpu_exec_census((unsigned)f2);
				uint64_t l = gbuc_cpu_illegal_census((unsigned)f2);

				if (e == 0u && l == 0u)
					continue;
				printf("    %-7s w=%04X family=%d exec=%llu illegal=%llu\n",
				       rows[i].mn, rows[i].w, f2,
				       (unsigned long long)e, (unsigned long long)l);
			}
			for (row = 0; row < gbuc_cpu_family_rows(); row++)
				illegal_total += gbuc_cpu_illegal_census((unsigned)row);
			illegal_total += gbuc_cpu_illegal_census((unsigned)gbuc_cpu_family_rows());
			printf("    illegal-path hits total=%llu (families + .word)\n",
			       (unsigned long long)illegal_total);
		}
	}
#else
	printf("  SKIP: census rows need -DGBUC_EXEC_CENSUS=1 (probes + this stage)\n");
#endif
	(void)games_dir;
}

/* ---- stage 9: interrupt re-arm + queue gate (plan2-port §3 P0.7) ------------
 *
 * gbuc_irq_rearm() is the line-for-line port of AtmelContext
 * .UpdateInterruptFlags() (AtmelContext.cs:118-141); the queue gate is upstream's
 * `if (AtmelContext.InterruptPending && CheckInterrupts())` (AtmelProcessor.cs:130)
 * behind GBUC_IRQ_QUEUE. Expectations are written so they hold on BOTH knob
 * values where upstream and hardware agree, and are knob-aware where they do not
 * (progress.txt's BUILDDIR trap: a knob build that did not relink the test runs
 * the default objects, so the stage prints the knob value it was built with).
 */
static void irq_arm_spif(struct gbuc_ctx *ctx, int spie, int i_set)
{
	gbuc_ctx_init(ctx);
	ctx->io[GBUC_IO_SPCR] = (uint8_t)((1u << GBUC_SPCR_SPE) |
		(spie ? (1u << GBUC_SPCR_SPIE) : 0u));
	ctx->io[GBUC_IO_SPSR] = (uint8_t)(1u << GBUC_SPSR_SPIF);
	ctx->sreg = (uint8_t)(i_set ? GBUC_FLAG_I : 0u);
}

static void test_irq_rearm(void)
{
	static struct gbuc_ctx ctx;
	static struct gbuc_spi spi;
	const int q = GBUC_IRQ_QUEUE;
	int fired;

	printf("stage 9: interrupt re-arm + queue gate (GBUC_IRQ_QUEUE=%d, plan2-port P0.7)\n", q);

	/* A. P0.7's bar, armed the upstream way: the flag is raised inside a handler
	 * (SREG.I clear), the model re-arms, then RETI re-enables the global gate. */
	irq_arm_spif(&ctx, 1, 0);
	gbuc_irq_rearm(&ctx);
	CHECK(ctx.irq_pending_spi == 1u,
	      "SPIF + SPIE with SREG.I == 0 arms the SPI queue bit (AtmelContext.cs:129-130)");
	CHECK(ctx.interrupt_pending == 1u, "the queue bit propagates to the single pending flag (:134-135)");
	ctx.sreg = GBUC_FLAG_I;
	CHECK(gbuc_cpu_check_interrupts(&ctx) == 4, "SPIF + SPIE + SREG.I takes the vector, 4 cycles (§8.4)");
	CHECK(ctx.pc == 0x0022u, "SPI_STC = __vector_17 = word 0x22 (avr-libc numbering)");
	CHECK((ctx.io[GBUC_IO_SPSR] & (1u << GBUC_SPSR_SPIF)) == 0u,
	      "the vector clears SPSR.SPIF (DS40011 §17.4, not upstream's SPCR write)");
	CHECK(ctx.interrupt_pending == 0u, "servicing empties the queue");

	/* B. P0.7's other half: SPIE off -> no vector, on both sides of the knob. */
	irq_arm_spif(&ctx, 0, 0);
	gbuc_irq_rearm(&ctx);
	CHECK(ctx.irq_pending_spi == 0u, "SPIF without SPIE queues nothing (AtmelContext.cs:129)");
	ctx.sreg = GBUC_FLAG_I;
	CHECK(gbuc_cpu_check_interrupts(&ctx) == 0, "SPIE off -> no vector (both knob values)");
	CHECK(ctx.pc == 0u, "no vector, no PC move");
	CHECK((ctx.io[GBUC_IO_SPSR] & (1u << GBUC_SPSR_SPIF)) != 0u,
	      "and the flag the guest set is left standing");

	/* C. the axis the knob moves: a flag raised with SREG.I already set. Hardware
	 * takes it on its flag + enable pair; upstream never queues it, because its
	 * SPI condition ends in `&& (SREG.I == 0)` (AtmelContext.cs:130). */
	irq_arm_spif(&ctx, 1, 1);
	fired = gbuc_cpu_check_interrupts(&ctx);
	CHECK(fired == (q ? 0 : 4), q
	      ? "queue=1: an unqueued SPIF takes no vector (AtmelProcessor.cs:130)"
	      : "queue=0: flag + enable + I takes the vector with no queue (plan.md OD-7)");
	CHECK(ctx.pc == (q ? 0u : 0x0022u), q ? "queue=1 leaves PC alone" : "queue=0 lands on word 0x22");
	gbuc_irq_rearm(&ctx);
	CHECK(ctx.irq_pending_spi == 0u, "upstream's SREG.I == 0 test: with I set the SPI queue never arms");
	CHECK(ctx.interrupt_pending == 0u, "and nothing else feeds the queue here");

	/* D. the sources upstream has NO queue entry for (D6's whole content): INT0 and
	 * the ADC completion. Hardware fires them, the golden queue never does. */
	gbuc_ctx_init(&ctx);
	ctx.sreg = GBUC_FLAG_I;
	ctx.io[GBUC_IO_EIFR] = (uint8_t)(1u << 0);    /* INTF */
	ctx.io[GBUC_IO_EIMSK] = (uint8_t)(1u << 0);   /* INT0 */
	fired = gbuc_cpu_check_interrupts(&ctx);
	CHECK(fired == (q ? 0 : 4), q ? "queue=1: upstream knows no INT0 source (CheckInterrupts, 1473-1554)"
	      : "queue=0: INT0 fires on EIFR.INTF + EIMSK.INT0");
	if (!q)
		CHECK(ctx.pc == 0x0002u, "INT0 = __vector_1 = word 0x02");

	gbuc_ctx_init(&ctx);
	ctx.sreg = GBUC_FLAG_I;
	ctx.io[GBUC_IO_ADCSRA] = (uint8_t)((1u << 4) | (1u << 3));   /* ADIF + ADIE */
	fired = gbuc_cpu_check_interrupts(&ctx);
	CHECK(fired == (q ? 0 : 4), q ? "queue=1: no ADC source upstream either" : "queue=0: ADIF + ADIE fires");
	if (!q)
		CHECK(ctx.pc == 0x002Au, "ADC = __vector_21 = word 0x2A");

	/* E. the re-arm is a RECOMPUTE (its first three lines clear) and the three
	 * timer flags feed it (AtmelContext.cs:120, :136-141). */
	gbuc_ctx_init(&ctx);
	ctx.interrupt_pending = 7u;
	gbuc_irq_rearm(&ctx);
	CHECK(ctx.interrupt_pending == 0u, "a stale pending flag dies at AtmelContext.cs:120");
	ctx.t1_ovf = 1u;
	gbuc_irq_rearm(&ctx);
	CHECK(ctx.interrupt_pending == 1u, "the timer flags feed the pending flag (:136-141)");
	ctx.t1_ovf = 0u;

	ctx.io[GBUC_IO_UCSR0A] = (uint8_t)(1u << 6);   /* TXC0 */
	ctx.io[GBUC_IO_UCSR0B] = (uint8_t)(1u << 5);   /* UDRIE0 */
	gbuc_irq_rearm(&ctx);
	CHECK(ctx.irq_pending_udre == 1u, "TXC0 + UDRIE0 + I == 0 arms the UDRE queue bit (:125-126)");
	ctx.io[GBUC_IO_UCSR0B] = 0u;
	gbuc_irq_rearm(&ctx);
	CHECK(ctx.irq_pending_udre == 0u, "TXC0 without UDRIE0 queues nothing");

	/* F. the models call it: the two SPI event sites upstream calls it from. */
	gbuc_ctx_init(&ctx);
	gbuc_spi_attach(&spi, &ctx, NULL);
	ctx.sreg = 0u;                                /* inside a handler */
	ctx.io[GBUC_IO_SPCR] = (uint8_t)((1u << GBUC_SPCR_SPE) | (1u << GBUC_SPCR_SPIE));
	gbuc_io_write(&ctx, GBUC_IO_SPDR, 0x3Cu);
	CHECK(spi.writes_active == 1u, "the SPDR write ran the transfer");
	CHECK((ctx.io[GBUC_IO_SPSR] & (1u << GBUC_SPSR_SPIF)) != 0u, "the transfer raised SPSR.SPIF");
	CHECK(ctx.irq_pending_spi == 1u, "the SPDR write site calls gbuc_irq_rearm (SPI.cs:73)");
	ctx.io[GBUC_IO_SPSR] = (uint8_t)(ctx.io[GBUC_IO_SPSR] & ~(1u << GBUC_SPSR_SPIF));
	ctx.irq_pending_spi = 0u;
	gbuc_spi_receive_byte(&spi, &ctx, 0x5Au);
	CHECK(ctx.irq_pending_spi == 1u, "gbuc_spi_receive_byte() calls gbuc_irq_rearm (SPI.cs:58)");
	CHECK(ctx.irq_pending_udre == 0u, "and no other queue bit moved");

	/* G. Step() calls it after a serviced vector (AtmelProcessor.cs:130-134). Two
	 * timer sources are ready: the dispatcher takes the higher-priority one and the
	 * re-arm KEEPS the other queued; with one source the queue empties. */
	gbuc_ctx_init(&ctx);
	ctx.flash[0] = 0x0000u;                       /* nop */
	ctx.sreg = GBUC_FLAG_I;
	ctx.t1_ovf = 1u; ctx.t0_ocf = 1u;
	ctx.io[GBUC_IO_TIFR1] = (uint8_t)(1u << 0);   /* TOV1 */
	ctx.io[GBUC_IO_TIMSK1] = (uint8_t)(1u << 0);  /* TOIE1 */
	ctx.io[GBUC_IO_TIFR0] = (uint8_t)(1u << 0);   /* TOV0 */
	ctx.io[GBUC_IO_TIMSK0] = (uint8_t)(1u << 0);  /* TOIE0 */
	gbuc_irq_rearm(&ctx);
	CHECK(gbuc_cpu_step(&ctx) == 0, "step() returns 0 on a serviced vector (upstream's Step() convention)");
	CHECK(ctx.pc == 0x001Au, "Timer1 OVF = __vector_13 = word 0x1A (priority 13 beats Timer0's 16)");
	CHECK(ctx.t1_ovf == 0u, "the serviced source's flag is cleared");
	CHECK(ctx.t0_ocf == 1u, "the other source is untouched");
	CHECK(ctx.interrupt_pending == 1u, "step() re-arms after the vector: the second source stays queued");

	gbuc_ctx_init(&ctx);
	ctx.flash[0] = 0x0000u;
	ctx.sreg = GBUC_FLAG_I;
	ctx.t0_ocf = 1u;
	ctx.io[GBUC_IO_TIFR0] = (uint8_t)(1u << 0);
	ctx.io[GBUC_IO_TIMSK0] = (uint8_t)(1u << 0);
	gbuc_irq_rearm(&ctx);
	CHECK(gbuc_cpu_step(&ctx) == 0, "one source: step() takes it");
	CHECK(ctx.pc == 0x0020u, "Timer0 OVF = __vector_16 = word 0x20");
	CHECK(ctx.interrupt_pending == 0u, "one source: the re-arm leaves the queue empty");

	if (GBUC_EXEC_CENSUS) {
		printf("  census: rearm_calls=%llu (this stage), rows=%d, gated=%llu\n",
		       (unsigned long long)gbuc_cpu_irq_rearm_calls(),
		       gbuc_cpu_irq_rows(), (unsigned long long)gbuc_cpu_irq_gated());
	}
}

/* ---- stage 10: the flag registers as the guest writes them (flaws F13) ----
 * An interrupt flag is written by hardware; a guest write can only CLEAR it
 * (DS40011 §12.6.2 TIFR0/1/2, §12.6.4 PCIFR/EIFR, §21.5.4 ADCSRA.ADIF), SPSR's
 * SPIF/WCOL are hardware-only (§19.4.2), and every other bit of the register
 * takes the byte written. SBI/CBI inherit the rule: they write the byte they read
 * back, so every flag bit that byte carries as a 1 is cleared.
 * The rule's history (the 101STARS.HEX empty screen, the reboot chain it was
 * opened with, and the commands that show that chain does NOT reproduce) is in
 * src/ctx.c's table comment and doc/simulation-flaws.md F13/F14 — this stage is
 * the rule itself. Words are avr-as -mmcu=atmega328p output. */
static void test_flag_writes(void)
{
	static struct gbuc_ctx ctx;
	static const uint16_t words[] = {
		0xE111, /* ldi  r17, 0x11 */
		0xBB17, /* out  0x17, r17 */
		0x9AB8, /* sbi  0x17, 0   : a guest write of 1 to TOV2 */
		0xE084, /* ldi  r24, 0x04 */
		0xBB87, /* out  0x17, r24 */
		0x9AB9, /* sbi  0x17, 1   : OCF2A (TOV2 is written as 1 by the same byte) */
		0x98B8, /* cbi  0x17, 0   : TOV2, already 0 */
		0x9380, 0x0037, /* sts 0x0037, r24 : the LowPower restore shape */
		0xBB87, /* out  0x17, r24 */
		0x9A22, /* sbi  0x04, 2   : DDRB bit2, a plain bit */
		0xC000  /* rjmp .+0 */
	};
	unsigned i;

	printf("stage 10: flag-register guest writes (W1C, flaws F13)\n");

	gbuc_ctx_init(&ctx);
	ctx.io[GBUC_IO_TIFR2] = 0x05u;                     /* TOV2 + OCF2B */
	gbuc_io_write_guest(&ctx, GBUC_IO_TIFR2, 0x01u);   /* the 101STARS restore byte */
	CHECK(gbuc_io_read(&ctx, GBUC_IO_TIFR2) == 0x04u,
	      "TIFR2: a guest write of 1 to TOV2 clears it, OCF2B stays");
	gbuc_io_write_guest(&ctx, GBUC_IO_TIFR2, 0x02u);
	CHECK(gbuc_io_read(&ctx, GBUC_IO_TIFR2) == 0x04u,
	      "TIFR2: a guest write of 1 to OCF2A sets nothing");
	gbuc_io_write_guest(&ctx, GBUC_IO_TIFR2, 0x00u);
	CHECK(gbuc_io_read(&ctx, GBUC_IO_TIFR2) == 0x04u,
	      "TIFR2: a guest write of 0 changes no flag bit");

	ctx.io[GBUC_IO_TIFR0] = 0x07u;
	gbuc_io_write_guest(&ctx, GBUC_IO_TIFR0, 0x07u);
	CHECK(gbuc_io_read(&ctx, GBUC_IO_TIFR0) == 0x00u,
	      "TIFR0: TOV0/OCF0A/OCF0B are write-1-to-clear");
	ctx.io[GBUC_IO_TIFR1] = 0x2Bu;
	gbuc_io_write_guest(&ctx, GBUC_IO_TIFR1, 0x2Bu);
	CHECK(gbuc_io_read(&ctx, GBUC_IO_TIFR1) == 0x00u,
	      "TIFR1: TOV1/OCF1A/OCF1B/ICF1 are write-1-to-clear (ICF1 is bit 5)");
	ctx.io[0x3Bu] = 0x07u;                             /* PCIFR = _SFR_IO8(0x1B) */
	gbuc_io_write_guest(&ctx, 0x3Bu, 0x03u);
	CHECK(gbuc_io_read(&ctx, 0x3Bu) == 0x04u,
	      "PCIFR (data 0x3B): PCIF0/PCIF1 cleared, PCIF2 stays");
	ctx.io[GBUC_IO_EIFR] = 0x15u;
	gbuc_io_write_guest(&ctx, GBUC_IO_EIFR, 0x15u);
	CHECK(gbuc_io_read(&ctx, GBUC_IO_EIFR) == 0x00u,
	      "EIFR: INTF0/INTF1/PCIF0..2 are write-1-to-clear");

	ctx.io[GBUC_IO_ADCSRA] = 0x70u;                    /* ADSC + ADATE + ADIF */
	gbuc_io_write_guest(&ctx, GBUC_IO_ADCSRA, 0x10u);
	CHECK(gbuc_io_read(&ctx, GBUC_IO_ADCSRA) == 0x00u,
	      "ADCSRA: ADIF is write-1-to-clear, and ADSC/ADATE take the byte written");
	gbuc_io_write_guest(&ctx, GBUC_IO_ADCSRA, 0x91u);
	CHECK(gbuc_io_read(&ctx, GBUC_IO_ADCSRA) == 0x81u,
	      "ADCSRA: ADEN/ADPSx are the guest's bits (ADIF was 0, writing 1 to it clears 0)");

	ctx.io[GBUC_IO_SPSR] = 0x80u;                      /* SPIF raised by the model */
	gbuc_io_write_guest(&ctx, GBUC_IO_SPSR, 0xC0u);
	CHECK(gbuc_io_read(&ctx, GBUC_IO_SPSR) == 0x80u,
	      "SPSR: a guest write neither sets nor clears SPIF/WCOL");
	gbuc_io_write_guest(&ctx, GBUC_IO_SPSR, 0x01u);
	CHECK(gbuc_io_read(&ctx, GBUC_IO_SPSR) == 0x81u,
	      "SPSR: SPI2X is the guest's, SPIF survives the write");

	gbuc_io_write_guest(&ctx, GBUC_IO_TIMSK2, 0x07u);
	CHECK(gbuc_io_read(&ctx, GBUC_IO_TIMSK2) == 0x07u,
	      "TIMSK2 is not a flag register: stored verbatim");
	gbuc_io_write_guest(&ctx, GBUC_IO_DDRB, 0xFFu);
	CHECK(gbuc_io_read(&ctx, GBUC_IO_DDRB) == 0xFFu,
	      "DDRB is not a flag register: stored verbatim");

	/* The model's own store is untouched by the rule: src/spi.c and src/usart.c raise
	 * their flags with gbuc_io_write(), and that path must stay verbatim. */
	gbuc_io_write(&ctx, GBUC_IO_TIFR2, 0x01u);
	CHECK(gbuc_io_read(&ctx, GBUC_IO_TIFR2) == 0x01u,
	      "gbuc_io_write() stays the model's verbatim store (it may raise TOV2)");
	gbuc_io_write(&ctx, GBUC_IO_SPSR, 0xC0u);
	CHECK(gbuc_io_read(&ctx, GBUC_IO_SPSR) == 0xC0u,
	      "gbuc_io_write() lets the model set SPIF/WCOL");

	/* The funnels carry the rule, not the guest byte: OUT, SBI, CBI, STS. TIMSK2 is
	 * zero here, so no vector is taken and every step below is the guest's own. */
	gbuc_ctx_init(&ctx);
	gbuc_ctx_reset(&ctx);
	for (i = 0u; i < sizeof(words) / sizeof(words[0]); i++)
		ctx.flash[i] = words[i];
	ctx.pc = 0u;
	ctx.sreg = 0u;
	ctx.io[GBUC_IO_TIFR2] = 0x05u;   /* TOV2 + OCF2B, as a Timer2 overflow leaves them */
	ctx.io[GBUC_IO_TIMSK2] = 0u;     /* no mask armed: every step below is the guest's own */
	ctx.io[GBUC_IO_DDRB] = 0u;

	gbuc_cpu_step(&ctx);              /* ldi r17, 0x11 */
	gbuc_cpu_step(&ctx);              /* out 0x17, r17 = 0x11 */
	CHECK(gbuc_io_read(&ctx, GBUC_IO_TIFR2) == 0x14u,
	      "OUT 0x11 to TIFR2: TOV2 (written 1) cleared, hardware-set OCF2B (written 0) kept, spare bit 4 stored");
	gbuc_cpu_step(&ctx);              /* sbi 0x17, 0 : the guest's write of 1 to TOV2 */
	CHECK(gbuc_io_read(&ctx, GBUC_IO_TIFR2) == 0x10u,
	      "SBI reads, sets bit 0, writes the byte back: that byte carries 1 to TOV2 AND to OCF2B, so both clear");
	gbuc_cpu_step(&ctx);              /* ldi r24, 0x04 */
	gbuc_cpu_step(&ctx);              /* out 0x17, r24 = 0x04 */
	CHECK(gbuc_io_read(&ctx, GBUC_IO_TIFR2) == 0x00u,
	      "OUT 0x04 to TIFR2 clears the hardware-set OCF2B (written 1) and sets nothing");
	gbuc_cpu_step(&ctx);              /* sbi 0x17, 1 : OCF2A */
	CHECK(gbuc_io_read(&ctx, GBUC_IO_TIFR2) == 0x00u,
	      "SBI on OCF2A sets nothing either");
	gbuc_cpu_step(&ctx);              /* cbi 0x17, 0 : TOV2 is already 0 */
	CHECK(gbuc_io_read(&ctx, GBUC_IO_TIFR2) == 0x00u,
	      "CBI on a flag bit that is already 0 changes nothing else");
	gbuc_cpu_step(&ctx);              /* sts 0x0037, r24 = 0x04 : the LowPower restore shape */
	CHECK(gbuc_io_read(&ctx, GBUC_IO_TIFR2) == 0x00u,
	      "STS to data 0x37 (TIFR2) applies the same rule as OUT: no flag bit is set");
	gbuc_cpu_step(&ctx);              /* out 0x17, r24 = 0x04 */
	CHECK(gbuc_io_read(&ctx, GBUC_IO_TIFR2) == 0x00u,
	      "one more OUT of 0x04 arms no flag");
	gbuc_cpu_step(&ctx);              /* sbi 0x04, 2 : DDRB, a plain bit */
	CHECK(gbuc_io_read(&ctx, GBUC_IO_DDRB) == 0x04u,
	      "SBI on a plain register (DDRB) sets its bit: the rule is flag bits only");
	gbuc_cpu_step(&ctx);              /* rjmp .+0 : the next word (the k field is relative to PC+1) */
	CHECK(ctx.pc == 0x000cu,
	      "no vector was taken all through: the flags the guest wrote never armed one");

	/* And the interrupt the rule protects: a flag the HARDWARE raised, with its mask
	 * armed, takes its vector; the guest's ack write clears it, and the same write
	 * can never arm it again. This is 101STARS' shape minus the register restore. */
	gbuc_ctx_init(&ctx);
	gbuc_ctx_reset(&ctx);
	ctx.flash[0x0100u] = 0xCFFFu;   /* rjmp .+0 : where the guest runs */
	ctx.flash[0x0101u] = 0xB127u;   /* out 0x17, r1 : r1 is avr-libc's zero register */
	ctx.flash[0x0012u] = 0x0000u;   /* __vector_9 = TIMER2_OVF: nop, we watch the landing */
	ctx.flash[0x0102u] = 0xCFFFu;   /* rjmp .+0 : the guest sits here */
	ctx.pc = 0x0100u;
	ctx.sreg = GBUC_FLAG_I;
	ctx.io[GBUC_IO_TIFR2] = 0x01u;   /* TOV2 raised by the model, not by the guest */
	ctx.io[GBUC_IO_TIMSK2] = 0x01u;  /* TOIE2 armed, as 101STARS leaves it */
	gbuc_cpu_step(&ctx);
	CHECK(ctx.pc == 0x0012u, "TOV2 + TOIE2 + SREG.I takes __vector_9 (word 0x12)");
	CHECK((ctx.io[GBUC_IO_TIFR2] & 0x01u) == 0u, "servicing the vector clears TOV2");
	ctx.pc = 0x0101u;
	gbuc_cpu_step(&ctx);             /* out 0x17, r1 = 0 : the guest's flag ack */
	CHECK(gbuc_io_read(&ctx, GBUC_IO_TIFR2) == 0x00u,
	      "the guest's ack write leaves no flag bit that could fire again");
	gbuc_cpu_step(&ctx);             /* rjmp .+0 : the guest keeps running */
	CHECK(ctx.pc == 0x0102u, "and no second Timer2 vector is armed by that write");

	gbuc_ctx_init(&ctx);
	ctx.io[GBUC_IO_EIFR] = 0x01u;
	gbuc_mem_write(&ctx, GBUC_IO_EIFR, 0x01u);
	CHECK(gbuc_io_read(&ctx, GBUC_IO_EIFR) == 0x00u,
	      "gbuc_mem_write(0x3C, 1) clears INTF0 (the guest's EIFR ack)");
}

/* ---- stage 11: the step batch (plan.md §12 OD-9 (b) / plan2-port §2 D30) ----------
 *
 * What the axis promises, pinned as a machine test:
 *   A  the knob's shape (the reset value is the compiled GBUC_STEP_BATCH, clamped 1..256);
 *   B  n = 1 parity: the shipped per-instruction path and a batched path run the SAME
 *      program over the SAME cycle budget to the SAME machine state;
 *   C  the frame-slice budget stays exact at every n: the overshoot is at most the tail of
 *      the instruction that crossed the boundary (3 cycles = GBUC_BATCH_MAX_CYCLES - 1).
 *      That is why the cap divides the remaining cycles by the table's largest charge
 *      (pinned below); clamping by instruction count instead overshoots 192 cycles at
 *      n = 64 (measured 2026-11-30);
 *   D  the batch's early ends, observed by their effect: a write to a hook-attached
 *      register (PORTC) and a write of SREG end the batch, so an armed vector is taken AT
 *      that instruction and not up to n-1 instructions later;
 *   E  the vector end: PC lands on the vector word at n = 1 and at n = 64;
 *   F  the point of the axis: the timer+interrupt pair runs once per batch, not once per
 *      instruction (census build only, GBUC_EXEC_CENSUS = 1).
 *
 * Program words are avr-as encodings read back with avr-objdump (tools/enc/asmwords.py);
 * 0xCFFF is `rjmp .-1`, the self loop the run spins in.
 */
static unsigned g_bh;
static void bh(void *u, struct gbuc_ctx *c, unsigned a, uint8_t o, uint8_t n)
{
	(void)u; (void)c; (void)a; (void)o; (void)n;
	g_bh++;
}

struct batch_snap {
	uint64_t cycles;
	uint32_t pc;
	uint32_t sp;
	uint8_t sreg;
	uint8_t r24;
	uint32_t sram;
};

static uint32_t batch_sram(const struct gbuc_ctx *ctx)
{
	uint32_t h = 0u;
	unsigned a;

	for (a = 0x0100u; a < 0x0200u; a++)
		h = h * 33u + ctx->sram[a - GBUC_SRAM_BASE];
	return h;
}

/* One machine, one program, one budget: the snapshot the parity checks compare. */
static struct batch_snap batch_run(const uint16_t *words, unsigned nwords, int n,
                                   uint64_t budget, int hook, int armed)
{
	static struct gbuc_ctx ctx;
	struct batch_snap s;
	unsigned i;

	gbuc_ctx_init(&ctx);
	gbuc_ctx_reset(&ctx);
	for (i = 0u; i < nwords; i++)
		ctx.flash[i] = words[i];
	ctx.pc = 0u;
	ctx.sreg = 0u;
	ctx.next_timer_event = UINT64_MAX;   /* no timer event inside the window */
	g_bh = 0u;
	if (hook)
		gbuc_bus_attach_write(&ctx, GBUC_IO_PORTC, bh, NULL);
	if (armed) {   /* the Timer0 overflow source, armed the way the engine gates it: the
			 * upstream flag field (ctx->t0_ocf, AtmelContext.Timer0OutputCompareFlag) plus
			 * its TIFR0/TIMSK0 bits, and SREG.I — stage 9's case G, word for word. */
		ctx.sreg = GBUC_FLAG_I;
		ctx.t0_ocf = 1u;
		ctx.io[GBUC_IO_TIFR0] = (uint8_t)(1u << 0);
		ctx.io[GBUC_IO_TIMSK0] = (uint8_t)(1u << 0);
		gbuc_irq_rearm(&ctx);
		ctx.io_sync = 0u;   /* the setup's re-arm is not part of the program under test */
	}
	gbuc_cpu_set_step_batch(&ctx, n);
	(void)gbuc_cpu_run(&ctx, budget);
	s.cycles = ctx.cycles;
	s.pc = ctx.pc;
	s.sp = ctx.sp;
	s.sreg = ctx.sreg;
	s.r24 = GBUC_R(&ctx, 24);
	s.sram = batch_sram(&ctx);
	return s;
}

static void test_batch(void)
{
	static const uint16_t loop_words[] = {
		0xE082,            /* ldi  r24, 0x02 */
		0x9380, 0x0128,    /* sts  0x0128, r24 : plain SRAM, no hook, no early end */
		0x9380, 0x0129,    /* sts  0x0129, r24 */
		0x0F89,            /* add  r24, r25 */
		0xCFFF             /* rjmp .-1 : self loop, 2 cycles */
	};
	static const uint16_t sync_words[] = {
		0xE082,            /* ldi  r24, 0x02 */
		0x9380, 0x0128,    /* sts  0x0128, r24 */
		0xB988,            /* out  0x08, r24 : PORTC - the hook-attached write */
		0x9380, 0x0129,    /* sts  0x0129, r24 : reached only if the batch runs past it */
		0xCFFF             /* rjmp .-1 */
	};
	static const uint16_t sreg_words[] = {
		0xE088,            /* ldi  r24, 0x08 */
		0x9380, 0x012C,    /* sts  0x012C, r24 */
		0xBF8F,            /* out  0x3F, r24 : SREG (data 0x5F) */
		0x9380, 0x012D,    /* sts  0x012D, r24 */
		0xCFFF             /* rjmp .-1 */
	};
	const unsigned nl = sizeof(loop_words) / sizeof(loop_words[0]);
	const unsigned ns = sizeof(sync_words) / sizeof(sync_words[0]);
	const unsigned nr = sizeof(sreg_words) / sizeof(sreg_words[0]);
	static struct gbuc_ctx ctx;
	struct batch_snap a1, b1;
	uint64_t max_cycles = 0u;
	unsigned w;
	int n;

	printf("stage 11: the step batch (plan.md §12 OD-9 (b), GBUC_STEP_BATCH=%d, "
	       "GBUC_EXEC_CENSUS=%d)\n", GBUC_STEP_BATCH, GBUC_EXEC_CENSUS);

	/* A. the knob is a machine setting with the compiled default, clamped. */
	gbuc_ctx_init(&ctx);
	gbuc_ctx_reset(&ctx);
	CHECK(gbuc_cpu_step_batch(&ctx) == GBUC_STEP_BATCH,
	      "a reset machine runs the compiled GBUC_STEP_BATCH");
	gbuc_cpu_set_step_batch(&ctx, 0);
	CHECK(gbuc_cpu_step_batch(&ctx) == 1, "n = 0 clamps to 1 (never zero instructions per service)");
	gbuc_cpu_set_step_batch(&ctx, 64);
	CHECK(gbuc_cpu_step_batch(&ctx) == 64, "the setter reaches the machine");
	gbuc_cpu_set_step_batch(&ctx, 5000);
	CHECK(gbuc_cpu_step_batch(&ctx) == 256, "n is clamped to 256");
	gbuc_ctx_reset(&ctx);
	CHECK(gbuc_cpu_step_batch(&ctx) == GBUC_STEP_BATCH,
	      "the option is a configuration, not state: gbuc_ctx_reset() re-seeds the knob");

	/* The cap's divisor is the table's own largest charge: 4 (RET/RETI). If a handler ever
	 * charges more, the cap in gbuc_cpu_run() stops keeping the budget exact and this says
	 * so. */
	gbuc_cpu_init();
	for (w = 0u; w < 0x10000u; w++) {
		uint8_t id, size, cyc;

		if (gbuc_cpu_table_get((uint16_t)w, &id, &size, &cyc) && cyc > max_cycles)
			max_cycles = cyc;
	}
	CHECK(max_cycles == GBUC_BATCH_MAX_CYCLES,
	      "the cap divides by the table's largest charge (4 cycles = RET/RETI)");

	/* B + C. n = 1 parity and the exact budget, on a program with no hook-attached write,
	 * no SREG write and no armed interrupt: the batch changes the SERVICE granularity
	 * only, never the instruction stream. */
	for (n = 2; n <= 4; n++) {
		const int nn = (n == 2) ? 8 : ((n == 3) ? 32 : 64);
		const uint64_t budget = 20000u;

		a1 = batch_run(loop_words, nl, 1, budget, 0, 0);
		b1 = batch_run(loop_words, nl, nn, budget, 0, 0);
		CHECK(a1.cycles == b1.cycles && a1.pc == b1.pc && a1.sp == b1.sp &&
		      a1.sreg == b1.sreg && a1.r24 == b1.r24 && a1.sram == b1.sram,
		      "n = 1 parity: the batched run ends in the identical machine state");
		CHECK(a1.cycles >= budget && a1.cycles - budget <= GBUC_BATCH_MAX_CYCLES - 1u,
		      "the n = 1 slice overshoots by at most the tail instruction (3 cycles)");
		CHECK(b1.cycles >= budget && b1.cycles - budget <= GBUC_BATCH_MAX_CYCLES - 1u,
		      "and the same at n = 8/32/64: plan.md §5's frame budget stays exact");
	}

	/* The tail of the slice is the cap's worst case: 3 remaining cycles at n = 64 must
	 * still run exactly one instruction. */
	a1 = batch_run(loop_words, nl, 1, 3u, 0, 0);
	b1 = batch_run(loop_words, nl, 64, 3u, 0, 0);
	CHECK(a1.cycles >= 3u && a1.cycles - 3u <= GBUC_BATCH_MAX_CYCLES - 1u,
	      "a 3-cycle slice at n = 1 keeps making progress");
	CHECK(b1.cycles >= 3u && b1.cycles - 3u <= GBUC_BATCH_MAX_CYCLES - 1u,
	      "and a 3-cycle slice at n = 64 runs one instruction, not 64");

	/* D + E. the sync early end, measured by the vector's landing point. TOV0 is armed from
	 * the first instruction: at n = 1 the vector is taken before the PORTC write is ever
	 * executed (the hook never fires); at n = 64 the batch runs to the hook-attached write
	 * and ends THERE, so the hook fires exactly once and the vector is taken at that
	 * boundary. Both land on __vector_16 = word 0x20. */
	a1 = batch_run(sync_words, ns, 1, 400u, 1, 1);
	CHECK(a1.pc == 0x0020u, "n = 1: TOV0 + TOIE0 + I takes __vector_16 = word 0x20");
	CHECK(g_bh == 0u, "n = 1: the vector precedes the PORTC write, the hook never fires");
	b1 = batch_run(sync_words, ns, 64, 400u, 1, 1);
	CHECK(b1.pc == 0x0020u, "n = 64: the same vector is taken");
	CHECK(g_bh == 1u,
	      "n = 64: the batch ends ON the hook-attached write, so the armed vector is taken "
	      "there and not up to n-1 instructions later");
	CHECK((b1.sreg & GBUC_FLAG_I) == 0u, "the taken vector cleared SREG.I (as at n = 1)");

	/* SREG is in the sync set for the same reason: its write moves SREG.I. Parity across
	 * that early end is the pin. */
	a1 = batch_run(sreg_words, nr, 1, 400u, 0, 0);
	b1 = batch_run(sreg_words, nr, 64, 400u, 0, 0);
	CHECK(a1.sreg == 0x08u && b1.sreg == 0x08u, "the SREG write lands at both n");
	CHECK(a1.cycles == b1.cycles && a1.pc == b1.pc && a1.sram == b1.sram,
	      "parity holds across the SREG early ends too");

#if GBUC_EXEC_CENSUS
	/* F. the point of the axis, census build only: one pair per batch, and the call count
	 * of the amortized work down by more than 8x. */
	{
		uint64_t ck1, ck64, b64, in64;

		gbuc_cpu_batch_census_reset();
		(void)batch_run(loop_words, nl, 1, 20000u, 0, 0);
		ck1 = gbuc_cpu_irq_checks();
		CHECK(gbuc_cpu_batches() == 0u,
		      "n = 1 takes the shipped per-instruction path (no batch is counted)");

		gbuc_cpu_batch_census_reset();
		(void)batch_run(loop_words, nl, 64, 20000u, 0, 0);
		ck64 = gbuc_cpu_irq_checks();
		b64 = gbuc_cpu_batches();
		in64 = gbuc_cpu_batch_instructions();
		CHECK(ck64 == b64, "one timer + interrupt service per batch, none per instruction");
		CHECK(ck64 * 8u < ck1, "the service calls dropped by more than 8x on this program");
		CHECK(in64 > 0u && b64 > 0u && in64 / b64 >= 2u,
		      "the batches are real: at least 2 instructions per service here");
		CHECK(gbuc_cpu_batch_end(GBUC_BATCH_END_BUDGET) > 0u &&
		      gbuc_cpu_batch_end(GBUC_BATCH_END_VECTOR) == 0u &&
		      gbuc_cpu_batch_end(GBUC_BATCH_END_SYNC) == 0u,
		      "this program's batches end on the cap: no vector, no sync write");

		/* The SYNC row as a count: every batch of sync_words ends on the PORTC write, so
		 * the row equals the number of hook hits. */
		gbuc_cpu_batch_census_reset();
		(void)batch_run(sync_words, ns, 64, 2000u, 1, 0);
		CHECK(gbuc_cpu_batch_end(GBUC_BATCH_END_SYNC) == (uint64_t)g_bh,
		      "every batch ended on the hook-attached write (the SYNC row counts them)");
	}
#endif
}

/* ---- stage 12: the early enable of global interrupt (plan.md §12 OD-16) -----
 *
 * DS40011 §12.6.1: "if the I-bit in SREG is set, the next instruction is executed
 * before the interrupt is served". Our dispatcher checks the sources between every
 * instruction, so without the rule a vector is taken in the gap avr-libc's
 * __pro_saves/__pro_restores leave open (`cli; out SPH; out SREG; out SPL`): the ISR
 * frame is pushed with SP = (new SPH)<<8 | (old SPL). doc/simulation-flaws.md F18
 * measures that on braverats (ISR entry f=1381 SP=0x08CA inside main's live 147-byte
 * GameState temp -> the '?' card); the real DIY Gamebuino and the JS golden are
 * deterministic on the same hex, which is why the rule ships at 1.
 */
static void test_irq_early_enable(void)
{
	static struct gbuc_ctx ctx;
	const int e = GBUC_IRQ_EARLY_ENABLE;
	int fired;

	printf("stage 12: the early enable of global interrupt (GBUC_IRQ_EARLY_ENABLE=%d, "
	       "plan.md §12 OD-16)\n", e);

	/* A. SEI/BSET's own write: I 0->1 spends exactly ONE check, then the dispatcher
	 * is live again - the rule delays a vector, it never blocks one. */
	irq_arm_spif(&ctx, 1, 0u);
	gbuc_sreg_flags(&ctx, GBUC_FLAG_I, 1);
	CHECK(ctx.irq_arm_defer == (e ? 1u : 0u),
	      "gbuc_sreg_flags(I, on) arms the defer: it is the SREG funnel, so SEI, RETI and out SREG all "
	      "arm it (knob 0 compiles the arming out, so the field stays 0 - that is the knob's own A/B)");
	fired = gbuc_cpu_check_interrupts(&ctx);
	CHECK(fired == (e ? 0 : 4), e
	      ? "the check right after the I 0->1 write is spent (DS40011 §12.6.1)"
	      : "knob 0 (the measuring stick): the ready SPIF vectors on the first check");
	CHECK(ctx.pc == (e ? 0u : 0x0022u), e ? "no vector, PC stays put" : "knob 0 lands on word 0x22");
	CHECK(ctx.irq_arm_defer == (e ? 1u : 0u),
	      e ? "a check does NOT spend the defer: the anchor is an EXECUTED INSTRUCTION "
	            "(gbuc_cpu_exec's ctx->instr_seq), not a check. The count-based form was spent by "
	            "whichever check came first, and at step_batch > 1 that is a batch boundary, so the "
	            "boundary inside the gap was left undefended - measured in stage 16"
	          : "knob 0 arms nothing, so there is nothing to spend");
	ctx.flash[ctx.pc] = 0x0000u;   /* nop: the "next instruction" DS40011 §12.6.1 requires */
	(void)gbuc_cpu_step(&ctx);     /* timer + check (blocked by the rule) + this instruction */
	fired = gbuc_cpu_check_interrupts(&ctx);
	CHECK(fired == (e ? 4 : 0), e
	      ? "the check after ONE executed instruction takes the vector: the rule delays, never blocks"
	      : "knob 0: the first check already took it and cleared SPIF, so nothing is left to take");
	CHECK(ctx.pc == (e ? 0x0022u : 0x0023u), e
	      ? "SPI_STC = word 0x22 (stage 9's vector)"
	      : "knob 0: the vector ran on the first check, so the nop above is the instruction at 0x22");

	/* B. the F18 window itself, instruction for instruction as __pro_restores emits it. */
	irq_arm_spif(&ctx, 1, 0u);
	gbuc_sp_set(&ctx, 0x08CCu);                        /* SPL = 0xCC, SPH = 0x08 */
	gbuc_io_write(&ctx, GBUC_SPH, 0x08u);              /* out 0x3e,r29 - SPH first, as avr-libc does */
	gbuc_io_write(&ctx, GBUC_SREG_ADDR, GBUC_FLAG_I);  /* out 0x3f,r0 - undoes the cli: I 0->1 */
	fired = gbuc_cpu_check_interrupts(&ctx);           /* the gap our core used to take a vector in */
	CHECK(fired == (e ? 0 : 4), e
	      ? "the __pro_restores gap takes no vector, so no ISR frame is pushed at a half-updated SP"
	      : "knob 0: the vector lands in the gap, at SP = (SPH<<8)|SPL");
	CHECK(ctx.sp == (e ? 0x08CCu : 0x08CAu), e
	      ? "the SP in the gap is the half-updated value, and the rule keeps every ISR byte out of it"
	      : "knob 0: the ISR's PC frame is pushed AT the half-updated SP - F18's 0x08CA shape");
	gbuc_io_write(&ctx, GBUC_SPL, 0x5Fu);              /* out 0x3d,r28 - the SPL write runs */
	CHECK(ctx.sp == 0x085Fu, "the SPL write completes the SP the ISR must see");
	ctx.flash[ctx.pc] = 0x0000u;   /* the io_write above is direct; on the machine the SPL write IS
	                                * an instruction, so one is executed to represent it */
	(void)gbuc_cpu_step(&ctx);
	fired = gbuc_cpu_check_interrupts(&ctx);
	CHECK(fired == (e ? 4 : 0), e
	      ? "the vector is taken on the next check, with the restored SP"
	      : "knob 0: the flag was already consumed by the vector taken in the gap - the ISR ran once, early");
	CHECK(ctx.pc == (e ? 0x0022u : 0x0023u), e
	      ? "SPI_STC = word 0x22 on both sides"
	      : "knob 0: the gap vector already ran, so 0x22 held the ISR, not this nop");
	CHECK(ctx.sp == (e ? 0x085Du : 0x085Fu), e
	      ? "two bytes of PC pushed below the restored SP (plan.md §12 OD-13 SP convention)"
	      : "knob 0: the push happened above it, at the half-updated SP (F18's corruption site)");

	/* C. a write that does not MOVE I arms nothing: the rule is about enabling, not about
	 * touching SREG, so the flag-formula path (gbuc_flags writes SREG on every ALU op) is
	 * not a per-instruction brake. */
	irq_arm_spif(&ctx, 1, 1u);
	gbuc_io_write(&ctx, GBUC_SREG_ADDR, GBUC_FLAG_I);  /* I stays 1 */
	CHECK(ctx.irq_arm_defer == 0u, "an SREG write with I already set arms no defer");
	CHECK(gbuc_cpu_check_interrupts(&ctx) == 4, "and the vector goes on the first check");
}

/* ---- stage 13: the early-enable rule INSIDE the step batch (OD-16 x OD-9 (b)) ----
 *
 * The batch (plan.md §12 OD-9 (b)) does one timer service and ONE interrupt check per
 * batch, so "spend one check" is not the same rule at n > 1: a boundary that lands on
 * the `cli` of __pro_restores sees I = 0 and returns at the global gate, so a
 * check-counted defer is never spent there, it survives boundaries, and the vector is
 * taken one or two batches late. The rule is a property of the INSTRUCTION stream (the
 * next instruction must execute), so the counter has to be spent by executed instructions.
 *
 * The program is the app's own idiom, byte for byte, from
 * _Z13resolve_roundP9GameState4CardS1_.constprop.96 (avr-gcc assembled it for the
 * encodings), with one added instruction that raises the interrupt source AFTER the
 * window closes, so a vector inside the window can only come from the rule failing:
 *
 *   in r0,0x3f / cli / out 0x3e,r29 / out 0x3f,r0 / out 0x3d,r28 / out 0x2e,r17 / rjmp
 *                                   ^SREG write: the gap      ^SPL    ^SPDR: the SPI model raises SPSR.SPIF here
 *
 * SP starts at 0x08CC with r28 = 0x5F, r29 = 0x08: the SPH write leaves SP = 0x08CC
 * (SPH 0x08, SPL still 0xCC) and the SPL write makes it 0x085F, so an ISR entered in the
 * gap pushes its PC at 0x08CA (F18's number) and one entered with the rule honoured at 0x085D.
 */
#define STAGE13_LOOP 0x100u

static void stage13_load(struct gbuc_ctx *ctx)
{
	/* in r0,0x3f / cli / out 0x3e,r29 / out 0x3f,r0 / out 0x3d,r28 / out 0x2e,r17 / rjmp -7 */
	static const uint16_t prog[7] = {
		0xb60fu, 0x94f8u, 0xbfdeu, 0xbe0fu, 0xbfcdu, 0xbd1eu, 0xcff9u
	};
	unsigned i;

	for (i = 0u; i < 7u; i++)
		ctx->flash[STAGE13_LOOP + i] = prog[i];
	ctx->flash[0x0022u] = 0x9478u;   /* the SPI vector: sei (the reti's I re-enable, which arms the rule */
	ctx->flash[0x0023u] = 0x940cu;   /* again) and jmp 0x100, so the loop keeps running with I set */
	ctx->flash[0x0024u] = (uint16_t)STAGE13_LOOP;
}

static void test_irq_batch_window(void)
{
	static struct gbuc_ctx ctx;
	static struct gbuc_spi spi;
	const int e = GBUC_IRQ_EARLY_ENABLE;
	static const uint16_t ns[] = { 1u, 2u, 3u, 4u, 5u, 6u, 8u, 16u, 32u, 64u };
	unsigned k;

	printf("stage 13: the early-enable rule inside the step batch (GBUC_IRQ_EARLY_ENABLE=%d, "
	       "plan.md §12 OD-16 x OD-9 (b))\n", e);

	for (k = 0u; k < sizeof(ns) / sizeof(ns[0]); k++) {
		uint16_t n = ns[k];
		unsigned vecs = 0u, gap = 0u, iter;
		uint64_t cycles = 0u;

		gbuc_ctx_init(&ctx);
		stage13_load(&ctx);
		gbuc_spi_attach(&spi, &ctx, NULL);       /* the SPDR write is what raises SPIF */
		gbuc_sp_set(&ctx, 0x08CCu);              /* SPL = 0xCC, SPH = 0x08 */
		GBUC_R(&ctx, 28) = 0x5Fu;                /* what the SPL write installs */
		GBUC_R(&ctx, 29) = 0x08u;                /* what the SPH write installs */
		GBUC_R(&ctx, 17) = 0x3Cu;                /* the SPI payload */
		ctx.sreg = GBUC_FLAG_I;                   /* the loop runs with I set, as in the app */
		ctx.io[GBUC_IO_SPCR] = (uint8_t)((1u << GBUC_SPCR_SPE) | (1u << GBUC_SPCR_SPIE));
		ctx.pc = STAGE13_LOOP;
		ctx.step_batch = n;
		ctx.cycles = 0u;                          /* keep the timer event out of a short run */
		ctx.next_timer_event = GBUC_CLOCK_HZ;

		for (iter = 0u; iter < 300u; iter++) {
			uint64_t c0 = ctx.cycles;

			(void)gbuc_cpu_run(&ctx, 2000u);
			cycles += ctx.cycles - c0;
			if (ctx.pc == 0x0022u) {             /* the vector was the last thing serviced */
				vecs++;
				if (ctx.sp == 0x08CAu)
					gap++;
			}
		}

		printf("    n=%2u: vectors=%u, taken in the __pro_restores gap (SP=0x08CA): %u, %llu cycles, "
		       "%.3f vectors per 1000 cycles\n", (unsigned)n, vecs, gap,
		       (unsigned long long)cycles, vecs * 1000.0 / (double)cycles);

		if (!e) {
			printf("    SKIP: the rule is compiled out (the measuring stick)\n");
			continue;
		}
		CHECK(gap == 0u, "no ISR is entered in the __pro_restores gap at any batch size");
		CHECK(vecs >= 100u, "the rule delays, it never blocks: about one vector per loop pass");
		CHECK(vecs * 1000.0 / (double)cycles > 0.55,
		      "the interrupt latency does not grow with the batch: ~1 vector per 15 cycles at every n");
	}
}

/* ---- stage 14: interrupt latency versus the step batch (OD-16 x OD-9 (b)) -------
 *
 * The question stage 13 cannot answer: gbuc_cpu_run() ENDS the slice on a serviced
 * vector (upstream's convention, src/board.h), so with a permanently pending flag every
 * call services exactly one vector and the latency is invisible. Here the flag is raised
 * ONCE, by the model's own SPI transfer on an `out SPDR`, and the loop after it counts
 * its own passes into SRAM 0x0200, so "how many instructions ran between the flag and
 * the vector" is a byte we can read:
 *
 *   0x100: out 0x2e,r17   SPI 1c  the SPDR write raises SPSR.SPIF (the model, SPI.cs:73)
 *   0x102: dec r20        1c      r20 counts the passes
 *   0x103: sts 0x0200,r20 2c      and publishes the count
 *   0x105: rjmp 0x102     2c      5 cycles per pass
 *   0x022: sei; jmp 0x102         the ISR stub: reti-shaped exit (I back on, which arms
 *                                the rule), then back into the counting loop
 */
static void test_irq_batch_latency(void)
{
	static struct gbuc_ctx ctx;
	static struct gbuc_spi spi;
	static const uint16_t ns[] = { 1u, 2u, 4u, 8u, 16u, 32u, 64u };
	unsigned k;

	printf("stage 14: interrupt latency versus the step batch (GBUC_IRQ_EARLY_ENABLE=%d, "
	       "plan.md §12 OD-16 x OD-9 (b))\n", GBUC_IRQ_EARLY_ENABLE);

	for (k = 0u; k < sizeof(ns) / sizeof(ns[0]); k++) {
		uint16_t n = ns[k];

		gbuc_ctx_init(&ctx);
		gbuc_spi_attach(&spi, &ctx, NULL);
		ctx.flash[0x0100u] = 0xbd1eu;   /* out 0x2e,r17: the SPDR write raises SPIF */
		ctx.flash[0x0102u] = 0x954au;   /* dec r20 */
		ctx.flash[0x0103u] = 0x9340u;   /* sts 0x0200,r20 */
		ctx.flash[0x0104u] = 0x0200u;
		ctx.flash[0x0105u] = 0xc000u;   /* rjmp 0x102 */
		ctx.flash[0x0022u] = 0x9478u;   /* sei (the reti-shaped I re-enable) */
		ctx.flash[0x0023u] = 0x940cu;   /* jmp 0x102 */
		ctx.flash[0x0024u] = 0x0102u;
		ctx.sreg = GBUC_FLAG_I;
		ctx.io[GBUC_IO_SPCR] = (uint8_t)((1u << GBUC_SPCR_SPE) | (1u << GBUC_SPCR_SPIE));
		ctx.io[GBUC_IO_SPSR] = 0u;      /* the flag starts clear: exactly one raise */
		GBUC_R(&ctx, 17) = 0x3Cu;
		GBUC_R(&ctx, 20) = 0u;
		ctx.pc = 0x0100u;
		ctx.step_batch = n;
		ctx.cycles = 0u;
		ctx.next_timer_event = GBUC_CLOCK_HZ;

		(void)gbuc_cpu_run(&ctx, 4000u);
		printf("    n=%2u: vector taken after %u counting passes (5 cycles each) = ~%u cycles "
		       "of latency, %llu cycles charged\n", (unsigned)n,
		       (unsigned)ctx.sram[0x0200u - 0x0100u],
		       (unsigned)ctx.sram[0x0200u - 0x0100u] * 5u + 1u,
		       (unsigned long long)ctx.cycles);
		CHECK(ctx.pc == 0x0022u, "the vector was taken (the slice ends on it, src/board.h)");
		CHECK((ctx.io[GBUC_IO_SPSR] & (1u << GBUC_SPSR_SPIF)) == 0u, "the vector consumed the flag");
	}
}

/* ---- stage 15: the flag pending THROUGH the __pro window, batch 1..64 (OD-16) ----
 *
 * Stage 13 raises the source after the window closes, so a window entry there is
 * impossible by construction. Here the source is raised BEFORE the idiom, so the flag is
 * pending when the window opens, and the batch boundary decides where the vector lands.
 * SP starts at RAMEND 0x08FF and the idiom installs 0x085F, so every entry site has its
 * own signature after the 2-byte PC push:
 *
 *   0x08FD  before the idiom        (SP = 0x08FF, legal, the rule is not involved)
 *   0x08CA  IN THE GAP              (SP = (SPH<<8)|old SPL = 0x08CC - F18's number)
 *   0x085D  after the SPL write     (SP = 0x085F, the value the ISR must see)
 *
 *   0x100: out 0x2e,r17 / in r0,0x3f / cli / out 0x3e,r29 / out 0x3f,r0 / out 0x3d,r28 /
 *   rjmp 0x100,  ISR stub at 0x022 = sei; jmp 0x100
 */
static void test_irq_pending_window(void)
{
	static struct gbuc_ctx ctx;
	static struct gbuc_spi spi;
	static const uint16_t ns[] = { 1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u, 12u, 16u, 32u, 64u };
	unsigned k;

	printf("stage 15: source pending through the __pro window, batch sweep "
	       "(GBUC_IRQ_EARLY_ENABLE=%d, plan.md §12 OD-16 x OD-9 (b))\n", GBUC_IRQ_EARLY_ENABLE);

	for (k = 0u; k < sizeof(ns) / sizeof(ns[0]); k++) {
		uint16_t n = ns[k];
		unsigned iter, pre = 0u, gap = 0u, post = 0u, vecs = 0u;

		gbuc_ctx_init(&ctx);
		gbuc_spi_attach(&spi, &ctx, NULL);
		ctx.flash[0x0100u] = 0xbd1eu;   /* out 0x2e,r17: the SPDR write raises SPSR.SPIF */
		ctx.flash[0x0102u] = 0xb60fu;   /* in r0,0x3f: snapshot SREG with I set */
		ctx.flash[0x0103u] = 0x94f8u;   /* cli */
		ctx.flash[0x0104u] = 0xbfdeu;   /* out 0x3e,r29: SPH = 0x08, SPL still 0xFF */
		ctx.flash[0x0105u] = 0xbe0fu;   /* out 0x3f,r0: I back on - THE GAP */
		ctx.flash[0x0106u] = 0xbfcdu;   /* out 0x3d,r28: SPL = 0x5F */
		ctx.flash[0x0107u] = 0xcffau;   /* rjmp 0x100 */
		ctx.flash[0x0022u] = 0x9518u;   /* reti: pops the PC frame (SP back), sets I -> arms the rule */
		ctx.flash[0x0023u] = 0x940cu;   /* jmp 0x100 */
		ctx.flash[0x0024u] = 0x0100u;
		gbuc_sp_set(&ctx, 0x08FFu);     /* RAMEND: the "before the idiom" signature */
		GBUC_R(&ctx, 28) = 0x5Fu;
		GBUC_R(&ctx, 29) = 0x08u;
		GBUC_R(&ctx, 17) = 0x3Cu;
		ctx.sreg = GBUC_FLAG_I;
		ctx.io[GBUC_IO_SPCR] = (uint8_t)((1u << GBUC_SPCR_SPE) | (1u << GBUC_SPCR_SPIE));
		ctx.io[GBUC_IO_SPSR] = 0u;
		ctx.pc = 0x0100u;
		ctx.step_batch = n;
		ctx.cycles = 0u;
		ctx.next_timer_event = GBUC_CLOCK_HZ;

		for (iter = 0u; iter < 500u; iter++) {
			/* re-raise the source every call: the vector consumes it */
			ctx.io[GBUC_IO_SPSR] = (uint8_t)(1u << GBUC_SPSR_SPIF);
			(void)gbuc_cpu_run(&ctx, 40u);
			if (ctx.pc == 0x0022u) {
				vecs++;
				if (ctx.sp == 0x08FDu)
					pre++;
				else if (ctx.sp == 0x08CAu)
					gap++;
				else if (ctx.sp == 0x085Du)
					post++;
			}
		}

		printf("    n=%2u: vectors=%3u | before the idiom 0x08FD=%3u, IN THE GAP 0x08CA=%3u, "
		       "after the SPL write 0x085D=%3u\n", (unsigned)n, vecs, pre, gap, post);
		if (!GBUC_IRQ_EARLY_ENABLE)
			continue;
		CHECK(gap == 0u, "the rule holds at every batch size: no ISR is entered in the gap");
		CHECK(post > 0u, "the vector is taken with the SP the ISR must see");
	}
}

/* ---- stage 16: where the batch boundary lands, phase sweep (OD-16 x OD-9 (b)) ----
 *
 * Stages 13-15 raised the source with `out SPDR`, and plan.md §12 OD-9 (b) ends a batch
 * on exactly that kind of write (ctx->io_sync: a register whose write has a synchronous
 * side effect), so the check ran at the raise itself and never inside the window. Here the
 * source is pending from the call boundary, so the batch boundary is the ONLY thing that
 * decides where the vector lands - and the program publishes its own position:
 *
 *   mark 0 = at/before the SPH write   mark 1 = after it   mark 2 = after the SPL write
 *
 * plus `out 0x3d,r19` (r19 = 0xAB) at the top of every pass, so SPL is 0xAB until the
 * idiom installs 0x5F. That makes the half-updated SP of the gap a distinct number: the
 * ISR's 2-byte PC push lands at 0x08A9 in the gap and at 0x085D after the SPL write.
 *
 *   w0  ldi r18,0 | w1  out 0x3d,r19 (SPL=0xAB) | w2-3  sts 0x0200,r18 (mark 0)
 *   w4  in r0,0x3f | w5  cli | w6  out 0x3e,r29 (SPH) | w7  ldi r18,1 | w8-9  sts (mark 1)
 *   w10 out 0x3f,r0  <-- THE GAP opens here | w11 out 0x3d,r28 (SPL=0x5F)
 *   w12 ldi r18,2 | w13-14 sts (mark 2) | w15 rjmp w0
 *
 * 13 instructions per pass, the gap after instruction 9. A boundary (a multiple of n)
 * reaches instruction 9 iff gcd(n,13) | 9, i.e. for every n that is not a multiple of 13 -
 * n = 13 is the one size in the sweep that can never land there.
 */
static void test_irq_batch_phase(void)
{
	static struct gbuc_ctx ctx;
	static struct gbuc_spi spi;
	static const uint16_t ns[] = { 1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u, 9u, 10u, 11u, 12u,
		13u, 14u, 16u, 32u, 64u };
	static const uint16_t prog[16] = {
		0xe020u, 0xbf3du, 0x9320u, 0x0200u, 0xb60fu, 0x94f8u, 0xbfdeu, 0xe021u,
		0x9320u, 0x0200u, 0xbe0fu, 0xbfcdu, 0xe022u, 0x9320u, 0x0200u, 0xcff0u
	};
	unsigned k;

	printf("stage 16: batch-boundary phase vs the __pro gap (GBUC_IRQ_EARLY_ENABLE=%d, "
	       "plan.md §12 OD-16 x OD-9 (b))\n", GBUC_IRQ_EARLY_ENABLE);

	for (k = 0u; k < sizeof(ns) / sizeof(ns[0]); k++) {
		uint16_t n = ns[k];
		unsigned iter, gap = 0u, post = 0u, pre = 0u, vecs = 0u, other = 0u;
		unsigned i;

		gbuc_ctx_init(&ctx);
		gbuc_spi_attach(&spi, &ctx, NULL);
		for (i = 0u; i < 16u; i++)
			ctx.flash[0x0100u + i] = prog[i];
		ctx.flash[0x0022u] = 0x9518u;   /* reti: pops the PC frame, sets I (arms the rule) */
		ctx.flash[0x0023u] = 0x940cu;   /* jmp 0x100 */
		ctx.flash[0x0024u] = 0x0100u;
		gbuc_sp_set(&ctx, 0x08FFu);
		GBUC_R(&ctx, 18) = 0u;
		GBUC_R(&ctx, 19) = 0xABu;   /* the SPL value the idiom replaces */
		GBUC_R(&ctx, 28) = 0x5Fu;   /* the SPL the idiom installs */
		GBUC_R(&ctx, 29) = 0x08u;   /* the SPH the idiom installs */
		ctx.sreg = GBUC_FLAG_I;
		ctx.io[GBUC_IO_SPCR] = (uint8_t)((1u << GBUC_SPCR_SPE) | (1u << GBUC_SPCR_SPIE));
		ctx.pc = 0x0100u;
		ctx.step_batch = n;
		ctx.cycles = 0u;
		ctx.next_timer_event = GBUC_CLOCK_HZ;

		for (iter = 0u; iter < 240u; iter++) {
			ctx.io[GBUC_IO_SPSR] = (uint8_t)(1u << GBUC_SPSR_SPIF);   /* pending at the boundary */
			(void)gbuc_cpu_run(&ctx, 60u);
			if (ctx.pc == 0x0022u) {
				unsigned mark = ctx.sram[0x0200u - 0x0100u];

				vecs++;
#if GBUC_STAGE16_TRACE
				if (vecs <= 8u)
					printf("      vec%u: sp=0x%03X mark=%u spl=0x%02X sph=0x%02X\n",
					       vecs, (unsigned)ctx.sp, mark,
					       (unsigned)GBUC_R(&ctx, 28), (unsigned)GBUC_R(&ctx, 29));
#endif
				if (ctx.sp == 0x08A9u && mark == 1u)
					gap++;                 /* SP = 0x08AB, SPL not written: F18's state */
				else if (ctx.sp == 0x085Du)
					post++;                /* SP = 0x085F: the value the ISR must see */
				else if (mark == 0u)
					pre++;                 /* at/before the SPH write: legal */
				else
					other++;
			}
		}

		printf("    n=%2u: vectors=%3u | IN THE GAP (SP=0x08AB)=%3u, AFTER the SPL write"
		       " (SP=0x085F)=%3u, before the window=%3u, other=%3u\n",
		       (unsigned)n, vecs, gap, post, pre, other);
		if (!GBUC_IRQ_EARLY_ENABLE)
			continue;
		CHECK(gap == 0u, "no batch size lets an ISR into the gap once the rule ships");
		CHECK(vecs == 240u, "the rule delays vectors, it never blocks them");
		/* post == 0 for the coarse sizes is NOT a flaw: with a batch of 7 the boundary lands
		 * before the window, where the SP is the value the app left, so the ISR is legal there.
		 * Which side of the window a boundary lands on is the batch's phase (OD-9 (b)); what
		 * OD-16 owns is the gap. */
	}
}

/* ---- stage 17: ADIW's carry is the carry OUT of bit 15 (handoff-millis-corruption) ----
 *
 * The first cut transposed the ADIW/SBIW carry formulas: it passed SBIW's borrow
 * (not(Rdh7) & R15) for ADIW's C as well, instead of the carry out of bit 15
 * (Rdh7 & not(R15)). Measured consequence (handoff-millis-corruption.md, bare
 * millisprobe, 4096-frame hostview runs): the Arduino core's millis() ISR does the
 * 32-bit increment `adiw r24, 2; adc r26, r1; adc r27, r1` on its m+=2 path, so
 * an inverted C corrupts byte 2 of the guest's timer0_millis by +-0x10000 — the
 * counter jumped 32766 -> 98304 (+65538, true carry 0 read as 1) and
 * 131070 -> 65536 (-65534, true carry 1 read as 0), one sample each, keyed to the
 * counter value. Golden agrees with the fixed side: AtmelProcessor.js ADIW sets
 * `C = not_R15 & Rdh7`, SBIW `C = R15 & not_Rdh7`.
 *
 * Part 1 is the flag table one instruction at a time; part 2 runs the ISR idiom
 * verbatim (words assembled with avr-as 2.45, objdump-verified) over the two
 * measured starting values and reads the published SRAM cells back.
 */
static void test_adiw_carry(void)
{
	static struct gbuc_ctx ctx;
	static const struct {
		uint16_t pair;      /* R25:R24 before */
		uint16_t word;      /* the adiw/sbiw word */
		uint16_t result;    /* R25:R24 after */
		uint8_t c, n, v, z, s;
		const char *name;
	} cases[] = {
		/* ADIW: C = Rdh7 & !R15 (carry out), V = !Rdh7 & R15 */
		{ 0x7FFE, 0x9602, 0x8000, 0, 1, 1, 0, 0, "adiw r24,2 from 0x7FFE (the +65538 jump)" },
		{ 0xFFFE, 0x9602, 0x0000, 1, 0, 0, 1, 0, "adiw r24,2 from 0xFFFE (the -65534 jump)" },
		{ 0xFFFF, 0x9601, 0x0000, 1, 0, 0, 1, 0, "adiw r24,1 from 0xFFFF wraps with C=1" },
		{ 0x8000, 0x9601, 0x8001, 0, 1, 0, 0, 1, "adiw r24,1 from 0x8000: C stays 0" },
		{ 0x0001, 0x96CF, 0x0040, 0, 0, 0, 0, 0, "adiw r24,0x3f (max K) does not carry" },
		/* SBIW: C = !Rdh7 & R15 (borrow), V = Rdh7 & !R15 — unchanged by the fix */
		{ 0x0001, 0x9702, 0xFFFF, 1, 1, 0, 0, 1, "sbiw r24,2 from 0x0001 borrows C=1" },
		{ 0x8001, 0x9702, 0x7FFF, 0, 0, 1, 0, 1, "sbiw r24,2 from 0x8001: C=0, V=1" },
		{ 0x0000, 0x9701, 0xFFFF, 1, 1, 0, 0, 1, "sbiw r24,1 from 0x0000 borrows C=1" },
	};
	/* the ISR idiom, byte for byte: eor r1,r1 / case A (0x00007FFE+2) published at
	 * 0x0200 / case B (0x0001FFFE+2) published at 0x0204 / adiw+sbiw max-K / rjmp . */
	static const uint16_t prog[] = {
		0x2411, 0xEF8E, 0xE79F, 0xE0A0, 0xE0B0,   /* eor r1,r1; ldi r24,0xFE; ldi r25,0x7F;
			                                       ldi r26,0; ldi r27,0 */
		0x9602, 0x1DA1, 0x1DB1,                   /* adiw r24,2; adc r26,r1; adc r27,r1 */
		0x9380, 0x0200, 0x9390, 0x0201,           /* sts 0x0200,r24; sts 0x0201,r25 */
		0x93A0, 0x0202, 0x93B0, 0x0203,           /* sts 0x0202,r26; sts 0x0203,r27 */
		0xEF8E, 0xEF9F, 0xE0A1, 0xE0B0,           /* ldi r24,0xFE; ldi r25,0xFF;
			                                       ldi r26,1; ldi r27,0 */
		0x9602, 0x1DA1, 0x1DB1,                   /* adiw r24,2; adc r26,r1; adc r27,r1 */
		0x9380, 0x0204, 0x9390, 0x0205,           /* sts 0x0204,r24; sts 0x0205,r25 */
		0x93A0, 0x0206, 0x93B0, 0x0207,           /* sts 0x0206,r26; sts 0x0207,r27 */
		0x96CF, 0x97CF, 0xC000                    /* adiw r24,0x3f; sbiw r24,0x3f; rjmp . */
	};
	static const uint8_t want_a[4] = { 0x00, 0x80, 0x00, 0x00 };   /* 0x00008000 */
	static const uint8_t want_b[4] = { 0x00, 0x00, 0x02, 0x00 };   /* 0x00020000 */
	unsigned i;

	printf("stage 17: ADIW's carry is the carry out of bit 15 (handoff-millis-corruption)\n");

	for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		uint8_t sreg_pre = (uint8_t)(GBUC_FLAG_H | GBUC_FLAG_T);
		uint8_t sreg;

		gbuc_ctx_init(&ctx);
		ctx.flash[0x0100u] = cases[i].word;
		ctx.pc = 0x0100u;
		ctx.sreg = sreg_pre;                 /* I stays clear: no vector can interfere */
		GBUC_R(&ctx, 24) = (uint8_t)(cases[i].pair & 0xFFu);
		GBUC_R(&ctx, 25) = (uint8_t)(cases[i].pair >> 8);
		ctx.cycles = 0u;
		ctx.next_timer_event = GBUC_CLOCK_HZ;

		(void)gbuc_cpu_step(&ctx);
		sreg = ctx.sreg;

		CHECK((uint16_t)(GBUC_R(&ctx, 24) | ((uint16_t)GBUC_R(&ctx, 25) << 8))
		        == cases[i].result,
		      cases[i].name);   /* the result word pins the opcode decode too */
		CHECK(((sreg & GBUC_FLAG_C) != 0) == (cases[i].c != 0),
		      "C: the carry out of bit 15 (the transposed formula inverts it)");
		CHECK(((sreg & GBUC_FLAG_N) != 0) == (cases[i].n != 0), "N = R15");
		CHECK(((sreg & GBUC_FLAG_V) != 0) == (cases[i].v != 0), "V per the opcode family");
		CHECK(((sreg & GBUC_FLAG_Z) != 0) == (cases[i].z != 0), "Z = the 16-bit result is zero");
		CHECK(((sreg & GBUC_FLAG_S) != 0) == (cases[i].s != 0), "S = N ^ V");
		if (i == 0u) {
			CHECK((sreg & GBUC_FLAG_H) == (sreg_pre & GBUC_FLAG_H)
			       && (sreg & GBUC_FLAG_T) == (sreg_pre & GBUC_FLAG_T),
			      "H and T are untouched");
		}
	}

	/* part 2: the measured corruption end to end — the idiom's published cells. */
	gbuc_ctx_init(&ctx);
	for (i = 0; i < sizeof(prog) / sizeof(prog[0]); i++)
		ctx.flash[0x0100u + i] = prog[i];
	ctx.pc = 0x0100u;
	ctx.cycles = 0u;
	ctx.next_timer_event = GBUC_CLOCK_HZ;
	(void)gbuc_cpu_run(&ctx, 200u);

	for (i = 0; i < 4u; i++) {
		CHECK(ctx.sram[0x0200u + i - 0x0100u] == want_a[i],
		      "case A cell: 0x00007FFE + 2 = 0x00008000 (the old C wrote 0x00018000)");
		CHECK(ctx.sram[0x0204u + i - 0x0100u] == want_b[i],
		      "case B cell: 0x0001FFFE + 2 = 0x00020000 (the old C wrote 0x00010000)");
	}
}

int main(int argc, char **argv)
{
	printf("GBUC cpu_test\n");
	test_table();
	test_corpus(argc > 1 ? argv[1] : "tests/games");
	test_timers();
	test_bus_chain();
	test_sp_width();
	test_regfile_alias();
	test_illegal();
	test_legality(argc > 1 ? argv[1] : "tests/games");
	test_irq_rearm();
	test_irq_early_enable();
	test_irq_batch_window();
	test_irq_batch_latency();
	test_irq_pending_window();
	test_irq_batch_phase();
	test_adiw_carry();
	test_flag_writes();
	test_batch();

	printf("cpu_test: %d checks, %d failures\n", g_checks, g_fails);
	return g_fails ? 1 : 0;
}
