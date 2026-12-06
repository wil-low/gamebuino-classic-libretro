/* GBUC — diagnostics: stub-touch counters + the progress watch
 *
 * MIT — Gamebuino Classic (GBUC) libretro core, Copyright (c) 2026 Andrii Ivushkin.
 * See LICENSE (MIT), NOTICE and THIRD-PARTY.md.
 *
 * Why this exists: a game that touches a register the engine does not model talks
 * to nothing. The failure mode is a guest busy-wait: avr-libc's eeprom_write()
 * and analogRead() poll EECR.EEPE / ADCSRA.ADSC until the hardware clears the
 * bit, and while no model clears it the game spins forever with a perfectly
 * healthy CPU - no halt, nothing in the log. That is the shape of the braverats
 * "hangs after the 1st turn" device report (progress.txt 2026-11-21), and it
 * needs specific inputs, so it cannot be reproduced with hostview's scripted
 * presses.
 *
 * The census outlived the stubs: §6.8 ADC and §6.6 EEPROM have models now
 * (plan2-port P1, P2), §6.7 SD CS, I2C and the backlight do not. The counters
 * stay because they are what a device log quotes, and because a model that
 * self-clears a strobe changes how far a game gets - moumou.ino.hex reaches the
 * high-score save and halts with the stub (stalls=383) and runs clean with the
 * EEPROM model (halts=0), which is a measurement only the counters name.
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
	/* EEPROM (§6.6 + plan2-port §4 P2, src/eeprom.c). Writes to EEDR/EEARL/EEARH are
	 * counted by diag's own chain entries; EECR is OWNED by the model, so its writes
	 * and its polls are fed by the model (the spi.c/usart.c precedent: a hook on an
	 * address a model owns counts the model's own stores as guest writes).
	 *
	 * Before P2 the busy-wait signature was a huge eeprom_r with eewe_stuck != 0 -
	 * no model cleared EEPE, so avr-libc's `sbic EECR,EEPE` loop spun (the shape of
	 * the braverats device report). With the model attached the bit self-clears, so
	 * the signature of a stuck EEPROM is now a big ee_busy with ee_ok == 0 (a write
	 * in flight that never commits, GBUC_EE_DELAY > 0) or a big ee_no (EEPE strobes
	 * the EEMPE guard rejected). */
	uint64_t eeprom_w, eeprom_r, eepe_set, eemwe_set, ee_eerie;
	uint64_t ee_ok, ee_no, ee_busy, ee_eardy, ee_held;   /* no ee_read: the raw
	 * read census is eeprom_r, diag's own hook counts it on both knob values */
	uint8_t  eecr_last, eearl_last, eearh_last, eedr_last;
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
	uint8_t  pin_low[3];      /* AND of the same: a bit the guest ever read LOW shows as 0 */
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

	/* The READ-ONLY card model of plan2-port §4 P4b (src/sd.c, doc/sdcard.md). Fed by the
	 * model, which owns NO register (it is a SPI subscriber, SdDevice.cs:34), so diag has
	 * no hook on its behalf anywhere. sd_cmd[] is the enum gbuc_sd_cmd order (src/sd.h):
	 * cmd0, cmd8, cmd16, cmd17, cmd23, cmd55, cmd58, acmd41, filler(0xFF), other
	 * (every command we do not answer, every WRITE command included). */
	uint64_t sd_cmd[10];
	uint64_t sd_gate;    /* MOSI bytes dropped: CS not active (the panel's traffic) */
	uint64_t sd_off;     /* MOSI bytes dropped: model off / no card = plan.md §6.7 */
	uint64_t sd_reads;   /* CMD17 blocks answered from the image */
	uint64_t sd_zeros;   /* bytes answered as zeros (golden's catch, SdDevice.cs:136) */
	uint64_t sd_range;   /* CMD17 with an offset past THIS card's end */
	uint64_t sd_bytes;   /* bytes published to MISO */
	uint64_t sd_wrap;    /* the Received[10] overflow guard (upstream runs off the end) */
	int      sd_present; /* a card image is open */
	uint64_t sd_blocks;  /* its size in 512-byte blocks */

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

	/* TWI master (plan.md §12 OD-28, src/twi.c): the GUEST writes of the registers the TWI
	 * exposes, and what the master state machine answered. Fed by the model, which owns
	 * TWCR/TWSR/TWDR/TWAR — the spi/usart/eeprom precedent, so diag has NO hook on those
	 * addresses (a hook there would count the model's own stores as guest writes). The op
	 * counts follow the enum gbuc_diag_twi_kind order below; twi_status is the last Table 20-7
	 * status answered, twi_frame/twi_pc the first op (B-Rally's freeze is a Wire busy-wait, so
	 * "which title touched TWI, from where" is the row the device perf line has to show).
	 * GBUC_TWI = 0 attaches no hooks, so every field here stays 0 — the A side of the knob,
	 * asserted in tests/twi_test.c. */
	uint64_t twi_cr_w, twi_sr_w, twi_dr_w, twi_ar_w;
	uint64_t twi_ops, twi_starts, twi_restarts, twi_stops, twi_nacks, twi_idle, twi_off;
	uint64_t twi_held, twi_irq, twi_slave;
	uint8_t  twi_status;
	int      twi_seen;
	uint32_t twi_frame;
	uint32_t twi_pc;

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

	/* Audio (§6.5 + plan2-port §4 P3, src/audio.c): the OCR2B writes the sound model
	 * saw, the value range it saw, how many sit BELOW the golden mapping's zero
	 * point 128 (the phase census: on this corpus 128 is written by NOBODY and half
	 * the writes are 0, the library's silence, so the mapping inverts their phase),
	 * the samples emitted, the samples muted when the audio model is off
	 * (GBUC_AUDIO_ENABLED = 0, plan.md §12 OD-15), the writes that
	 * did not fit the frame window, the last frame's RMS and the largest |sample| of
	 * the run; and the plan2-port P3 unit-2 wave axis — the decoded WGM22..0 the model
	 * last played, the duty it is playing now (Q16), the largest carrier it derived
	 * (1/100 Hz), how many writes MOVED the duty, and how many hit a duty that cannot
	 * move (CS22..0 = 0, WGM 4/6). The model owns the Timer2 group, so diag has no hook
	 * there (the spi/usart/eeprom precedent below). */
	uint64_t audio_w, audio_below128, audio_eq128, audio_samples, audio_muted, audio_lost;
	uint64_t audio_wave_changed, audio_wave_frozen;
	uint8_t  audio_min, audio_max;      /* 0/255 when no write happened */
	uint8_t  audio_mode;                /* the last decoded WGM22..0 */
	uint32_t audio_d16, audio_hz100;    /* the duty played now, the peak carrier derived */
	int32_t  audio_peak, audio_rms;
	int      audio_seen;

	/* Self-programming census (plan.md §12 OD-26, owner ruling "full path" 2026-12-05). The events
	 * are owned by src/cpu.c's SPM handler, so they live in the ctx and diag reports them from the
	 * ctx it is attached to: erase / page-buffer load / write-commit / fuse-or-lock counts, the two
	 * refusals (boot-section privilege, EEPROM-busy SPMEE rule), a store with SPMEN clear, the
	 * 4-cycle self-timeout expiries, and `stall` = the AVR cycles this process owed to the internal
	 * write time (4.6 ms per erase, write and lock-byte operation at 16 MHz). This is the row the
	 * device perf line shows, so a page written on the device is visible without a rebuild. */
	struct gbuc_ctx *spm_ctx;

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

/* Feed the EEPROM census from the src/eeprom.c model (plan2-port §4 P2). It owns
 * EECR, so the outcome columns can only come from it: one call per write that
 * landed on the array, per EEPE strobe the EEMPE guard rejected, per EECR read
 * answered with EEPE set (the busy window), per EERDY raised, and per side effect
 * ctx->active refused (D11). The raw touch counts are NOT here: diag has its own
 * chain entries on EEDR/EEARL/EEARH/EECR, so a guest EECR write, an EECR read (a
 * poll) and the golden-side EEDR read all count through eeprom_w/eeprom_r. */
void gbuc_diag_eeprom_commit(struct gbuc_diag *d);
void gbuc_diag_eeprom_reject(struct gbuc_diag *d);
void gbuc_diag_eeprom_busy(struct gbuc_diag *d);
void gbuc_diag_eeprom_eardy(struct gbuc_diag *d);
void gbuc_diag_eeprom_held(struct gbuc_diag *d);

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

/* Feed the SD census from the read-only card model of plan2-port §4 P4b (src/sd.c
 * owns no register, so diag has no hook for it — the spi.c/usart.c precedent).
 * gbuc_sd_cmd ids are in src/sd.h; an id out of range is ignored, never clamped
 * (a new command must be added to the enum, not squeezed into a counter). */
void gbuc_diag_sd_cmd(struct gbuc_diag *d, unsigned id);
void gbuc_diag_sd_gate(struct gbuc_diag *d);
void gbuc_diag_sd_off(struct gbuc_diag *d);
void gbuc_diag_sd_bytes(struct gbuc_diag *d, unsigned n);
void gbuc_diag_sd_read(struct gbuc_diag *d, int out_of_range, unsigned bytes_read);
void gbuc_diag_sd_wrap(struct gbuc_diag *d);
void gbuc_diag_sd_card(struct gbuc_diag *d, int present, uint64_t blocks);

/* Feed the audio census from the audio.c model (it owns OCR2B, diag.h): one call
 * per guest OCR2B write (with the byte), one per emitted frame with the frame's
 * numbers (samples, muted samples, lost writes, the run's peak, this frame's RMS). */
void gbuc_diag_audio_write(struct gbuc_diag *d, uint8_t val);
void gbuc_diag_audio_frame(struct gbuc_diag *d, unsigned samples, unsigned muted,
	uint64_t lost, int32_t peak, int32_t rms, unsigned mode, uint32_t d16,
	uint32_t hz100, uint64_t wave_changed, uint64_t wave_frozen);

/* Feed the USART census from the usart.c model (it owns UDR0/UCSR0A/UCSR0B):
 * one call per transmitted character (with the byte), per UCSR0A read, per
 * UCSR0A/UCSR0B guest write, and per write ctx->active refused (D11). */
void gbuc_diag_usart_tx(struct gbuc_diag *d, uint8_t ch, uint64_t frame,
	uint32_t pc);
void gbuc_diag_usart_read(struct gbuc_diag *d);
void gbuc_diag_usart_held(struct gbuc_diag *d);
void gbuc_diag_usart_ucsr0a_w(struct gbuc_diag *d);
void gbuc_diag_usart_ucsr0b_w(struct gbuc_diag *d);

/* The TWI feeds (plan.md §12 OD-28): src/twi.c owns TWCR/TWSR/TWDR/TWAR, so these are the only
 * way that census advances (the spi_publish/usart_* precedent). `reg` is the enum
 * gbuc_diag_twi_reg order; `kind` the enum gbuc_diag_twi_kind order, `status` the Table 20-7 byte
 * the model answered (0 for the refusals), frame/pc from the machine at the moment of the op. */
enum gbuc_diag_twi_reg {
	GBUC_DIAG_TWI_TWCR = 0, GBUC_DIAG_TWI_TWSR = 1, GBUC_DIAG_TWI_TWDR = 2, GBUC_DIAG_TWI_TWAR = 3
};

enum gbuc_diag_twi_kind {
	GBUC_DIAG_TWI_OP = 0,   /* a completed op with no more specific row below            */
	GBUC_DIAG_TWI_START,    /* 0x08 start transmitted                                   */
	GBUC_DIAG_TWI_RESTART,  /* 0x10 repeated start transmitted                        */
	GBUC_DIAG_TWI_STOP,     /* 0xA0 stop generated, operation over                    */
	GBUC_DIAG_TWI_NACK,     /* 0x20 / 0x30 / 0x48 / 0x58: the no-subscriber answer     */
	GBUC_DIAG_TWI_IDLE,     /* the strobe Table 20-7 has NO row for (named in twi.h)  */
	GBUC_DIAG_TWI_OFF,      /* strobe with TWEN clear: the interface is off            */
	GBUC_DIAG_TWI_IRQ,      /* TWINT left set with TWIE set: the vector is armed       */
	GBUC_DIAG_TWI_SLAVE,    /* TWAR write with TWEN (bit 0): slave mode asked, not modelled */
	GBUC_DIAG_TWI_HELD      /* strobe ctx->active refused (plan2-port §2 D11, §3 P0.2)  */
};

void gbuc_diag_twi_write(struct gbuc_diag *d, unsigned reg, uint8_t val);
void gbuc_diag_twi_op(struct gbuc_diag *d, unsigned kind, uint8_t status,
	uint32_t frame, uint32_t pc);

/* One-line summary for the log: "eeprom w=.. r=.. EEWE=1 pc=0x.. | adc ... |
 * sd ... | usart ...". Returns buf for chaining.
 * GBUC_DIAG_SUMMARY_LEN is the buffer callers must pass: the longest line the
 * counters can print was measured at 316 bytes (moumou.ino.hex, 120 frames,
 * plan2-port P0.4) and at 358 bytes with the P1 usart column (same title, same
 * run: `tests/probe_restart tests/games/moumou.ino.hex 120 8=256 20=0`, the
 * `diag:` line, 355 B on the other four titles), 405 B with the P2 EEPROM outcome
 * columns (moumou, same command; progress.txt re-dates the claim to 448), and every
 * column added since (spi, ports, pin, usart, ee-outcome, audio) has grown it, so the
 * call sites use the constant rather than a local guess. Re-measured 2026-11-25 with
 * the P3 audio column: `tests/probe_audio tests/games/<title>.hex 600 8=256 20=0`
 * (the `diag:` line), number in progress.txt. snprintf truncates safely, so a short
 * buffer shortens the line and never overflows; growing this constant is the fix for
 * a line that reaches it. Grown again for the P4b `sd` command census (the same
 * command, moumou.ino.hex, 600 frames: the length is measured at run-tests time by
 * tests/board_test's sd stage, which prints the summary it produced). */
#define GBUC_DIAG_SUMMARY_LEN 960
void gbuc_diag_summary(const struct gbuc_diag *d, char *buf, size_t len);

/* Called once per watched frame (every 60 frames from libretro.c).
 * `sent` = panel refresh bytes (lcd.bytes_data), `lit` = lit pixels, context only.
 * Returns 0 = progressing/nothing to say, 1 = stall newly detected (3 watches,
 * ~3 s, with no panel refresh at all), 2 = panel refresh resumed after a stall. */
int gbuc_diag_watch(struct gbuc_diag *d, uint64_t sent, uint64_t lit);

/* Reset the counters (new content / reset). Hooks are not touched. */
void gbuc_diag_reset(struct gbuc_diag *d);

#endif /* GBUC_DIAG_H */
