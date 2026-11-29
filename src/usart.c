/* GBUC — USART0 / Serial model implementation (see usart.h for the port map)
 *
 * MIT — Gamebuino Classic (GBUC) libretro core, Copyright (c) 2026 Andrii Ivushkin.
 * See LICENSE (MIT), NOTICE and THIRD-PARTY.md.
 *
 * The four hooks are USART.cs's four subscriptions (:57-60), and the rules they
 * implement name their authority (plan2-port §6 fidelity order: hardware > golden >
 * invent). What the header states, in the order the code below applies it:
 * the datasheet's flag semantics (DS40011 §19.6.3 + §19.10.2), upstream's
 * constant read (USART.cs:64-67), upstream's empty write handler (:70-79), the
 * two UpdateInterruptFlags() call sites (:87, :100 — plan2-port §3 P0.7's re-arm,
 * ported, not collapsed) and the transmit log (:35-49, :94).
 */
#include "usart.h"

#include "bus.h"
#include "cpu.h"
#include "ctx.h"
#include "diag.h"
#include "log.h"

#include <stddef.h>

#define UDRE (1u << GBUC_UCSR0A_UDRE0)
#define TXC  (1u << GBUC_UCSR0A_TXC0)
#define RXC  (1u << GBUC_UCSR0A_RXC0)

/* The reset byte of UCSR0A. Hardware (DS40011 §19.10.2 "Initial Value" row):
 * RXC0 0, TXC0 0, UDRE0 1 -> 0x20 ("UDREn is set after a reset to indicate that
 * the Transmitter is ready"). Upstream: the register file is zeroed by ClearRAM,
 * and its read handler answers 0x60 whatever is stored, so the golden machine
 * boots with 0x00 stored and 0x60 read. A plain store, not gbuc_io_write(): the
 * seeding must not fire the chain, exactly like spi.c's last_portb seed. */
static uint8_t ucsra_reset(void)
{
#if GBUC_USART_GOLDEN
	return 0x00u;
#else
	return (uint8_t)UDRE;
#endif
}

/* Raise the transmitter's flags after a character was written to UDR0: the
 * transfer is over (the model completes it on the spot, usart.h), so the buffer
 * is empty again (UDRE0 = 1) and the frame has been shifted out (TXC0 = 1) —
 * DS40011 §19.6.3 for both, USART.cs:97 for TXC0. Written through gbuc_io_write
 * so the store path stays uniform with a guest write and the UCSR0A chain (our
 * write hook + diag's counter) sees it; `raising` makes our own write hook
 * self-accepting (ctx.c's depth-1 veto rule). */
static void tx_complete(struct gbuc_usart *u, struct gbuc_ctx *ctx)
{
	uint8_t v = ctx->io[GBUC_IO_UCSR0A];

	v = (uint8_t)((v & ~RXC) | UDRE | TXC);
	if (v == ctx->io[GBUC_IO_UCSR0A]) {
		return;   /* the flags already stand: a flag is not a counter */
	}
	u->raising = 1;
	gbuc_io_write(ctx, GBUC_IO_UCSR0A, v);
	u->raising = 0;
}

/* ---------------------------------------------------------- UDR0 write hook */

static void usart_udr0_write(void *user, struct gbuc_ctx *ctx, unsigned addr,
	uint8_t oldv, uint8_t newv)
{
	struct gbuc_usart *u = (struct gbuc_usart *)user;
	uint8_t seen;

	(void)addr;
	(void)oldv;

	u->tx++;
	u->last_char = newv;
	if (u->diag != NULL) {
		gbuc_diag_usart_tx(u->diag, newv, ctx->frames, ctx->pc);
	}

	/* The TransmitLog collector (USART.cs:35-49 + :94). plan.md §6.8 puts the
	 * characters in $LOGS_PATH/GBUC.txt; the flush level is DEBUG, which is the
	 * core option gbuc_logging (plan.md §6.10), so a game that prints does not
	 * fill the log file by default. The count is never gated: it is the diag
	 * column and the device-visible signal. A '\n' ends a line and is not stored. */
	if (newv == '\n') {
		gbuc_usart_flush(u);
	} else {
		if (u->line_n >= sizeof(u->line) - 1u) {
			gbuc_usart_flush(u);
		}
		u->line[u->line_n++] = (char)newv;
	}

	if (!ctx->active) {
		/* plan2-port §2 D11 + §3 P0.2: AtmelContext.Active (AtmelContext.cs:52-59)
		 * suppresses the register side effects of an access made outside the
		 * running machine. Here that is the TXC0 raise and the re-arm; the log and
		 * the count are census, not machine state, so they keep advancing. */
		u->held++;
		if (u->diag != NULL) {
			gbuc_diag_usart_held(u->diag);
		}
		return;
	}

	/* The rule speaks about the flag AS THE PROGRAM SEES IT, so the test uses the
	 * byte the read hook answers, spelled out per knob value instead of calling
	 * gbuc_io_read: the call would count itself in the model's read census
	 * (measured 2026-11-23: the golden side showed every write as ignored and the
	 * read census grew by the model's own probe). */
#if GBUC_USART_GOLDEN
	seen = (uint8_t)(UDRE | TXC);   /* USART.cs:66 answers the constant, whatever is stored */
#else
	seen = ctx->io[GBUC_IO_UCSR0A];
#endif
	if ((seen & UDRE) == 0u) {
		/* DS40011 §19.10.2: "Data written to UDRn when the UDREn Flag is not set
		 * will be ignored by the USART Transmitter." Counted, not applied: in a
		 * no-transfer-time model the only clear of UDRE0 is the dispatcher's own
		 * acknowledge of the UDRE vector (src/cpu.c), and applying the rule there
		 * would eat the interrupt-driven transmitter's write. The census says how
		 * often a transfer-time model would have to apply it. */
		u->ignored++;
	}

	if (!u->logged) {
		u->logged = 1;
		LOGI("usart: first TX char 0x%02X '%c' at PC=0x%X, UCSR0A=0x%02X "
			"(plan.md §6.8: TX goes to $LOGS_PATH/GBUC.txt)",
			(unsigned)newv, (newv >= 32u && newv < 127u) ? (char)newv : '.',
			(unsigned)ctx->pc, (unsigned)ctx->io[GBUC_IO_UCSR0A]);
	}

	tx_complete(u, ctx);
	gbuc_irq_rearm(ctx);   /* USART.cs:100 */
}

/* --------------------------------------------------------- UCSR0A read hook */

static uint8_t usart_ucsr0a_read(void *user, struct gbuc_ctx *ctx, unsigned addr,
	uint8_t cur)
{
	struct gbuc_usart *u = (struct gbuc_usart *)user;

	(void)addr;
	(void)ctx;   /* the knob-1 side answers a constant and needs no machine state */
	u->ucsra_r++;
	if (u->diag != NULL) {
		gbuc_diag_usart_read(u->diag);
	}

#if GBUC_USART_GOLDEN
	(void)cur;
	return (uint8_t)(UDRE | TXC);   /* USART.cs:66 verbatim: the constant, "the
	                                   * transmit buffer is always empty for now" */
#else
	return cur;   /* the live byte: the model keeps UDRE0/TXC0 in it (tx_complete),
	               * the write hook below applies the write-1-to-clear rules */
#endif
}

/* -------------------------------------------------------- UCSR0A write hook */

static void usart_ucsr0a_write(void *user, struct gbuc_ctx *ctx, unsigned addr,
	uint8_t oldv, uint8_t newv)
{
	struct gbuc_usart *u = (struct gbuc_usart *)user;
	uint8_t v;

	(void)addr;

	if (u->raising) {
		return;   /* the model's own flag store, see tx_complete: the census counts
		           * GUEST writes only (the ADCSRA counter pair of diag.h is the
		           * precedent for counting a model's own store, this one does not). */
	}
	u->ucsra_w++;
	if (u->diag != NULL) {
		gbuc_diag_usart_ucsr0a_w(u->diag);
	}
#if GBUC_USART_GOLDEN
	(void)oldv;
	(void)newv;   /* USART.cs:70-79: the write handler is EMPTY — upstream accepts
	               * the byte and the read handler ignores it (usart.h) */
	(void)ctx;
	(void)v;
#else
	/* The flags the model owns are kept from OLDV, never from ctx->io: gbuc_io_write
	 * stores the guest's byte BEFORE firing the chain (the §7.1 bus shape, handoff
	 * §7.1/T4), so reading the register inside the hook reads back the guest's own
	 * byte. Measured 2026-11-23: that read turned the 0x40 write of stage 13 A3 into
	 * 0x00, destroying UDRE0, and the stage's vector cadence with it. */
	/* DS40011 §19.10.2 bit by bit:
	 *   RXC0  no receiver is attached (plan.md §6.8) and "If the Receiver is
	 *         disabled, the receive buffer will be flushed and consequently the
	 *         RXCn bit will become zero" -> always 0;
	 *   TXC0  "cleared by writing a one to its bit location", else the model's
	 *         flag stays;
	 *   UDRE0 not guest-writable ("always write this bit to zero when writing the
	 *         UCSRnA Register", §19.6.3): the model's state stands;
	 *   FE0/DOR0/UPE0 "Always set this bit to zero when writing to UCSRnA" -> 0;
	 *   U2X0/MPCM0 are the guest's bits. */
	v = (uint8_t)(newv & GBUC_UCSR0A_GUEST);
	if ((newv & TXC) == 0u) {
		v = (uint8_t)(v | (oldv & TXC));
	}
	v = (uint8_t)(v | (oldv & UDRE));
	if (v != newv) {
		u->raising = 1;
		gbuc_io_write(ctx, GBUC_IO_UCSR0A, v);
		u->raising = 0;
	}
#endif
}

/* --------------------------------------------------------- UCSR0B write hook */

static void usart_ucsr0b_write(void *user, struct gbuc_ctx *ctx, unsigned addr,
	uint8_t oldv, uint8_t newv)
{
	struct gbuc_usart *u = (struct gbuc_usart *)user;

	(void)addr;
	(void)oldv;
	u->ucsrb_w++;
	if (u->diag != NULL) {
		gbuc_diag_usart_ucsr0b_w(u->diag);
	}

	/* USART.cs:81-89 verbatim: "is the Transmit Complete Interrupt flags being
	 * enabled? yep, so check if we need to generate an interrupt". The test is on
	 * the written byte, not on a 0->1 edge — upstream's own shape. */
	if ((newv & (1u << GBUC_UCSR0B_UDRIE0)) != 0u) {
		gbuc_irq_rearm(ctx);   /* USART.cs:87 */
	}
}

/* ------------------------------------------------------------------ wiring */

void gbuc_usart_flush(struct gbuc_usart *u)
{
	if (u == NULL || u->line_n == 0u) {
		return;
	}
	u->line[u->line_n] = '\0';
	u->tx_lines++;
	LOGD("usart tx: %s", u->line);
	u->line_n = 0u;
	u->line[0] = '\0';
}

void gbuc_usart_attach(struct gbuc_usart *u, struct gbuc_ctx *ctx,
	struct gbuc_diag *diag)
{
	if (u == NULL || ctx == NULL) {
		return;
	}
	u->diag = diag;
	u->raising = 0;
	u->tx = 0u;
	u->tx_lines = 0u;
	u->held = 0u;
	u->ignored = 0u;
	u->ucsra_r = 0u;
	u->ucsra_w = 0u;
	u->ucsrb_w = 0u;
	u->last_char = 0u;
	u->line_n = 0u;
	u->line[0] = '\0';
	u->logged = 0;

	ctx->io[GBUC_IO_UCSR0A] = ucsra_reset();

	gbuc_bus_attach_read (ctx, GBUC_IO_UCSR0A, usart_ucsr0a_read, u);
	gbuc_bus_attach_write(ctx, GBUC_IO_UCSR0A, usart_ucsr0a_write, u);
	gbuc_bus_attach_write(ctx, GBUC_IO_UCSR0B, usart_ucsr0b_write, u);
	gbuc_bus_attach_write(ctx, GBUC_IO_UDR0,   usart_udr0_write,  u);
}
