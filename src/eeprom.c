/* GBUC — EEPROM model implementation (see eeprom.h for the port map + the rows)
 *
 * MIT — Gamebuino Classic (GBUC) libretro core contributors, 2026.
 * See LICENSE (MIT), NOTICE and THIRD-PARTY.md.
 *
 * Three bus hooks - the three subscriptions of EEPROM.cs:14-20 - and one piece of
 * machine state: the in-flight write. The register bytes (EECR/EEDR/EEARL/EEARH)
 * stay in ctx->io[] (ctx.h's handoff §6 note forbids duplicating them), and the
 * self-clearing bits are applied to them with PLAIN stores, the dispatcher's
 * shape in src/cpu.c ("Plain store: the bus veto path belongs to the IN/OUT
 * instruction handlers"): hardware clearing EERE/EEPE/EEMPE is not a bus event,
 * so it must not fire the chain, and diag's counters keep counting guest writes
 * only (the spi.c/usart.c precedent, taken further - here the model's own writes
 * never enter the chain at all).
 */
#include "eeprom.h"

#include "bus.h"
#include "ctx.h"
#include "diag.h"
#include "log.h"

#define EERE  (1u << GBUC_EE_EERE)
#define EEPE  (1u << GBUC_EE_EEPE)
#define EEMPE (1u << GBUC_EE_EEMPE)
#define EERIE (1u << GBUC_EE_BIT_EERIE)

/* EEAR is 10 bits on this chip: EEARH note 5 (only bits 1:0 exist) + 8 bits of
 * EEARL, and the array is 1 KB (plan.md §2), so the address is already in range. */
static uint16_t eear(const struct gbuc_ctx *ctx)
{
	return (uint16_t)(((uint16_t)(ctx->io[GBUC_IO_EEARH] & 0x03u) << 8) |
		ctx->io[GBUC_IO_EEARL]);
}

/* Commit what the clock says is done: the in-flight write lands on the array, and
 * EEMPE times out four cycles after the guest wrote it. The guest poll that waits
 * for a write to finish is `sbic EECR,EEPE` + `rjmp` - src/cpu.c's GBUC_OP_SBIC
 * reads ctx->io[] DIRECTLY (it is a skip-if-bit-clear, not a bus access), so no
 * hook sees that loop: the busy bit must live in the register byte, and clearing
 * it here (at the next bus event after the deadline) is the only place this model
 * has. Measured with GBUC_EE_DELAY=52800, see progress.txt. */
void gbuc_eeprom_flush(struct gbuc_eeprom *e, struct gbuc_ctx *ctx)
{
	uint8_t v;

	if (e == NULL || ctx == NULL) {
		return;
	}

	if (e->writing != 0u && ctx->cycles >= e->commit_cycle) {
		if (e->latch_addr < GBUC_EEPROM_SIZE) {
			ctx->eeprom[e->latch_addr] = e->latch_data;
		}
		e->writing = 0u;
		e->write_ok++;
		/* "EEPE is cleared by hardware when the write is completed" (the EEPE row) -
		 * and this is the last place the bit is standing, so the clearing has to
		 * happen here: the guest's poll is `sbic EECR,EEPE`, which src/cpu.c
		 * evaluates on ctx->io[] directly. */
		ctx->io[GBUC_IO_EECR] = (uint8_t)(ctx->io[GBUC_IO_EECR] & ~EEPE);
		if (e->diag != NULL) {
			gbuc_diag_eeprom_commit(e->diag);
		}
		/* EERDY: the access is over. The chip has no readable flag bit for this
		 * source (Table 12-1 #23 has an enable, EERIE, and no flag), so the flag
		 * is model state - see GBUC_EE_EERIE in the header. */
		ctx->eeardy = 1u;
		e->eardy++;
		if (e->diag != NULL) {
			gbuc_diag_eeprom_eardy(e->diag);
		}
		/* The queue half: gbuc_irq_rearm() recomputes interrupt_pending from the
		 * five sources upstream knows, and EEPROM is not one of them
		 * (AtmelContext.cs:118-141), so a source this model raises has to arm the
		 * flag itself - exactly src/adc.c's shape with ADIF. */
		ctx->interrupt_pending = 1u;
	}

	if (e->armed != 0u && ctx->cycles >= e->eempe_cycle) {
		e->armed = 0u;
		v = ctx->io[GBUC_IO_EECR];
		if ((v & EEMPE) != 0u) {
			/* "When EEMPE has been written to one by software, hardware clears the
			 * bit to zero after four clock cycles" (the EEMPE row). */
			ctx->io[GBUC_IO_EECR] = (uint8_t)(v & ~EEMPE);
		}
	}
}

/* --------------------------------------------------------- EECR write hook */

static void eeprom_eecr_write(void *user, struct gbuc_ctx *ctx, unsigned addr,
	uint8_t oldv, uint8_t newv)
{
	struct gbuc_eeprom *e = (struct gbuc_eeprom *)user;
	uint16_t a;

	(void)addr;
	(void)oldv;

#if GBUC_EE_GOLDEN
	/* EEPROM.cs:37-55 verbatim. The EEMPE guard is upstream's own commented-out
	 * block (:39-43), so EEPE alone writes; the data is R[EEDR], "the actual
	 * value written, not what it returns if we read it" (:50); the write is
	 * instantaneous (:9); nothing is cleared, no flag, no interrupt, no re-arm
	 * (upstream's EEPROM model calls no UpdateInterruptFlags at all). */
	e->eecr_w++;
	if ((newv & EEPE) != 0u) {
		if (!ctx->active) {
			e->held++;
			if (e->diag != NULL) {
				gbuc_diag_eeprom_held(e->diag);
			}
			return;   /* plan2-port §2 D11: the side effect is refused, the byte stands */
		}
		a = eear(ctx);
		if (a < GBUC_EEPROM_SIZE) {
			ctx->eeprom[a] = ctx->io[GBUC_IO_EEDR];
			e->write_ok++;
			if (e->diag != NULL) {
				gbuc_diag_eeprom_commit(e->diag);
			}
		}
	}
#else
	uint8_t armed_now;
	uint8_t byte = newv;   /* what io[EECR] ends up holding: the strobes this model
	                        * consumed are cleared, every other bit stands */

	gbuc_eeprom_flush(e, ctx);   /* the byte the guest is about to write must be current */

	e->eecr_w++;

	if (!ctx->active) {
		/* plan2-port §2 D11 + §3 P0.2: an access made outside the running machine
		 * spends no side effect. Here that is the read strobe (which loads EEDR),
		 * the write (which commits to the array) and every self-clear. The EECR
		 * READ answer stays ungated, like the ADCH/ADCL hooks: a read must answer
		 * something, it just spends nothing. */
		e->held++;
		if (e->diag != NULL) {
			gbuc_diag_eeprom_held(e->diag);
		}
		return;
	}

	if ((newv & EEMPE) != 0u) {
		/* "When EEMPE has been written to one by software, hardware clears the bit to
		 * zero after four clock cycles" (the EEMPE row). The window is what makes
		 * avr-libc's `sbi EECR,EEMPE` + `sbi EECR,EEPE` pair work at all: the second
		 * sbi writes back THE BYTE THIS MODEL ANSWERED at its read (src/cpu.c
		 * GBUC_OP_SBI is a read-modify-write through the bus), so EEMPE has to be in
		 * that answer for the guard to be satisfiable.
		 *
		 * armed_now is the window BEFORE this byte: "The EEMPE bit must be written
		 * to one BEFORE a logical one is written to EEPE, otherwise no EEPROM write
		 * takes place", so setting both in one write is a write that does nothing -
		 * the state this write creates cannot authorize itself. */
		armed_now = (uint8_t)((e->armed != 0u && ctx->cycles < e->eempe_cycle) ? 1u : 0u);
		e->armed = 1u;
		e->eempe_cycle = ctx->cycles + GBUC_EE_EEMPE_WINDOW;
	} else {
		armed_now = 0u;
		e->armed = 0u;
	}

	if ((newv & EEPE) != 0u) {
		/* The write strobe. The datasheet's guard has two halves, and both are
		 * enforced: EEMPE must be set in the byte ("If EEMPE is zero, setting EEPE
		 * will have no effect"), and it must still be inside its four-cycle window
		 * ("setting EEPE within four clock cycles will write data"). */
		if ((newv & EEMPE) != 0u && armed_now != 0u &&
		    ctx->cycles < e->eempe_cycle) {
			e->latch_addr = eear(ctx);
			e->latch_data = ctx->io[GBUC_IO_EEDR];
			if (GBUC_EE_DELAY == 0u) {
				if (e->latch_addr < GBUC_EEPROM_SIZE) {
					ctx->eeprom[e->latch_addr] = e->latch_data;
				}
				e->write_ok++;
				if (e->diag != NULL) {
					gbuc_diag_eeprom_commit(e->diag);
				}
				byte = (uint8_t)(byte & ~(EEPE | EEMPE));
				e->armed = 0u;
				ctx->eeardy = 1u;
				e->eardy++;
				if (e->diag != NULL) {
					gbuc_diag_eeprom_eardy(e->diag);
				}
				ctx->interrupt_pending = 1u;
			} else {
				/* Table 7-2: 26 368 calibrated RC cycles = 3.3 ms typ. EEPE stands
				 * in the byte for that long - it is the bit the guest polls - and
				 * EEMPE keeps its own four-cycle timeout. */
				e->writing = 1u;
				e->commit_cycle = ctx->cycles + e->delay;
			}
		} else {
			/* No EEMPE, or the window already timed out: "setting EEPE will have no
			 * effect". Both are strobes, so neither stays in the byte. */
			e->write_no++;
			byte = (uint8_t)(byte & ~(EEPE | EEMPE));
			if (e->diag != NULL) {
				gbuc_diag_eeprom_reject(e->diag);
			}
		}
	}

	if ((newv & EERE) != 0u) {
		if (e->writing != 0u) {
			/* "If a write operation is in progress, it is neither possible to read
			 * the EEPROM, nor to change the EEAR Register" (the EERE row). The byte
			 * stands, EERE included: the read was accepted by nobody. (EEAR is not
			 * locked by this model - only the read is refused.) */
			e->read_op++;
		} else {
			a = eear(ctx);
			if (a < GBUC_EEPROM_SIZE) {
				ctx->io[GBUC_IO_EEDR] = ctx->eeprom[a];   /* "the requested data is
				                                              * available immediately" */
			}
			byte = (uint8_t)(byte & ~EERE);   /* the strobe self-clears */
			e->read_op++;
			e->eardy++;
			ctx->eeardy = 1u;
			if (e->diag != NULL) {
				gbuc_diag_eeprom_eardy(e->diag);
			}
			ctx->interrupt_pending = 1u;
		}
	}

	ctx->io[GBUC_IO_EECR] = byte;

	/* EERIE, EEPM1/EEPM0 and bit 7 are the guest's own bits: the byte ctx.c
	 * stored stands. The mode bits (Table 7-1: erase-only / write-only) are
	 * counted by diag and not honoured - this model always does the atomic
	 * erase+write, the shape the 3.3 ms number of Table 7-2 is quoted for. */
#endif
}

/* ---------------------------------------------------------- EECR read hook */

static uint8_t eeprom_eecr_read(void *user, struct gbuc_ctx *ctx, unsigned addr,
	uint8_t cur)
{
	struct gbuc_eeprom *e = (struct gbuc_eeprom *)user;

	(void)addr;

	e->eecr_r++;

#if GBUC_EE_GOLDEN
	(void)cur;
	(void)ctx;
	return 0u;   /* EEPROM.cs:25 verbatim: "eeprom is alreadys ready to read and
	              * write", the constant 0 - it answers EERIE = 0 too, so a reader
	              * of EERIE sees the enable as always clear. */
#else
	gbuc_eeprom_flush(e, ctx);
	if ((cur & EEPE) != 0u) {
		e->busy_poll++;
		if (e->diag != NULL) {
			gbuc_diag_eeprom_busy(e->diag);
		}
	}
	return cur;   /* the live byte: self-clearing bits are cleared by the model,
	               * EERIE and the mode bits are the guest's own */
#endif
}

/* ---------------------------------------------------------- EEDR read hook */

#if GBUC_EE_GOLDEN
/* EEPROM.cs:28-35 verbatim: "yes, grab the address and data" - reading EEDR
 * answers EEPROM[EEAR] whatever the register byte holds, with no read strobe
 * involved. The hardware shape (the default side) has no hook here at all: the
 * EERE strobe loads the array byte INTO the register, and the reader sees the
 * register. */
static uint8_t eeprom_eedr_read(void *user, struct gbuc_ctx *ctx, unsigned addr,
	uint8_t cur)
{
	struct gbuc_eeprom *e = (struct gbuc_eeprom *)user;
	uint16_t a;

	(void)addr;
	(void)cur;

	e->read_op++;   /* diag counts the same touch with its own EEDR read hook (it is
	                 * registered first, this one answers last): no double count here */
	a = eear(ctx);
	return (a < GBUC_EEPROM_SIZE) ? ctx->eeprom[a] : 0xFFu;
}
#endif

/* ------------------------------------------------------------------ wiring */

void gbuc_eeprom_attach(struct gbuc_eeprom *e, struct gbuc_ctx *ctx,
	struct gbuc_diag *diag)
{
	if (e == NULL || ctx == NULL) {
		return;
	}

	e->diag = diag;
	e->writing = 0u;
	e->armed = 0u;
	e->commit_cycle = 0u;
	e->eempe_cycle = 0u;
	e->latch_addr = 0u;
	e->latch_data = 0u;
	e->delay = (uint64_t)GBUC_EE_DELAY;

	e->read_op = 0u;
	e->write_ok = 0u;
	e->write_no = 0u;
	e->busy_poll = 0u;
	e->eardy = 0u;
	e->held = 0u;
	e->eecr_r = 0u;
	e->eecr_w = 0u;

	/* EECR resets to 0x00 (Register Summary "Initial Value" row); the golden
	 * side's reset byte is its ClearRAM value, which is also 0x00. A plain
	 * store, like usart.c's UCSR0A seed: seeding must not fire the chain. */
	ctx->io[GBUC_IO_EECR] = 0u;

	gbuc_bus_attach_write(ctx, GBUC_IO_EECR, eeprom_eecr_write, e);
	gbuc_bus_attach_read (ctx, GBUC_IO_EECR, eeprom_eecr_read, e);
#if GBUC_EE_GOLDEN
	gbuc_bus_attach_read (ctx, GBUC_IO_EEDR, eeprom_eedr_read, e);
#endif
}
