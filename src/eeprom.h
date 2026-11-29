/* GBUC — EEPROM model (plan.md §6.6, plan2-port §4 P2)

 * MIT — Gamebuino Classic (GBUC) libretro core, Copyright (c) 2026 Andrii Ivushkin.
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
 * plan.md §6.6 file persistence is the SECOND unit (plan2-port §4 P2, 2026-11-25):
 * gbuc_eeprom_file_open() / gbuc_eeprom_file_save() / gbuc_eeprom_maybe_flush()
 * below. It is NOT a Simbuino port — EEPROM.cs has no file at all (its EEPROM array
 * lives only as long as the process), so the authority for this part is plan.md
 * §6.6 alone: path `$SAVES_PATH/GBUC/<rom basename>.SAV` — the extension is the legacy
 * wiki's convention for the loader's EEPROM dump, "<GAME NAME>.SAV"
 * (legacy.gamebuino.com/Memory §"How Game Switching Works"), renamed from `.eeprom`
 * 2026-11-29. "create on first
 * write", "0xFF-initialised if absent", flush "on retro_unload_context, on
 * retro_serialize, and every ~10 s of gameplay", "write via temp file + rename".
 * The array itself stays in struct gbuc_ctx (ctx.h); the file functions read and
 * write it in place, so a load after a reset is one call.
 *
 *   GBUC_EE_FILE (default 1) — 1: persistence on. 0: no file is opened, read or
 *     written at all; the path is still derived and logged, so a build with the
 *     knob off prints the path it deliberately does not touch. This is the axis the
 *     corpus A/B measures: with 0 a second run of the same ROM starts from the
 *     erased array, with 1 it starts from the saved array (progress.txt).
 *   GBUC_EE_FLUSH_CYCLES (default 160 000 000 = 10 s of gameplay at 16 MHz) — the
 *     ~10 s of plan.md §6.6 counted on the machine clock (ctx->cycles), not on
 *     wall time: 600 frames x 266 666 cycles = 160 000 000, i.e. one tick per
 *     600-frame corpus run. A tick only saves when the array is dirty, and the
 *     unload/serialize flushes are forced by the caller.
 */
#ifndef GBUC_EEPROM_H
#define GBUC_EEPROM_H

#include <stddef.h>   /* size_t, for gbuc_eeprom_path() */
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

/* plan.md §6.6 persistence: 1 (default) = the file is opened/created/flushed, 0 =
 * no file I/O at all (the array lives only in the machine). Both values measured. */
#ifndef GBUC_EE_FILE
#define GBUC_EE_FILE 1
#endif

/* The "~10 s of gameplay" of plan.md §6.6, in CPU cycles: 10 s at 16 MHz. */
#ifndef GBUC_EE_FLUSH_CYCLES
#define GBUC_EE_FLUSH_CYCLES 160000000u
#endif

/* The save file's extension, plan.md §6.6: the legacy Gamebuino wiki names the
 * loader's EEPROM dump "<GAME NAME>.SAV" (legacy.gamebuino.com/Memory,
 * §"How Game Switching Works"), so the per-ROM dump uses that name. */
#define GBUC_EE_EXT "SAV"

/* Path buffer: <save dir>/<sanitized rom basename>.SAV. */
#define GBUC_EE_PATH_MAX 192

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
	struct gbuc_ctx *ctx;         /* set by attach: the file functions write the array in place */

	/* plan.md §6.6 persistence state (plan2-port §4 P2 unit 2). Not machine state:
	 * the file is the host side of the model, so none of this is in the §6.11
	 * payload, and a savestate restore re-reads the file (P5's job). */
	char path[GBUC_EE_PATH_MAX];  /* empty = no file target (no dir, or GBUC_EE_FILE=0) */
	uint64_t ever_dirty;          /* a write landed on the array since the last open/load */
	uint64_t dirty;               /* writes since the LAST save (the create-on-write rule) */
	uint64_t last_flush_cycle;    /* ctx->cycles at the last save/open (the ~10 s tick) */
	uint32_t fingerprint;         /* FNV-1a over the 1024 bytes at the last load/save */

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

	/* plan.md §6.6 census (printed by tests/board_test stage 15 and
	 * tests/probe_restart's `eeprom file:` line). */
	uint64_t load_ok;         /* array replaced by a file of exactly 1024 bytes */
	uint64_t load_missing;    /* no file at the path: the array keeps the reset fill */
	uint64_t load_reject;     /* a file was there and was refused (size/open) */
	uint64_t save_ok;         /* temp+rename completed */
	uint64_t save_fail;       /* open/write/rename failed (path named in the WARN) */
	uint64_t flush_tick;      /* ~10 s ticks that elapsed with a dirty array */
	uint64_t skip_clean;      /* flush calls that found nothing to write */
	uint64_t bytes_written;   /* bytes written by successful saves */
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

/* ----------------------------------------------------- plan.md §6.6 persistence */

/* The path rule of plan.md §6.6, spelled out so the unit stage can test it
 * directly: <dir>/<sanitized basename of rom_path with its last extension
 * dropped>.SAV. The basename is everything after the last '/' or '\\'; every
 * character outside [A-Za-z0-9._-] becomes '_', and leading '.' are dropped, so a
 * ROM path can never escape the save directory ("../evil.hex" -> "evil.SAV").
 * A NULL/empty dir yields an empty string (no persistence target), a NULL
 * rom_path yields "game". Returns the length written, 0 for "no target". */
size_t gbuc_eeprom_path(char *out, size_t n, const char *dir, const char *rom_path);

/* Point the model at its file and load it. Call AFTER the machine was (re)set —
 * gbuc_board_load_flash()/gbuc_board_reset() erase the array, the file restores it.
 * Returns 1 when the array came from a file, 0 when it stays at the reset fill
 * (no file, refused, GBUC_EE_FILE=0), -1 when there is no target at all. */
int gbuc_eeprom_file_open(struct gbuc_eeprom *e, struct gbuc_ctx *ctx,
	const char *dir, const char *rom_path);

/* Write the array to the path: <path>.tmp then rename(2). Writes only what a
 * write to the array earned (plan.md §6.6 "Create on first write") and only when
 * the array changed since the last save. 1 = saved, 0 = nothing to do,
 * -1 = failed (the WARN names the path). */
int gbuc_eeprom_file_save(struct gbuc_eeprom *e);

/* The ~10 s tick of plan.md §6.6, driven by ctx->cycles. Saves when a full
 * interval has elapsed AND the array is dirty; counts the tick and the skips.
 * Returns what gbuc_eeprom_file_save() returned, or 0 when no interval elapsed. */
int gbuc_eeprom_maybe_flush(struct gbuc_eeprom *e, struct gbuc_ctx *ctx);

/* plan2-port §4 P5 (the save-state restore path of §6.11): re-open the persistence
 * block WITHOUT reading the file. A restored 1 KB array came from the STATE, which is
 * the newer fact; the file is the image of the moment the last flush ran, so the
 * array is marked dirty and the next flush (unload / serialize / the ~10 s tick)
 * brings the file up to it. gbuc_eeprom_file_open() must NOT be used here: it reads
 * the file INTO the array, which would replace the state the user just loaded.
 * Returns 1 when a file target exists, 0 when persistence is off (GBUC_EE_FILE=0),
 * -1 when there is no target at all. */
int gbuc_eeprom_file_sync(struct gbuc_eeprom *e, struct gbuc_ctx *ctx,
	const char *dir, const char *rom_path);

#endif /* GBUC_EEPROM_H */
