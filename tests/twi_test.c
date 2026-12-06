/* GBUC — TWI/I2C master model unit stage (see tests below) — plan.md §12 OD-28,
 * plan2-port §3 P0.7's interrupt table, doc/simulation-flaws.md F22.
 *
 * MIT — Gamebuino Classic (GBUC) libretro core, Copyright (c) 2026 Andrii Ivushkin.
 * See LICENSE (MIT), NOTICE and THIRD-PARTY.md.
 *
 * WHAT THIS STAGE IS (the T1 ruling's gate leg, ratified 2026-12-06: "TWI master, no
 * subscribers"). B-RALLY.HEX pinned in the Wire library's bus-wait loop at word 0x0A53 with
 * the machine at full speed (host and device, 2026-12-06): the loop waits for a state only a
 * TWI interrupt advances, and this core had no TWI model. The legs below drive src/twi.c the
 * way that compiled game drives it, with the escape conditions read out of the game's own
 * instructions (twi.h names the PC of every one):
 *   1-6  the master state machine's Table 20-7 answers: START 0x08, SLA+W NACK 0x20, data
 *        NACK 0x30, repeated start 0x10, SLA+R NACK 0x48, STOP 0xA0 — with NO subscriber,
 *        which is what a real ATmega328P does with nothing on SDA/SCL.
 *   7    the two polls B-Rally's own code runs: TWSTA clearing (byte 0x34C8, the loop whose
 *        escape is `sts 0x0544,r1` = the Wire status byte going Idle) and TWSTO clearing
 *        (byte 0x1490). Both must SELF-CLEAR, or the game has no exit.
 *   8-10 the rows the datasheet does not answer: a TWINT strobe with no action bit and the
 *        bus idle (no row in Table 20-7 — acknowledged, no invented status), a control write
 *        with no strobe (stored verbatim), and TWEN clear (the interface is off).
 *   11-12 the split ownership of TWSR: bits 2..0 are the guest's prescaler, bits 7..3 are the
 *        hardware's status — the ISR's `andi 0xF8` (byte 0x5430) must see OUR status.
 *   13   TWAR with bit 0 (slave mode): counted, not modelled (twi.h names it).
 *   14   the census: diag's twi column equals the model's counters, first op frame + PC.
 *   15   ctx->active = 0 refuses the strobe (plan2-port §2 D11) — counted `held`, no flag.
 *   16-17 the interrupt integration (src/cpu.c's new row): with TWCR.TWIE + SREG.I the vector
 *        at word 0x30 is TAKEN and TWINT is cleared by the service (§12.6.2); with TWIE clear
 *        it is not, and TWINT stays set — which is the poll the Wire library runs.
 *   18   GBUC_TWI = 0, the measuring stick = the 2026-12-06 machine: plain storage, no
 *        TWI row in src/cpu.c (the row is inside the knob, measured), so the guest's own
 *        TWINT+TWIE byte arms nothing, TWSTA never clears and the 0x0A53 pin returns.
 *
 * Build: make tests/twi_test. The other side of the knob is a rebuild
 * (`rm -rf build/obj && make EXTRA_CFLAGS=-DGBUC_TWI=0 tests/twi_test`) — the AGENTS.md rule
 * that a compile-time knob needs a wiped object tree, host half included.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../src/board.h"
#include "../src/ctx.h"
#include "../src/cpu.h"
#include "../src/diag.h"
#include "../src/twi.h"

static int fails;
static int checks;

/* The TWI vector is the ATmega328P's last one: datasheet address 0x60 = WORD 0x30
 * (measured 2026-12-06 on B-RALLY.HEX: word 0x60 holds `jmp 0x540e`, the Wire ISR).
 * src/cpu.c's row carries the same number. */
#define GBUC_IRQ_TWI_VECTOR_WORD 0x30u

/* The program words legs_irq() installs. They are the game's own shape, assembled with
 * avr-as -m avr5 (bytes ED81 9380 00BC CFFF = `ldi r24,0xD1; sts 0x00BC,r24; rjmp .-2`), and
 * 0xCFFF (`rjmp .-2`, a self-loop) at vector word 0x30: reaching that word is the proof the
 * vector was taken. ldi r24, v is `1110 kkkk rrrr kkkk` with rrrr = 8 for r24, checked against
 * avr-as: 0xD1 -> 0xED81, 0xD0 -> 0xE080. */
#define LDI_R24(v)   (uint16_t)(0xE000u | (((v) & 0xF0u) << 4) | (8u << 4) | ((v) & 0x0Fu))
#define P_LDI_TWIE   LDI_R24(0xD1u)   /* TWINT | TWEN | TWSTA | TWIE  (byte 0x349E's 0xD5 + TWIE) */
#define P_LDI_NOIE   LDI_R24(0xD0u)   /* TWINT | TWEN | TWSTA, TWIE CLEAR                        */
#define P_STS_TWCR   0x9380u          /* sts 0x00BC, r24 — the strobe                  */
#define P_ADDR_LO    0x00BCu          /* the second word of the STS                    */
#define P_RJMP_LOOP  0xCFFFu          /* rjmp .-2                                      */


static struct gbuc_ctx ctx;
static struct gbuc_twi twi;
static struct gbuc_diag diag;

static void ok(int cond, const char *what)
{
	checks++;
	if (!cond) {
		fails++;
		fprintf(stderr, "FAIL: %s\n", what);
	}
}

static void note(const char *what)
{
	fprintf(stderr, "  %s\n", what);
}

/* A guest write, as the chip's OUT/STS would do it. */
static void wr(uint8_t addr, uint8_t v)
{
	gbuc_io_write_guest(&ctx, addr, v);
}

static uint8_t rd(uint8_t addr)
{
	return gbuc_io_read(&ctx, addr);
}

/* TW_STATUS as the game's ISR computes it: `lds r24,0x00B9; andi 0xF8` (byte 0x5430). */
static uint8_t tstatus(void)
{
	return (uint8_t)(rd(GBUC_IO_TWSR) & GBUC_TWI_STATUS_MASK);
}

#define B(b) (1u << (b))

/* --------------------------------------------------------------- the legs */

static void leg_reset(void)
{
	gbuc_ctx_init(&ctx);
	gbuc_ctx_reset(&ctx);
	memset(&diag, 0, sizeof(diag));   /* no gbuc_diag_init(): the house shape is a zeroed struct
	                                   * fed by the model (tests/sd_test.c does the same) */
	gbuc_twi_attach(&twi, &ctx, &diag);
	ctx.active = 1u;
	ctx.frames = 1u;
}

#if GBUC_TWI

static void legs_machine(void)
{
	leg_reset();

	/* 1. START: TWINT + TWEN + TWSTA, the shape of byte 0x349E (`ldi r24,0xD5;
	 *    sts 0x00BC`) and of the Wire library's startTransmission. */
	wr(GBUC_IO_TWCR, (uint8_t)(B(GBUC_TWI_TWINT) | B(GBUC_TWI_TWEN) | B(GBUC_TWI_TWSTA)));
	ok(tstatus() == GBUC_TWI_ST_START, "leg1 START answers TWSR 0x08");
	ok((rd(GBUC_IO_TWCR) & B(GBUC_TWI_TWSTA)) == 0u, "leg1 TWSTA self-cleared");
	ok((rd(GBUC_IO_TWCR) & B(GBUC_TWI_TWINT)) != 0u, "leg1 TWINT set for the poll to see");
	ok(twi.phase == GBUC_TWI_ADDR, "leg1 phase -> ADDR");
	ok(twi.starts == 1u && twi.ops == 1u, "leg1 census: 1 start, 1 op");

	/* 2. SLA+W: TWDR = 0x53<<1 (the ADXL345 address, write), strobe with no action bit.
	 *    No subscriber answers, so 0x20 — the byte the game's ISR stores to twi_error at
	 *    0x5486, i.e. what endTransmission() reports as 2 = "address NACK". */
	wr(GBUC_IO_TWDR, (uint8_t)(0x53u << 1));
	wr(GBUC_IO_TWCR, (uint8_t)(B(GBUC_TWI_TWINT) | B(GBUC_TWI_TWEN)));
	ok(tstatus() == GBUC_TWI_ST_SLAW_NACK, "leg2 SLA+W ends NACK 0x20 (no subscriber)");
	ok(twi.phase == GBUC_TWI_TX, "leg2 phase -> TX (the master may keep sending)");
	ok(twi.nacks == 1u, "leg2 census: 1 nack");

	/* 3. A data byte on top of a NACKed address: 0x30, data transmitted, NO ACK. */
	wr(GBUC_IO_TWDR, 0x00u);
	wr(GBUC_IO_TWCR, (uint8_t)(B(GBUC_TWI_TWINT) | B(GBUC_TWI_TWEN)));
	ok(tstatus() == GBUC_TWI_ST_DATA_NACK, "leg3 data ends NACK 0x30");

	/* 4. Repeated start: the datasheet separates it from a start by the bus state, and the
	 *    game's ISR switches on both (0x08 at 0x5454, 0x10 at 0x5446). */
	wr(GBUC_IO_TWCR, (uint8_t)(B(GBUC_TWI_TWINT) | B(GBUC_TWI_TWEN) | B(GBUC_TWI_TWSTA)));
	ok(tstatus() == GBUC_TWI_ST_RESTART, "leg4 repeated start answers 0x10");
	ok(twi.phase == GBUC_TWI_ADDR && twi.restarts == 1u, "leg4 census: 1 restart");

	/* 5. SLA+R: TWDR bit0 = 1 -> 0x48, and no data phase can follow a NACKed address. */
	wr(GBUC_IO_TWDR, (uint8_t)((0x53u << 1) | 1u));
	wr(GBUC_IO_TWCR, (uint8_t)(B(GBUC_TWI_TWINT) | B(GBUC_TWI_TWEN)));
	ok(tstatus() == GBUC_TWI_ST_SLAR_NACK, "leg5 SLA+R ends NACK 0x48");
	ok(twi.phase == GBUC_TWI_IDLE, "leg5 phase -> IDLE (no read can start)");

	/* 6. STOP. */
	wr(GBUC_IO_TWCR, (uint8_t)(B(GBUC_TWI_TWINT) | B(GBUC_TWI_TWEN) | B(GBUC_TWI_TWSTO)));
	ok(tstatus() == GBUC_TWI_ST_STOP, "leg6 STOP answers 0xA0");
	ok((rd(GBUC_IO_TWCR) & B(GBUC_TWI_TWSTO)) == 0u, "leg6 TWSTO self-cleared");
	ok(twi.phase == GBUC_TWI_IDLE && twi.stops == 1u, "leg6 phase -> IDLE, 1 stop");
}

static void legs_polls(void)
{
	/* 7a. The game's own escape, byte 0x34C8: `lds r18,0x00BC; sbrc r18,4` — it waits for
	 *     TWSTA to CLEAR, and only then does 0x34D0 write the Wire status byte Idle. */
	leg_reset();
	wr(GBUC_IO_TWCR, 0xD5u);   /* TWINT|TWEN|TWSTA|TWWC, verbatim from 0x349E */
	ok((rd(GBUC_IO_TWCR) & B(GBUC_TWI_TWSTA)) == 0u, "leg7a TWSTA clears: the poll at 0x34C8 escapes");
	ok((rd(GBUC_IO_TWCR) & B(GBUC_TWI_TWWC)) == 0u, "leg7a TWWC cleared by the model");
	ok(tstatus() == GBUC_TWI_ST_START, "leg7a the START status is in TWSR");

	/* 7b. Byte 0x1490: `lds r24,0x00BC; sbrc r24,3` — the same rule for TWSTO. */
	leg_reset();
	wr(GBUC_IO_TWCR, (uint8_t)(B(GBUC_TWI_TWINT) | B(GBUC_TWI_TWEN) | B(GBUC_TWI_TWSTO)));
	ok((rd(GBUC_IO_TWCR) & B(GBUC_TWI_TWSTO)) == 0u, "leg7b TWSTO clears: the poll at 0x1490 escapes");
}

static void legs_no_rows(void)
{
	/* 8. A TWINT strobe with no action bit while the bus is idle. Table 20-7 has NO row for
	 *    it, and the B-Rally ISR reaches exactly this shape (byte 0x5604 `ldi r24,0xA4;
	 *    sts 0x00BC` = TWINT|TWEA|TWWC, TWEN CLEAR — the ISR releasing the interface, leg 10).
	 *    With TWEN set and no action bit the model acknowledges the strobe and leaves TWSR
	 *    alone (twi.h names the no-row case). */
	leg_reset();
	wr(GBUC_IO_TWCR, 0xC4u);   /* TWINT|TWEN|TWWC: a strobe with no action bit, bus idle */
	ok(tstatus() == 0u, "leg8 no status invented for a row Table 20-7 does not have");
	ok((rd(GBUC_IO_TWCR) & B(GBUC_TWI_TWINT)) != 0u, "leg8 the strobe is acknowledged (TWINT set)");
	ok(twi.idle_strobe == 1u && twi.ops == 1u, "leg8 counted `idle`, not guessed");

	/* 9. A control write with no strobe (TWEN/TWEA/TWIE only) is the guest's own byte. */
	leg_reset();
	wr(GBUC_IO_TWCR, (uint8_t)(B(GBUC_TWI_TWEN) | B(GBUC_TWI_TWEA) | B(GBUC_TWI_TWIE)));
	ok(rd(GBUC_IO_TWCR) == (uint8_t)(B(GBUC_TWI_TWEN) | B(GBUC_TWI_TWEA) | B(GBUC_TWI_TWIE)),
		"leg9 a write with no TWINT is stored verbatim");
	ok(twi.ops == 0u, "leg9 no operation was initiated");

	/* 10. TWEN clear = the interface is off (the Wire library's end() writes TWCR = 0). */
	leg_reset();
	wr(GBUC_IO_TWCR, 0xD5u);
	wr(GBUC_IO_TWCR, 0x00u);
	ok(rd(GBUC_IO_TWCR) == 0u, "leg10 TWCR = 0 stored (the interface is off)");
	ok(twi.off == 1u, "leg10 counted `off`");
	ok(twi.phase == GBUC_TWI_IDLE, "leg10 the transaction is dropped");
	ok(twi.ops == 1u, "leg10 the START above is the only op so far");
	wr(GBUC_IO_TWCR, 0xD5u);   /* TWEN is set again by this very write, so it starts a START */
	ok(twi.ops == 2u, "leg10 a strobe that carries TWEN starts its operation");
	ok(tstatus() == GBUC_TWI_ST_START, "leg10 TWSR answers the START, the off branch left it standing");
	wr(GBUC_IO_TWCR, 0xA4u);   /* byte 0x5604 verbatim: TWINT|TWEA|TWWC, TWEN clear */
	ok(twi.ops == 2u && twi.off == 2u, "leg10 TWEN clear: the strobe is refused, counted `off`");
}

static void legs_twsr(void)
{
	/* 11. Bits 2..0 are the guest's prescaler (Wire.begin writes TWSR = 0x00, i.e. TWPS = 0);
	 *     writing 0x03 must land in the prescaler and leave the status alone. */
	leg_reset();
	wr(GBUC_IO_TWCR, 0xD5u);   /* status 0x08 */
	wr(GBUC_IO_TWSR, 0x03u);
	ok((rd(GBUC_IO_TWSR) & 0x07u) == 0x03u, "leg11 the guest owns TWSR bits 2..0 (prescaler)");
	ok(tstatus() == GBUC_TWI_ST_START, "leg11 the guest's write left the status bits alone");

	/* 12. The status bits are the HARDWARE's: a guest write of 0xF8 must not forge a status,
	 *     because the ISR's switch reads exactly those bits (byte 0x5430). */
	wr(GBUC_IO_TWSR, 0xF8u);
	ok(tstatus() == GBUC_TWI_ST_START, "leg12 a guest cannot forge TW_STATUS (0x20 path stays reachable)");
}

static void legs_twar(void)
{
	/* 13. TWAR with bit 0 = slave mode asked for. Not modelled; counted (twi.h). */
	leg_reset();
	wr(GBUC_IO_TWAR, 0x01u);
	ok(twi.slave == 1u && twi.twar_w == 1u, "leg13 TWAR.TWEN counted `slave`, not modelled");
	wr(GBUC_IO_TWAR, (uint8_t)(0x53u << 1));   /* the master-side address register shape */
	ok(twi.slave == 1u && twi.twar_w == 2u, "leg13 a TWAR write without bit 0 is plain storage");
}

static void legs_census(void)
{
	/* 14. diag's twi column is the model's counters (the model owns every TWI register, so
	 *     diag has no hook there — the spi/usart/eeprom precedent). */
	uint64_t d, m;

	leg_reset();
	wr(GBUC_IO_TWCR, 0xD5u);          /* start */
	wr(GBUC_IO_TWDR, 0xA6u);          /* SLA+W */
	wr(GBUC_IO_TWCR, 0xC0u);          /* send the address -> 0x20 */
	wr(GBUC_IO_TWCR, 0xC8u);          /* stop -> 0xA0 */
	d = diag.twi_cr_w; m = twi.twcr_w;
	ok(d == m && d == 3u, "leg14 diag twi_cr_w == the model's guest TWCR writes");
	ok(diag.twi_dr_w == twi.twdr_w && diag.twi_dr_w == 1u, "leg14 diag twi_dr_w");
	ok(diag.twi_ops == twi.ops && diag.twi_ops == 3u, "leg14 diag twi_ops == 3 (start, SLA, stop)");
	ok(diag.twi_starts == 1u && diag.twi_stops == 1u && diag.twi_nacks == 1u,
		"leg14 diag starts/stops/nacks");
	ok(diag.twi_status == GBUC_TWI_ST_STOP, "leg14 diag carries the last status answered");
	/* The first-op row is the one the device perf line shows, so a hook-driven leg (no CPU,
	 * PC = 0) and the CPU leg (PC = 0x101, see leg16's log) both have to name the moment. */
	ok(diag.twi_seen && diag.twi_frame == ctx.frames && diag.twi_pc == ctx.pc,
		"leg14 the first op names its frame and PC (the device perf line reads this row)");
}

static void leg_held(void)
{
	/* 15. plan2-port §2 D11 + §3 P0.2: an access made while the machine is not active has no
	 *     register side effect. Counted `held`. */
	leg_reset();
	gbuc_ctx_set_active(&ctx, 0);
	wr(GBUC_IO_TWCR, 0xD5u);
	ok(twi.held == 1u && twi.ops == 0u, "leg15 ctx->active = 0 refuses the strobe, counted");
	ok(tstatus() == 0u, "leg15 no status written while held");
	gbuc_ctx_set_active(&ctx, 1);
}

/* 16-17. The interrupt integration: src/cpu.c's TWI row is
 *        { GBUC_IRQ_TWI, 24, TWCR bit 7, TWCR bit 0, 0, 0x0030 }.
 * The program is the game's own shape, four words, assembled with
 *   avr-as -m avr5 (bytes: ED81 9380 00BC CFFF = `ldi r24,0xD1; sts 0x00BC,r24; rjmp .-2`)
 * and 0xCFFF at vector word 0x30 (`rjmp .-2`, a self-loop that is the proof the vector was
 * taken). 0xD1 = TWINT|TWEN|TWSTA|TWIE. */

static void legs_irq(int want_vector, const char *tag)
{
	uint32_t pc = 0x100u;   /* a code word well clear of the vectors */
	int i, took = 0;
	uint8_t twcr_at_service = 0u;
	uint16_t ldi_word = want_vector ? P_LDI_TWIE : P_LDI_NOIE;

	leg_reset();
	for (i = 0; i < 0x400; i++) {
		ctx.flash[i] = 0x0000u;   /* NOP-shaped filler; never executed */
	}
	ctx.flash[pc] = ldi_word;
	ctx.flash[pc + 1u] = P_STS_TWCR;
	ctx.flash[pc + 2u] = P_ADDR_LO;
	ctx.flash[pc + 3u] = P_RJMP_LOOP;
	ctx.flash[GBUC_IRQ_TWI_VECTOR_WORD] = P_RJMP_LOOP;
	ctx.sreg = 0x80u;                       /* SREG.I: global interrupt enable */
	ctx.pc = pc;
	ctx.sp = 0x00FFu;                       /* a RAM stack pointer (SP = RAMEND at reset) */

	for (i = 0; i < 40; i++) {
		if (ctx.pc == GBUC_IRQ_TWI_VECTOR_WORD) {
			took = 1;
			twcr_at_service = rd(GBUC_IO_TWCR);
			break;
		}
		/* gbuc_cpu_step() returns the CYCLES the instruction consumed (0 when it took an
		 * interrupt), not an error code — cpu.h. Stopping on a non-zero return would stop
		 * after one instruction; tests/cpu_test.c calls it the same way. */
		(void)gbuc_cpu_step(&ctx);
	}

	if (want_vector) {
		ok(took, "leg16 TWIE + TWINT + SREG.I -> the TWI vector (word 0x30) is taken");
		ok((twcr_at_service & B(GBUC_TWI_TWINT)) == 0u,
			"leg16 the service cleared TWINT (plan.md §12.6.2, the row's clear half)");
		ok(tstatus() == GBUC_TWI_ST_START, "leg16 the ISR's TWSR read answers 0x08");
		ok(twi.irq >= 1u && diag.twi_irq >= 1u, "leg16 the arming is counted");
	} else {
		ok(!took, "leg17 with TWIE clear the vector is NOT taken (the poll shape the Wire lib runs)");
		ok((rd(GBUC_IO_TWCR) & B(GBUC_TWI_TWINT)) != 0u, "leg17 TWINT stays set for the poll");
	}
	note(tag);
}

#else /* !GBUC_TWI — the measuring stick: plain storage, nothing self-clears */

static void legs_machine(void)
{
	wr(GBUC_IO_TWCR, 0xD5u);
	ok(rd(GBUC_IO_TWCR) == 0xD5u, "knob0 TWCR is plain storage (the 2026-12-06 machine)");
	ok(rd(GBUC_IO_TWSR) == 0u, "knob0 TWSR untouched: no status exists");
	ok(twi.ops == 0u, "knob0 no operation is answered");
}

static void legs_polls(void)
{
	/* The F22 pin, stated exactly: the game's polls at 0x34C8 (TWSTA) and 0x1490 (TWSTO)
	 * never see their bit clear, so 0x34D0's `sts 0x0544,r1` is never reached. */
	wr(GBUC_IO_TWCR, 0xD5u);
	ok((rd(GBUC_IO_TWCR) & B(GBUC_TWI_TWSTA)) != 0u,
		"knob0 TWSTA STAYS set: the escape at 0x34D0 is unreachable (F22's pin)");
	wr(GBUC_IO_TWCR, 0xC8u);
	ok((rd(GBUC_IO_TWCR) & B(GBUC_TWI_TWSTO)) != 0u,
		"knob0 TWSTO STAYS set: the poll at 0x1490 never escapes");
}

static void legs_no_rows(void) { note("knob0: no op is answered, nothing to assert"); }
static void legs_twsr(void)
{
	wr(GBUC_IO_TWSR, 0xF8u);
	ok(rd(GBUC_IO_TWSR) == 0xF8u, "knob0 a guest forges TW_STATUS freely (no model owns it)");
}
static void legs_twar(void)
{
	wr(GBUC_IO_TWAR, 0x01u);
	ok(twi.slave == 0u && twi.twar_w == 0u, "knob0 nothing is attached, so nothing is counted");
}
static void legs_census(void)
{
	ok(diag.twi_cr_w == 0u && diag.twi_ops == 0u && diag.twi_irq == 0u && !diag.twi_seen,
		"knob0 diag's twi column is all zeros (no model feeds it)");
}
static void leg_held(void) { note("knob0: no model, so no Active gate to assert"); }

static void legs_irq(int want_vector, const char *tag)
{
	uint32_t pc = 0x100u;
	int i, took = 0;

	/* knob 0 arms the vector with the guest's own byte: 0xD1 carries TWINT and TWIE. */
	const uint16_t ldi_word = P_LDI_TWIE;

	(void)want_vector;
	(void)ldi_word;
	leg_reset();
	for (i = 0; i < 0x400; i++) {
		ctx.flash[i] = 0x0000u;
	}
	ctx.flash[pc] = ldi_word;
	ctx.flash[pc + 1u] = P_STS_TWCR;
	ctx.flash[pc + 2u] = P_ADDR_LO;
	ctx.flash[pc + 3u] = P_RJMP_LOOP;
	ctx.flash[GBUC_IRQ_TWI_VECTOR_WORD] = P_RJMP_LOOP;
	ctx.sreg = 0x80u;
	ctx.pc = pc;
	ctx.sp = 0x00FFu;
	for (i = 0; i < 40; i++) {
		if (ctx.pc == GBUC_IRQ_TWI_VECTOR_WORD) {
			took = 1;
			break;
		}
		(void)gbuc_cpu_step(&ctx);
	}
	/* The row in src/cpu.c reads the REGISTER, and with no model the guest's own byte is what
	 * sits there: 0xD1 has TWINT and TWIE set, so the vector IS taken — and nothing ever
	 * clears TWSTA, which is the pin. This is the shape F22 measures on the device, with the
	 * vector arm added by the row. */
	/* The row in src/cpu.c is INSIDE the knob (measured 2026-12-06: with the row unconditional
	 * the guest's own `sts TWCR, 0xD1` armed the vector and the 0x0A53 pin disappeared, so the
	 * knob stopped reproducing the machine it measures). So on this side there is no row, no
	 * model, and the Wire library's own polls never see their bit clear: that is F22's pin. */
	ok(!took, "knob0 no TWI row: the guest's TWINT+TWIE byte arms nothing (the 2026-12-06 machine)");
	ok((rd(GBUC_IO_TWCR) & B(GBUC_TWI_TWINT)) != 0u,
		"knob0 TWINT stays set: nothing clears it, so the poll at 0x14A6 never escapes");
	ok((rd(GBUC_IO_TWCR) & B(GBUC_TWI_TWSTA)) != 0u,
		"knob0 TWSTA STAYS set: the escape at 0x34D0 is unreachable (F22's pin)");
	ok(tstatus() == 0u, "knob0 TWSR carries no status, so the ISR's `andi 0xF8` switches on 0x00");
	note(tag);
}

#endif /* GBUC_TWI */

/* ---------------------------------------------------------------- main */

int main(void)
{
	printf("twi_test: GBUC_TWI=%d\n", GBUC_TWI);

	legs_machine();
	legs_polls();
	legs_no_rows();
	legs_twsr();
	legs_twar();
	legs_census();
	leg_held();
	legs_irq(1, "vector leg");

#if GBUC_TWI
	/* 17: the same program with TWIE clear (0xD0 = TWINT|TWEN|TWSTA) must NOT take the
	 * vector: the flag is set, the enable is not — plan.md OD-7's pair. */
	legs_irq(0, "no-TWIE leg");

	/* The state machine survives a reset: the phase must not leak across it. */
	leg_reset();
	wr(GBUC_IO_TWCR, 0xD5u);
	wr(GBUC_IO_TWDR, 0xA6u);
	wr(GBUC_IO_TWCR, 0xC0u);
	ok(twi.phase == GBUC_TWI_TX, "reset leg: phase is TX after a NACKed SLA+W");
	gbuc_twi_init(&twi);
	ok(twi.phase == GBUC_TWI_IDLE && gbuc_twi_status(&twi) == 0u,
		"reset leg: gbuc_twi_init() drops the transaction (the ctx.h reset order)");
#endif

	printf("twi_test: %d checks, %d fails\n", checks, fails);
	return fails ? 1 : 0;
}
