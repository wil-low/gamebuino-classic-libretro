/* GBUC — diagnostics implementation (see diag.h for the purpose)
 *
 * MIT — Gamebuino Classic (GBUC) libretro core, Copyright (c) 2026 Andrii Ivushkin.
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
#include "input.h"   /* GBUC_PORT_B/C/D for the PINx read census (plan2-port P0.4) */
#include "log.h"

/* Register bit numbers, per avr/iom328p.h (EECR is numbered from the LSB at both
 * spellings: EERE 0, EEPE 1, EEMPE 2, EERIE 3 - plan2-port §4 P2 names them). */
#define EECR_EERE   0u
#define EECR_EEPE   1u   /* the 328P name; EEWE is the legacy ATmega8 spelling */
#define EECR_EEMPE  2u
#define EECR_EERIE  3u
#define ADCSRA_ADSC 6u   /* avr/iom328p.h: ADCSRA = ADEN7 ADSC6 ADATE5 ADIF4 ADIE3 */
#define PORTB_CS    2u   /* PB2 = SD CARD ENABLE (CS), plan.md §2 */

#define BIT_(v, b) (((v) >> (b)) & 1u)

static uint32_t at(struct gbuc_ctx *ctx)
{
	return ctx ? ctx->pc : 0u;
}

/* ------------------------------------------------------------------ EEPROM */

/* The EEPROM census: diag's own chain entries on all four addresses. Since
 * plan2-port §4 P2 src/eeprom.c owns EECR's writes and fires LAST in that chain,
 * so `newv` here is the byte the GUEST wrote, not the byte the model stored (it
 * self-clears the strobes it consumed): the census is of the guest's touches.
 * The outcomes only the model knows (accepted / rejected / held / busy / EERDY)
 * arrive through gbuc_diag_eeprom_commit, _reject, _held, _busy and _eardy. */
static void eeprom_write(void *user, struct gbuc_ctx *ctx, unsigned addr,
	uint8_t oldv, uint8_t newv)
{
	struct gbuc_diag *d = (struct gbuc_diag *)user;

	(void)oldv;
	d->eeprom_w++;
	if (d->eeprom_pc == 0u)
		d->eeprom_pc = at(ctx);

	switch (addr) {
	case GBUC_IO_EEDR:  d->eedr_last  = newv; break;
	case GBUC_IO_EEARL: d->eearl_last = newv; break;
	case GBUC_IO_EEARH: d->eearh_last = newv; break;
	case GBUC_IO_EECR:
		d->eecr_last = newv;
		if (BIT_(newv, EECR_EEPE))  { d->eepe_set++;  }
		if (BIT_(newv, EECR_EEMPE)) { d->eemwe_set++; }
		if (BIT_(newv, EECR_EERIE)) { d->ee_eerie++;  }
		break;
	default: break;
	}
}

static uint8_t eeprom_read(void *user, struct gbuc_ctx *ctx, unsigned addr,
	uint8_t cur)
{
	struct gbuc_diag *d = (struct gbuc_diag *)user;

	(void)addr;
	d->eeprom_r++;
	if (d->eeprom_pc == 0u)
		d->eeprom_pc = at(ctx);
	return cur;   /* a census never changes the byte (ctx.c's depth-1 rule) */
}

void gbuc_diag_eeprom_commit(struct gbuc_diag *d)
{
	if (d != NULL) d->ee_ok++;
}

void gbuc_diag_eeprom_reject(struct gbuc_diag *d)
{
	if (d != NULL) d->ee_no++;
}

void gbuc_diag_eeprom_busy(struct gbuc_diag *d)
{
	if (d != NULL) d->ee_busy++;
}

void gbuc_diag_eeprom_eardy(struct gbuc_diag *d)
{
	if (d != NULL) d->ee_eardy++;
}

void gbuc_diag_eeprom_held(struct gbuc_diag *d)
{
	if (d != NULL) d->ee_held++;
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
	/* ADCSRA has two subscribers since plan2-port P0.2: the adc.c model (the
	 * conversion start, which reports through gbuc_diag_adc_write() below) and
	 * diag's own adcsra_write() counter on the same address. */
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

/* The ADCSRA write chain entry plan2-port P0.2 adds (adc.c owns the model hook on
 * the same address): a counter of the guest's own writes, with no model logic, so
 * it measures the fan-out without touching the machine. */
static void adcsra_write(void *user, struct gbuc_ctx *ctx, unsigned addr,
	uint8_t oldv, uint8_t newv)
{
	struct gbuc_diag *d = (struct gbuc_diag *)user;

	(void)ctx;
	(void)addr;
	(void)oldv;
	d->adcsra_w++;
	d->adcsra_last = newv;
}

/* Side effects the models REFUSED because ctx->active == 0 (plan2-port P0.2):
 * one counter per model, so the suppression is measured, not asserted. */
void gbuc_diag_adc_held(struct gbuc_diag *d)
{
	if (d == NULL) {
		return;
	}
	d->adc_held++;
}

void gbuc_diag_spi_held(struct gbuc_diag *d)
{
	if (d == NULL) {
		return;
	}
	d->spi_held++;
}

/* ------------------------------------------------------------------ ports */

/* PB2 = SD CARD ENABLE (CS): the §6.7 freeze watch. From plan2-port P0.2 this is
 * a bus hook of its own, attached at PORTB/DDRB/PORTC/PORTD: board.c's ioport
 * model is a subscriber of the same addresses, not a fan-out point (upstream's
 * shape: every device subscribes to the register it needs, LcdDevice.cs:110-113,
 * SPI.cs:32). Counters only, so the fan-out cannot change what a game sees. */
static void port_write(void *user, struct gbuc_ctx *ctx, unsigned addr,
	uint8_t oldv, uint8_t newv)
{
	struct gbuc_diag *d = (struct gbuc_diag *)user;

	(void)oldv;

	if (addr == GBUC_IO_PORTC) {
		d->portc_w++;
		return;
	}
	if (addr == GBUC_IO_PORTD) {
		d->portd_w++;
		return;
	}
	if (addr == GBUC_IO_PORTB) {
		d->portb_last = newv;
	} else if (addr == GBUC_IO_DDRB) {
		d->ddrb_last = newv;
	} else {
		return;
	}

	d->sd_cs_w++;
	/* CS is active low: PB2 an output and low == the game enabling the card. */
	if ((d->ddrb_last & (1u << PORTB_CS)) && !(d->portb_last & (1u << PORTB_CS))) {
		d->sd_cs_active++;
		if (!d->sd_seen) {
			d->sd_seen = 1;
			d->sd_pc = ctx ? ctx->pc : 0u;
			LOGI("diag: SD card enable (PB2) driven active at PC=0x%X — %s",
				(unsigned)d->sd_pc,
				d->sd_present
					? "the read-only card model answers it (plan2-port P4b, doc/sdcard.md)"
					: "no card image, so MISO keeps answering 0xFF (plan.md §6.7)");
		}
	}
}

/* PINx READ census (plan2-port §3 P0.4). A read hook of the same address as
 * board.c's pin model, attached LAST in the read chain, so it observes the byte the
 * guest actually gets: it returns `cur` untouched, which is the chain's identity
 * (src/ctx.c's gbuc_io_read pipeline), so the census cannot change what a game sees.
 * It answers the P0.4 question: does any title read PINx at all, which bits does it
 * ever observe, and what does it read on the FIRST read after reset (the level the
 * GBUC_PIN_IDLE_LOW axis moves). The census prints both accumulators: obs= is the OR
 * (which bits the guest ever saw high) and low= is the AND (which bits it ever saw
 * LOW) — a key press is only visible in the second one. */
static int pin_index(unsigned addr)
{
	if (addr == GBUC_IO_PINB) {
		return GBUC_PORT_B;
	}
	if (addr == GBUC_IO_PINC) {
		return GBUC_PORT_C;
	}
	if (addr == GBUC_IO_PIND) {
		return GBUC_PORT_D;
	}
	return -1;
}

static uint8_t pin_read(struct gbuc_diag *d, struct gbuc_ctx *ctx, int p, uint8_t cur)
{
	static const uint8_t ddr_of[3] = { GBUC_IO_DDRB, GBUC_IO_DDRC, GBUC_IO_DDRD };

	d->pin_r[p]++;
	d->pin_obs[p] = (uint8_t)(d->pin_obs[p] | cur);
	/* The OR alone cannot show a press: a bit that goes 1 -> 0 leaves the OR at 1.
	 * Accumulate the AND too, so "the guest read this bit low at least once" is a
	 * number, not a guess (AGENTS.md: silent input is not proof). */
	d->pin_low[p] = d->pin_r[p] == 1u ? cur : (uint8_t)(d->pin_low[p] & cur);
	if (!d->pin_first_seen) {
		d->pin_first_seen = 1;
		d->pin_first_port = (uint8_t)p;
		d->pin_first_val = cur;
		d->pin_first_ddr = ctx->io[ddr_of[p]];
		d->pin_first_frame = ctx->frames;
		d->pin_first_pc = ctx->pc;
	}
	return cur;
}

static uint8_t pin_read_hook(void *user, struct gbuc_ctx *ctx, unsigned addr,
	uint8_t cur)
{
	int p = pin_index(addr);

	if (p < 0 || ctx == NULL) {
		return cur;
	}
	return pin_read((struct gbuc_diag *)user, ctx, p, cur);
}

/* ------------------------------------------------------------------- USART */

/* Counters fed by src/usart.c, the module that owns UDR0/UCSR0A/UCSR0B (the spi.c
 * precedent below): a bus hook on an address a model owns counts the MODEL's own
 * stores as guest writes, which is what diag's old UDR0 hook did before plan2-port
 * P1 attached a model there. Counters only: no write to ctx->io, no veto, so the
 * census cannot change what a game sees. */
/* The audio census is fed by src/audio.c, which owns OCR2B (the spi/usart/eeprom
 * rule: a hook on an address a model owns would count the model's own stores as
 * guest writes, and audio.c has no store to OCR2B at all — it is a pure sink). */
void gbuc_diag_audio_write(struct gbuc_diag *d, uint8_t val)
{
	if (d == NULL) {
		return;
	}
	if (!d->audio_seen) {
		d->audio_seen = 1;
		d->audio_min = val;
		d->audio_max = val;
	} else {
		if (val < d->audio_min)
			d->audio_min = val;
		if (val > d->audio_max)
			d->audio_max = val;
	}
	d->audio_w++;
	if (val < 128u)
		d->audio_below128++;
	else if (val == 128u)
		d->audio_eq128++;
}

void gbuc_diag_audio_frame(struct gbuc_diag *d, unsigned samples, unsigned muted,
	uint64_t lost, int32_t peak, int32_t rms, unsigned mode, uint32_t d16,
	uint32_t hz100, uint64_t wave_changed, uint64_t wave_frozen)
{
	if (d == NULL) {
		return;
	}
	d->audio_samples += samples;
	d->audio_muted += muted;
	d->audio_lost = lost;
	d->audio_peak = peak;
	d->audio_rms = rms;
	d->audio_mode = (uint8_t)mode;
	d->audio_d16 = d16;
	d->audio_hz100 = hz100;
	d->audio_wave_changed = wave_changed;
	d->audio_wave_frozen = wave_frozen;
}

void gbuc_diag_usart_tx(struct gbuc_diag *d, uint8_t ch, uint64_t frame,
	uint32_t pc)
{
	if (d == NULL) {
		return;
	}
	d->usart_tx++;
	d->usart_last = ch;
	if (!d->usart_seen) {
		d->usart_seen = 1;
		d->usart_pc = pc;
		d->usart_frame = (uint32_t)frame;
	}
}

void gbuc_diag_usart_read(struct gbuc_diag *d)
{
	if (d == NULL) {
		return;
	}
	d->usart_rd++;
}

/* The TWI feeds (plan.md §12 OD-28): src/twi.c owns every TWI register, so these are the
 * only way the census moves — the spi/usart/eeprom precedent (see diag.h). */
void gbuc_diag_twi_write(struct gbuc_diag *d, unsigned reg, uint8_t val)
{
	if (d == NULL) {
		return;
	}
	switch (reg) {
	case GBUC_DIAG_TWI_TWCR: d->twi_cr_w++;  break;
	case GBUC_DIAG_TWI_TWSR: d->twi_sr_w++;  break;
	case GBUC_DIAG_TWI_TWDR: d->twi_dr_w++;  break;
	case GBUC_DIAG_TWI_TWAR: d->twi_ar_w++;  break;
	default: return;
	}
	(void)val;   /* the registers are plain storage in ctx->io; diag keeps counts, not copies */
}

void gbuc_diag_twi_op(struct gbuc_diag *d, unsigned kind, uint8_t status,
	uint32_t frame, uint32_t pc)
{
	if (d == NULL) {
		return;
	}
	switch (kind) {
	case GBUC_DIAG_TWI_OP:      d->twi_ops++;     break;
	case GBUC_DIAG_TWI_START:   d->twi_ops++; d->twi_starts++;  break;
	case GBUC_DIAG_TWI_RESTART: d->twi_ops++; d->twi_restarts++; break;
	case GBUC_DIAG_TWI_STOP:    d->twi_ops++; d->twi_stops++;   break;
	case GBUC_DIAG_TWI_NACK:    d->twi_ops++; d->twi_nacks++;   break;
	case GBUC_DIAG_TWI_IDLE:    d->twi_ops++; d->twi_idle++;    break;
	case GBUC_DIAG_TWI_OFF:     d->twi_off++;   break;
	case GBUC_DIAG_TWI_IRQ:     d->twi_irq++;   break;
	case GBUC_DIAG_TWI_SLAVE:   d->twi_slave++; break;
	case GBUC_DIAG_TWI_HELD:    d->twi_held++;  break;
	default: return;
	}
	if (status != 0u) {
		d->twi_status = status;
	}
	if (!d->twi_seen && kind != GBUC_DIAG_TWI_IRQ) {
		d->twi_seen = 1;
		d->twi_frame = frame;
		d->twi_pc = pc;
	}
}

void gbuc_diag_usart_held(struct gbuc_diag *d)
{
	if (d == NULL) {
		return;
	}
	d->usart_held++;
}

void gbuc_diag_usart_ucsr0a_w(struct gbuc_diag *d)
{
	if (d == NULL) {
		return;
	}
	d->usart_ucsr0a_w++;
}

void gbuc_diag_usart_ucsr0b_w(struct gbuc_diag *d)
{
	if (d == NULL) {
		return;
	}
	d->usart_ucsr0b_w++;
}

/* UBRR0L: the one USART register no model owns (the baud divisor, plan.md §6.8's
 * "no device attached"), so this census hook stays a plain write counter. */
static void usart_ubrr_write(void *user, struct gbuc_ctx *ctx, unsigned addr,
	uint8_t oldv, uint8_t newv)
{
	struct gbuc_diag *d = (struct gbuc_diag *)user;

	(void)ctx;
	(void)oldv;
	(void)addr;
	(void)newv;
	d->usart_ubrr_w++;
}

/* --------------------------------------------------------------------- SPI */

/* Counter feeds from src/spi.c, the module that owns SPDR/SPSR. It stays a
 * counter feed rather than a bus hook because the numbers diag reports are the
 * model's (subscribers reached, MISO byte answered, bytes assembled), which a
 * byte-only hook cannot see. Counters only: no write to ctx->io, no veto, so the
 * census cannot change what a game sees. */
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

/* ------------------------------------------------------- the read-only card */
/* Plan2-port §4 P4b (src/sd.c, doc/sdcard.md): the card model is a SPI subscriber
 * (SdDevice.cs:34), so it owns no register and diag has no hook for it — the
 * spi.c/usart.c precedent. Counters only, like every other diag leg. */

void gbuc_diag_sd_cmd(struct gbuc_diag *d, unsigned id)
{
	if (d == NULL || id >= sizeof(d->sd_cmd) / sizeof(d->sd_cmd[0])) {
		return;   /* an unknown id is a missing enum row, never a clamped counter */
	}
	d->sd_cmd[id]++;
}

void gbuc_diag_sd_gate(struct gbuc_diag *d)
{
	if (d == NULL) {
		return;
	}
	d->sd_gate++;
}

void gbuc_diag_sd_off(struct gbuc_diag *d)
{
	if (d == NULL) {
		return;
	}
	d->sd_off++;
}

void gbuc_diag_sd_bytes(struct gbuc_diag *d, unsigned n)
{
	if (d == NULL) {
		return;
	}
	d->sd_bytes += n;
}

void gbuc_diag_sd_read(struct gbuc_diag *d, int out_of_range, unsigned bytes_read)
{
	if (d == NULL) {
		return;
	}
	if (out_of_range) {
		d->sd_range++;
	}
	if (bytes_read < 512u) {
		d->sd_zeros += 512u - bytes_read;   /* golden's catch shape, SdDevice.cs:136 */
	}
}

void gbuc_diag_sd_wrap(struct gbuc_diag *d)
{
	if (d == NULL) {
		return;
	}
	d->sd_wrap++;
}

void gbuc_diag_sd_card(struct gbuc_diag *d, int present, uint64_t blocks)
{
	if (d == NULL) {
		return;
	}
	d->sd_present = present;
	d->sd_blocks = blocks;
}

/* ------------------------------------------------------------------ wiring */

void gbuc_diag_attach(struct gbuc_diag *d, struct gbuc_ctx *ctx)
{
	if (!d || !ctx)
		return;

	d->spm_ctx = ctx;      /* plan.md §12 OD-26: the self-programming census is read from the ctx */

	/* plan2-port P0.2: the bus is a CHAIN, so diag counters sit on the same
	 * addresses the models own instead of being fed by a fan-out dispatcher.
	 * Attach order is the firing order: board.c's ioport mirror first, then the
	 * device models, then these counters (a counter never vetoes, ctx.c's depth-1
	 * rule, so its position in the chain cannot change a byte). */
	gbuc_bus_attach_write(ctx, GBUC_IO_EEDR,  eeprom_write, d);
	gbuc_bus_attach_write(ctx, GBUC_IO_EEARL, eeprom_write, d);
	gbuc_bus_attach_write(ctx, GBUC_IO_EEARH, eeprom_write, d);
	/* EECR since plan2-port §4 P2: src/eeprom.c owns the address and fires LAST in
	 * the chain, so this counter sees the byte the GUEST wrote, not the byte the
	 * model ended up storing (the strobes it self-cleared) - the census is of the
	 * guest's touches, which is what the stub-era columns meant. The outcomes the
	 * guest cannot report (accepted/rejected/held/busy/EERDY) come from the model
	 * through gbuc_diag_eeprom_* below. */
	gbuc_bus_attach_write(ctx, GBUC_IO_EECR,  eeprom_write, d);
	gbuc_bus_attach_read (ctx, GBUC_IO_EECR,  eeprom_read,  d);
#if GBUC_EE_GOLDEN
	/* The read EEPROM.cs hooks (its EEDR read answering EEPROM[EEAR], :28-35). On
	 * the datasheet side EEDR has no read hook anywhere: the EERE strobe loads the
	 * array byte INTO the register (src/eeprom.c), so a read of it is not a model
	 * event. */
	gbuc_bus_attach_read (ctx, GBUC_IO_EEDR,  eeprom_read,  d);
#endif

	/* A poll written as SBIC/SBIS is invisible to both counters: src/cpu.c reads
	 * io[] directly for those two, so it is the EECR READ (IN, LDS) census that
	 * counts a busy-wait. */

	gbuc_bus_attach_write(ctx, GBUC_IO_ADMUX,  adc_write, d);
	gbuc_bus_attach_read (ctx, GBUC_IO_ADCSRA, adc_read,  d);
	/* The two-claimant address plan2-port §3 P1 names: adc.c owns the ADCSRA
	 * write hook (the conversion start), diag counts the same writes here. */
	gbuc_bus_attach_write(ctx, GBUC_IO_ADCSRA, adcsra_write, d);

	gbuc_bus_attach_write(ctx, GBUC_IO_UBRR0L, usart_ubrr_write, d);

	gbuc_bus_attach_write(ctx, GBUC_IO_PORTB, port_write, d);
	gbuc_bus_attach_write(ctx, GBUC_IO_DDRB,  port_write, d);
	gbuc_bus_attach_write(ctx, GBUC_IO_PORTC, port_write, d);
	gbuc_bus_attach_write(ctx, GBUC_IO_PORTD, port_write, d);

	/* plan2-port §3 P0.4: the PINx READ census. Second in the read chain, after
	 * board.c's pin model (models_attach runs first), and it answers with `cur`. */
	gbuc_bus_attach_read (ctx, GBUC_IO_PINB,  pin_read_hook, d);
	gbuc_bus_attach_read (ctx, GBUC_IO_PINC,  pin_read_hook, d);
	gbuc_bus_attach_read (ctx, GBUC_IO_PIND,  pin_read_hook, d);
}

/* ------------------------------------------------------------------ report */

void gbuc_diag_summary(const struct gbuc_diag *d, char *buf, size_t len)
{
	if (!d || !buf || len == 0u)
		return;

	snprintf(buf, len,
		"eeprom w=%llu r=%llu ok=%llu no=%llu busy=%llu held=%llu eardy=%llu "
		"EEPE=%d EEMPE=%d EERIE=%d addr=0x%02X%02X pc=0x%X"
		" | adc w=%llu r=%llu ADSC=%d conv=%llu adcsra w=%llu held=%llu mux=0x%02X pc=0x%X"
		" | sd cs=%llu active=%s pc=0x%X card=%s blocks=%llu cmd0=%llu cmd8=%llu "
		"cmd16=%llu cmd17=%llu cmd23=%llu cmd55=%llu cmd58=%llu acmd41=%llu other=%llu "
		"filler=%llu rd=%llu zero=%llu oob=%llu bytes=%llu gated=%llu off=%llu wrap=%llu"
		" | usart tx=%llu rd=%llu w=%llu/%llu ubrr=%llu held=%llu last=0x%02X f%u@0x%X"
		" | spi w=%llu active=%llu r=%llu bytes=%llu rx=%llu held=%llu bitbang=%llu sub=%u"
		" | ports c=%llu d=%llu"
		" | pin r=%llu/%llu/%llu obs=%02X/%02X/%02X low=%02X/%02X/%02X first=%c@f%u %02X ddr=%02X pc=%X"
		" | audio w=%llu range=%u..%u <128=%llu ==128=%llu s=%llu muted=%llu lost=%llu "
		"rms=%d peak=%d mode=%u d=%u f=%u.%02u dw=%llu frz=%llu"
		" | spm e=%llu l=%llu w=%llu f=%llu priv=%llu ee=%llu noen=%llu win=%llu stall=%llu"
		" | twi w=%llu/%llu/%llu/%llu ops=%llu sta=%llu rst=%llu sto=%llu nack=%llu "
		"idle=%llu off=%llu held=%llu irq=%llu slave=%llu sts=0x%02X f%u@0x%X",
		(unsigned long long)d->eeprom_w, (unsigned long long)d->eeprom_r,
		(unsigned long long)d->ee_ok,
		(unsigned long long)d->ee_no, (unsigned long long)d->ee_busy,
		(unsigned long long)d->ee_held, (unsigned long long)d->ee_eardy,
		(int)d->eepe_set, (int)d->eemwe_set, (int)d->ee_eerie,
		(unsigned)d->eearh_last, (unsigned)d->eearl_last, (unsigned)d->eeprom_pc,
		(unsigned long long)d->adc_w, (unsigned long long)d->adc_r,
		d->adsc_stuck, (unsigned long long)d->adc_conv,
		(unsigned long long)d->adcsra_w, (unsigned long long)d->adc_held,
		(unsigned)d->admux_last, (unsigned)d->adc_pc,
		(unsigned long long)d->sd_cs_w, d->sd_cs_active ? "yes" : "no", (unsigned)d->sd_pc,
			d->sd_present ? "read-only" : "none", (unsigned long long)d->sd_blocks,
			(unsigned long long)d->sd_cmd[0], (unsigned long long)d->sd_cmd[1],
			(unsigned long long)d->sd_cmd[2], (unsigned long long)d->sd_cmd[3],
			(unsigned long long)d->sd_cmd[4], (unsigned long long)d->sd_cmd[5],
			(unsigned long long)d->sd_cmd[6], (unsigned long long)d->sd_cmd[7],
			(unsigned long long)d->sd_cmd[8], (unsigned long long)d->sd_cmd[9],
			(unsigned long long)d->sd_reads, (unsigned long long)d->sd_zeros,
			(unsigned long long)d->sd_range, (unsigned long long)d->sd_bytes,
			(unsigned long long)d->sd_gate, (unsigned long long)d->sd_off,
			(unsigned long long)d->sd_wrap,
		(unsigned long long)d->usart_tx, (unsigned long long)d->usart_rd,
		(unsigned long long)d->usart_ucsr0a_w, (unsigned long long)d->usart_ucsr0b_w,
		(unsigned long long)d->usart_ubrr_w, (unsigned long long)d->usart_held,
		(unsigned)d->usart_last, (unsigned)d->usart_frame, (unsigned)d->usart_pc,
		(unsigned long long)d->spi_w, (unsigned long long)d->spi_active,
		(unsigned long long)d->spi_r, (unsigned long long)d->spi_delivered,
		(unsigned long long)d->spi_rx, (unsigned long long)d->spi_held,
		(unsigned long long)d->spi_bitbang,
		d->spi_sub_last,
		(unsigned long long)d->portc_w, (unsigned long long)d->portd_w,
		(unsigned long long)d->pin_r[GBUC_PORT_B],
		(unsigned long long)d->pin_r[GBUC_PORT_C],
		(unsigned long long)d->pin_r[GBUC_PORT_D],
		(unsigned)d->pin_obs[GBUC_PORT_B], (unsigned)d->pin_obs[GBUC_PORT_C],
		(unsigned)d->pin_obs[GBUC_PORT_D],
		(unsigned)d->pin_low[GBUC_PORT_B], (unsigned)d->pin_low[GBUC_PORT_C],
		(unsigned)d->pin_low[GBUC_PORT_D],
		d->pin_first_seen ? "BCD"[d->pin_first_port] : '-',
		(unsigned)d->pin_first_frame, (unsigned)d->pin_first_val,
		(unsigned)d->pin_first_ddr, (unsigned)d->pin_first_pc,
		(unsigned long long)d->audio_w,
		(unsigned)d->audio_min, (unsigned)d->audio_max,
		(unsigned long long)d->audio_below128, (unsigned long long)d->audio_eq128,
		(unsigned long long)d->audio_samples, (unsigned long long)d->audio_muted,
		(unsigned long long)d->audio_lost,
		(int)d->audio_rms, (int)d->audio_peak,
		(unsigned)d->audio_mode, (unsigned)(d->audio_d16 >> 8),
		(unsigned)(d->audio_hz100 / 100u), (unsigned)(d->audio_hz100 % 100u),
		(unsigned long long)d->audio_wave_changed,
		(unsigned long long)d->audio_wave_frozen
		,
		(unsigned long long)(d->spm_ctx ? d->spm_ctx->spm_erases : 0u),
		(unsigned long long)(d->spm_ctx ? d->spm_ctx->spm_loads : 0u),
		(unsigned long long)(d->spm_ctx ? d->spm_ctx->spm_pages : 0u),
		(unsigned long long)(d->spm_ctx ? d->spm_ctx->spm_fuses : 0u),
		(unsigned long long)(d->spm_ctx ? d->spm_ctx->spm_priv_fail : 0u),
		(unsigned long long)(d->spm_ctx ? d->spm_ctx->spm_ee_block : 0u),
		(unsigned long long)(d->spm_ctx ? d->spm_ctx->spm_noenable : 0u),
		(unsigned long long)(d->spm_ctx ? d->spm_ctx->spm_window_expired : 0u),
		(unsigned long long)(d->spm_ctx ? d->spm_ctx->spm_cycles : 0u),
		(unsigned long long)d->twi_cr_w, (unsigned long long)d->twi_sr_w,
		(unsigned long long)d->twi_dr_w, (unsigned long long)d->twi_ar_w,
		(unsigned long long)d->twi_ops, (unsigned long long)d->twi_starts,
		(unsigned long long)d->twi_restarts, (unsigned long long)d->twi_stops,
		(unsigned long long)d->twi_nacks, (unsigned long long)d->twi_idle,
		(unsigned long long)d->twi_off, (unsigned long long)d->twi_held,
		(unsigned long long)d->twi_irq, (unsigned long long)d->twi_slave,
		(unsigned)d->twi_status, (unsigned)d->twi_frame, (unsigned)d->twi_pc);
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
