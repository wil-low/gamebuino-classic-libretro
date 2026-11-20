/* GBUC — timer model (plan.md §6.2 "timer.c — the NextTimerEvent scheduler")
 *
 * MIT — Gamebuino Classic (GBUC) libretro core contributors, 2026.
 * See LICENSE (MIT), NOTICE and THIRD-PARTY.md.
 *
 * Derived work (plan.md §4, OD-1 Option A) of Myndale/Simbuino's
 * Simbuino.Emulator/AtmelProcessor.cs (MIT, Copyright (c) 2014-2015 Mark
 * Feldman). UpdateTimers() (AtmelProcessor.cs:1560-1631) and
 * InvalidateTimers() (:1633-1636) are ported keeping:
 *   - the NextTimerEvent horizon, the LastTimerUpdate delta and the
 *     1-second (ClockSpeed = 16,000,000 cycles) minimum horizon,
 *   - the prescaler table 0/1/8/64/128/256/1024/1023(=128*8) for timers 0 and 1,
 *   - the WGM decode wgm = (TCCRA & 3) | ((TCCRB << 1) & 8) with the normal,
 *     CTC, phase-correct, fast-PWM and phase-and-frequency-correct branches as
 *     upstream has them — the last three are upstream "todo" branches, so they
 *     are the documented no-ops they are upstream,
 *   - the timer-1 "OCR1A == 280" Gamebuino millis tick special case, which is
 *     the ATmega328P CTC wiring the Gamebuino Classic library uses,
 *   - the TIFR0/TIFR1 bits plus the out-of-RAM output-compare / overflow flags
 *     the interrupt layer reads (plan.md §6.2),
 *   - the registers that re-arm the scheduler: CLKPR, TCCR0A, TCCR0B, TCCR1A,
 *     TCCR1B, TCNT1H, TCNT1L (the hooks AtmelContext.cs:254-291 attaches), plus
 *     the TCCR2A/TCCR2B/TCNT2/OCR2A/OCR2B write hook plan.md §6.2/§6.5 asks for
 *     so the OCR2B audio path (plan.md §6.5, milestone M2) sees every
 *     duty-cycle change.
 * Two deliberate, recorded translation notes (progress.txt, M1-b):
 *   1. Upstream computes the elapsed-cycle delta as a 32-bit int
 *      ((int)(Clock - LastTimerUpdate)) and the horizon with int arithmetic;
 *      the port keeps 32-bit deltas so the numbers match the golden reference
 *      (the upstream truncation only matters after ~134 s of emulation).
 *   2. UpdateTimers' own writes to TCNT0/TCNT1H/TCNT1L are stored directly.
 *      In C#/JS those writes pass through the observable registers, so the
 *      TCNT1H/TCNT1L hooks fire and set NextTimerEvent = Clock; combined with
 *      upstream's Math.Min(...) + "= Clock" tail that produces a horizon of
 *      2*Clock, and it makes the next evaluation run with a zero delta, which
 *      in C# throws and in JS turns the counter into NaN. Storing them directly
 *      gives the same horizon in every normal case (min(Clock, delta) + Clock
 *      == delta + Clock whenever delta < Clock + ClockSpeed) and cannot divide
 *      by zero. A delta of 0 also skips the timer blocks (no time passed).
 */
#include "timer.h"

#include "ctx.h"
#include "log.h"

#define GBUC_TIMER_SECOND  ((long)GBUC_CLOCK_HZ)   /* 16,000,000 cycles = 1 s */

/* AtmelIO.cs bit numbers. */
#define BIT_TOV0  0
#define BIT_TOV1  0
#define BIT_OCF1A 1

/* Gamebuino Classic: the library's 60 fps tick is timer 1 CTC with
 * OCR1A = 280 (AtmelProcessor.cs:1610 fires the compare on exactly that). */
#define GBUC_MILLIS_OCR1A 280

void gbuc_timer_invalidate(struct gbuc_ctx *ctx)
{
	/* AtmelProcessor.InvalidateTimers(): force an evaluation now. */
	ctx->next_timer_event = ctx->cycles;
}

static void invalidate_hook(void *user, struct gbuc_ctx *ctx, unsigned addr,
	uint8_t oldv, uint8_t newv)
{
	(void)user;
	(void)addr;
	(void)oldv;
	(void)newv;
	gbuc_timer_invalidate(ctx);
}

void gbuc_timer_attach_ocr2(struct gbuc_ctx *ctx, gbuc_io_write_fn fn, void *user)
{
	gbuc_bus_attach_write(ctx, GBUC_IO_TCCR2A, fn, user);
	gbuc_bus_attach_write(ctx, GBUC_IO_TCCR2B, fn, user);
	gbuc_bus_attach_write(ctx, GBUC_IO_TCNT2, fn, user);
	gbuc_bus_attach_write(ctx, GBUC_IO_OCR2A, fn, user);
	gbuc_bus_attach_write(ctx, GBUC_IO_OCR2B, fn, user);
}

void gbuc_timer_init(struct gbuc_ctx *ctx)
{
	gbuc_bus_attach_write(ctx, GBUC_IO_CLKPR, invalidate_hook, NULL);
	gbuc_bus_attach_write(ctx, GBUC_IO_TCCR0A, invalidate_hook, NULL);
	gbuc_bus_attach_write(ctx, GBUC_IO_TCCR0B, invalidate_hook, NULL);
	gbuc_bus_attach_write(ctx, GBUC_IO_TCCR1A, invalidate_hook, NULL);
	gbuc_bus_attach_write(ctx, GBUC_IO_TCCR1B, invalidate_hook, NULL);
	gbuc_bus_attach_write(ctx, GBUC_IO_TCNT1H, invalidate_hook, NULL);
	gbuc_bus_attach_write(ctx, GBUC_IO_TCNT1L, invalidate_hook, NULL);
}

/* AtmelProcessor.cs:1574 / :1600 prescaler table:
 * 0 stopped, 1..7 = 1, 8, 64, 128, 256, 1024, 1023 (which means 128*8). */
static long gbuc_prescale(int select, long cycles)
{
	static const long prescale[8] = { 0, 1, 8, 64, 128, 256, 1024, 128 * 8 };

	return cycles * prescale[select & 7];
}

void gbuc_timer_update(struct gbuc_ctx *ctx)
{
	int cycles = (int)(ctx->cycles - ctx->last_timer_update);
	uint8_t tccr0a = ctx->io[GBUC_IO_TCCR0A];
	uint8_t tccr0b = ctx->io[GBUC_IO_TCCR0B];
	uint8_t tccr1a = ctx->io[GBUC_IO_TCCR1A];
	uint8_t tccr1b = ctx->io[GBUC_IO_TCCR1B];
	uint8_t tifr0 = ctx->io[GBUC_IO_TIFR0];
	uint8_t tifr1 = ctx->io[GBUC_IO_TIFR1];
	int wgm0 = (tccr0a & 3) | ((tccr0b >> 1) & 4);
	int select0 = tccr0b & 7;
	int wgm1 = (tccr1a & 3) | ((tccr1b << 1) & 8);
	int select1 = tccr1b & 7;
	long horizon;

	if (cycles <= 0) {
		/* No time has passed: nothing to advance, and upstream's div would be
		 * 0 (a divide-by-zero in C, a NaN in the JS reference). Re-arm and go. */
		ctx->next_timer_event = ctx->cycles;
		ctx->last_timer_update = ctx->cycles;
		return;
	}

	/* AtmelProcessor.cs:1567 — minimum horizon of one second. */
	horizon = (long)cycles + GBUC_TIMER_SECOND;

	if (select0 != 0) {
		long div0 = gbuc_prescale(select0, (long)cycles);
		int tcnt0 = ctx->io[GBUC_IO_TCNT0] + (int)(ctx->timer0 / (uint32_t)div0);

		ctx->timer0 %= (uint32_t)div0;
		if (tcnt0 >= 0x100) {
			tcnt0 %= 0x100;
			tifr0 |= (uint8_t)(1u << BIT_TOV0);
			ctx->t0_ocf = 1;                 /* AtmelContext.Timer0OutputCompareFlag */
			ctx->interrupt_pending = 1;
		}
		ctx->io[GBUC_IO_TCNT0] = (uint8_t)tcnt0;
		switch (wgm0) {
		case 2:
			break;    /* CTC: upstream wires no compare flag for timer 0 */
		case 3:
			break;
		default:
			break;    /* normal, and upstream's two todo branches */
		}
		if (div0 * (long)(0x100 - tcnt0) < horizon)
			horizon = div0 * (long)(0x100 - tcnt0);
	}

	if (select1 != 0) {
		long div1 = gbuc_prescale(select1, (long)cycles);
		int tcnt1 = ((int)ctx->io[GBUC_IO_TCNT1H] << 8) + ctx->io[GBUC_IO_TCNT1L] +
			(int)(ctx->timer1 / (uint64_t)div1);
		int ocr1a = ((int)ctx->io[GBUC_IO_OCR1AH] << 8) + ctx->io[GBUC_IO_OCR1AL];

		ctx->timer1 %= (uint32_t)div1;
		if (tcnt1 >= 0x10000) {
			tcnt1 %= 0x10000;
			tifr1 |= (uint8_t)(1u << BIT_TOV1);
			ctx->t1_ovf = 1;                /* AtmelContext.Timer1OverflowFlag */
			ctx->interrupt_pending = 1;
		}
		ctx->io[GBUC_IO_TIFR1] = tifr1;
		ctx->io[GBUC_IO_TCNT1H] = (uint8_t)(tcnt1 >> 8);
		ctx->io[GBUC_IO_TCNT1L] = (uint8_t)tcnt1;

		switch (wgm1) {
		case 9:
			break;    /* phase correct PWM: upstream todo */
		case 15:
			break;    /* fast PWM: upstream todo */
		case 8:
			break;    /* phase and frequency correct PWM: upstream todo */
		case 4:
		case 12:      /* CTC */
			if (tcnt1 >= ocr1a) {
				tifr1 |= (uint8_t)(1u << BIT_TOV1);
				tifr1 |= (uint8_t)(1u << BIT_OCF1A);
				tifr1 |= (uint8_t)(1u << BIT_OCF1A);
				if (ocr1a == GBUC_MILLIS_OCR1A) {
					ctx->t1_ocf = 1;        /* AtmelContext.Timer1OutputCompareFlag */
					ctx->interrupt_pending = 1;
				}
				if (ocr1a > 0)
					tcnt1 %= ocr1a;
				ctx->io[GBUC_IO_TCNT1H] = (uint8_t)(tcnt1 >> 8);
				ctx->io[GBUC_IO_TCNT1L] = (uint8_t)tcnt1;
			}
			ctx->io[GBUC_IO_TIFR1] = tifr1;
			if (div1 * (long)(0x10000 - tcnt1) < horizon)
				horizon = div1 * (long)(0x10000 - tcnt1);
			break;
		default:      /* normal (0, 1, 2, 3, 5..7, 10, 11, 13, 14) */
			if (div1 * (long)(0x10000 - tcnt1) < horizon)
				horizon = div1 * (long)(0x10000 - tcnt1);
			break;
		}
	}

	ctx->io[GBUC_IO_TIFR0] = tifr0;
	ctx->io[GBUC_IO_TIFR1] = tifr1;
	if (horizon < 0)
		horizon = 0;                       /* upstream's Debug.Assert(>= 0) */
	ctx->next_timer_event = ctx->cycles + (uint64_t)horizon;
	ctx->last_timer_update = ctx->cycles;
}
