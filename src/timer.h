/* GBUC — timer model: the NextTimerEvent scheduler (plan.md §6.2, §6.5, handoff §7.2)
 *
 * MIT — Gamebuino Classic (GBUC) libretro core, Copyright (c) 2026 Andrii Ivushkin.
 * See LICENSE (MIT), NOTICE and THIRD-PARTY.md.
 *
 * Derived work (plan.md §4, OD-1 Option A) of Myndale/Simbuino's
 * Simbuino.Emulator/AtmelProcessor.cs — the timer parts: UpdateTimers()
 * (:1560-1631), InvalidateTimers() (:1633-1636), the prescaler table
 * (:1574/:1600), the WGM decode and the "ClockSpeed = 16000000 / NextTimerEvent /
 * LastTimerUpdate" scheduling fields (MIT, Copyright (c) 2014-2015 Mark Feldman)
 * — see THIRD-PARTY.md "C# source -> C module".
 *
 * Data-address constants: timer.c indexes ctx->io[] by DATA address (handoff §6
 * alias rule — TCCR0A is _SFR_IO8(0x24), so `in r24,0x24` and `lds r24,0x0044` are
 * the same register, data 0x44). The GBUC_IO_* names below are the timer-visible
 * subset of the ctx.h §6 block; the two spellings are byte-identical, so the
 * overlap is a legal C11 macro redefinition (6.10.2p2) and both headers stay
 * self-contained.
 */
#ifndef GBUC_TIMER_H
#define GBUC_TIMER_H

#include <stdint.h>

#include "bus.h"   /* gbuc_io_write_fn, the hook type attach_ocr2 takes */
#include "ctx.h"   /* struct gbuc_ctx, GBUC_CLOCK_HZ */

/* --- timer data addresses (handoff §6 list, cross-checked against iom328p.h:
 * _SFR_IO8(x) ⇒ data x + 0x20, _SFR_MEM8(y) ⇒ data y) ---------------------- */
#define GBUC_IO_TIFR0    0x35u   /* I/O 0x15 */
#define GBUC_IO_TIFR1    0x36u   /* I/O 0x16 */
#define GBUC_IO_TCCR0A   0x44u   /* I/O 0x24 */
#define GBUC_IO_TCCR0B   0x45u   /* I/O 0x25 */
#define GBUC_IO_TCNT0    0x46u   /* I/O 0x26 */
#define GBUC_IO_OCR0A    0x47u   /* I/O 0x27 */
#define GBUC_IO_OCR0B    0x48u   /* I/O 0x28 — backlight PWM (PD5) */
#define GBUC_IO_CLKPR    0x61u   /* _SFR_MEM8(0x61) */
#define GBUC_IO_TCCR1A   0x80u
#define GBUC_IO_TCCR1B   0x81u
#define GBUC_IO_TCNT1L   0x84u
#define GBUC_IO_TCNT1H   0x85u
#define GBUC_IO_OCR1AL   0x88u
#define GBUC_IO_OCR1AH   0x89u
#define GBUC_IO_TCCR2A   0xB0u
#define GBUC_IO_TCCR2B   0xB1u
#define GBUC_IO_TCNT2    0xB2u
#define GBUC_IO_OCR2A    0xB3u
#define GBUC_IO_OCR2B    0xB4u   /* SOUND PWM (PD3) write hook, plan.md §6.5 */

/* Attach the scheduler's invalidating write hooks (CLKPR, TCCR0A/B, TCCR1A/B,
 * TCNT1H/L — the registers AtmelContext.cs:254-291 wires). Call after
 * gbuc_bus_init(). Idempotent. */
void gbuc_timer_init(struct gbuc_ctx *ctx);

/* The M2 audio path (plan.md §6.5) wants every TCCR2A/TCCR2B/TCNT2/OCR2A/OCR2B
 * write, i.e. the whole 400 Hz→30 kHz PWM wiring, on its own hook + instance.
 * Upstream attaches a device to those registers the same way. */
void gbuc_timer_attach_ocr2(struct gbuc_ctx *ctx, gbuc_io_write_fn fn, void *user);

/* Force a timer evaluation at the current clock (AtmelProcessor.InvalidateTimers:
 * NextTimerEvent = Clock). Called by the register hooks, and by tests. */
void gbuc_timer_invalidate(struct gbuc_ctx *ctx);

/* Advance timer 0/timer 1 to ctx->cycles, raise the overflow/compare flags and
 * the single pending-interrupt flag, and re-arm ctx->next_timer_event
 * (AtmelProcessor.UpdateTimers). Safe with a zero delta — see the two
 * translation notes in src/timer.c. */
void gbuc_timer_update(struct gbuc_ctx *ctx);

#endif /* GBUC_TIMER_H */
