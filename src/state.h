/* GBUC — save state: the plan.md §6.11 payload (plan2-port §4 P5)
 *
 * MIT — Gamebuino Classic (GBUC) libretro core, Copyright (c) 2026 Andrii Ivushkin.
 * See LICENSE (MIT), NOTICE and THIRD-PARTY.md.
 *
 * NOT a Simbuino port: the gaps audit (doc/port-simbuino-gaps.md §2) lists the UI-side
 * ContextSerializer.cs with no C counterpart, and Simbuino serialises NOTHING of the
 * machine (no EEPROM file, no audio, no state format at all). The authority for the
 * layout below is plan.md §6.11 alone (turn #30): the block list, the header fields,
 * the CRC/size gate (risk R10) and the "no forward compat promise" rule. What is
 * derived from upstream is only the FIELD LIST of each model — every field a model
 * carries is machine state, so the payload is written from this core's structs, not
 * from a C# class. See THIRD-PARTY.md "C# source -> C module" (ContextSerializer row).
 *
 * plan.md §6.11 layout (little-endian, one blob for retro_serialize_size /
 * _serialize / _unserialize), and how this implementation fills it:
 *
 *   magic "GBUC" | version u32 | rom_crc32 u32 | rom_size u32      -> "header"
 *   cpu: R[32] SREG PC SPS cycle_counter clkpr mcucr               -> "cpu"
 *        + the scheduler/interrupt fields §6.11 does not name (timer0/1
 *        accumulators, t0_ocf/t1_ocf/t1_ovf, interrupt_pending/flags, the two
 *        P0.7 queue bits, eeardy, halted, the illegal-opcode tag, spm_writes,
 *        rng_seed, active) — without them a restored machine takes the next
 *        interrupt at the wrong cycle. `mcucr` §6.11 lists is not modelled
 *        (no sleep/power-down, plan.md §9 scope); the row carries the fields
 *        THIS machine has.
 *   sram: 2048 B                                                  -> "sram"
 *   flash: 32768 B                                                -> "flash", and it is
 *        NOT emitted by default: §6.11's own note is "ROM bytes are **not**
 *        included — the header carries rom_crc32 + rom_size and
 *        retro_unserialize refuses a mismatch". GBUC_STATE_FLASH=1 emits the block
 *        (the literal reading of the layout line) for the A/B measurement; default 0.
 *        SPM does not touch flash (plan.md §6.2, ctx->spm_writes is a counter), so
 *        the block is the ROM the loader already has.
 *   eeprom: 1024 B                                                -> "eeprom" + "eemod"
 *        ("eemod" = the model's in-flight write: EEPE standing, its EEMPE window,
 *        the latched address/data and the commit cycle — plan.md §6.6's write that is
 *        in flight at the save moment must land after the restore.)
 *   io: pin/port/ddr B,C,D; spcr/spsr/spdr; admux/adcsr/adch/adcl  -> "io" = the whole
 *        256-byte data window, which is a superset of §6.11's list (the window is one
 *        array in this core: ctx->io[], ctx.h).
 *   timer: tccr0a/b tcnt0 ocr0a/b, tccr1a/b tcnt1 ocr1a/b,
 *          tccr2a/b tcnt2 ocr2a/b                                  -> inside "io"
 *   lcd: page RAM 84x6, x, y, extended, powerdown,
 *        invert/blank mode, vop, dc, ce, rst                       -> "lcd"
 *   audio: last ocr2b, low-pass state, resampler phase             -> "audio" (+ the
 *        frame's pending write stream and the DC-block mean: both are audible state,
 *        §6.5/P3 unit 5 — the mean decides the samples the next frame emits.)
 *   input: none (transient)                                       -> keys are NOT in
 *        the payload (the frontend polls them every frame); pin_level is.
 *   (spi, usart) — no §6.11 row exists for them (the layout predates P0.1/P1): the
 *        SPI transfer state and the USART TransmitLog line are machine state, so they
 *        get their own blocks. Recorded as a §6.11 widening in plan.md §13.
 *
 * Deliberately NOT in the payload, with the rule each one cites:
 *   - ctx->io_hook_w/io_hook_r + chain lengths: pointers, never serializable (ctx.h's
 *     own save-state note). The models re-attach after a restore —
 *     gbuc_board_hooks_attach(), the same call board.c makes at init/reset.
 *   - struct gbuc_diag: counters only, "they never change what the guest sees"
 *     (board.h). A restored machine continues counting from where the host's log is.
 *   - struct gbuc_eeprom's persistence block (path, dirty, fingerprint, census): the
 *     §6.6 FILE is the host side of the model, not machine state (eeprom.h says so).
 *     gbuc_eeprom_file_sync() re-opens it after a restore and marks the restored
 *     array dirty, so the file catches up with the state; a restore NEVER loads the
 *     file over the state (§9 M2's "high score survives reboot" is the reset path,
 *     not the savestate path).
 *   - board->cycles_ran / frames_ran / slices_ran / stalls: the plan.md §10.2 perf
 *     numerator, deliberately cumulative across a restore (board.c's own rule).
 *   - the SPI subscriber list: pointers, re-attached (board.c's panel sink).
 *
 * Version: 3 (plan2-port §4 P4b). Version 2 is the 12-block body the 1.0.x core wrote,
 * with no SD row: it is refused with a message naming both versions, the same rule that
 * moved 1 -> 2. Version 1 is the M0 blob the shipped core wrote: the 16-byte header
 * only, no body (src/libretro.c's "M0 ships the header only" comment). It is refused
 * with a message naming both versions — plan.md §6.11's "reject … with a clear
 * message", and the reason the version number moved rather than the meaning of 1.
 *
 * The 13th block, "sd": the read-only card of plan2-port §4 P4b. Its command engine is
 * machine state (a state taken mid-CMD17 has a 516-byte response queued), the image
 * path is, and the fd is NOT (a handle is in the pointer class the bullet above
 * excludes) — a restore re-opens the restored path (src/libretro.c).
 */
#ifndef GBUC_STATE_H
#define GBUC_STATE_H

#include <stddef.h>
#include <stdint.h>

#include "board.h"   /* struct gbuc_board, the payload's source of truth */

/* The header, §6.11's first line. */
#define GBUC_STATE_MAGIC     "GBUC"
#define GBUC_STATE_MAGIC_LEN 4u
#define GBUC_STATE_VERSION   3u
#define GBUC_STATE_V1_HEADER 1u   /* the M0 blob: header only, no body */
#define GBUC_STATE_HEADER_SIZE 16u

/* GBUC_STATE_FLASH — the §6.11 contradiction, measured on both sides (plan2-port §4 P5):
 * §6.11's layout line says "flash: 32768 B", its own note says the ROM bytes are NOT
 * included and the header's rom_crc32 + rom_size is what validates the ROM.
 *   0 (default, §6.11's note + §4's decision): the block is NOT emitted; a state is
 *     ~7.8 KB and is only valid for the ROM whose CRC it carries.
 *   1 (the layout line read literally): the block IS emitted (32 768 B), so a state
 *     carries the program memory too and is 40 KB. Same restore, same frames — the
 *     measurement is in progress.txt; it is the cost side of the A/B, not a feature.
 * Both values are measured (plan2-port §6 rule). */
#ifndef GBUC_STATE_FLASH
#define GBUC_STATE_FLASH 0
#endif

/* Refusal reasons (gbuc_state_deserialize's `why`). */
enum gbuc_state_refuse {
	GBUC_STATE_OK = 0,
	GBUC_STATE_NO_BUFFER,      /* null pointer / size below the payload */
	GBUC_STATE_NO_MAGIC,       /* not a GBUC state */
	GBUC_STATE_REFUSE_VERSION, /* version we do not read (v1 = header only). NAMED with the
	                          * REFUSE prefix: the macro GBUC_STATE_VERSION above is the
	                          * format version, and an enumerator with that name would be
	                          * replaced by the macro before the enum is parsed. */
	GBUC_STATE_ROM_CRC,        /* R10: state of another ROM */
	GBUC_STATE_ROM_SIZE,       /* R10: state of another ROM */
	GBUC_STATE_LAYOUT,         /* the body does not match this build's layout */
	GBUC_STATE_N_REFUSE
};

struct gbuc_state_refusal {
	int kind;                  /* enum gbuc_state_refuse */
	uint32_t got_version;
	uint32_t got_crc;
	uint32_t got_size;
	uint32_t want_crc;         /* the ROM this core has loaded (the gate's other side) */
	uint32_t want_size;
	size_t got_bytes;
	size_t want_bytes;
};

/* Census: the save/load traffic of this process. Printed by the log line, by
 * tests/board_test stage 19 and by tests/probe_restart's `state:` line. */
struct gbuc_state_census {
	uint64_t saves;
	uint64_t loads;
	uint64_t refused;
	uint64_t bytes_saved;
	uint64_t bytes_loaded;
	uint32_t last_fnv;         /* FNV-1a of the last blob written */
};

/* The block table: name + size, in blob order. Used by the layout self-check and by
 * tests (a block whose size changed is a format change, so it must be visible). */
struct gbuc_state_block {
	const char *name;
	size_t size;
};

/* Total blob size this build writes (header included). */
size_t gbuc_state_size(void);
unsigned gbuc_state_block_count(void);
const struct gbuc_state_block *gbuc_state_block(unsigned i);
size_t gbuc_state_block_size(const char *name);
int gbuc_state_flash_knob(void);

/* Write the whole blob. `size` must be >= gbuc_state_size(): returns the bytes
 * written, or 0 (nothing touched) when the buffer is too small. Counts a save. */
size_t gbuc_state_serialize(const struct gbuc_board *b, uint8_t *dst, size_t size,
	uint32_t rom_crc32, uint32_t rom_size);

/* Restore a blob into a RUNNING board (hooks stay attached; gbuc_board_hooks_attach()
 * is the re-attach call the caller makes after it). Validates first: on any refusal
 * the board is untouched and *why names the reason. Returns 1 on success, 0 on a
 * refusal. `rom_crc32`/`rom_size` are the ROM now loaded: pass 0/0 to accept any
 * ROM (the no-ROM case, src/libretro.c's g_rom_size == 0). */
int gbuc_state_deserialize(struct gbuc_board *b, const uint8_t *src, size_t size,
	uint32_t rom_crc32, uint32_t rom_size, struct gbuc_state_refusal *why);

/* The §6.11 message for a refusal: one string built from `why`, used by the log line
 * and by the retro_set_environment MESSAGE callback. */
void gbuc_state_refusal_message(const struct gbuc_state_refusal *why,
	char *out, size_t n);

/* Check that every block writer produces exactly its table size and that the sum is
 * gbuc_state_size(). Returns 0 when the layout is consistent, else the number of
 * mismatched blocks; `reported`/`written` receive the two totals. */
int gbuc_state_layout_selftest(const struct gbuc_board *b,
	size_t *reported, size_t *written);

const struct gbuc_state_census *gbuc_state_census(void);
void gbuc_state_census_reset(void);

/* FNV-1a/32 over a blob: the log/probe handle that says WHICH state was written
 * (same hash family as the §6.6 EEPROM file fingerprint, eeprom.c). */
uint32_t gbuc_state_fnv1a(const uint8_t *p, size_t n);

#endif /* GBUC_STATE_H */
