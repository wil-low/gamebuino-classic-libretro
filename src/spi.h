/* GBUC — ATmega328P SPI model: SPDR/SPSR/SPCR + the byte fan-out to the
 * devices on the bus (plan.md §6.4 SPI→LCD, §6.7 SD/MISO, plan2-port P0.1)
 *
 * MIT — Gamebuino Classic (GBUC) libretro core, Copyright (c) 2026 Andrii Ivushkin.
 * See LICENSE (MIT), NOTICE and THIRD-PARTY.md.
 *
 * Derived work (plan.md §4, OD-1 Option A) of Myndale/Simbuino's
 * Simbuino.Emulator/SPI.cs (MIT, Copyright (c) 2014-2015 Mark Feldman) —
 * translation map, upstream line numbers as in the pinned tree:
 *   - SPI.cs:12-13  OnReceivedByte event          -> the subscriber list below
 *   - SPI.cs:15     static int SPDR_ReadBuffer    -> struct gbuc_spi.read_buffer
 *                                                    (per machine, not static)
 *   - SPI.cs:17-20  SDIN_PORT/SDIN_BIT = B/3, SCLK_PORT/SCLK_BIT = B/5
 *                                                 -> GBUC_SPI_BB_SDIN/SCLK bits
 *   - SPI.cs:29-38  constructor's SPDR hooks      -> gbuc_spi_attach()
 *   - SPI.cs:40-50  SPDR_OnRegisterRead           -> spi_spdr_read()
 *   - SPI.cs:52-59  static ReceiveByte(val)       -> gbuc_spi_receive_byte()
 *     (both event sites call AtmelContext.UpdateInterruptFlags(), SPI.cs:58 and
 *      :73: that call is ported as gbuc_irq_rearm() from src/cpu.c, plan2-port
 *      §3 P0.7 — it is NOT collapsed into the dispatcher poll)
 *   - SPI.cs:61-74  SPDR_OnRegisterChanged        -> spi_spdr_write()
 *   - SPI.cs:76-106 OnClkChanged (PORTB bit-bang) -> gbuc_spi_port_write()
 * See THIRD-PARTY.md "C# source -> C module" for the divergence rows.
 *
 * What is taken verbatim, quirk included (plan2-port §6: quirks are ported
 * as-is behind a knob with BOTH knob values measured): the bit-bang guard
 * `if (SPCR.SPE == 1) return;` at SPI.cs:79, whose own comment says
 * "what's going on here? this should be 0?". The Gamebuino drives the panel
 * and the SD card through the HARDWARE SPI (SPCR.SPE = 1, plan.md §6.4
 * SPI_MODE3 divider 8), so on this console that guard rejects every edge —
 * which is the hardware-faithful answer, and the reason GBUC_SPI_BITBANG
 * defaults to 0.
 *
 * What is ours (plan.md §6.2/§6.4, the datasheet):
 *   - SPCR.SPE = 0 means SPDR is a plain register: no broadcast, no SPIF, and
 *     a read returns the stored byte, not MISO (ATmega328P datasheet, "When
 *     SPE = 0, the SPI is disabled and the pins can be used as normal I/O,
 *     SPDR functions as an ordinary register").
 *   - SPSR.SPIF is bit 7, SPCR.SPE bit 6, SPCR.SPIE bit 7 (avr/iom328p.h);
 *     cpu.c's GBUC_IRQ_SPDR row already gates the transfer-complete vector
 *     (word 0x22) on exactly that pair.
 */
#ifndef GBUC_SPI_H
#define GBUC_SPI_H

#include <stdint.h>

struct gbuc_ctx;
struct gbuc_diag;

/* MOSI byte a subscriber receives: the panel (src/lcd.c) and, from plan2-port
 * P4, the SD device. Upstream's `event ReceivedByteHandler` is a list; the
 * subscriber list below is the same thing (plan2-port §3 P1), bounded because
 * the Gamebuino has exactly two devices on SPI. */
typedef void (*gbuc_spi_byte_fn)(void *user, uint8_t byte);
#define GBUC_SPI_SUBSCRIBERS 4

/* SCLK/SDIN positions of upstream's bit-bang path (SPI.cs:17-20), both on port B.
 * On the Gamebuino those are PB5 = SCK and PB3 = MOSI (plan.md §2 pin map,
 * AVR_SPI MOSI), i.e. the hardware SPI pins — software bit-banging them is what
 * upstream accepts as "SPI traffic". */
#define GBUC_SPI_BB_SCLK_BIT 5u   /* PB5 */
#define GBUC_SPI_BB_SDIN_BIT 3u   /* PB3 */
#define GBUC_SPI_BB_SCLK     (1u << GBUC_SPI_BB_SCLK_BIT)
#define GBUC_SPI_BB_SDIN     (1u << GBUC_SPI_BB_SDIN_BIT)

/* SPCR/SPSR bits (avr/iom328p.h: SPCR = SPIE7 SPE6 DORD5 MSTR4 SPR3..0,
 * SPSR = SPIF7 WCOL6 SSIL5 RES4 RES3 SPR2..0). */
#define GBUC_SPCR_SPIE 7u
#define GBUC_SPCR_SPE  6u
#define GBUC_SPSR_SPIF 7u

/* --- Knob 1: the software-SPI bit-bang path (SPI.cs:76-106).
 * 0 (default, hardware-faithful): the console drives the SPI in hardware, so a
 *   PORTB edge is not an SPI clock and nothing is assembled.
 * 1 (golden parity): upstream's OnClkChanged runs, guard and all.
 * Both values are measured on the corpus, progress.txt 2026-11-23. */
#ifndef GBUC_SPI_BITBANG
#define GBUC_SPI_BITBANG 0
#endif

/* --- Knob 2: what clears SPSR.SPIF.
 * 1 (default, plan2-port P0.1's acceptance bar == upstream SPI.cs:40-50): a
 *   read of SPDR clears SPIF.
 * 0 (datasheet, DS40011 §17.4 "clearing the SPIF flag"): SPIF is cleared by the
 *   interrupt vector, or by a read of SPDR FOLLOWED BY a write of SPSR; the read
 *   alone leaves it set. avr-libc's SPI_transfer() returns the SPDR read, so on
 *   hardware SPIF stays set until the next write to SPSR — a game that polls
 *   SPIF twice with no write between the polls spins here and not there.
 * The axis is measured on the corpus, both values, progress.txt 2026-11-23. */
#ifndef GBUC_SPIF_CLEAR_ON_READ
#define GBUC_SPIF_CLEAR_ON_READ 1
#endif

/* Per-machine state: upstream keeps SPDR_ReadBuffer static (one SPI per
 * process, which is how its single-window GUI works); struct gbuc_ctx is
 * per-machine here (handoff §7.1), so the MISO buffer and the bit-bang
 * shifter live in this struct. */
struct gbuc_spi {
	gbuc_spi_byte_fn sub[GBUC_SPI_SUBSCRIBERS];
	void *sub_user[GBUC_SPI_SUBSCRIBERS];
	unsigned sub_n;

	uint8_t read_buffer;   /* SPI.cs:15 SPDR_ReadBuffer — the MISO byte. No slave
	                      * drives it today, so it stays 0xFF, which is plan.md
	                      * §6.7's rule for the absent card. */

	uint8_t bb_byte;       /* SPI.cs:26-27 CurrentByte/CurrentBit */
	uint8_t bb_bit;
	uint8_t last_portb;    /* the PORTB byte the last edge compare used */
	uint8_t miso_read;     /* GBUC_SPIF_CLEAR_ON_READ = 0: an SPDR read has
	                      * happened, so the next SPSR write clears SPIF */

	int raising;           /* 1 while the model writes SPSR itself: the SPSR hook
	                      * must read that as the model, not as the guest */
	struct gbuc_diag *diag;   /* census sink, may be NULL (no counters) */

	/* Census, printed in the log line (gbuc_diag_summary's "spi" column). */
	uint64_t writes;         /* guest writes to SPDR, whatever SPE says */
	uint64_t writes_active;  /* of those, SPE = 1: transfers issued */
	uint64_t reads;          /* SPDR reads served (the MISO answer) */
	uint64_t rx;             /* bytes a slave published via gbuc_spi_receive_byte() */
	uint64_t delivered;      /* bytes broadcast to the subscriber list (log "bytes=") */
	uint64_t fanout;         /* total deliveries: broadcast bytes x subscribers */
	uint64_t spif_set;       /* transfers completed (SPIF raised) */
	uint64_t spif_clear;     /* SPIF cleared by the model (knob 2 decides when) */
	uint64_t held;           /* SPIF clears SKIPPED because ctx->active == 0
	                          * (SPI.cs:45: upstream gates this clear and nothing
	                          * else on Active) — plan2-port P0.2's census */
	uint64_t bb_edges;        /* rising SCLK edges accepted (knob 1) */
	uint64_t bb_bytes;       /* bytes assembled from them (knob 1) */
	int logged;              /* log the first transfer once, not every byte */
};

/* Zero the model. gbuc_board_init/reset() calls it with the hook tables. */
void gbuc_spi_init(struct gbuc_spi *s);

/* Attach the model to one machine: the SPDR write + read hooks and, when
 * GBUC_SPI_BITBANG is 1, the SPSR write hook that completes the datasheet's
 * "read SPDR, then write SPSR" clearing. Call after gbuc_ctx_init(), which
 * clears the hook tables (src/ctx.c's reset note). `diag` receives the census
 * (src/diag.c's rule: models model, diag counts). */
void gbuc_spi_attach(struct gbuc_spi *s, struct gbuc_ctx *ctx,
	struct gbuc_diag *diag);

/* Subscribe to MOSI bytes (upstream's `OnReceivedByte +=`). Returns 0 on
 * success, -1 when the list is full — a dropped subscriber is a bug, so it is
 * reported, not silently ignored. */
int gbuc_spi_subscribe(struct gbuc_spi *s, gbuc_spi_byte_fn fn, void *user);

/* Upstream SPI.ReceiveByte (SPI.cs:52-59), the entry point the SD device uses
 * (SdDevice.cs:63, :227): publish the MISO byte the master will read, raise
 * SPSR.SPIF and let the dispatcher see it. */
void gbuc_spi_receive_byte(struct gbuc_spi *s, struct gbuc_ctx *ctx,
	uint8_t value);

/* Feed the bit-bang path with a PORTB byte (SCLK = PB5, SDIN = PB3, SPI.cs:17-20).
 * The model calls this itself from its own PORTB bus hook — attached in
 * gbuc_spi_attach() when GBUC_SPI_BITBANG is 1, which is upstream's topology
 * (SPI.cs:32 subscribes OnClkChanged to port B's write register, plan2-port P0.2).
 * It stays exported because tests/probe_* drive it directly; the default build
 * compiles its body out. */
void gbuc_spi_port_write(struct gbuc_spi *s, struct gbuc_ctx *ctx,
	uint8_t portb);

#endif /* GBUC_SPI_H */
