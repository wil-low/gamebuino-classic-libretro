/* GBUC — USART0 / Serial model (plan.md §6.8, plan2-port §4 P1)

 * MIT — Gamebuino Classic (GBUC) libretro core, Copyright (c) 2026 Andrii Ivushkin.
 * See LICENSE (MIT), NOTICE and THIRD-PARTY.md.
 *
 * Translation of Myndale/Simbuino's Simbuino.Emulator/USART.cs (MIT, Copyright
 * (c) 2014-2015 Mark Feldman), plan.md §4 OD-1 Option A. The line-by-line map:
 *
 *   USART.cs:53-61   the constructor: UCSR0A read + write, UCSR0B write and UDR0
 *                    write subscriptions. Those four hooks are the whole model —
 *                    this module subscribes to exactly those four addresses.
 *   USART.cs:63-67   UCSR0A read -> `(1<<UDRE0)|(1<<TXC0)`, with the comment
 *                    "the transmit buffer is always empty for now". Upstream
 *                    answers a CONSTANT and never looks at the stored byte.
 *   USART.cs:70-79   UCSR0A write handler: EMPTY (the write-1-to-clear-TXC code
 *                    sits there commented out at :72-78). Upstream has no
 *                    semantics for a write to UCSR0A at all.
 *   USART.cs:81-89   UCSR0B write: if the written byte has UDRIE0 set ->
 *                    AtmelContext.UpdateInterruptFlags() (= gbuc_irq_rearm,
 *                    plan2-port §3 P0.7).
 *   USART.cs:91-101  UDR0 write: TransmitLog += the char; UCSR0A.TXC0 |= 1
 *                    ("assume transfer happened immediately"); UpdateInterruptFlags().
 *   AtmelProcessor.cs:1533-1543  the UDRE vector: PC = USART_UDRE, SREG.I = 0,
 *                    UCSR0A.TXC0 = 0 (the flag the golden armed with).
 *
 * The authority for the flags is the ATmega328P datasheet (the fidelity order of
 * plan2-port §6: hardware > golden > invent), read out of
 * vendor/simbuino/reference/ATMega328p_data_sheet.pdf:
 *   §19.6.3 "Transmitter Flags and Interrupts": UDREn "is set when the transmit
 *     buffer is empty, and cleared when the transmit buffer contains data ... that
 *     has not yet been moved into the Shift Register"; "UDREn is cleared by writing
 *     UDRn"; "the Data Register Empty interrupt routine must either write new data
 *     to UDRn in order to clear UDREn or disable the Data Register Empty interrupt,
 *     otherwise a new interrupt will occur once the interrupt routine terminates";
 *     TXCn "is set one when the entire frame in the Transmit Shift Register has
 *     been shifted out", "automatically cleared when a transmit complete interrupt
 *     is executed, or it can be cleared by writing a one to its bit location".
 *   §19.10.2 (UCSR0A row): RXC0 TXC0 UDRE0 FE0 DOR0 UPE0 U2X0 MPCM0, initial
 *     value 0 0 1 0 0 0 0 0 — UCSR0A resets to 0x20, with UDRE0 = 1 ("UDREn is set
 *     after a reset to indicate that the Transmitter is ready") and TXC0 = 0.
 *     "The transmit buffer can only be written when the UDREn Flag ... is set.
 *     Data written to UDRn when the UDREn Flag is not set, will be ignored by the
 *     USART Transmitter."
 *   §19.8.1 RXCn: "If the Receiver is disabled, the receive buffer will be
 *     flushed and consequently the RXCn bit will become zero" — with no device on
 *     PD0 (plan.md §6.8 "no device attached"), RXC0 is 0 and no RX vector exists.
 *
 * TRANSFER TIME. This model completes a transmission on the spot, the house rule
 * of plan.md §6.8 ("No sampling = no added cycles, which is the tg5040 rule"), the
 * same shape as the SPI transfer (spi.c raises SPIF on the write) and the ADC
 * conversion (adc.c completes on the write), and it is upstream's own comment at
 * USART.cs:96. Hardware spends 10 bit times per character
 * (10·(UBRR0+1)·(U2X0 ? 8 : 16) cycles = 16 640 cycles = 1.04 ms at UBRR0 = 103,
 * the 9600-baud setting): a polling print loop burns that many cycles per char.
 * Not modelled, recorded as a divergence (plan2-port §2 D16, THIRD-PARTY.md §6),
 * measured on the corpus: no title writes UDR0 (usart tx=0, five titles, 600
 * frames), so no title pays the difference today.
 *
 * GBUC_USART_GOLDEN — the knob for the two places where upstream's register has
 * no hardware counterpart:
 *   0 (default, hardware-faithful, the datasheet rows above): UCSR0A is a live
 *     register. Reset byte 0x20 (UDRE0=1, TXC0=0). A UDR0 write sets TXC0 and
 *     keeps UDRE0 (the transfer is over, so the buffer is empty again). A write
 *     honours "write a one to clear" for RXC0/TXC0, keeps the model's UDRE0 (the
 *     guest cannot write it), forces FE0/DOR0/UPE0 to 0 ("Always set this bit to
 *     zero when writing to UCSRnA") and passes U2X0/MPCM0 through. The reader
 *     sees that byte.
 *   1 (golden parity, USART.cs:64-67): the read answers the CONSTANT
 *     (1<<UDRE0)|(1<<TXC0) = 0x60 whatever is stored, and the write handler does
 *     nothing (USART.cs:70-79 is empty), so a guest write to UCSR0A — including
 *     its "write 1 to clear TXC0" — is invisible. The reset byte is upstream's
 *     ClearRAM value 0x00 (the read answers 0x60 all the same).
 * Measured (plan.md §13, tests/board_test stage 13): the axis is the READ BYTE
 * only — 0x20 vs 0x60 at reset, 0x62 vs 0x60 after `out UCSR0A,U2X0` plus a
 * transmitted char, 0x20 vs 0x60 after a write-1-to-clear TXC0. The vector
 * cadence is the same on both values, so the five 600-frame corpus numbers are
 * byte-identical on both (no title reads UCSR0A: diag's `usart rd=` census).
 *
 * What upstream's UDRE vector does that this model does not: it clears
 * UCSR0A.TXC0 (AtmelProcessor.cs:1541). Our dispatcher clears the row's hardware
 * flag bit (UCSR0A.UDRE0 for the UDRE row, UCSR0A.TXC0 for the TXC row — the
 * datasheet's "automatically cleared when a transmit complete interrupt is
 * executed"), which gives the same cadence: one UDRE vector per transmitted
 * character, not one per CPU step. With the read pinned to the constant 0x60, the
 * golden's TXC0 clear is not observable inside the golden model, so it is not
 * faked here. Recorded as a divergence, not a bug.
 */
#ifndef GBUC_USART_H
#define GBUC_USART_H

#include <stdint.h>

struct gbuc_ctx;
struct gbuc_diag;

#ifndef GBUC_USART_GOLDEN
#define GBUC_USART_GOLDEN 0
#endif

/* Register bits (avr/iom328p.h; datasheet §19.10.2/§19.10.3). */
#define GBUC_UCSR0A_RXC0   7u
#define GBUC_UCSR0A_TXC0   6u
#define GBUC_UCSR0A_UDRE0  5u
#define GBUC_UCSR0A_GUEST  0x03u   /* the writable bits: U2X0 + MPCM0 */
#define GBUC_UCSR0B_UDRIE0 5u

/* The model's own state + its census. The flags themselves live in
 * ctx->io[GBUC_IO_UCSR0A] (the dispatcher reads the flag register byte, src/cpu.c's
 * interrupt table), so this struct holds counters only plus the TX line collector. */
struct gbuc_usart {
	struct gbuc_diag *diag;
	uint8_t  raising;         /* self-accept guard for the model's own UCSR0A store
	                           * (src/ctx.c's depth-1 veto rule, same as spi.c) */
	uint64_t tx;              /* UDR0 writes = characters the transmitter sent */
	uint64_t tx_lines;        /* log lines flushed (the device-visible count) */
	uint64_t held;            /* UDR0 writes that spent no side effect (ctx->active == 0) */
	uint64_t ignored;         /* writes arriving with UDRE0 clear: the datasheet §19.10.2
	                           * "ignored by the USART Transmitter" census (see usart.c) */
	uint64_t ucsra_r, ucsra_w, ucsrb_w;
	uint8_t  last_char;
	char     line[64];        /* the TransmitLog collector (USART.cs:35-49), flushed on
	                           * '\n' or when full: $LOGS_PATH/GBUC.txt, plan.md §6.8 */
	unsigned line_n;
	int      logged;          /* log the first transmitted char once, not per char */
};

/* Attach the model to one machine: the four addresses USART.cs subscribes to
 * (UCSR0A read+write, UCSR0B write, UDR0 write). Call after gbuc_ctx_init() /
 * gbuc_ctx_reset(), like every other model (src/board.c's models_attach); this
 * also seeds ctx->io[GBUC_IO_UCSR0A] with the reset value of the knob in use. */
void gbuc_usart_attach(struct gbuc_usart *u, struct gbuc_ctx *ctx,
	struct gbuc_diag *diag);

/* Flush the collected TX characters as one log line (called on a full/'\n'
 * buffer, and by the host at unload; gbuc_diag_summary() reports the count). */
void gbuc_usart_flush(struct gbuc_usart *u);

#endif /* GBUC_USART_H */
