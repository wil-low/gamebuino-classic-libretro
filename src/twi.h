/* GBUC — the TWI (Two-Wire Interface / I2C master) model: plan2-port §6 fidelity order,
 * plan.md §12 OD-28 (2026-12-06, ruling T1: "TWI master, no subscribers").
 *
 * MIT — Gamebuino Classic (GBUC) libretro core, Copyright (c) 2026 Andrii Ivushkin.
 * See LICENSE (MIT), NOTICE and THIRD-PARTY.md.
 *
 * WHY THIS MODULE EXISTS (measured 2026-12-06, doc/simulation-flaws.md F22): a title with a
 * Wire leg pins in twi.c's bus-wait loop with the machine running at full speed. B-RALLY.HEX
 * is the first corpus title that hits it: setup() → titleScreen → Wire.begin() → testACC() →
 * Wire.beginTransmission(0x53) → `twi_writeTo()` never returns. The pinned PC is word 0x0A53
 * (byte 0x14A6 `lds r24,0x0544`, the Wire library's status byte), the loop's own escape is a
 * timeout dword at SRAM 0x0546..0x0549 that NOTHING in the ROM writes (8 reads, 0 stores), so
 * it is 0 = "no timeout". It waits for a state only the TWI interrupt advances, and this core
 * had no TWI model at all: src/ctx.h named TWBR/TWSR/TWAR/TWDR/TWAMR and no TWCR, so
 * gbuc_io_read() answered the stored byte and TWINT was never raised.
 *
 * THE CONSUMER CONTRACT, read out of the compiled game (not recalled). B-RALLY.HEX installs
 * its TWI ISR at vector word 0x30 (byte 0x60 `jmp 0x540e`), and that ISR's switch is
 * `lds r24,0x00B9 (TWSR); andi 0xF8` — TW_STATUS — over 0x00, 0x08, 0x10, 0x18, 0x20, 0x28,
 * 0x30, 0x38, 0x40, 0x48, 0x50, 0x58, 0x60, 0x68, 0x70, 0x78, 0x88, 0x98. Its paths prove
 * what the hardware owes the master:
 *   byte 0x1490  `lds r24,0x00BC; sbrc r24,3`   polls TWCR **TWSTO (bit 3) clearing**
 *   byte 0x34C8  `lds r18,0x00BC; sbrc r18,4`   polls TWCR **TWSTA (bit 4) clearing**
 *   byte 0x34D0  `sts 0x0544,r1`                the bus-wait's escape: the Wire status byte
 *                                              goes Idle only after that strobe completes
 *   byte 0x5430  `lds TWSR; andi 0xF8`          the status the ISR switches on
 *   byte 0x5486  `sts 0x0542,r24`               status 0x20 = SLA+W NO ACK → twi_error, i.e.
 *                                              the Wire library's endTransmission() == 2
 * So TWSTA/TWSTO must be self-clearing, TWINT must rise, and TWSR must carry a real status.
 * A model that does those three things makes B-Rally take its own no-accelerometer branch
 * (`ACCAvail` stays false, adxl345.ino:4-7) and reach `openTrackFile()` — the plan2-port P4b
 * card leg, which is measured good on the same core (307 004 card bytes in 240 frames on the
 * WIREON-off build of the same game).
 *
 * FIDELITY (plan2-port §6: hardware > golden > invent). Golden has NOTHING to copy:
 * Simbuino4Web ships ADC/SPI/USART/Lcd/Buttons/EEPROM/SdDevice/Loader devices and **no TWI
 * device at all**, and the corpus has a WIREON-off B-Rally build
 * (bin/B-Rally_SimbuinoVersion.hex touches 0xB8..0xBC zero times; the published build 25
 * times) — that is how golden runs this title. So the authority here is the datasheet
 * (DS40011 §20.7 "Master Mode", Table 20-7 statuses, §20.7.1's "the next action is initiated
 * by writing TWCR with TWINT set in the same write"; TWSTA/TWSTO are self-clearing; TWINT is
 * cleared by hardware when the vector is executed) plus the compiled game above.
 *
 * THE RULING (plan.md §12 OD-28, T1): the bus has **no subscribers**. Every address phase ends
 * NACK — 0x20 (SLA+W, no ACK) / 0x48 (SLA+R, no ACK), and a data phase that continues past a
 * NACK ends 0x30 (data transmitted, no ACK) / 0x58 (data received, not-ack = the last byte).
 * That is what a real ATmega328P does with nothing on SDA/SCL, and it is the reading the game
 * is designed for ("use the accelerometer *if available*"). An ADXL345 device model is NOT
 * built: tg5040 has no accelerometer to read, so its 6 axis bytes would be invention, the
 * tier this project takes last. Recorded in THIRD-PARTY.md §6 as "we do more than golden".
 *
 * ZERO TIME, the house rule (plan.md §6.8/§6.5 "no sampling = no added cycles", spi.c/usart.c/
 * adc.c all complete on the write): the operation completes inside the TWCR write, so a
 * transaction costs the guest the ISR latency (4 cycles/vector) and nothing else. Real hardware
 * at TWBR=12 (Arduino's `Wire.begin()` for 400 kHz) spends ~25 µs per byte (≈ 400 cycles); a
 * title with a real ADXL345 pays ~2 800 cycles for `getAccelerometerData()` per 20 Hz frame
 * (~0.35 % of the 800 000-cycle frame). Not modelled, named: with no subscriber the master's
 * transaction is 3 strobes (START, SLA, STOP), so the corpus pays ~0.
 *
 * WHAT IS NAMED AND NOT GUESSED:
 *   - A TWINT strobe with no action bit while the bus is idle has **no row in Table 20-7**
 *     (the B-Rally ISR reaches it at byte 0x5604 `ldi r24,0xA4; sts 0x00BC`). The model
 *     acknowledges the strobe (TWINT stays 1, TWSTA/TWSTO/TWWC clear) and leaves TWSR's status
 *     alone. Counted `idle`, never answered with an invented status.
 *   - Slave mode (TWAR.TWEN + TWEA, the 0x68..0x98 statuses) is not modelled — nothing on this
 *     console addresses the Gamebuino as a slave. Counted `slave` on a TWAR write with bit 0
 *     set, and the master rows answer it. Named, not faked.
 *   - Arbitration lost (0x38/0x40) needs a second master: unmodelled, unreachable on a
 *     single-master bus. Counted never.
 *   - Clock stretching, SCL/SDA line state, the bus-busy status 0x68, start/stop bit
 *     timing: not modelled (the core has no two-wire line state, same posture as plan.md
 *     §6.7's card and §6.8's "no device attached").
 *   - The save state: this model has **no block** in it (`GBUC_STATE_VERSION` stays 3, the
 *     `sd`/`usart`/`eeprom` blocks are the precedent for adding one). A restore re-seeds
 *     `phase = IDLE` and the census, so a state taken mid-transaction resumes as an idle bus.
 *     Named, not fixed: reopen trigger = a title that saves mid-transaction, or the next
 *     format bump (plan2-port §6.1: a format change bumps the version, never renumbers).
 *   - The Wire library's own error path **retries forever** when nothing ACKs (measured on
 *     B-RALLY.HEX: 158 260 repeated starts in 240 frames, ~35 % of the frame budget in the
 *     ISR chain). Real hardware pays ~400 cycles/byte for the same livelock (bus time, CPU
 *     mostly waiting); the zero-time rule above charges ~0, so it shows as ISR traffic.
 *     That is a divergence, not a defect: the title has no subscriber to talk to.
 *   - TWWC (bit 2) is written 0 by the model on every completed op: a collision needs a
 *     slave-mode write, which this model does not have.
 *
 * GBUC_TWI — the axis knob, a BUILD knob (AGENTS.md "new features get a device-visible
 * switch", narrowed by plan.md §12 OD-14: an axis whose measurements already settled the answer
 * ships as a code default, its A/B as a build knob — the shipped menu stays 3 options):
 *   1 (default, hardware-faithful, ruling T1): the master state machine runs. TWSTA/TWSTO
 *     self-clear, TWINT rises, TWSR carries Table 20-7 statuses, the TWI vector
 *     (word 0x30, TWCR.TWIE) is taken. B-RALLY.HEX reaches its card leg.
 *   0 (the measuring stick = the 2026-12-06 machine): no hooks. TWCR/TWSR/TWDR/TWAR are plain
 *     storage, so TWSTA/TWSTO never clear, TWINT never rises and any Wire title pins in
 *     twi.c. tests/twi_test.c asserts both sides, so the knob is measurable in the gate.
 */
#ifndef GBUC_TWI_H
#define GBUC_TWI_H

#include <stdint.h>

struct gbuc_ctx;
struct gbuc_diag;

#ifndef GBUC_TWI
#define GBUC_TWI 1
#endif

/* TWCR bits, avr/iom328p.h (data address GBUC_IO_TWCR = 0xBC, see ctx.h). */
#define GBUC_TWI_TWIE   0u   /* TWI Interrupt Enable  — the row's enable bit (cpu.c) */
#define GBUC_TWI_TWWC   2u   /* TWI Write Collision Flag (model clears)               */
#define GBUC_TWI_TWSTO  3u   /* STOP condition — SELF-CLEARING, B-Rally polls it      */
#define GBUC_TWI_TWSTA  4u   /* START condition — SELF-CLEARING, B-Rally polls it     */
#define GBUC_TWI_TWEA   5u   /* TWSI acknowledge enable (slave mode, unmodelled)      */
#define GBUC_TWI_TWEN   6u   /* TWI Enable — the interface is on                      */
#define GBUC_TWI_TWINT  7u   /* TWI Interrupt Flag — the model raises it, hardware     */
                             /* clears it when the vector is executed (cpu.c row)     */

/* TWSR (0xB9): bits 7..4 = TW_STATUS, set by hardware; bits 2..0 = the prescaler the
 * guest owns (TWPS1/TWPS0 at bits 1..0, bit 3 is the reserved "read as 1" bit). */
#define GBUC_TWI_STATUS_MASK 0xF8u   /* the ISR's `andi 0xF8`, verbatim */
#define GBUC_TWI_GUEST       0x07u   /* the bits a guest write owns */

/* Table 20-7 "Master Mode TWI Status" — the rows this model can answer. */
#define GBUC_TWI_ST_START      0x08u /* start transmitted                              */
#define GBUC_TWI_ST_RESTART    0x10u /* repeated start transmitted                   */
#define GBUC_TWI_ST_SLAW_NACK  0x20u /* SLA+W transmitted, NO ACK  ← no subscriber   */
#define GBUC_TWI_ST_DATA_NACK  0x30u /* data transmitted, NO ACK   ← no subscriber   */
#define GBUC_TWI_ST_SLAR_NACK  0x48u /* SLA+R transmitted, NO ACK  ← no subscriber   */
#define GBUC_TWI_ST_RX_LAST    0x58u /* data received, NOT ACK (the last byte)       */
#define GBUC_TWI_ST_STOP       0xA0u /* STOP condition generated, operation over     */

/* The master's position in a transaction. The datasheet derives it from the bus; with no
 * subscriber there is only one path through it, so these four states are the whole table. */
enum gbuc_twi_phase {
	GBUC_TWI_IDLE = 0,   /* bus idle: a START starts a transaction                */
	GBUC_TWI_ADDR,       /* start sent: the next strobe sends TWDR = SLA           */
	GBUC_TWI_TX,         /* address ACKed (never here): the next strobe sends data */
	GBUC_TWI_RX          /* address ACKed for read: the next strobe reads data     */
};

/* One machine's TWI. Per-machine like every model (struct gbuc_ctx is per-machine). */
struct gbuc_twi {
	struct gbuc_ctx  *ctx;
	struct gbuc_diag *diag;          /* census sink, may be NULL */
	uint8_t  raising;                /* self-accept guard for the model's own stores
	                                  * (src/ctx.c's depth-1 veto rule, spi.c/usart.c) */
	uint8_t  phase;                  /* enum gbuc_twi_phase */
	uint8_t  status;                 /* the last Table 20-7 status the model answered */

	/* --- census (diag's `twi` column, src/diag.c): GUEST writes only, the
	   * model's own stores are filtered by `raising` (the usart.c precedent) --- */
	uint64_t twcr_w, twsr_w, twdr_w, twar_w;
	uint64_t ops;                    /* operations completed (a TWINT strobe answered) */
	uint64_t starts, restarts, stops;
	uint64_t nacks;                  /* 0x20 / 0x30 / 0x48 / 0x58: the no-subscriber answer */
	uint64_t idle_strobe;            /* the row Table 20-7 has no entry for (see above) */
	uint64_t off;                    /* TWINT strobes while TWEN is clear: interface off */
	uint64_t held;                   /* strobes ctx->active refused (plan2-port §2 D11, §3 P0.2) */
	uint64_t irq;                    /* strobes that left TWINT set with TWIE set */
	uint64_t slave;                  /* TWAR writes with TWEN (bit 0) = slave mode asked */
	int      logged;                 /* log the first op once, not every strobe */
};

/* Zero the model. gbuc_board_init()/models_attach() calls it (src/board.c). */
void gbuc_twi_init(struct gbuc_twi *t);

/* Attach the model: TWCR write (the state machine), TWSR write (the prescaler byte, the
 * status bits stay the model's), TWDR + TWAR write (census + the slave-mode census).
 * Called after gbuc_ctx_init()/gbuc_ctx_reset() like every other model. With
 * GBUC_TWI = 0 NOTHING is attached: the four registers stay plain storage. */
void gbuc_twi_attach(struct gbuc_twi *t, struct gbuc_ctx *ctx, struct gbuc_diag *diag);

/* The last status the model answered, for logs/tests (0 = none yet). */
uint8_t gbuc_twi_status(const struct gbuc_twi *t);

#endif /* GBUC_TWI_H */
