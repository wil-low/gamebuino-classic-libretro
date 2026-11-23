/* GBUC — diagnostics implementation (see diag.h for the purpose)
 *
 * MIT — Gamebuino Classic (GBUC) libretro core contributors, 2026.
 * See LICENSE (MIT), NOTICE and THIRD-PARTY.md.
 *
 * Every hook here does three things: store the byte the guest already wrote into
 * a "last seen" field, bump a counter, and remember the PC of the first touch.
 * None of them writes to ctx->io, so no hook vetoes or re-enters the bus
 * (src/ctx.c's depth-1 rule) and the guest sees exactly what the M1 model gives
 * it today.
 */
#include "diag.h"

#include <stdio.h>
#include <string.h>

#include "bus.h"
#include "ctx.h"
#include "log.h"

/* Register bit numbers, per avr/iom328p.h. */
#define EECR_EERE   0u
#define EECR_EEWE   1u
#define EECR_EEMWE  2u
#define ADCSRA_ADSC 6u   /* avr/iom328p.h: ADCSRA = ADEN7 ADSC6 ADATE5 ADIF4 ADIE3 */
#define PORTB_CS    2u   /* PB2 = SD CARD ENABLE (CS), plan.md §2 */

#define BIT_(v, b) (((v) >> (b)) & 1u)

static uint32_t at(struct gbuc_ctx *ctx)
{
	return ctx ? ctx->pc : 0u;
}

/* ------------------------------------------------------------------ EEPROM */

static void eeprom_write(void *user, struct gbuc_ctx *ctx, unsigned addr,
	uint8_t oldv, uint8_t newv)
{
	struct gbuc_diag *d = (struct gbuc_diag *)user;

	(void)oldv;
	d->eeprom_w++;
	if (d->eeprom_pc == 0u)
		d->eeprom_pc = at(ctx);

	switch (addr) {
	case GBUC_IO_EECR:
		d->eecr_last = newv;
		if (BIT_(newv, EECR_EEWE))  { d->eewe_set++;  d->eewe_stuck = 1; }
		if (BIT_(newv, EECR_EEMWE)) { d->eemwe_set++; }
		if (BIT_(newv, EECR_EERE))  { /* a read request: nothing to model here */ }
		break;
	case GBUC_IO_EEDR:  d->eedr_last  = newv; break;
	case GBUC_IO_EEARL: d->eearl_last = newv; break;
	case GBUC_IO_EEARH: d->eearh_last = newv; break;
	default: break;
	}
}

/* An EECR read is a poll. avr-libc's eeprom_write()/eeprom_read() spin on
 * EECR.EEWE/EEPE until the hardware clears it; with no §6.6 model it never
 * clears, so eeprom_r climbing into the millions is the signature of a game
 * stuck in that loop. */
static uint8_t eeprom_read(void *user, struct gbuc_ctx *ctx, unsigned addr,
	uint8_t cur)
{
	struct gbuc_diag *d = (struct gbuc_diag *)user;

	(void)ctx;
	(void)addr;
	d->eeprom_r++;
	return cur;   /* the stored byte, exactly as an unhooked read returns */
}

/* --------------------------------------------------------------------- ADC */

static void adc_write(void *user, struct gbuc_ctx *ctx, unsigned addr,
	uint8_t oldv, uint8_t newv)
{
	struct gbuc_diag *d = (struct gbuc_diag *)user;

	(void)oldv;
	d->adc_w++;
	if (d->adc_pc == 0u)
		d->adc_pc = at(ctx);

	if (addr == GBUC_IO_ADMUX) {
		d->admux_last = newv;
	}
	/* ADCSRA belongs to the adc.c model (one hook slot per address, src/bus.c),
	 * which reports its touches through gbuc_diag_adc_write() below. */
}

/* Fed by the adc.c model: every guest ADCSRA write, and every conversion the
 * model completed. */
void gbuc_diag_adc_write(struct gbuc_diag *d, uint8_t adcsra)
{
	if (d == NULL) {
		return;
	}
	d->adc_w++;
	d->adcsra_last = adcsra;
	if (BIT_(adcsra, ADCSRA_ADSC)) {
		d->adsc_set++;
		/* The pre-§6.8 build never cleared ADSC, which is the busy-wait
		 * signature; the model self-clears it, so a stuck bit here means the
		 * model did not answer (ADEN off). */
		d->adsc_stuck = 1;
	}
}

void gbuc_diag_adc_conv(struct gbuc_diag *d)
{
	if (d == NULL) {
		return;
	}
	d->adc_conv++;
	d->adsc_stuck = 0;   /* the conversion completed: the poll exits */
}

static uint8_t adc_read(void *user, struct gbuc_ctx *ctx, unsigned addr,
	uint8_t cur)
{
	struct gbuc_diag *d = (struct gbuc_diag *)user;

	(void)ctx;
	(void)addr;
	d->adc_r++;
	return cur;
}

/* ------------------------------------------------------ SD CS (PB2), USART */

void gbuc_diag_port_write(struct gbuc_diag *d, struct gbuc_ctx *ctx,
	unsigned addr, uint8_t newv)
{
	if (addr == GBUC_IO_PORTB)
		d->portb_last = newv;
	else if (addr == GBUC_IO_DDRB)
		d->ddrb_last = newv;
	else
		return;

	d->sd_cs_w++;
	/* CS is active low: PB2 an output and low == the game enabling the card. */
	if ((d->ddrb_last & (1u << PORTB_CS)) && !(d->portb_last & (1u << PORTB_CS))) {
		d->sd_cs_active++;
		if (!d->sd_seen) {
			d->sd_seen = 1;
			d->sd_pc = ctx ? ctx->pc : 0u;
			LOGI("diag: SD card enable (PB2) driven active at PC=0x%X — no SD "
				"emulation in v1 (plan.md §6.7), so a card-probing loop will not "
				"be answered", (unsigned)d->sd_pc);
		}
	}
}

static void usart_write(void *user, struct gbuc_ctx *ctx, unsigned addr,
	uint8_t oldv, uint8_t newv)
{
	struct gbuc_diag *d = (struct gbuc_diag *)user;

	(void)ctx;
	(void)oldv;
	(void)addr;
	d->usart_tx++;
	d->usart_last = newv;
}

/* --------------------------------------------------------------------- SPI */

/* Counter feeds from src/spi.c, the module that owns SPDR/SPSR (one hook slot
 * per address, src/bus.c — the ADCSRA precedent above). Counters only: no
 * write to ctx->io, no veto, so the census cannot change what a game sees. */
void gbuc_diag_spi_write(struct gbuc_diag *d, uint8_t spdr, int active,
	unsigned delivered)
{
	if (d == NULL) {
		return;
	}
	d->spi_w++;
	d->spdr_last = spdr;
	if (active) {
		d->spi_active++;
		if (delivered > 0u) {
			d->spi_delivered++;   /* bytes that reached the subscriber list */
		}
		d->spi_sub_last = delivered;
	}
}

void gbuc_diag_spi_read(struct gbuc_diag *d, uint8_t miso)
{
	if (d == NULL) {
		return;
	}
	d->spi_r++;
	d->miso_last = miso;
}

void gbuc_diag_spi_rx(struct gbuc_diag *d, uint8_t value)
{
	if (d == NULL) {
		return;
	}
	d->spi_rx++;
	d->miso_last = value;
}

void gbuc_diag_spi_bitbang(struct gbuc_diag *d, uint8_t byte)
{
	if (d == NULL) {
		return;
	}
	d->spi_bitbang++;
	(void)byte;
}

/* ------------------------------------------------------------------ wiring */

void gbuc_diag_attach(struct gbuc_diag *d, struct gbuc_ctx *ctx)
{
	if (!d || !ctx)
		return;

	/* Only addresses no model owns: ioport has PINx/PORTx/DDRx, spi.c has SPDR
	 * (and board.c fans out PORTC/PORTB). One slot per address, so these must
	 * not overlap a model's register. */
	gbuc_bus_attach_write(ctx, GBUC_IO_EECR,  eeprom_write, d);
	gbuc_bus_attach_write(ctx, GBUC_IO_EEDR,  eeprom_write, d);
	gbuc_bus_attach_write(ctx, GBUC_IO_EEARL, eeprom_write, d);
	gbuc_bus_attach_write(ctx, GBUC_IO_EEARH, eeprom_write, d);
	gbuc_bus_attach_read (ctx, GBUC_IO_EECR,  eeprom_read,  d);

	gbuc_bus_attach_write(ctx, GBUC_IO_ADMUX,  adc_write, d);
	gbuc_bus_attach_read (ctx, GBUC_IO_ADCSRA, adc_read,  d);

	gbuc_bus_attach_write(ctx, GBUC_IO_UDR0,   usart_write, d);
}

/* ------------------------------------------------------------------ report */

void gbuc_diag_summary(const struct gbuc_diag *d, char *buf, size_t len)
{
	if (!d || !buf || len == 0u)
		return;

	snprintf(buf, len,
		"eeprom w=%llu r=%llu EEWE=%d EEMWE=%d addr=0x%02X%02X pc=0x%X"
		" | adc w=%llu r=%llu ADSC=%d conv=%llu mux=0x%02X pc=0x%X"
		" | sd cs=%llu active=%s pc=0x%X"
		" | usart tx=%llu"
		" | spi w=%llu active=%llu r=%llu bytes=%llu rx=%llu bitbang=%llu sub=%u",
		(unsigned long long)d->eeprom_w, (unsigned long long)d->eeprom_r,
		d->eewe_stuck, (int)d->eemwe_set,
		(unsigned)d->eearh_last, (unsigned)d->eearl_last, (unsigned)d->eeprom_pc,
		(unsigned long long)d->adc_w, (unsigned long long)d->adc_r,
		d->adsc_stuck, (unsigned long long)d->adc_conv,
		(unsigned)d->admux_last, (unsigned)d->adc_pc,
		(unsigned long long)d->sd_cs_w, d->sd_cs_active ? "yes" : "no", (unsigned)d->sd_pc,
		(unsigned long long)d->usart_tx,
		(unsigned long long)d->spi_w, (unsigned long long)d->spi_active,
		(unsigned long long)d->spi_r, (unsigned long long)d->spi_delivered,
		(unsigned long long)d->spi_rx, (unsigned long long)d->spi_bitbang,
		d->spi_sub_last);
}

/* Progress = the panel is being REFRESHED, i.e. the game's Display::update() is
 * still sending MOSI bytes. That is the honest test, and it is what separates a
 * hang from a menu: a Gamebuino game that is sitting in a title screen waiting
 * for a key press still runs the library's pacing loop, which calls
 * Display::update() every frame, so `sent` keeps climbing with a pixel-identical
 * picture (lit unchanged). A game stuck in a loop that never reaches
 * Display::update() is the one that stops sending. lit alone is therefore only
 * context, never the trigger. */
int gbuc_diag_watch(struct gbuc_diag *d, uint64_t sent, uint64_t lit)
{
	int progressed;

	if (!d)
		return 0;

	progressed = (sent != d->last_sent);
	d->last_sent = sent;
	d->last_lit  = lit;

	if (progressed) {
		d->stuck_frames = 0u;
		if (d->stuck) {
			d->stuck = 0;
			d->announced = 0;
			return 2;   /* progress resumed after a stall */
		}
		return 0;
	}

	d->stuck_frames++;
	if (d->stuck_frames >= 3u && !d->stuck) {
		d->stuck = 1;
		if (!d->announced) {
			d->announced = 1;
			return 1;   /* newly announced stall */
		}
	}
	return 0;
}

void gbuc_diag_reset(struct gbuc_diag *d)
{
	if (!d)
		return;
	memset(d, 0, sizeof(*d));
}
