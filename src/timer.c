/* GBUC — timer model (plan.md §6.2 "timer.c — the NextTimerEvent scheduler")
 *
 * MIT — Gamebuino Classic (GBUC) libretro core, Copyright (c) 2026 Andrii Ivushkin.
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
#define BIT_OCF1B 2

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

/* AtmelProcessor.cs:25-26 prescaler table (the real ATmega328P select table:
 * 0 stopped, then 1, 8, 64, 256, 1024; selects 6/7 mean 1). The first cut had
 * the old ATmega8 values {1, 8, 64, 128, 256, 1024, 1023} - index 4 must be
 * 256, or a TCCR0B select of 4 prescales by 128 instead of 256. The "clock"
 * factor is ClockTable[CLKPR] = 2^CLKPR for CLKPR 0..8 (1 by default - it is
 * a DIVIDE factor, not a Hz; the first cut passed the delta-cycle count here,
 * which inflated div by six orders of magnitude and stopped the timers). */
static long gbuc_prescale(int select, long clock)
{
	static const long prescale[8] = { 0, 1, 8, 64, 256, 1024, 1, 1 };

	return clock * prescale[select & 7];
}

/* ClockTable[CLKPR] (AtmelProcessor.cs:25): 2^CLKPR for 0..8, 1 above. */
static long gbuc_clock_factor(const struct gbuc_ctx *ctx)
{
	int clkpr = ctx->io[GBUC_IO_CLKPR];

	if (clkpr < 0 || clkpr > 8)
		return 1;
	return 1L << clkpr;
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
	/* Upstream: (TCCR1B >> 1) & 0x0C — wgm bits 3-2 from TCCR1B bits 3-2.
	 * The first cut had (tccr1b << 1) & 8, which reads bit 2: with the real
	 * CTC encoding TCCR1B = 0x09 (WGM12 = bit 3) it decodes wgm = 0, normal
	 * mode, and the OCR1A == 280 Gamebuino millis tick never fires. */
	int wgm1 = (tccr1a & 3) | ((tccr1b >> 1) & 0x0C);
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
		long div0 = gbuc_prescale(select0, gbuc_clock_factor(ctx));
		int tcnt0;

		/* Upstream :1575-1577: Timer0 += cycles (the fractional cycle
		 * accumulator), THEN tcnt0 += Timer0/div, THEN Timer0 %= div.
		 * The first cut dropped the +=, so the accumulator never moved
		 * and TCNT0 never ticked. */
		ctx->timer0 += (uint32_t)cycles;
		tcnt0 = ctx->io[GBUC_IO_TCNT0] + (int)(ctx->timer0 / (uint32_t)div0);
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
		long div1 = gbuc_prescale(select1, gbuc_clock_factor(ctx));
		int tcnt1;
		int ocr1a = ((int)ctx->io[GBUC_IO_OCR1AH] << 8) + ctx->io[GBUC_IO_OCR1AL];

		ctx->timer1 += (uint32_t)cycles;        /* upstream :1597 */
		tcnt1 = ((int)ctx->io[GBUC_IO_TCNT1H] << 8) + ctx->io[GBUC_IO_TCNT1L] +
			(int)(ctx->timer1 / (uint64_t)div1);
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
				/* T16: no OCF1B here. CTC on OCR1A sets OCF1A only (iom328p.h
				 * WGM12: "Compare Match A"), and the frame tick is the TIMER1_COMPA
				 * vector (__vector_11, TIMSK1.OCIE1A) - see src/cpu.c's dispatcher
				 * table. Setting OCF1B here armed the compare-B row for a match that
				 * never happened. */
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
			/* CTC horizon: the next event is the COMPARE at OCR1A, not the
			 * 0x10000 overflow. The first cut used (0x10000 - tcnt1) here, so
			 * with the real CTC encoding the Gamebuino millis tick fired
			 * every ~65536 cycles instead of every OCR1A = 280. Upstream:
			 * "if (OCR1A > 0) NextTimerEvent = Math.Min(..., div1 * (OCR1A -
			 * tcnt1))". With ocr1a <= tcnt1 (after the modulo above tcnt1 is
			 * already < ocr1a; ocr1a == 0 keeps the overflow horizon like
			 * upstream, which skips the Min for a zero OCR1A). */
			if (ocr1a > tcnt1 && div1 * (long)(ocr1a - tcnt1) < horizon)
				horizon = div1 * (long)(ocr1a - tcnt1);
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
