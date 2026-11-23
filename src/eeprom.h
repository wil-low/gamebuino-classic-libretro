/* GBUC — EEPROM model (plan.md §6.6, plan2-port §4 P2)

 * MIT — Gamebuino Classic (GBUC) libretro core contributors, 2026.
 * See LICENSE (MIT), NOTICE and THIRD-PARTY.md.
 *
 * Translation of Myndale/Simbuino's Simbuino.Emulator/EEPROM.cs (MIT, Copyright
 * (c) 2014-2015 Mark Feldman), plan.md §4 OD-1 Option A. The line-by-line map:
 *
 *   EEPROM.cs:14-20   the constructor: EECR read + write, EEDR read. Three
 *                     subscriptions, and they are the whole upstream model.
 *   EEPROM.cs:22-26   EECR read -> `val = 0`, with the comment "eeprom is
 *                     alreadys ready to read and write". Upstream answers a
 *                     CONSTANT zero: the busy bit never blocks anyone, and the
 *                     EERIE enable bit is invisible to a reader.
 *   EEPROM.cs:28-35   EEDR read -> `val = EEPROM[EEARH*256 + EEARL]`: reading the
 *                     Data Register always answers the array at the current
 *                     address, with no read operation involved.
 *   EEPROM.cs:37-55   EECR write: `if ((newVal & (1 << EEPE)) != 0)` then
 *                     `EEPROM[address] = R[EEDR]` (":50: use the actual value
 *                     written, not what it returns if we read it"). The EEMPE
 *                     master-write guard is sitting THERE COMMENTED OUT at :39-43
 *                     with upstream's own question "what's going on here? why
 *                     isn't this value being set?", and the header comment at :9
 *                     says "eeprom writes currently occur instantaneously, need
 *                     to add a delay".
 *
 * The authority for the shipped default is the ATmega328P datasheet
 * (vendor/simbuino/reference/ATMega328p_data_sheet.pdf = DS40011, the
 * fidelity order of plan2-port §6: hardware > golden > invent):
 *   Register Summary 0x1F (0x3F) EECR: bit3 EERIE, bit2 EEMPE, bit1 EEPE,
 *     bit0 EERE, bits 5:4 EEPM1/EEPM0, reset value 0x00. EEDR 0x20 (0x40),
 *     EEARL 0x21 (0x41), EEARH 0x22 (0x42) with note 5 (only bits 1:0 valid).
 *   §7.4.1 + the EERE row: "The EEPROM read access takes one instruction, and
 *     the requested data is available immediately. When the EEPROM is read, the
 *     CPU is halted for four cycles before the next instruction is executed."
 *     EERE is the read strobe and hardware clears it when the read is done.
 *   The EEMPE row: "When EEMPE is set, setting EEPE within four clock cycles
 *     will write data ... If EEMPE is zero, setting EEPE will have no effect.
 *     When EEMPE has been written to one by software, hardware clears the bit to
 *     zero after four clock cycles." The EEPE row's procedure step 1 is "Wait
 *     until EEPE becomes zero", and the Caution names the four-cycle timeout as
 *     the reason interrupts must be off during the sequence.
 *   Table 7-1 (mode bits): EEPM1:EEPM0 = 0b00 Erase and Write in one operation,
 *     3.4 ms; 0b01 Erase Only 1.8 ms; 0b10 Write Only 1.8 ms.
 *   Table 7-2: "EEPROM write (from CPU)" = 26 368 calibrated RC Oscillator
 *     cycles = 3.3 ms typ = 52 800 CPU cycles at 16 MHz.
 *   Table 12-1 #23 "EE READY" (vector 0x002C, priority 25 in Table 12-2):
 *     enabled by EECR.EERIE, and it is the one interrupt of this chip with NO
 *     flag bit in any register. The EERIE row: "The EEPROM Ready interrupt
 *     generates a constant interrupt when EEPE is cleared. The interrupt will not
 *     be generated during EEPROM write or SPM."
 *
 * What the guest code in the corpus actually does (avr-objdump on
 * tests/games/moumou.ino.hex, the only title containing EEPROM code; bytes
 * 0x445c-0x4486 = words 0x222E-0x2243, avr-libc's eeprom_read_byte/eeprom_write_byte):
 *   read : out EEARH,r25 / out EEARL,r24 / sbi EECR,EERE / in r24,EEDR / ret
 *   write: sbic EECR,EEPE ; rjmp .-4        (the poll: reads io[] DIRECTLY, cpu.c's
 *                                          * GBUC_OP_SBIC does not go through the bus)
 *          out EECR,r1                     (EERE=1, EEPE/EEMPE cleared)
 *          out EEARH,r25 / out EEARL,r24 / out EEDR,r18
 *          in r0,SREG / cli / sbi EECR,EEMPE / sbi EECR,EEPE / out SREG,r0
 *   Two consequences for the model, both measured: (a) the read issues a read
 *   strobe and then reads EEDR with no poll, so the model must put
 *   eeprom[EEAR] INTO the EEDR register byte at the strobe; (b) the last two
 *   sbi's are read-modify-write through the bus (src/cpu.c GBUC_OP_SBI), so the
 *   byte the guest writes for EEPE is THE BYTE THIS MODEL ANSWERS at the EEMPE
 *   read - if the EEMPE bit is already gone from that answer, the datasheet's
 *   guard rejects every write. The 4-cycle window is therefore not decoration:
 *   EEMPE is answered set for four cycles after the guest writes it.
 *
 * Knobs, each with BOTH values measured (plan2-port §6 rule; progress.txt carries
 * the numbers). Named GBUC_EE_* like the other measured axes:
 *
 *   GBUC_EE_GOLDEN (default 0) — 0: the datasheet shape above (a live register:
 *     EERE strobes a read, EEPE writes only with EEMPE, the self-clearing bits
 *     self-clear, the reader sees the byte). 1: upstream verbatim — the EECR read
 *     answers 0 whatever is stored (EEPROM.cs:25), the EEDR read answers
 *     EEPROM[EEAR] with no read strobe involved (:31-34), the write needs only
 *     EEPE (:46, the EEMPE guard is upstream's commented-out block :39-43) and
 *     completes on the spot.
 *   GBUC_EE_DELAY (default 0 = upstream's instantaneous write, plan2-port §2 D7's
 *     recommendation) — the write's busy length in CPU cycles. Datasheet value:
 *     52800 (3.3 ms at 16 MHz, Table 7-2; Table 7-1's atomic erase+write row
 *     says 3.4 ms). While busy, EEPE stands in the register byte, the array
 *     commit is deferred to the end of the window, and EEMPE times out after four
 *     cycles.
 *   GBUC_EE_RESET_ZERO (default 0, ctx.c's reset fill) — 0: a reset leaves the
 *     array ERASED (0xFF), which is what an ATmega328P EEPROM reads after
 *     factory programming (plan2-port §3 P0.3 item 3, and upstream's
 *     ClearEEPROM() writes 0xFF, AtmelContext.cs constructor). 1: the old M1-b
 *     zero fill.
 *   GBUC_EE_EERIE (default 0) — which pairing src/cpu.c's EEPROM Ready row uses.
 *     0 (the shipped row): flag and enable both read EECR bit2 (EEMPE), the
 *     shortcut plan2-port §3 P0.7 measured; it fires on the guest's own EEMPE
 *     writes, with no EEPROM interrupt in the datasheet behind it.
 *     1 (the datasheet pairing): the flag is the model-raised EERDY
 *     (ctx->eeardy, raised at every read and write completion - the chip has no
 *     readable flag bit for this source) and the enable is EERIE (EECR bit3).
 *     Measured on the corpus (2026-11-24, 600 frames + keys): **no title ever
 *     writes EERIE** (`ee_eerie = 0` on all five, and the `0x1f` scan of all five
 *     `.hex`), so at 1 no title takes the vector and the corpus is byte-identical
 *     on the axis; the only vector the knob shows is the unit probe's
 *     (`tests/board_test` stage 14: vectors 0 -> 1, one handler run). At 0 moumou
 *     takes no vector either, for a reason the model created: the row's flag is
 *     `EEMPE`, and the model self-clears `EEMPE` at the write, so the bit that
 *     stood in the byte all through the pre-P2 build (and fired the vector that
 *     moved moumou onto the `PC=0x3FFE` tail, plan2-port P0.7's `gated = 1`) is
 *     gone. Both knob values leave moumou running; the pairing is a fidelity
 *     choice, not a corpus one, and the halt-tally consequence (3 by-design halts
 *     -> 2) is flaws F2's kind of call: the user's.
 *
 * Recorded divergences from the datasheet, both sides of the knob (THIRD-PARTY.md
 * §6 D17/D18): the CPU-halt cost of an access (4 cycles read, 2 cycles write,
 * §7.4.1) is NOT charged, the plan.md §6.8 "no sampling = no added cycles" rule,
 * the same shape as spi.c's transfer and usart.c's character; and the datasheet's
 * "constant interrupt when EEPE is cleared" is modelled as ONE EERDY raise per
 * completed access, so a guest that sets EERIE gets one vector per EEPROM access
 * instead of a continuous stream.
 *
 * plan.md §6.6 file persistence ($SAVES_PATH/GBUC/<rom>.eeprom, flush on unload /
 * serialize / every ~10 s, temp+rename) is NOT in this module yet: it needs the
 * host glue (retro_get_memory / retro_unload_context) and the §6.11 state body
 * (plan2-port §4 P5), so it lands as P2's second unit. The array stays in
 * struct gbuc_ctx (ctx.h) and gbuc_ctx_reset()'s fill is the only load path today.
 */
#ifndef GBUC_EEPROM_H
#define GBUC_EEPROM_H

#include <stdint.h>

#include "ctx.h"   /* GBUC_EEPROM_SIZE, GBUC_EE_RESET_ZERO */

struct gbuc_ctx;
struct gbuc_diag;

#ifndef GBUC_EE_GOLDEN
#define GBUC_EE_GOLDEN 0
#endif

/* Write busy length in CPU cycles. 0 = upstream's instantaneous write
 * (EEPROM.cs:9 "eeprom writes currently occur instantaneously", plan2-port §2 D7
 * default). 52800 = the datasheet's 3.3 ms at 16 MHz (Table 7-2, 26 368
 * calibrated RC cycles). */
#ifndef GBUC_EE_DELAY
#define GBUC_EE_DELAY 0u
#endif

/* Which pairing src/cpu.c's EEPROM Ready row uses; see the header. */
#ifndef GBUC_EE_EERIE
#define GBUC_EE_EERIE 0
#endif

/* Register bit numbers, per the datasheet Register Summary and avr/iom328p.h
 * (both number EECR from the LSB: EERE 0, EEPE 1, EEMPE 2, EERIE 3). */
#define GBUC_EE_EERE   0u
#define GBUC_EE_EEPE   1u
#define GBUC_EE_EEMPE  2u
#define GBUC_EE_BIT_EERIE 3u   /* the bit; the KNOB above shares the name's stem */
#define GBUC_EE_EEPM0  4u   /* Table 7-1 mode bits: counted, not honoured */
#define GBUC_EE_EEPM1  5u

/* EEMPE's self-timeout, in CPU cycles (the EEMPE row: "hardware clears the bit
 * to zero after four clock cycles"). */
#define GBUC_EE_EEMPE_WINDOW 4u

/* The model's state + its census. The register bytes themselves live in
 * ctx->io[] (EECR 0x3F, EEDR 0x40, EEARL 0x41, EEARH 0x42) - the model keeps no
 * copy of them (ctx.h's handoff §6 note is explicit about not duplicating them).
 * Only the in-flight write and the two deadlines are machine state, and they are
 * part of the plan.md §6.11 payload with the io[] bytes (plan2-port §4 P5). */
struct gbuc_eeprom {
	struct gbuc_diag *diag;

	uint8_t writing;        /* a write is in flight: EEPE is set in the byte */
	uint8_t armed;          /* EEMPE is standing inside its 4-cycle window */
	uint64_t commit_cycle;  /* cycle the in-flight write lands on the array */
	uint64_t eempe_cycle;   /* cycle the armed window ends */
	uint16_t latch_addr;    /* EEAR at the moment EEPE was written */
	uint8_t latch_data;     /* EEDR at that same moment */
	uint64_t delay;         /* the busy length in force (GBUC_EE_DELAY default) */

	uint64_t read_op;       /* EERE strobes = read accesses */
	uint64_t write_ok;      /* EEPE writes that landed on the array */
	uint64_t write_no;      /* EEPE writes the EEMPE guard rejected (datasheet side) */
	uint64_t busy_poll;     /* EECR reads answered with EEPE set (the delay census) */
	uint64_t eardy;         /* EERDY raised: one per completed access */
	uint64_t held;          /* side effects ctx->active refused (plan2-port P0.2/D11) */
	uint64_t eecr_r, eecr_w;
};

/* Attach the model to one machine: the three addresses EEPROM.cs subscribes to
 * (EECR read + write, and EEDR read on the golden side only). Call after
 * gbuc_ctx_init()/gbuc_ctx_reset() like every other model (src/board.c's
 * models_attach), and BEFORE gbuc_diag_attach(): diag drops its own EECR hooks
 * when the model owns the address, and is fed by the model instead (the spi.c /
 * usart.c precedent). */
void gbuc_eeprom_attach(struct gbuc_eeprom *e, struct gbuc_ctx *ctx,
	struct gbuc_diag *diag);

/* Run any deadline that has passed (the EEMPE timeout, the in-flight write's
 * commit). Every model entry point calls it first, so a guest poll sees a
 * register that is current as of ctx->cycles. Exported for the unit stage,
 * which measures a busy window without touching the register. */
void gbuc_eeprom_flush(struct gbuc_eeprom *e, struct gbuc_ctx *ctx);

#endif /* GBUC_EEPROM_H */
