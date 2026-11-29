/* GBUC — ATmega328P SPI model implementation (see spi.h for the port map)
 *
 * MIT — Gamebuino Classic (GBUC) libretro core, Copyright (c) 2026 Andrii Ivushkin.
 * See LICENSE (MIT), NOTICE and THIRD-PARTY.md.
 *
 * Translation of Myndale/Simbuino's Simbuino.Emulator/SPI.cs (MIT, Copyright
 * (c) 2014-2015 Mark Feldman), plan.md §4 OD-1 Option A; the line-by-line map
 * is in spi.h. The rules this file implements, with their authority named
 * (plan.md §4 fidelity order: hardware > golden > invent):
 *
 *   SPE = 1, SPDR write  -> broadcast the byte to every subscriber, then raise
 *     SPSR.SPIF. Upstream SPI.cs:61-74 ("broadcast the byte immediately" +
 *     "set the transfer complete flag"); hardware: writing SPDR starts a
 *     transfer and SPIF is set when it completes (DS40011 §17.6.1). The
 *     transfer completes here on the spot, which is plan.md §6.4's model of a
 *     ~2 MHz clock seen from a 16 MHz CPU, and it is what makes avr-libc's
 *     `SPI_transfer()` poll terminate.
 *   SPDR read -> the MISO byte (upstream's SPDR_ReadBuffer, SPI.cs:40-43). No
 *     slave drives it on this board, so it is 0xFF, plan.md §6.7's rule for the
 *     absent card. Upstream also clears SPSR.SPIF here (SPI.cs:45-49), which
 *     is plan2-port P0.1's acceptance bar and knob GBUC_SPIF_CLEAR_ON_READ=1;
 *     the datasheet's own clearing rule (§17.4: the vector, or read SPDR
 *     *followed by a write of SPSR*) is the measured 0 side of that knob.
 *   SPE = 0 -> SPDR is an ordinary register: no broadcast, no SPIF, and the
 *     read answers the stored byte (DS40011 §17.4 "When SPE = 0 ... SPDR
 *     functions as a general purpose I/O register"). Upstream has no SPE gate
 *     on the read path at all (its read answers the MISO buffer whatever SPE
 *     says) — divergence row in THIRD-PARTY.md.
 *   SPSR.SPIF is bit 7, SPCR.SPE is bit 6 (avr/iom328p.h). The transfer-complete
 *     vector (word 0x22) is gated on SPSR.SPIF + SPCR.SPIE by cpu.c's
 *     GBUC_IRQ_SPDR row, and both SPI event sites call gbuc_irq_rearm()
 *     (plan2-port §3 P0.7): SPI.cs:58 and :73 call AtmelContext
 *     .UpdateInterruptFlags() and that call is ported, not collapsed.
 */
#include "spi.h"

#include "bus.h"
#include "cpu.h"
#include "ctx.h"
#include "diag.h"
#include "log.h"

#include <stddef.h>

#define SPIF_BIT (1u << GBUC_SPSR_SPIF)
#define SPE_BIT  (1u << GBUC_SPCR_SPE)

static int spe_on(const struct gbuc_ctx *ctx)
{
	return (ctx->io[GBUC_IO_SPCR] & SPE_BIT) != 0u;
}

/* Raise SPSR.SPIF. Written through gbuc_io_write so the store path stays
 * uniform with a guest write (src/ctx.c), which also means the SPSR hook —
 * ours, in the GBUC_SPIF_CLEAR_ON_READ=0 build — sees it. `raising` is the
 * re-entry guard for that: our own raise must not be read as the datasheet's
 * "write of SPSR" clearing. */
static void spif_raise(struct gbuc_spi *s, struct gbuc_ctx *ctx)
{
	uint8_t v;

	if ((ctx->io[GBUC_IO_SPSR] & SPIF_BIT) != 0u) {
		return;   /* already set: a transfer-complete flag is not a counter */
	}
	v = (uint8_t)(ctx->io[GBUC_IO_SPSR] | SPIF_BIT);
	s->raising = 1;
	gbuc_io_write(ctx, GBUC_IO_SPSR, v);
	s->raising = 0;
	s->spif_set++;
}

/* Clear SPSR.SPIF on the spot (plain store, the same shape cpu.c's dispatcher
 * uses when it clears a source flag: the readable byte is ctx->io[], and the
 * IN/OUT veto path belongs to the instruction handlers, not to the model).
 * The bus store is kept uniform via gbuc_io_write so a diag/trace hook on SPSR
 * sees it. Only the GBUC_SPIF_CLEAR_ON_READ = 1 build clears here; in the 0
 * build the clear happens in the SPSR write hook below, and the vector clear is
 * cpu.c's own flag store (handoff §8.4). */
#if GBUC_SPIF_CLEAR_ON_READ
static void spif_clear(struct gbuc_spi *s, struct gbuc_ctx *ctx, const char *why)
{
	uint8_t v;

	if ((ctx->io[GBUC_IO_SPSR] & SPIF_BIT) == 0u) {
		return;
	}
	if (!ctx->active) {
		s->held++;   /* SPI.cs:45-49: `if (AtmelContext.Active)` wraps exactly this
		              * clear. An out-of-band read answers the MISO byte and leaves
		              * the flag alone, which is what the census counts here. */
		if (s->diag != NULL) {
			gbuc_diag_spi_held(s->diag);
		}
		return;
	}
	v = (uint8_t)(ctx->io[GBUC_IO_SPSR] & ~SPIF_BIT);
	s->raising = 1;   /* self-accepting: the SPSR hook must not re-clear */
	gbuc_io_write(ctx, GBUC_IO_SPSR, v);
	s->raising = 0;
	s->spif_clear++;
	(void)why;
}
#endif

/* --------------------------------------------------------- SPDR write hook */

static void spi_spdr_write(void *user, struct gbuc_ctx *ctx, unsigned addr,
	uint8_t oldv, uint8_t newv)
{
	struct gbuc_spi *s = (struct gbuc_spi *)user;
	unsigned i, delivered = 0u;

	(void)addr;
	(void)oldv;

	s->writes++;

	if (!spe_on(ctx)) {
		if (s->diag != NULL) {
			gbuc_diag_spi_write(s->diag, newv, 0, 0u);
		}
		return;   /* SPI disabled: SPDR is a plain register, the byte is stored
		           * by the bus and nothing else happens (spi.h) */
	}
	s->writes_active++;

	/* Upstream's OnReceivedByte event list (SPI.cs:12-13, :68-69): every
	 * subscriber sees the byte, in attach order. The panel is subscriber 0 on
	 * a Gamebuino (plan.md §6.4); the SD device joins at plan2-port P4. */
	for (i = 0u; i < s->sub_n; i++) {
		if (s->sub[i] != NULL) {
			s->sub[i](s->sub_user[i], newv);
			delivered++;
		}
	}
	s->delivered += (delivered > 0u) ? 1u : 0u;   /* bytes broadcast, not deliveries:
	                                          * the log column "bytes=" */
	s->fanout += delivered;                     /* total subscriber deliveries */

	spif_raise(s, ctx);
	gbuc_irq_rearm(ctx);      /* SPI.cs:73 — upstream calls UpdateInterruptFlags()
	                           * on the same line as the SPIF set. plan2-port P0.7:
	                           * the call is ported, and at GBUC_IRQ_QUEUE=1 the
	                           * queue it fills is what arms the vector. */

	if (!s->logged) {
		s->logged = 1;
		LOGI("spi: first transfer: 0x%02X to %u subscriber(s) at PC=0x%X, "
			"SPSR.SPIF set (SPCR=0x%02X, plan.md §6.4)",
			(unsigned)newv, delivered, (unsigned)ctx->pc,
			(unsigned)ctx->io[GBUC_IO_SPCR]);
	}
	if (s->diag != NULL) {
		gbuc_diag_spi_write(s->diag, newv, 1, delivered);
	}
}

/* ---------------------------------------------------------- SPDR read hook */

static uint8_t spi_spdr_read(void *user, struct gbuc_ctx *ctx, unsigned addr,
	uint8_t cur)
{
	struct gbuc_spi *s = (struct gbuc_spi *)user;

	(void)addr;
	s->reads++;

	if (!spe_on(ctx)) {
		return cur;   /* plain register: the byte that is stored there */
	}

#if GBUC_SPIF_CLEAR_ON_READ
	spif_clear(s, ctx, "read");
#else
	/* Datasheet rule: the read only *arms* the clear; SPSR written afterwards
	 * completes it (the SPSR write hook below). ctx->active == 0 does not even
	 * arm it: an out-of-band read must leave the machine as it found it
	 * (AtmelContext.cs:52-59). */
	if (ctx->active) {
		s->miso_read = 1;
	} else {
		s->held++;
		if (s->diag != NULL) {
			gbuc_diag_spi_held(s->diag);
		}
	}
#endif

	if (s->diag != NULL) {
		gbuc_diag_spi_read(s->diag, s->read_buffer);
	}
	return s->read_buffer;
}

#if !GBUC_SPIF_CLEAR_ON_READ
/* SPSR write hook, present only in the datasheet-side build: "SPIF is cleared
 * by a read of the SPI Data register followed by a write to the SPI Status
 * register" (DS40011 §17.4). The veto re-enters this hook with the cleared
 * value, so it is self-accepting (src/ctx.c's depth-1 rule). */
static void spi_spsr_write(void *user, struct gbuc_ctx *ctx, unsigned addr,
	uint8_t oldv, uint8_t newv)
{
	struct gbuc_spi *s = (struct gbuc_spi *)user;

	(void)addr;
	(void)oldv;

	if (s->raising) {
		return;               /* the model's own SPIF raise/raise-clear */
	}
	if (!s->miso_read) {
		return;               /* no preceding SPDR read: nothing to clear */
	}
	s->miso_read = 0;
	if ((newv & SPIF_BIT) != 0u) {
		gbuc_io_write(ctx, GBUC_IO_SPSR, (uint8_t)(newv & ~SPIF_BIT));
		s->spif_clear++;
	}
}
#endif

/* --------------------------------------------------- slave -> master byte */

void gbuc_spi_receive_byte(struct gbuc_spi *s, struct gbuc_ctx *ctx,
	uint8_t value)
{
	if (s == NULL || ctx == NULL) {
		return;
	}
	s->read_buffer = value;   /* SPI.cs:15 SPDR_ReadBuffer */
	s->rx++;
	spif_raise(s, ctx);       /* SPI.cs:57 "set the SPIF flag" */
	gbuc_irq_rearm(ctx);      /* SPI.cs:58 — see spi_spdr_write(): the re-arm call */
	if (s->diag != NULL) {
		gbuc_diag_spi_rx(s->diag, value);
	}
}

/* --------------------------------------------------- the bit-bang path (knob) */

/* Upstream SPI.cs:32 subscribes OnClkChanged to port B's write register itself:
 * the SPI model listens to its own clock line, the ioport model is only another
 * subscriber of the same address (plan2-port P0.2's fan-out chain). Compiled in
 * only when the knob is on, so the default build spends no chain slot on PORTB. */
#if GBUC_SPI_BITBANG
static void spi_portb_write(void *user, struct gbuc_ctx *ctx, unsigned addr,
	uint8_t oldv, uint8_t newv)
{
	(void)addr;
	(void)oldv;
	gbuc_spi_port_write((struct gbuc_spi *)user, ctx, newv);
}
#endif

void gbuc_spi_port_write(struct gbuc_spi *s, struct gbuc_ctx *ctx,
	uint8_t portb)
{
	uint8_t old;

	if (s == NULL || ctx == NULL) {
		return;
	}
	old = s->last_portb;
	s->last_portb = portb;

#if GBUC_SPI_BITBANG
	/* SPI.cs:76-106 OnClkChanged, guard verbatim. */
	if (spe_on(ctx)) {
		return;   /* upstream's inverted guard, SPI.cs:79 */
	}
	if (((old ^ portb) & GBUC_SPI_BB_SCLK) == 0u) {
		return;   /* the clock bit did not move */
	}
	if ((portb & GBUC_SPI_BB_SCLK) == 0u) {
		return;   /* not a rising edge */
	}
	s->bb_edges++;
	s->bb_byte = (uint8_t)(s->bb_byte << 1);
	if ((portb & GBUC_SPI_BB_SDIN) != 0u) {
		s->bb_byte |= 1u;
	}
	s->bb_bit++;
	if (s->bb_bit < 8u) {
		return;
	}
	s->bb_bit = 0u;
	s->bb_bytes++;
	if (s->diag != NULL) {
		gbuc_diag_spi_bitbang(s->diag, s->bb_byte);
	}
	for (unsigned i = 0u; i < s->sub_n; i++) {
		if (s->sub[i] != NULL) {
			s->sub[i](s->sub_user[i], s->bb_byte);
		}
	}
	s->bb_byte = 0u;
#else
	(void)old;
#endif
}

/* ------------------------------------------------------------------ wiring */

void gbuc_spi_init(struct gbuc_spi *s)
{
	unsigned i;

	if (s == NULL) {
		return;
	}
	for (i = 0u; i < GBUC_SPI_SUBSCRIBERS; i++) {
		s->sub[i] = NULL;
		s->sub_user[i] = NULL;
	}
	s->sub_n = 0u;
	s->read_buffer = 0xFFu;   /* plan.md §6.7: no card, MISO idles high */
	s->bb_byte = 0u;
	s->bb_bit = 0u;
	s->miso_read = 0u;
	s->last_portb = 0u;
	s->writes = 0u;
	s->writes_active = 0u;
	s->reads = 0u;
	s->rx = 0u;
	s->delivered = 0u;
	s->fanout = 0u;
	s->spif_set = 0u;
	s->spif_clear = 0u;
	s->held = 0u;
	s->bb_edges = 0u;
	s->bb_bytes = 0u;
	s->raising = 0;
	s->logged = 0;
}

int gbuc_spi_subscribe(struct gbuc_spi *s, gbuc_spi_byte_fn fn, void *user)
{
	if (s == NULL || fn == NULL || s->sub_n >= GBUC_SPI_SUBSCRIBERS) {
		return -1;
	}
	s->sub[s->sub_n] = fn;
	s->sub_user[s->sub_n] = user;
	s->sub_n++;
	return 0;
}

void gbuc_spi_attach(struct gbuc_spi *s, struct gbuc_ctx *ctx,
	struct gbuc_diag *diag)
{
	if (s == NULL || ctx == NULL) {
		return;
	}
	gbuc_spi_init(s);
	s->diag = diag;
	s->last_portb = ctx->io[GBUC_IO_PORTB];

	gbuc_bus_attach_write(ctx, GBUC_IO_SPDR, spi_spdr_write, s);
	gbuc_bus_attach_read(ctx, GBUC_IO_SPDR, spi_spdr_read, s);
#if !GBUC_SPIF_CLEAR_ON_READ
	gbuc_bus_attach_write(ctx, GBUC_IO_SPSR, spi_spsr_write, s);
#endif
#if GBUC_SPI_BITBANG
	gbuc_bus_attach_write(ctx, GBUC_IO_PORTB, spi_portb_write, s);   /* SPI.cs:32 */
#endif
}
