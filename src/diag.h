/* GBUC — diagnostics: stub-touch counters + the progress watch
 *
 * MIT — Gamebuino Classic (GBUC) libretro core contributors, 2026.
 * See LICENSE (MIT), NOTICE and THIRD-PARTY.md.
 *
 * Why this exists: plan.md §6.6 (EEPROM), §6.7 (SD CS) and §6.8 (ADC, backlight,
 * I2C, USART) are M2-M4 work, so in the M1 build a game that touches those
 * registers talks to nothing. The failure mode is a guest busy-wait: avr-libc's
 * eeprom_write()/analogRead() poll EECR.EEWE / ADCSRA.ADSC until the hardware
 * clears the bit, and no model clears it, so the game spins forever with a
 * perfectly healthy CPU - no halt, nothing in the log. That is the shape of the
 * braverats "hangs after the 1st turn" device report (progress.txt 2026-11-21),
 * and it needs specific inputs, so it cannot be reproduced with hostview's
 * scripted presses.
 *
 * This module counts those touches (and the reads that poll them) and watches for
 * a panel that stops changing, so a device log says WHERE a game is stuck
 * without turning on the per-frame DEBUG firehose. It is a counter, not a model:
 * it never clears a bit, never synthesises a value, never vetoes a write, so it
 * cannot change what a game sees (plan.md §6.6/§6.7/§6.8 stay the modules that
 * do the modelling).
 */
#ifndef GBUC_DIAG_H
#define GBUC_DIAG_H

#include <stdint.h>
#include <stddef.h>

struct gbuc_ctx;

struct gbuc_diag {
	/* EEPROM (§6.6): writes to EECR/EEDR/EEARL/EEARH and the EECR polls.
	 * A huge eeprom_r with eewe_stuck != 0 is the busy-wait signature. */
	uint64_t eeprom_w, eeprom_r, eewe_set, eemwe_set, eepe_set;
	uint8_t  eecr_last, eearl_last, eearh_last, eedr_last;
	int      eewe_stuck;      /* last EECR write set EEWE; never cleared */
	uint32_t eeprom_pc;       /* PC (word address) of the first EEPROM touch */

	/* ADC (§6.8): writes to ADCSRA/ADMUX, the ADSC polls and the conversions the
	 * adc.c model completed. adsc_stuck stayed 1 in the pre-§6.8 build (the
	 * busy-wait signature); with the model attached ADSC self-clears, so a big
	 * adsc_set with adc_conv == 0 is the signature of an app that starts
	 * conversions with ADEN off. */
	uint64_t adc_w, adc_r, adsc_set, adc_conv;
	uint64_t adcsra_w;      /* guest writes to ADCSRA, counted by diag's OWN chain
	                         * entry (plan2-port P0.2: adc.c's model hook and this one
	                         * are two subscribers of the same address) */
	uint64_t adc_held;      /* conversion starts refused: ctx->active == 0 (§P0.2) */
	uint8_t  adcsra_last, admux_last;
	int      adsc_stuck;
	uint32_t adc_pc;

	/* Port bytes diag sees through its own chain entries (plan2-port P0.2): the
	 * ioport model is a subscriber of the same addresses, so these count what the
	 * fan-out delivered, not what a dispatcher forwarded. */
	uint64_t portc_w, portd_w;

	/* PINx READ census (plan2-port §3 P0.4): which of the three pin bytes the guest
	 * reads at all, which bits it ever observes, and the FIRST read after reset (the
	 * value, the DDRx that made those bits inputs, the frame, the PC). This is the
	 * census P0.4's acceptance bar asks for: it says whether any title can see the
	 * GBUC_PIN_IDLE_LOW difference at all. Indexed by GBUC_PORT_B/C/D. */
	uint64_t pin_r[3];
	uint8_t  pin_obs[3];        /* OR of every value the guest read from PINx */
	uint8_t  pin_first_port;    /* the earliest PINx read after reset */
	uint8_t  pin_first_val;
	uint8_t  pin_first_ddr;
	uint32_t pin_first_frame;
	uint32_t pin_first_pc;
	int      pin_first_seen;

	/* SD card enable, PB2 (§6.7 + §2 pin map): CS driven active while PB2 is
	 * an output. Counted; the M3 freeze policy will act on it. */
	uint64_t sd_cs_w, sd_cs_active;
	uint8_t  ddrb_last, portb_last;
	int      sd_seen;
	uint32_t sd_pc;

	/* USART TX (§6.8 + plan2-port §4 P1): the characters the game printed, the UCSR0A
	 * reads that poll it, the control-register writes, the writes ctx->active refused,
	 * and the first touch (frame + PC). Fed by src/usart.c, which owns UDR0/UCSR0A/
	 * UCSR0B — the spi.c precedent below, so diag has NO hook on the addresses the
	 * model owns (a hook there would count the model's own stores as guest writes).
	 * UBRR0L is the one USART address no model owns, so its census hook lives here. */
	uint64_t usart_tx, usart_rd, usart_ucsr0a_w, usart_ucsr0b_w, usart_ubrr_w, usart_held;
	uint8_t  usart_last;
	int      usart_seen;
	uint32_t usart_frame;
	uint32_t usart_pc;

	/* SPI (plan2-port P0.1, src/spi.c): SPDR writes, the SPE=1 subset of them,
	 * bytes broadcast to subscribers, MISO reads, bytes a slave published, and
	 * bytes assembled by the software-SPI bit-bang (knob GBUC_SPI_BITBANG).
	 * Fed by src/spi.c, which owns SPDR/SPSR, so diag has no hook there (the
	 * ADCSRA precedent above). */
	uint64_t spi_w, spi_active, spi_delivered, spi_r, spi_rx, spi_bitbang;
	uint64_t spi_held;      /* SPDR reads whose SPIF clear was skipped: the census
	                         * of SPI.cs:45's `if (AtmelContext.Active)` gate */
	uint8_t  spdr_last, miso_last;
	unsigned spi_sub_last;    /* subscribers the last transfer reached */
	uint32_t spi_pc;

	/* Progress watch, fed once per watched frame with the panel counters.
	 * "progress" = panel refresh bytes advanced (see diag.c: a menu that draws
	 * the same picture every frame still advances them, so it is not a stall). */
	uint64_t last_sent, last_lit;
	uint32_t stuck_frames;    /* consecutive watches with no panel traffic */
	int      stuck;           /* 1 once a stall was announced */
	int      announced;       /* log each transition once */
};

/* Attach the diagnostic hooks to one machine. Call after gbuc_ctx_init() (which
 * clears the hook tables) and after the models that own addresses: plan2-port P0.2
 * made every address a CHAIN (src/bus.h), so diag's counters subscribe next to
 * the ioport mirror, the ADC model and the panel — the attach order is the firing
 * order, and a counter never vetoes, so it cannot change what a game sees. */
void gbuc_diag_attach(struct gbuc_diag *d, struct gbuc_ctx *ctx);

/* Fed by the ADCSRA/PORTx write chain entries (the PB2/SD CS watch, the ADCSRA
 * census, the PC/PD census). */
void gbuc_diag_adc_held(struct gbuc_diag *d);
void gbuc_diag_spi_held(struct gbuc_diag *d);

/* Feed the ADC watch from the adc.c model (it owns ADCSRA, so diag has no hook
 * there): one call per guest ADCSRA write, one per completed conversion. */
void gbuc_diag_adc_write(struct gbuc_diag *d, uint8_t adcsra);
void gbuc_diag_adc_conv(struct gbuc_diag *d);

/* Fed by the spi.c model (it owns SPDR/SPSR): one call per guest SPDR write
 * (with how many subscribers received it), per SPDR read (with the MISO byte
 * answered), per byte a slave published, and per bit-bang byte. */
void gbuc_diag_spi_write(struct gbuc_diag *d, uint8_t spdr, int active,
	unsigned delivered);
void gbuc_diag_spi_read(struct gbuc_diag *d, uint8_t miso);
void gbuc_diag_spi_rx(struct gbuc_diag *d, uint8_t value);
void gbuc_diag_spi_bitbang(struct gbuc_diag *d, uint8_t byte);

/* Feed the USART census from the usart.c model (it owns UDR0/UCSR0A/UCSR0B):
 * one call per transmitted character (with the byte), per UCSR0A read, per
 * UCSR0A/UCSR0B guest write, and per write ctx->active refused (D11). */
void gbuc_diag_usart_tx(struct gbuc_diag *d, uint8_t ch, uint64_t frame,
	uint32_t pc);
void gbuc_diag_usart_read(struct gbuc_diag *d);
void gbuc_diag_usart_held(struct gbuc_diag *d);
void gbuc_diag_usart_ucsr0a_w(struct gbuc_diag *d);
void gbuc_diag_usart_ucsr0b_w(struct gbuc_diag *d);

/* One-line summary for the log: "eeprom w=.. r=.. EEWE=1 pc=0x.. | adc ... |
 * sd ... | usart ...". Returns buf for chaining.
 * GBUC_DIAG_SUMMARY_LEN is the buffer callers must pass: the longest line the
 * counters can print was measured at 316 bytes (moumou.ino.hex, 120 frames,
 * plan2-port P0.4) and at 358 bytes with the P1 usart column (same title, same
 * run: `tests/probe_restart tests/games/moumou.ino.hex 120 8=256 20=0`, the
 * `diag:` line, 355 B on the other four titles), and every column added since
 * (spi, ports, pin, usart) has grown it, so the call sites use the constant
 * rather than a local guess. */
#define GBUC_DIAG_SUMMARY_LEN 448
void gbuc_diag_summary(const struct gbuc_diag *d, char *buf, size_t len);

/* Called once per watched frame (every 60 frames from libretro.c).
 * `sent` = panel refresh bytes (lcd.bytes_data), `lit` = lit pixels, context only.
 * Returns 0 = progressing/nothing to say, 1 = stall newly detected (3 watches,
 * ~3 s, with no panel refresh at all), 2 = panel refresh resumed after a stall. */
int gbuc_diag_watch(struct gbuc_diag *d, uint64_t sent, uint64_t lit);

/* Reset the counters (new content / reset). Hooks are not touched. */
void gbuc_diag_reset(struct gbuc_diag *d);

#endif /* GBUC_DIAG_H */
