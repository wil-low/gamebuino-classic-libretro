/* GBUC — the TWI (Two-Wire Interface) master model (see twi.h for the contract)
 *
 * MIT — Gamebuino Classic (GBUC) libretro core, Copyright (c) 2026 Andrii Ivushkin.
 * See LICENSE (MIT), NOTICE and THIRD-PARTY.md.
 *
 * The whole model is ONE hook with two supporting ones: TWCR is where the master's
 * "initiate the next action" strobe arrives (DS40011 §20.7.1), TWSR is where the guest
 * owns only the prescaler, TWDR/TWAR are census + the slave-mode census. twi.h names the
 * consumer contract this satisfies (measured out of B-RALLY.HEX) and why the answer is
 * NACK everywhere: plan.md §12 OD-28, ruling T1 "TWI master, no subscribers".
 *
 * Order of the code: the self-accept guard → the guest-write census → the three gates
 * (interface off / no strobe / machine not active) → the Table 20-7 answer → the stores →
 * the flag mirror + re-arm. The stores go through gbuc_io_write so the model's byte is the
 * one the guest's next read sees (ctx.c's depth-1 veto shape), and `raising` makes our own
 * write hooks self-accepting, so the census counts GUEST writes only (usart.c's precedent,
 * measured 2026-11-23 on the USART side).
 *
 * The flags the model owns are taken from OLDV, never from ctx->io: gbuc_io_write() stores
 * the guest's byte BEFORE firing the chain (the §7.1 bus shape, handoff §7.1/T4), so reading
 * the register inside the hook reads back the guest's own byte. usart.c names the same trap.
 */
#include "twi.h"

#include "bus.h"
#include "ctx.h"
#include "cpu.h"
#include "diag.h"
#include "log.h"

#include <stddef.h>

#define TWBIT(b) (1u << (b))

/* The whole state machine exists only on the modelled side: with GBUC_TWI = 0 nothing is
 * attached (gbuc_twi_attach at the bottom), and an unused static function is a warning. */
#if GBUC_TWI

/* -------------------------------------------------- the strobe's answer, Table 20-7 */

/* The no-subscriber answer for the op the guest strobed. Returns 0 when there is no row
 * for it (the interface is off / the strobe had no action bit and the bus is idle), which
 * the caller answers by acknowledging the strobe without inventing a status (twi.h). */
static uint8_t twi_answer(struct gbuc_twi *t, struct gbuc_ctx *ctx, uint8_t newv,
	int *kind, uint8_t *phase_next)
{
	uint8_t sla;

	*phase_next = t->phase;

	if ((newv & TWBIT(GBUC_TWI_TWSTA)) != 0u) {
		/* START / repeated start. The datasheet separates them by the bus state, and
		 * the game's ISR switches on both (0x08 at byte 0x5454, 0x10 at 0x5446). */
		*kind = (t->phase == GBUC_TWI_IDLE) ? GBUC_DIAG_TWI_START : GBUC_DIAG_TWI_RESTART;
		*phase_next = GBUC_TWI_ADDR;
		return (t->phase == GBUC_TWI_IDLE) ? GBUC_TWI_ST_START : GBUC_TWI_ST_RESTART;
	}

	if ((newv & TWBIT(GBUC_TWI_TWSTO)) != 0u) {
		*kind = GBUC_DIAG_TWI_STOP;
		*phase_next = GBUC_TWI_IDLE;
		return GBUC_TWI_ST_STOP;
	}

	switch (t->phase) {
	case GBUC_TWI_ADDR:
		/* The SLA byte is in TWDR; bit 0 is R/W. With no subscriber both directions
		 * end NACK — the rows real hardware answers with nothing on the bus. */
		sla = ctx->io[GBUC_IO_TWDR];
		*kind = GBUC_DIAG_TWI_NACK;
		if ((sla & 1u) != 0u) {
			*phase_next = GBUC_TWI_IDLE;   /* no ACK ⇒ no data phase can follow */
			return GBUC_TWI_ST_SLAR_NACK;
		}
		*phase_next = GBUC_TWI_TX;
		return GBUC_TWI_ST_SLAW_NACK;
	case GBUC_TWI_TX:
		*kind = GBUC_DIAG_TWI_NACK;
		return GBUC_TWI_ST_DATA_NACK;
	case GBUC_TWI_RX:
		/* Unreachable with no subscriber (the address phase NACKs first); kept so a
		 * future device model has the row and this one is not a guess. */
		*kind = GBUC_DIAG_TWI_NACK;
		return GBUC_TWI_ST_RX_LAST;
	default:
		*kind = GBUC_DIAG_TWI_IDLE;
		return 0u;   /* Table 20-7 has no row: acknowledge, do not invent (twi.h) */
	}
}

/* ------------------------------------------------------------- TWCR write hook */

static void twi_twcr_write(void *user, struct gbuc_ctx *ctx, unsigned addr,
	uint8_t oldv, uint8_t newv)
{
	struct gbuc_twi *t = (struct gbuc_twi *)user;
	uint8_t status, fin, presc;
	int kind = GBUC_DIAG_TWI_OP;
	uint8_t phase_next;

	(void)addr;

	if (t->raising) {
		return;   /* the model's own store (below): census counts guest writes only */
	}
	t->twcr_w++;
	gbuc_diag_twi_write(t->diag, GBUC_DIAG_TWI_TWCR, newv);

	if ((newv & TWBIT(GBUC_TWI_TWEN)) == 0u) {
		/* Interface disabled (the Wire library's `end()` writes TWCR = 0): no op can
		 * be initiated, so nothing is answered and no flag is raised. Counted. */
		t->off++;
		t->phase = GBUC_TWI_IDLE;
		gbuc_diag_twi_op(t->diag, GBUC_DIAG_TWI_OFF, 0u, ctx->frames, (uint32_t)ctx->pc);
		return;
	}

	if ((newv & TWBIT(GBUC_TWI_TWINT)) == 0u) {
		/* "the next action is initiated by writing TWCR with TWINT set in the SAME
		 * write" (§20.7.1). Without the strobe the byte is a control write
		 * (TWEN/TWEA/TWIE), the guest's own — accepted as written, no op. */
		return;
	}

	if (!ctx->active) {
		/* plan2-port §2 D11 + §3 P0.2: AtmelContext.Active suppresses the register side
		 * effects of an access made outside the running machine. The count keeps
		 * advancing (it is census), the strobe is not answered. */
		t->held++;
		gbuc_diag_twi_op(t->diag, GBUC_DIAG_TWI_HELD, 0u, ctx->frames, (uint32_t)ctx->pc);
		return;
	}

	presc = (uint8_t)(ctx->io[GBUC_IO_TWSR] & GBUC_TWI_GUEST);   /* from OLDV-era storage:
		* the model owns bits 7..3, the guest owns 2..0 (the prescaler). Reading the
		* stored TWSR here is safe — TWCR is the address the guest wrote, and TWSR has
		* no guest write in flight. */
	(void)oldv;

	status = twi_answer(t, ctx, newv, &kind, &phase_next);

	/* The stores, in the datasheet's order: the status first, so an ISR entered by the
	 * flag we raise next reads a TWSR that already answers it. */
	if (status != 0u) {
		t->status = status;
		t->nacks += (kind == GBUC_DIAG_TWI_NACK) ? 1u : 0u;
		t->raising = 1;
		gbuc_io_write(ctx, GBUC_IO_TWSR,
			(uint8_t)((status & GBUC_TWI_STATUS_MASK) | presc));
		t->raising = 0;
	}
	if (status == 0u) {
		t->idle_strobe++;   /* the no-row case, named in twi.h */
	}
	t->phase = phase_next;
	t->ops++;

	/* TWCR as the hardware leaves it: the strobe's action bits are SELF-CLEARING
	 * (B-Rally polls TWSTO at byte 0x1490 and TWSTA at 0x34C8 — both must read 0
	 * afterwards), TWINT is SET (the flag the polls and the ISR are waiting for; the
	 * dispatcher clears it when the vector is executed, §12.6.2, src/cpu.c's row), and
	 * TWWC clears: a collision needs a slave-mode write this model does not have. */
	fin = (uint8_t)((newv & ~(uint8_t)(TWBIT(GBUC_TWI_TWSTA) | TWBIT(GBUC_TWI_TWSTO) |
		TWBIT(GBUC_TWI_TWWC))) | TWBIT(GBUC_TWI_TWINT));
	t->raising = 1;
	gbuc_io_write(ctx, GBUC_IO_TWCR, fin);
	t->raising = 0;

	if ((newv & TWBIT(GBUC_TWI_TWIE)) != 0u) {
		/* The vector is armed: TWCR.TWINT (the row's flag) + TWCR.TWIE (its enable),
		 * src/cpu.c's TWI row → word 0x30. Mirrored so the §6.2 flag picture the save
		 * state carries stays honest (the dispatcher clears the mirror bit on service). */
		ctx->interrupt_flags |= (1u << GBUC_IRQ_TWI);
		t->irq++;
		gbuc_diag_twi_op(t->diag, GBUC_DIAG_TWI_IRQ, status, ctx->frames, (uint32_t)ctx->pc);
	}

	t->starts += (kind == GBUC_DIAG_TWI_START) ? 1u : 0u;
	t->restarts += (kind == GBUC_DIAG_TWI_RESTART) ? 1u : 0u;
	t->stops += (kind == GBUC_DIAG_TWI_STOP) ? 1u : 0u;
	gbuc_diag_twi_op(t->diag, (uint32_t)kind, status, ctx->frames, (uint32_t)ctx->pc);

	if (!t->logged) {
		t->logged = 1;
		LOGI("twi: first master op completed at PC=0x%X: TWCR 0x%02X -> 0x%02X, "
			"TWSR status 0x%02X, TWAR 0x%02X TWDR 0x%02X TWBR 0x%02X "
			"(plan.md §12 OD-28: no subscriber on the bus, so the answer is NACK)",
			(unsigned)ctx->pc, (unsigned)newv, (unsigned)fin, (unsigned)status,
			(unsigned)ctx->io[GBUC_IO_TWAR], (unsigned)ctx->io[GBUC_IO_TWDR],
			(unsigned)ctx->io[GBUC_IO_TWBR]);
	}

	/* The re-arm, upstream's UpdateInterruptFlags call-site shape (spi.c/usart.c): this
	 * is a model reacting to a guest access that just raised a source. It does not queue
	 * TWI (it knows five sources), and with GBUC_IRQ_QUEUE = 0 nothing gates on it —
	 * the row's flag+enable pair is what takes the vector (plan.md OD-7). */
	gbuc_irq_rearm(ctx);
}

/* ------------------------------------------------------------- TWSR write hook */

static void twi_twsr_write(void *user, struct gbuc_ctx *ctx, unsigned addr,
	uint8_t oldv, uint8_t newv)
{
	struct gbuc_twi *t = (struct gbuc_twi *)user;
	uint8_t v;

	(void)addr;

	if (t->raising) {
		return;
	}
	t->twsr_w++;
	gbuc_diag_twi_write(t->diag, GBUC_DIAG_TWI_TWSR, newv);

	/* The status bits are the hardware's (Table 20-7, read-only for the guest); bits
	 * 2..0 are the guest's prescaler. Wire.begin() writes 0x00 (prescaler 0). */
	v = (uint8_t)((newv & GBUC_TWI_GUEST) | (oldv & GBUC_TWI_STATUS_MASK));
	if (v != newv) {
		t->raising = 1;
		gbuc_io_write(ctx, GBUC_IO_TWSR, v);
		t->raising = 0;
	}
}

/* ------------------------------------------------- TWDR / TWAR write hooks (census) */

static void twi_twdr_write(void *user, struct gbuc_ctx *ctx, unsigned addr,
	uint8_t oldv, uint8_t newv)
{
	struct gbuc_twi *t = (struct gbuc_twi *)user;

	(void)ctx;
	(void)addr;
	(void)oldv;

	if (t->raising) {
		return;
	}
	t->twdr_w++;
	gbuc_diag_twi_write(t->diag, GBUC_DIAG_TWI_TWDR, newv);
}

static void twi_twar_write(void *user, struct gbuc_ctx *ctx, unsigned addr,
	uint8_t oldv, uint8_t newv)
{
	struct gbuc_twi *t = (struct gbuc_twi *)user;

	(void)ctx;
	(void)addr;
	(void)oldv;

	if (t->raising) {
		return;
	}
	t->twar_w++;
	gbuc_diag_twi_write(t->diag, GBUC_DIAG_TWI_TWAR, newv);
	if ((newv & 1u) != 0u) {
		/* TWAR.TWEN: the chip is addressed as a slave. Not modelled (twi.h) — counted,
		 * so a title that does this is named in the perf line instead of answered. */
		t->slave++;
		gbuc_diag_twi_op(t->diag, GBUC_DIAG_TWI_SLAVE, 0u, ctx->frames, (uint32_t)ctx->pc);
	}
}

#endif /* GBUC_TWI */

/* ------------------------------------------------------------------ wiring */

void gbuc_twi_init(struct gbuc_twi *t)
{
	if (t == NULL) {
		return;
	}
	t->ctx = NULL;
	t->diag = NULL;
	t->raising = 0u;
	t->phase = GBUC_TWI_IDLE;
	t->status = 0u;
	t->twcr_w = t->twsr_w = t->twdr_w = t->twar_w = 0u;
	t->ops = t->starts = t->restarts = t->stops = 0u;
	t->nacks = t->idle_strobe = t->off = t->irq = t->slave = t->held = 0u;
	t->logged = 0;
}

void gbuc_twi_attach(struct gbuc_twi *t, struct gbuc_ctx *ctx, struct gbuc_diag *diag)
{
	if (t == NULL || ctx == NULL) {
		return;
	}
	gbuc_twi_init(t);
	t->ctx = ctx;
	t->diag = diag;

#if GBUC_TWI
	gbuc_bus_attach_write(ctx, GBUC_IO_TWCR, twi_twcr_write, t);
	gbuc_bus_attach_write(ctx, GBUC_IO_TWSR, twi_twsr_write, t);
	gbuc_bus_attach_write(ctx, GBUC_IO_TWDR, twi_twdr_write, t);
	gbuc_bus_attach_write(ctx, GBUC_IO_TWAR, twi_twar_write, t);
#endif
}

uint8_t gbuc_twi_status(const struct gbuc_twi *t)
{
	return (t != NULL) ? t->status : 0u;
}
