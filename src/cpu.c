/* GBUC — ATmega328P CPU implementation (plan.md §6.2, handoff §8)
 *
 * MIT — Gamebuino Classic (GBUC) libretro core, Copyright (c) 2026 Andrii Ivushkin.
 * See LICENSE (MIT), NOTICE and THIRD-PARTY.md.
 *
 * Derived work (plan.md §4, OD-1 Option A) of Myndale/Simbuino's
 * Simbuino.Emulator/AtmelProcessor.cs + FlagsRegister.cs + AtmelInterrupt.cs
 * + OpCode.cs (MIT, Copyright (c) 2014-2015 Mark Feldman) — see THIRD-PARTY.md
 * "C# source -> C module".
 *
 * The decode table (T7), step/run (T8), the interrupt dispatcher (T9) and
 * handler group 1 (T10: data/ALU/flags/bit-I/O/IN/OUT/LDS/STS/stack/plain
 * pointer LD-ST) are real. Group 2 (T11: branches, calls, pointers, LPM,
 * SPM) lands next; unimplemented ids hit the loud stop, not a fake.
 *
 * Legality axes (plan2-port §3 P0.5, handoff §4) are build knobs, both values
 * measured (progress.txt 2026-11-24):
 *   GBUC_LEGALITY_GOLDEN = 0 (default, shipped): the ATmega328P-true set — the
 *     forms this part does not execute are ILLEGAL, SLEEP/SPM/LDS/STS execute.
 *   GBUC_LEGALITY_GOLDEN = 1: upstream's own set — every word upstream's opcode
 *     map cannot run halts here, tagged golden-throw, and XCH executes upstream's
 *     body. See the map + the measured throw census below.
 *   GBUC_EXEC_CENSUS = 1: count executions and illegal-path hits per family row
 *     (probes + tests/cpu_test only; zero cost in the default build).
 *
 * Interrupt queue (plan2-port §3 P0.7, plan.md OD-7), also a build knob with
 * both values measured (progress.txt 2026-11-24):
 *   GBUC_IRQ_QUEUE = 0 (default, shipped): the dispatcher is level-triggered from
 *     the flag + enable pairs of the 20 table rows, like the chip. The re-arm
 *     (gbuc_irq_rearm, AtmelContext.cs:118-141) is computed and carries no gate.
 *   GBUC_IRQ_QUEUE = 1: upstream's `InterruptPending && CheckInterrupts()`
 *     (AtmelProcessor.cs:130) — only the five sources the re-arm knows can fire.
 *   GBUC_EXEC_CENSUS = 1 adds the per-row vector census, the re-arm call count
 *     and the `gated` count (ready sources the queue gate would suppress).
 */
#include "cpu.h"

#include "ctx.h"
#include "timer.h"
#include "twi.h"      /* plan.md §12 OD-28: GBUC_TWI, the knob the TWI vector row sits inside */
#include "eeprom.h"
#include "log.h"

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

/* The P0.5 knobs are declared with their defaults in cpu.h (tests must see the
 * same values the table is built with); cpu.c only documents them. */

/* ===================================================================== */
/* T7 — decode table (handoff §8.1, handoff §3 "encoding ground truth")  */
/* ===================================================================== */

/* Instruction ids: one per decode rule family, named like the mnemonic
 * (handoff §8.1 "no strings at dispatch time": the mnemonic field exists for
 * the verification harness only, dispatch switches on these ids). Executing
 * GBUC_OP_ILLEGAL is the handoff §8.6 path (halted + illegal_count++ + log
 * once with PC), NOT a crash.
 * the second word of a 2-word instruction: never a decode target.
 * uint8_t ids cap the space at 255; 68 of them are used. */

/* Family attributes, one row per decode rule:
 *   { mask, pattern, mnemonic, id, size_words, cycles }
 *
 * PROVENANCE (handoff §8.1, the "transcribe, never hand-craft" rule):
 * rows are GENERATED, not typed by hand.
 *   tools/enc/families.txt     — the avr-as/avr-objdump -mmcu=atmega328p
 *                                family scan (mask = bits binutils treats as
 *                                fixed across the family, pattern, sample
 *                                words); committed ground truth.
 *   tools/enc/table-rules.txt  — the engine extension rows: canonical X/Y/Z
 *                                pointer + stack forms (Rd/Rr >= 16), LDS16/
 *                                STS16 2-word forms, the legal 32-bit q<=63
 *                                LD/ST halves, the SPM / SPM Z+ split, exact
 *                                LPM/ELPM words.
 *   tools/enc/table_scan.py    — merges the two, sorts by mask popcount
 *                                DESCENDING, simulates the engine decode over
 *                                all 65536 words, reports the census, and
 *                                emits these rows. Reproduce with:
 *                                  python3 tools/enc/table_scan.py
 *                                  python3 tools/enc/table_scan.py --emit
 * Census at commit time (table_scan.py, 141 rows):
 *   popcount monotonic descending: yes
 *   legal decode starts: 63619, illegal decode starts: 1803 (1279 leftover)
 *   id-level divergences vs the binutils family masks (per word, no stream
 *   effects): 0
 *   binutils ".word" set: 1279 words in 129 ranges -> the gbuc_word_ranges
 *   table below (a mask rule cannot express it: those words are scattered
 *   inside 0x0001..0x00FF, 0x9000..0x93FF, 0x9400..0x95FF, 0xF800..0xFFFF,
 *   and a mask specific enough to isolate them ranks above the legal
 *   families it overlaps, so it would swallow them)
 *
 * Why popcount order == priority order (handoff §3 nibble rule): a row with
 * a mask of MORE fixed bits is strictly more specific, so first-match-wins
 * over a popcount-descending list reproduces binutils' own decode priority.
 * gbuc_cpu_init() asserts the descending order at table-build time, so a
 * row inserted in the wrong place is caught by the T7 probe, not by luck.
 * Ties (same popcount) resolve by mask descending, then pattern ascending —
 * gbuc_cpu_init() checks a match against that same rule.
 *
 * Field layouts (verified against avr-as samples in tools/enc/probes/):
 *   ALU/immediate  Rd = bits 10..4, Rr = bits 4..0, K = bits 7..0,
 *                  A = ((w>>6)&0x30)|(w&0xF), b3..0 = SREG bit index.
 *   Z/Y pointers   q = ((w & 0x2000) >> 2) | ((w & 0x0C00) >> 7) | ((w & 0x0070) >> 4)
 *                  (q <= 63 legal; q >= 64 = GBUC_OP_ILLEGAL, plan.md §4),
 *                  pointer select = bit3 (1 = Y, 0 = Z), variant = bits1..0
 *                  (0 plain, 1 post-increment, 2 pre-decrement), Rd/Rr = bits 10..4.
 *   2-word ops     LDS/STS/CALL/JMP: the second word holds the 16-bit data
 *                  address / 11-bit page address (size_words = 2, the step
 *                  loop consumes both words, handoff §8.1).
 *   Stack          SP is 12-bit (SPL/SPH = data 0x5D/0x5E, handoff §6);
 *                  pushes write SP-1 then SP-2, pops read SP-1 then SP-2
 *                  (upstream PushWord/PopWord order), SP wraps at RAMEND+1.
 *
 * Cycle counts are the golden reference's own `return N;` values (handoff §2:
 * ADC 1, ADIW 2, BRBS/BRBC/SBIC/SBIS/SBRC/SBRS/CPSE 2-when-taken/1-not,
 * CALL 4, ICALL 3, IJMP 2, JMP 3, LD 1 (plain Z/Y) 2 (X and +/- forms), LDS/STS
 * 2, LPM 3, MUL/MULS/MULSU 2, POP/PUSH 2, RCALL 3, RET/RETI 4, RJMP 2, SLEEP 1,
 * ST 2, WDR 1, everything else 1). Rows that can skip carry the taken cost;
 * the handlers charge 1 when the skip is not taken (cpu.h skip rule). Sizes and
 * cycles are stored PER WORD (gbuc_size/gbuc_cycles below), not per id: one id
 * spans several (LDR = 1-cycle ld and 2-cycle ld X+/Y+; ILLEGAL covers DES's
 * 2 words and ELPM's 3-cycle cost).
 *
 * Legality routing (handoff §4, recorded in THIRD-PARTY.md): binutils decodes
 * many words the ATmega328P does not execute — FMUL/FMULS/FMULSU, LAC/LAS/LAT/
 * XCH, DES, EIJMP/EICALL, ELPM*, BREAK, SPM Z+ (0x95F8) and the 32-bit LD/ST
 * displacement forms (q >= 64). Those rows carry GBUC_OP_ILLEGAL: the engine
 * accepts the decode, and executing one is the handoff §8.6 path (halted=1,
 * illegal_count++, log once with PC, clean loop exit), never a crash. MUL,
 * MULS, MULSU, MOVW, ADIW, SBIW stay legal (the 328P has them; upstream has
 * methods for them). JSR collapses into the CALL family 0x940E (plan.md §6.2:
 * "no golden reference here, fine to improve").
 *
 * Binutils-parity collisions the ordering resolves (measured 2026-08 with
 * tools/enc/table_scan.py, T13 diffs the engine against the same oracle in bulk):
 *   0x9000 -> `lds r0, 0x9001` (LDS16 wins; `ld r0, X` is LDS-shaped on the 328P)
 *   0x914C -> `ld r20, X`      (canonical X forms carry Rd4 = bit8, so the
 *                               nibble-C rows cover only Rd >= 16; avr-as always
 *                               encodes them that way)
 *   0x9200 -> `st Z, r0`       (STS16 wins; `st X, r0` is STS-shaped)
 *   0x900F/0x920F -> POP/PUSH  (same canonical-Rd rule; Rd >= 16 encodings)
 *   0x95C8 -> `lpm` legal, and 0x9588/0x95A8 sleep/wdr are fixed 0xFFFF rows
 *                               above the LPM block, so they win
 *   0x95F8 -> SPM Z+ ILLEGAL: the families.txt spm row has mask 0xffef (bit4
 *                               free, so it claims 0x95f8 too), hence the engine
 *                               row carries the full 0xffff mask to outrank it
 *   0xB000 -> `in r0, 0x00`    (IN/OUT rank above the q<=63 LDD/STD words)
 *   0xF800 -> `brbs 0, .+2`    (BRBS/BRBC rank above BLD/BST/SBRC/SBRK)
 */
#define GBUC_FAM_ROWS 139   /* generated rows below; gbuc_cpu_init() asserts mask-popcount descending order */

struct gbuc_family {
	uint16_t mask;
	uint16_t pattern;
	const char *mnemonic;   /* verification/print only, never dispatch */
	uint8_t id;
	uint8_t size_words;
	uint8_t cycles;
};

static const struct gbuc_family gbuc_families[GBUC_FAM_ROWS] = {
	{ 0xffff, 0x0000, "nop", GBUC_OP_NOP, 1, 1 },  /* families.txt */
	{ 0xffff, 0x9408, "sec", GBUC_OP_BSET, 1, 1 },  /* families.txt */
	{ 0xffff, 0x9409, "ijmp", GBUC_OP_IJMP, 1, 2 },  /* families.txt */
	{ 0xffff, 0x9418, "sez", GBUC_OP_BSET, 1, 1 },  /* families.txt */
	{ 0xffff, 0x9419, "eijmp", GBUC_OP_ILLEGAL, 1, 1 },  /* families.txt */
	{ 0xffff, 0x9428, "sen", GBUC_OP_BSET, 1, 1 },  /* families.txt */
	{ 0xffff, 0x9438, "sev", GBUC_OP_BSET, 1, 1 },  /* families.txt */
	{ 0xffff, 0x9448, "ses", GBUC_OP_BSET, 1, 1 },  /* families.txt */
	{ 0xffff, 0x9458, "seh", GBUC_OP_BSET, 1, 1 },  /* families.txt */
	{ 0xffff, 0x9468, "set", GBUC_OP_BSET, 1, 1 },  /* families.txt */
	{ 0xffff, 0x9478, "sei", GBUC_OP_BSET, 1, 1 },  /* families.txt */
	{ 0xffff, 0x9488, "clc", GBUC_OP_BCLR, 1, 1 },  /* families.txt */
	{ 0xffff, 0x9498, "clz", GBUC_OP_BCLR, 1, 1 },  /* families.txt */
	{ 0xffff, 0x94a8, "cln", GBUC_OP_BCLR, 1, 1 },  /* families.txt */
	{ 0xffff, 0x94b8, "clv", GBUC_OP_BCLR, 1, 1 },  /* families.txt */
	{ 0xffff, 0x94c8, "cls", GBUC_OP_BCLR, 1, 1 },  /* families.txt */
	{ 0xffff, 0x94d8, "clh", GBUC_OP_BCLR, 1, 1 },  /* families.txt */
	{ 0xffff, 0x94e8, "clt", GBUC_OP_BCLR, 1, 1 },  /* families.txt */
	{ 0xffff, 0x94f8, "cli", GBUC_OP_BCLR, 1, 1 },  /* families.txt */
	{ 0xffff, 0x9508, "ret", GBUC_OP_RET, 1, 4 },  /* families.txt */
	{ 0xffff, 0x9509, "icall", GBUC_OP_ICALL, 1, 3 },  /* families.txt */
	{ 0xffff, 0x9518, "reti", GBUC_OP_RETI, 1, 4 },  /* families.txt */
	{ 0xffff, 0x9519, "eicall", GBUC_OP_ILLEGAL, 1, 1 },  /* families.txt */
	{ 0xffff, 0x9588, "sleep", GBUC_OP_SLEEP, 1, 1 },  /* families.txt */
	{ 0xffff, 0x9598, "break", GBUC_OP_ILLEGAL, 1, 1 },  /* families.txt */
	{ 0xffff, 0x95a8, "wdr", GBUC_OP_WDR, 1, 1 },  /* families.txt */
	{ 0xffff, 0x95c8, "lpm0", GBUC_OP_LPM, 1, 3 },  /* plain LPM (R0), the 0x95C8 word */
	{ 0xffff, 0x95d8, "elpm", GBUC_OP_ILLEGAL, 1, 3 },  /* ELPM (plain) is not an ATmega328P instruction */
	{ 0xffff, 0x95f8, "spm_z", GBUC_OP_ILLEGAL, 1, 1 },  /* SPM Z+ is not an ATmega328P instruction (full mask: it must outrank the families.txt spm row, whose mask 0xffef has bit4 free and therefore claims 0x95f8 too) */
	{ 0xffef, 0x95e8, "spm", GBUC_OP_SPM, 1, 2 },  /* accepted, lands in ctx->spm_page (plan.md §6.2; handler charges 2) */
	{ 0xff0f, 0x940b, "des", GBUC_OP_ILLEGAL, 2, 1 },  /* families.txt */
	{ 0xff0e, 0x9004, "lpm", GBUC_OP_LPM, 1, 3 },  /* LPM Rd,Z / LPM Rd,Z+ (w&1) */
	{ 0xff0e, 0x9006, "elpm", GBUC_OP_ILLEGAL, 1, 3 },  /* ELPM Rd,Z is not an ATmega328P instruction */
	{ 0xff0e, 0x9007, "elpmz", GBUC_OP_ILLEGAL, 1, 3 },  /* ELPM Rd,Z+ ditto */
	{ 0xfe0f, 0x1100, "sbrs", GBUC_OP_SBRS, 1, 1 },  /* 0x1100..0x11FF  SBRS Rd,b  (families.txt */
	{ 0xfe0f, 0x9000, "lds", GBUC_OP_LDS, 2, 2 },  /* families.txt */
	{ 0xfe0f, 0x9001, "ld", GBUC_OP_LDR, 1, 2 },  /* ld Rd,Z+    (0x9x01) */
	{ 0xfe0f, 0x9002, "ld", GBUC_OP_LDR, 1, 2 },  /* ld Rd,-Z    (0x9x02) */
	{ 0xfe0f, 0x9009, "ld", GBUC_OP_LDR, 1, 2 },  /* ld Rd,Y+    (0x9x09) */
	{ 0xfe0f, 0x900a, "ld", GBUC_OP_LDR, 1, 2 },  /* ld Rd,-Y    (0x9x0A) */
	{ 0xfe0f, 0x900c, "ld", GBUC_OP_LDR, 1, 2 },  /* ld Rd,X     (0x9x0C) */
	{ 0xfe0f, 0x900d, "ld", GBUC_OP_LDR, 1, 2 },  /* ld Rd,X+    (0x9x0D) */
	{ 0xfe0f, 0x900e, "ld", GBUC_OP_LDR, 1, 2 },  /* ld Rd,-X    (0x9x0E) */
	{ 0xfe0f, 0x900f, "pop", GBUC_OP_POP, 1, 2 },  /* families.txt */
	{ 0xfe0f, 0x900f, "pop", GBUC_OP_POP, 1, 2 },  /* POP Rd, Rd 16..31 */
	{ 0xfe0f, 0x9200, "sts", GBUC_OP_STS, 2, 2 },  /* families.txt */
	{ 0xfe0f, 0x9201, "st", GBUC_OP_STR, 1, 2 },  /* st Z+,Rr    (0x9x01) */
	{ 0xfe0f, 0x9202, "st", GBUC_OP_STR, 1, 2 },  /* st -Z,Rr    (0x9x02) */
	{ 0xfe0f, 0x9204, "xch", GBUC_OP_ILLEGAL, 1, 1 },  /* families.txt */
	{ 0xfe0f, 0x9205, "las", GBUC_OP_ILLEGAL, 1, 1 },  /* families.txt */
	{ 0xfe0f, 0x9206, "lac", GBUC_OP_ILLEGAL, 1, 1 },  /* families.txt */
	{ 0xfe0f, 0x9207, "lat", GBUC_OP_ILLEGAL, 1, 1 },  /* families.txt */
	{ 0xfe0f, 0x9209, "st", GBUC_OP_STR, 1, 2 },  /* st Y+,Rr    (0x9x09) */
	{ 0xfe0f, 0x920a, "st", GBUC_OP_STR, 1, 2 },  /* st -Y,Rr    (0x9x0A) */
	{ 0xfe0f, 0x920c, "st", GBUC_OP_STR, 1, 2 },  /* st X,Rr     (0x9x0C) */
	{ 0xfe0f, 0x920d, "st", GBUC_OP_STR, 1, 2 },  /* st X+,Rr    (0x9x0D) */
	{ 0xfe0f, 0x920e, "st", GBUC_OP_STR, 1, 2 },  /* st -X,Rr    (0x9x0E) */
	{ 0xfe0f, 0x920f, "push", GBUC_OP_PUSH, 1, 2 },  /* families.txt */
	{ 0xfe0f, 0x920f, "push", GBUC_OP_PUSH, 1, 2 },  /* PUSH Rd, Rd 16..31 */
	{ 0xfe0f, 0x9400, "com", GBUC_OP_COM, 1, 1 },  /* families.txt */
	{ 0xfe0f, 0x9401, "neg", GBUC_OP_NEG, 1, 1 },  /* families.txt */
	{ 0xfe0f, 0x9402, "swap", GBUC_OP_SWAP, 1, 1 },  /* families.txt */
	{ 0xfe0f, 0x9403, "inc", GBUC_OP_INC, 1, 1 },  /* families.txt */
	{ 0xfe0f, 0x9405, "asr", GBUC_OP_ASR, 1, 1 },  /* families.txt */
	{ 0xfe0f, 0x9406, "lsr", GBUC_OP_LSR, 1, 1 },  /* families.txt */
	{ 0xfe0f, 0x9407, "ror", GBUC_OP_ROR, 1, 1 },  /* families.txt */
	{ 0xfe0f, 0x940a, "dec", GBUC_OP_DEC, 1, 1 },  /* families.txt */
	{ 0xfe0f, 0x940c, "jmp", GBUC_OP_JMP, 2, 3 },  /* families.txt */
	{ 0xfe0f, 0x940d, "jmp", GBUC_OP_JMP, 2, 3 },  /* jmp with k bit 16 (nibble D) */
	{ 0xfe0f, 0x940e, "call", GBUC_OP_CALL, 2, 4 },  /* families.txt */
	{ 0xfe0f, 0x940f, "call", GBUC_OP_CALL, 2, 4 },  /* call with k bit 16 (nibble F) */
	{ 0xff88, 0x0300, "mulsu", GBUC_OP_MULSU, 1, 2 },  /* families.txt */
	{ 0xff88, 0x0308, "fmul", GBUC_OP_ILLEGAL, 1, 1 },  /* families.txt */
	{ 0xff88, 0x0380, "fmuls", GBUC_OP_ILLEGAL, 1, 1 },  /* families.txt */
	{ 0xff88, 0x0388, "fmulsu", GBUC_OP_ILLEGAL, 1, 1 },  /* families.txt */
	{ 0xfe0e, 0x9408, "word94b", GBUC_OP_ILLEGAL, 1, 1 },  /* 0x94x8/9 (and 0x95-97) beyond the exact rows */
	{ 0xfc0f, 0x9003, "word3", GBUC_OP_ILLEGAL, 1, 1 },  /* 0x9xx3 is not an ATmega328P instruction */
	{ 0xfc0f, 0x9008, "word8", GBUC_OP_ILLEGAL, 1, 1 },  /* 0x9xx8 ditto */
	{ 0xfc0f, 0x900b, "wordB", GBUC_OP_ILLEGAL, 1, 1 },  /* 0x9xxB ditto */
	{ 0xfc0f, 0x9203, "word3s", GBUC_OP_ILLEGAL, 1, 1 },  /* 0x9xx3 st-side */
	{ 0xfc0f, 0x9208, "word8s", GBUC_OP_ILLEGAL, 1, 1 },  /* 0x9xx8 st-side */
	{ 0xfc0f, 0x920b, "wordBs", GBUC_OP_ILLEGAL, 1, 1 },  /* 0x9xxB st-side */
	{ 0xfe0c, 0x9404, "word94", GBUC_OP_ILLEGAL, 1, 1 },  /* 0x94x4-x7 (and 0x95-97) decode nowhere */
	{ 0xfc07, 0xf000, "brcs", GBUC_OP_BRBS, 1, 2 },  /* families.txt */
	{ 0xfc07, 0xf001, "breq", GBUC_OP_BRBS, 1, 2 },  /* families.txt */
	{ 0xfc07, 0xf002, "brmi", GBUC_OP_BRBS, 1, 2 },  /* families.txt */
	{ 0xfc07, 0xf003, "brvs", GBUC_OP_BRBS, 1, 2 },  /* families.txt */
	{ 0xfc07, 0xf004, "brlt", GBUC_OP_BRBS, 1, 2 },  /* families.txt */
	{ 0xfc07, 0xf005, "brhs", GBUC_OP_BRBS, 1, 2 },  /* families.txt */
	{ 0xfc07, 0xf006, "brts", GBUC_OP_BRBS, 1, 2 },  /* families.txt */
	{ 0xfc07, 0xf007, "brie", GBUC_OP_BRBS, 1, 2 },  /* families.txt */
	{ 0xfc07, 0xf400, "brcc", GBUC_OP_BRBC, 1, 2 },  /* families.txt */
	{ 0xfc07, 0xf401, "brne", GBUC_OP_BRBC, 1, 2 },  /* families.txt */
	{ 0xfc07, 0xf402, "brpl", GBUC_OP_BRBC, 1, 2 },  /* families.txt */
	{ 0xfc07, 0xf403, "brvc", GBUC_OP_BRBC, 1, 2 },  /* families.txt */
	{ 0xfc07, 0xf404, "brge", GBUC_OP_BRBC, 1, 2 },  /* families.txt */
	{ 0xfc07, 0xf405, "brhc", GBUC_OP_BRBC, 1, 2 },  /* families.txt */
	{ 0xfc07, 0xf406, "brtc", GBUC_OP_BRBC, 1, 2 },  /* families.txt */
	{ 0xfc07, 0xf407, "brid", GBUC_OP_BRBC, 1, 2 },  /* families.txt */
	{ 0xff00, 0x0100, "movw", GBUC_OP_MOVW, 1, 1 },  /* families.txt */
	{ 0xff00, 0x0200, "muls", GBUC_OP_MULS, 1, 2 },  /* families.txt */
	{ 0xff00, 0x9600, "adiw", GBUC_OP_ADIW, 1, 2 },  /* families.txt */
	{ 0xff00, 0x9700, "sbiw", GBUC_OP_SBIW, 1, 2 },  /* families.txt */
	{ 0xff00, 0x9800, "cbi", GBUC_OP_CBI, 1, 1 },  /* families.txt */
	{ 0xff00, 0x9900, "sbic", GBUC_OP_SBIC, 1, 2 },  /* families.txt */
	{ 0xff00, 0x9a00, "sbi", GBUC_OP_SBI, 1, 1 },  /* families.txt */
	{ 0xff00, 0x9b00, "sbis", GBUC_OP_SBIS, 1, 2 },  /* families.txt */
	{ 0xfe08, 0xf800, "bld", GBUC_OP_BLD, 1, 1 },  /* families.txt */
	{ 0xfe08, 0xfa00, "bst", GBUC_OP_BST, 1, 1 },  /* families.txt */
	{ 0xfe08, 0xfc00, "sbrc", GBUC_OP_SBRC, 1, 2 },  /* families.txt */
	{ 0xfe08, 0xfe00, "sbrs", GBUC_OP_SBRS, 1, 1 },  /* families.txt */
	{ 0xfa02, 0x9000, "lpm", GBUC_OP_LPM, 1, 3 },  /* families.txt */
	{ 0xfc00, 0x0400, "cpc", GBUC_OP_CPC, 1, 1 },  /* families.txt */
	{ 0xfc00, 0x0800, "sbc", GBUC_OP_SBC, 1, 1 },  /* families.txt */
	{ 0xfc00, 0x0c00, "add", GBUC_OP_ADD, 1, 1 },  /* families.txt */
	{ 0xfc00, 0x1000, "cpse", GBUC_OP_CPSE, 1, 2 },  /* families.txt */
	{ 0xfc00, 0x1400, "cp", GBUC_OP_CP, 1, 1 },  /* families.txt */
	{ 0xfc00, 0x1800, "sub", GBUC_OP_SUB, 1, 1 },  /* families.txt */
	{ 0xfc00, 0x1c00, "adc", GBUC_OP_ADC, 1, 1 },  /* families.txt */
	{ 0xfc00, 0x2000, "and", GBUC_OP_AND, 1, 1 },  /* families.txt */
	{ 0xfc00, 0x2400, "eor", GBUC_OP_EOR, 1, 1 },  /* families.txt */
	{ 0xfc00, 0x2800, "or", GBUC_OP_OR, 1, 1 },  /* families.txt */
	{ 0xfc00, 0x2c00, "mov", GBUC_OP_MOV, 1, 1 },  /* families.txt */
	{ 0xfc00, 0x9c00, "mul", GBUC_OP_MUL, 1, 2 },  /* families.txt */
	{ 0xfa00, 0x9000, "elpm", GBUC_OP_ILLEGAL, 1, 3 },  /* families.txt */
	{ 0xee00, 0x8000, "ld", GBUC_OP_LDR, 1, 2 },  /* families.txt */
	{ 0xee00, 0x8200, "st", GBUC_OP_STR, 1, 2 },  /* families.txt */
	{ 0xf800, 0xb000, "in", GBUC_OP_IN, 1, 1 },  /* families.txt */
	{ 0xf800, 0xb800, "out", GBUC_OP_OUT, 1, 1 },  /* families.txt */
	{ 0xf000, 0x3000, "cpi", GBUC_OP_CPI, 1, 1 },  /* families.txt */
	{ 0xf000, 0x4000, "sbci", GBUC_OP_SBCI, 1, 1 },  /* families.txt */
	{ 0xf000, 0x5000, "subi", GBUC_OP_SUBI, 1, 1 },  /* families.txt */
	{ 0xf000, 0x6000, "ori", GBUC_OP_ORI, 1, 1 },  /* families.txt */
	{ 0xf000, 0x7000, "andi", GBUC_OP_ANDI, 1, 1 },  /* families.txt */
	{ 0xf000, 0xc000, "rjmp", GBUC_OP_RJMP, 1, 2 },  /* families.txt */
	{ 0xf000, 0xd000, "rcall", GBUC_OP_RCALL, 1, 3 },  /* families.txt */
	{ 0xf000, 0xe000, "ldi", GBUC_OP_LDI, 1, 1 },  /* families.txt */
	{ 0xd200, 0x8000, "ldd", GBUC_OP_LDR, 1, 2 },  /* families.txt */
	{ 0xd200, 0x8200, "std", GBUC_OP_STR, 1, 2 },  /* families.txt */
};

/* binutils ".word": executable-looking words no family row explains, i.e. the
 * ATmega328P has no instruction there (handoff §4, plan.md §4). Sorted,
 * non-overlapping ranges; gbuc_cpu_init() binary-searches them and marks the
 * words GBUC_OP_ILLEGAL, size 1. 1279 words in 129 ranges.
 *
 * The families.txt ".word" count is 1554; 275 of those words are claimed by
 * engine rows on purpose (plan.md §6.2): the LDS16/STS16 0x9000..0x900F /
 * 0x9200..0x920F halves (24 words, the 2-word LDS/STS forms the 328P has),
 * the canonical X/stack nibble-C/D forms for Rd >= 16 (0x910C..0x910F,
 * 0x930C..0x930F etc., 92 words) and the q>=64 halves binutils leaves
 * undecoded. Every one of them is a documented engine decision, and the
 * table_scan.py census prints the exact set, so nothing here is silent.
 */

/* sorted, non-overlapping; binary searched at table-build time */
#define GBUC_WORD_RANGES 129   /* generated rows below (tools/enc/table_apply.py) */
struct gbuc_word_range {
	uint16_t lo, hi;
};

static const struct gbuc_word_range gbuc_word_ranges[GBUC_WORD_RANGES] = {
	{ 0x0001, 0x00ff },
	{ 0xf808, 0xf80f },
	{ 0xf818, 0xf81f },
	{ 0xf828, 0xf82f },
	{ 0xf838, 0xf83f },
	{ 0xf848, 0xf84f },
	{ 0xf858, 0xf85f },
	{ 0xf868, 0xf86f },
	{ 0xf878, 0xf87f },
	{ 0xf888, 0xf88f },
	{ 0xf898, 0xf89f },
	{ 0xf8a8, 0xf8af },
	{ 0xf8b8, 0xf8bf },
	{ 0xf8c8, 0xf8cf },
	{ 0xf8d8, 0xf8df },
	{ 0xf8e8, 0xf8ef },
	{ 0xf8f8, 0xf8ff },
	{ 0xf908, 0xf90f },
	{ 0xf918, 0xf91f },
	{ 0xf928, 0xf92f },
	{ 0xf938, 0xf93f },
	{ 0xf948, 0xf94f },
	{ 0xf958, 0xf95f },
	{ 0xf968, 0xf96f },
	{ 0xf978, 0xf97f },
	{ 0xf988, 0xf98f },
	{ 0xf998, 0xf99f },
	{ 0xf9a8, 0xf9af },
	{ 0xf9b8, 0xf9bf },
	{ 0xf9c8, 0xf9cf },
	{ 0xf9d8, 0xf9df },
	{ 0xf9e8, 0xf9ef },
	{ 0xf9f8, 0xf9ff },
	{ 0xfa08, 0xfa0f },
	{ 0xfa18, 0xfa1f },
	{ 0xfa28, 0xfa2f },
	{ 0xfa38, 0xfa3f },
	{ 0xfa48, 0xfa4f },
	{ 0xfa58, 0xfa5f },
	{ 0xfa68, 0xfa6f },
	{ 0xfa78, 0xfa7f },
	{ 0xfa88, 0xfa8f },
	{ 0xfa98, 0xfa9f },
	{ 0xfaa8, 0xfaaf },
	{ 0xfab8, 0xfabf },
	{ 0xfac8, 0xfacf },
	{ 0xfad8, 0xfadf },
	{ 0xfae8, 0xfaef },
	{ 0xfaf8, 0xfaff },
	{ 0xfb08, 0xfb0f },
	{ 0xfb18, 0xfb1f },
	{ 0xfb28, 0xfb2f },
	{ 0xfb38, 0xfb3f },
	{ 0xfb48, 0xfb4f },
	{ 0xfb58, 0xfb5f },
	{ 0xfb68, 0xfb6f },
	{ 0xfb78, 0xfb7f },
	{ 0xfb88, 0xfb8f },
	{ 0xfb98, 0xfb9f },
	{ 0xfba8, 0xfbaf },
	{ 0xfbb8, 0xfbbf },
	{ 0xfbc8, 0xfbcf },
	{ 0xfbd8, 0xfbdf },
	{ 0xfbe8, 0xfbef },
	{ 0xfbf8, 0xfbff },
	{ 0xfc08, 0xfc0f },
	{ 0xfc18, 0xfc1f },
	{ 0xfc28, 0xfc2f },
	{ 0xfc38, 0xfc3f },
	{ 0xfc48, 0xfc4f },
	{ 0xfc58, 0xfc5f },
	{ 0xfc68, 0xfc6f },
	{ 0xfc78, 0xfc7f },
	{ 0xfc88, 0xfc8f },
	{ 0xfc98, 0xfc9f },
	{ 0xfca8, 0xfcaf },
	{ 0xfcb8, 0xfcbf },
	{ 0xfcc8, 0xfccf },
	{ 0xfcd8, 0xfcdf },
	{ 0xfce8, 0xfcef },
	{ 0xfcf8, 0xfcff },
	{ 0xfd08, 0xfd0f },
	{ 0xfd18, 0xfd1f },
	{ 0xfd28, 0xfd2f },
	{ 0xfd38, 0xfd3f },
	{ 0xfd48, 0xfd4f },
	{ 0xfd58, 0xfd5f },
	{ 0xfd68, 0xfd6f },
	{ 0xfd78, 0xfd7f },
	{ 0xfd88, 0xfd8f },
	{ 0xfd98, 0xfd9f },
	{ 0xfda8, 0xfdaf },
	{ 0xfdb8, 0xfdbf },
	{ 0xfdc8, 0xfdcf },
	{ 0xfdd8, 0xfddf },
	{ 0xfde8, 0xfdef },
	{ 0xfdf8, 0xfdff },
	{ 0xfe08, 0xfe0f },
	{ 0xfe18, 0xfe1f },
	{ 0xfe28, 0xfe2f },
	{ 0xfe38, 0xfe3f },
	{ 0xfe48, 0xfe4f },
	{ 0xfe58, 0xfe5f },
	{ 0xfe68, 0xfe6f },
	{ 0xfe78, 0xfe7f },
	{ 0xfe88, 0xfe8f },
	{ 0xfe98, 0xfe9f },
	{ 0xfea8, 0xfeaf },
	{ 0xfeb8, 0xfebf },
	{ 0xfec8, 0xfecf },
	{ 0xfed8, 0xfedf },
	{ 0xfee8, 0xfeef },
	{ 0xfef8, 0xfeff },
	{ 0xff08, 0xff0f },
	{ 0xff18, 0xff1f },
	{ 0xff28, 0xff2f },
	{ 0xff38, 0xff3f },
	{ 0xff48, 0xff4f },
	{ 0xff58, 0xff5f },
	{ 0xff68, 0xff6f },
	{ 0xff78, 0xff7f },
	{ 0xff88, 0xff8f },
	{ 0xff98, 0xff9f },
	{ 0xffa8, 0xffaf },
	{ 0xffb8, 0xffbf },
	{ 0xffc8, 0xffcf },
	{ 0xffd8, 0xffdf },
	{ 0xffe8, 0xffef },
	{ 0xfff8, 0xffff },
};

/* Decode tables, indexed by flash WORD address (not by opcode value):
 * gbuc_family_of[w] = row index, GBUC_NO_FAMILY for the ".word" set;
 * gbuc_decode[w] = row id (second words are plain data, see gbuc_cpu_init);
 * gbuc_size[w]/gbuc_cycles[w] = the row's cost for THIS word.
 * Built once at gbuc_cpu_init(); the step loop reads words, so word indexing
 * is the shape dispatch wants (plan.md §6.2). */
#define GBUC_NO_FAMILY 0xFFu
#define GBUC_OP_SECOND 0xFFu   /* legacy marker; no longer written anywhere */

static uint8_t gbuc_family_of[0x10000];
static uint8_t gbuc_decode[0x10000];
static uint8_t gbuc_size[0x10000];
static uint8_t gbuc_cycles[0x10000];
static int gbuc_built;

/* ---- plan2-port §3 P0.5: the golden-legality map (handoff §4 axis) ----------
 *
 * PROVENANCE, measured 2026-11-24 (progress.txt): the upstream set is the
 * comment-stripped census of vendor/simbuino/src/Simbuino.Emulator/AtmelProcessor.cs
 * (strip block + line comments, then grep NotImplementedException) = **14 live
 * throws**, at lines 405 594 600 606 612 618 624 644 650 715 721 727 1271 1277.
 * The two entries the raw grep also reports — 841 and 1382 — are INSIDE
 * commented-out blocks (the `OpCode_LDS16` / `OpCode_STS16` stubs for the
 * ATmega103 16-bit displacement forms, 1010 KKKK dddd KKKK): upstream implements
 * `lds` (828-834) and `sts` (1367-1376), i.e. the 2-word 328P forms the corpus
 * uses heavily. HANDOFF-M1b §2's "we implement LDS16/STS16 where upstream throws"
 * is therefore about the 16-bit displacement forms only, which this part
 * (and we) do not have.
 *
 * Everything upstream's opcode map has no handler for (FMULSU, the `.word` tail,
 * the q>=64 halves, ...) crashes at AtmelProcessor.cs:138 `OpCodeMap[opCode]`,
 * so it is on the golden crash side as well: our ILLEGAL set is already a
 * superset of that part, which is why the map below lists only the DELTA
 * (throw rows that are legal in the 328P model, plus XCH, the one row where
 * upstream has a body and the 328P has no instruction).
 *
 * 0 = unchanged, 1 = becomes the golden crash path (halt, tag golden-throw),
 * 2 = becomes executable with upstream's body. Matched by exact (mask, pattern).
 *
 * The whole map is compiled out at GBUC_LEGALITY_GOLDEN=0, so the shipped build
 * carries none of it.
 */
#if GBUC_LEGALITY_GOLDEN
struct gbuc_golden_row {
	uint16_t mask, pattern;
	uint8_t act;
};

static const struct gbuc_golden_row gbuc_golden_rows[] = {
	{ 0xffff, 0x9419, 1 },  /* eijmp  — AtmelProcessor.cs:606 */
	{ 0xffff, 0x9519, 1 },  /* eicall — :600 */
	{ 0xffff, 0x9598, 1 },  /* break  — :405 */
	{ 0xffff, 0x95d8, 1 },  /* elpm1 (plain R0) — :612 */
	{ 0xffff, 0x95f8, 1 },  /* spm Z+ — :1277 ("1001 0101 111x 1000" covers it) */
	{ 0xffef, 0x95e8, 1 },  /* spm    — :1277 (328P-true: accepted, plan.md §6.2) */
	{ 0xffff, 0x9588, 1 },  /* sleep  — :1271 (328P-true: NOP, plan.md §6.2) */
	{ 0xff0f, 0x940b, 1 },  /* des    — :594 */
	{ 0xff0e, 0x9006, 1 },  /* elpm2 Rd,Z   — :618 */
	{ 0xff0e, 0x9007, 1 },  /* elpm3 Rd,Z+  — :624 */
	{ 0xff88, 0x0308, 1 },  /* fmul   — :644 */
	{ 0xff88, 0x0380, 1 },  /* fmuls  — :650 */
	{ 0xfe0f, 0x9205, 1 },  /* las    — :721 */
	{ 0xfe0f, 0x9206, 1 },  /* lac    — :715 */
	{ 0xfe0f, 0x9207, 1 },  /* lat    — :727 */
	{ 0xfe0f, 0x9204, 2 },  /* xch — upstream HAS a body (:1460-1468); 328P has no XCH */
};

#define GBUC_GOLDEN_ROWS ((unsigned)(sizeof(gbuc_golden_rows) / sizeof(gbuc_golden_rows[0])))

static uint8_t gbuc_fam_golden[GBUC_FAM_ROWS];   /* 1: an ILLEGAL hit here is golden-throw */

static int gbuc_golden_row_action(unsigned f)
{
	for (unsigned i = 0; i < GBUC_GOLDEN_ROWS; i++)
		if (gbuc_families[f].mask == gbuc_golden_rows[i].mask &&
		    gbuc_families[f].pattern == gbuc_golden_rows[i].pattern)
			return gbuc_golden_rows[i].act;
	return 0;
}
#endif /* GBUC_LEGALITY_GOLDEN */

/* Tag of an ILLEGAL hit: 1 = "golden-throw" (upstream's crash path),
 * 0 = "illegal" (the 328P-true halt). The tag is only non-zero in a
 * GBUC_LEGALITY_GOLDEN=1 build, so the shipped build pays nothing. */
static uint8_t gbuc_illegal_is_golden(uint16_t w)
{
#if GBUC_LEGALITY_GOLDEN
	if (gbuc_family_of[w] == GBUC_NO_FAMILY)
		return 1u;   /* no handler in upstream's map => OpCodeMap[] throws */
	return gbuc_fam_golden[gbuc_family_of[w]];
#else
	(void)w;
	return 0u;
#endif
}

/* GBUC_EXEC_CENSUS: per-family execution / illegal-path counters. Off in the
 * shipped build (one array store per step is not free on tg5040, plan.md §10.2).
 * GBUC_NO_FAMILY maps to the extra slot [GBUC_FAM_ROWS] = the binutils ".word" set. */
#define GBUC_CENSUS_ROWS (GBUC_FAM_ROWS + 1u)
#define CENSUS_IDX(f)    ((uint8_t)((f) == GBUC_NO_FAMILY ? GBUC_FAM_ROWS : (f)))

#if GBUC_EXEC_CENSUS
static uint64_t gbuc_exec_census[GBUC_CENSUS_ROWS];
static uint64_t gbuc_illegal_census[GBUC_CENSUS_ROWS];
#endif

static void gbuc_census_exec(uint16_t w)
{
#if GBUC_EXEC_CENSUS
	gbuc_exec_census[CENSUS_IDX(gbuc_family_of[w])]++;
#else
	(void)w;
#endif
}

static void gbuc_census_illegal(uint16_t w)
{
#if GBUC_EXEC_CENSUS
	gbuc_illegal_census[CENSUS_IDX(gbuc_family_of[w])]++;
#else
	(void)w;
#endif
}


static int gbuc_popcount16(uint16_t v)
{
	int n = 0;
	for (int b = 0; b < 16; b++)
		n += (v >> b) & 1;
	return n;
}

/* word -> family row index, first match wins (handoff §8.1) */
static unsigned gbuc_family_find(uint16_t w)
{
	for (unsigned f = 0; f < GBUC_FAM_ROWS; f++)
		if ((w & gbuc_families[f].mask) == gbuc_families[f].pattern)
			return f;
	return GBUC_NO_FAMILY;
}

/* binary search over the sorted ".word" ranges */
static int gbuc_is_word_range(uint16_t w)
{
	unsigned lo = 0, hi = GBUC_WORD_RANGES;
	while (lo < hi) {
		unsigned mid = (lo + hi) / 2;
		if (w < gbuc_word_ranges[mid].lo)
			hi = mid;
		else if (w > gbuc_word_ranges[mid].hi)
			lo = mid + 1;
		else
			return 1;
	}
	return 0;
}

void gbuc_cpu_init(void)
{
	unsigned covered = 0;

	/* table-time assertions: popcount order, and tie order within a popcount
	 * group (mask descending, pattern ascending). A row in the wrong place
	 * stops the core at startup with a clear message (handoff §8.1). */
	for (unsigned f = 1; f < GBUC_FAM_ROWS; f++) {
		int pc0 = gbuc_popcount16(gbuc_families[f - 1].mask);
		int pc1 = gbuc_popcount16(gbuc_families[f].mask);
		if (pc1 > pc0) {
			fprintf(stderr, "gbuc: cpu table: family rows out of "
				"mask-popcount order at row %u (%s, %d < %d)\n",
				f, gbuc_families[f].mnemonic, pc0, pc1);
			exit(1);
		}
		if (pc1 == pc0) {
			if (gbuc_families[f].mask > gbuc_families[f - 1].mask) {
				fprintf(stderr, "gbuc: cpu table: tie order broken "
					"(mask) at row %u (%s)\n", f, gbuc_families[f].mnemonic);
				exit(1);
			}
			if (gbuc_families[f].mask == gbuc_families[f - 1].mask &&
			    gbuc_families[f].pattern < gbuc_families[f - 1].pattern) {
				fprintf(stderr, "gbuc: cpu table: tie order broken "
					"(pattern) at row %u (%s)\n", f, gbuc_families[f].mnemonic);
				exit(1);
			}
		}
	}

	for (unsigned w = 0; w < 0x10000; w++) {
		unsigned f = gbuc_family_find((uint16_t)w);
		uint8_t id = (f == GBUC_NO_FAMILY) ? (uint8_t)GBUC_OP_ILLEGAL
		                                   : gbuc_families[f].id;
		uint8_t sz = (f == GBUC_NO_FAMILY) ? 1 : gbuc_families[f].size_words;
		uint8_t cy = (f == GBUC_NO_FAMILY) ? 1 : gbuc_families[f].cycles;
		if (gbuc_is_word_range((uint16_t)w)) {
			id = (uint8_t)GBUC_OP_ILLEGAL;   /* binutils ".word" wins over a
			                                  * family mask: the mask is
			                                  * binutils' sloppiness, the
			                                  * non-decode is the fact */
			sz = 1;
			cy = 1;
			f = GBUC_NO_FAMILY;
		}
#if GBUC_LEGALITY_GOLDEN
		/* plan2-port §3 P0.5: upstream's legality, one build flag. Only the
		 * DELTA is applied (the map above), so every word upstream cannot run
		 * is ILLEGAL here and XCH gets its upstream body. */
		if (f != GBUC_NO_FAMILY) {
			int act = gbuc_golden_row_action(f);
			if (act == 1)
				id = (uint8_t)GBUC_OP_ILLEGAL;
			else if (act == 2 && id == (uint8_t)GBUC_OP_ILLEGAL)
				id = GBUC_OP_XCH;
		}
#endif
		gbuc_family_of[w] = (uint8_t)f;
		gbuc_decode[w] = id;
		gbuc_size[w] = sz;
		gbuc_cycles[w] = cy;
		if (id != GBUC_OP_ILLEGAL)
			covered++;
	}

#if GBUC_LEGALITY_GOLDEN
	for (unsigned f = 0; f < GBUC_FAM_ROWS; f++)
		gbuc_fam_golden[f] = (uint8_t)(gbuc_golden_row_action(f) == 1);
	LOGI("cpu legality: GBUC_LEGALITY_GOLDEN=1 (upstream set) — %u family rows "
	     "mapped to the golden crash path, XCH executes upstream's body",
	     (unsigned)GBUC_GOLDEN_ROWS - 1u);
#else
	LOGI("cpu legality: GBUC_LEGALITY_GOLDEN=0 (ATmega328P-true, handoff §4)");
#endif

	/* NOTE: there is no "second word" marking. decode[] is indexed by WORD
	 * VALUE, and a 2-word instruction's second word can be ANY value (it is
	 * data: a 16-bit address, a page number). Marking value w+1 for every
	 * size-2 word w corrupts unrelated legal opcodes - measured before the
	 * removal: it marked 0x9001 (ld r0,Z+), 0x9540 (com r20) and 300+ other
	 * legal words SECOND, because e.g. the CALL family's 0x940F-row values
	 * are w = 0x940F | (bits 8..4), so w+1 lands on arbitrary opcodes. The
	 * handlers read the second word with gbuc_peek_word() instead, and the
	 * step loop's fetch-advance (size 2) keeps PC consistent. */

	gbuc_built = 1;
	LOGI("cpu table: %u words decoded, %u illegal/.word, %u ranges",
		covered, (unsigned)(0x10000u - covered), (unsigned)GBUC_WORD_RANGES);
}

/* host verification accessors (handoff §8.1: the table is inspectable;
 * dispatch never calls these) */
int gbuc_cpu_table_get(uint16_t w, uint8_t *id, uint8_t *size, uint8_t *cycles)
{
	if (!gbuc_built)
		return 0;
	*id = gbuc_decode[w];
	*size = gbuc_size[w];
	*cycles = gbuc_cycles[w];
	return 1;
}

const char *gbuc_cpu_table_mnemonic(uint16_t w)
{
	if (!gbuc_built)
		return "<unbuilt>";
	if (gbuc_family_of[w] == GBUC_NO_FAMILY)
		return ".word";
	return gbuc_families[gbuc_family_of[w]].mnemonic;
}

/* ---- plan2-port §3 P0.5: legality + census accessors (tests/probes only) ---- */
int gbuc_cpu_legality_golden(void)
{
	return GBUC_LEGALITY_GOLDEN;
}

int gbuc_cpu_family_rows(void)
{
	return GBUC_FAM_ROWS;
}

int gbuc_cpu_family_of(uint16_t w)
{
	return gbuc_built ? (int)gbuc_family_of[w] : (int)GBUC_NO_FAMILY;
}

int gbuc_cpu_family_info(unsigned f, uint16_t *mask, uint16_t *pattern,
                         const char **mnemonic, uint8_t *declared_id)
{
	if (f >= GBUC_FAM_ROWS)
		return 0;
	if (mask)
		*mask = gbuc_families[f].mask;
	if (pattern)
		*pattern = gbuc_families[f].pattern;
	if (mnemonic)
		*mnemonic = gbuc_families[f].mnemonic;
	if (declared_id)
		*declared_id = gbuc_families[f].id;
	return 1;
}

uint64_t gbuc_cpu_exec_census(unsigned f)
{
#if GBUC_EXEC_CENSUS
	return (f < GBUC_CENSUS_ROWS) ? gbuc_exec_census[f] : 0u;
#else
	(void)f;
	return 0u;
#endif
}

uint64_t gbuc_cpu_illegal_census(unsigned f)
{
#if GBUC_EXEC_CENSUS
	return (f < GBUC_CENSUS_ROWS) ? gbuc_illegal_census[f] : 0u;
#else
	(void)f;
	return 0u;
#endif
}

void gbuc_cpu_census_reset(void)
{
#if GBUC_EXEC_CENSUS
	for (unsigned f = 0; f < GBUC_CENSUS_ROWS; f++) {
		gbuc_exec_census[f] = 0u;
		gbuc_illegal_census[f] = 0u;
	}
#endif
}

/* ===================================================================== */
/* T8 dispatch — handler bodies arrive at T10 (data/ALU/flags) and T11   */
/* (branches/stack/pointers/LPM). Each handler returns the cycles it     */
/* consumed, charging upstream's own numbers (handoff §2), and sets      */
/* *mod_pc when it wrote PC itself (the fetch-advance convention).       */
/* ===================================================================== */

/* ===================================================================== */
/* T10 - handler group 1: data, ALU, flags, bit/I/O, IN/OUT, LDS/STS,    */
/* stack, plain pointer LD/ST (handoff §8.3, plan.md §2 cycle table)      */
/* ===================================================================== */

/* Field extraction, datasheet section 29.1.1 ordering. Canonical X/stack forms
 * carry Rd >= 16 (handoff §8.3 "the Rd/Rr >= 16 rule"); the 0x9400-block forms
 * use the same rule as the family census (tools/enc/families.txt mask=fe0f). */
#define R_D(w)   ((uint8_t)(((w) >> 4) & 0x1Fu))
#define R_DHI(w) ((uint8_t)(16u + (((w) >> 4) & 0x0Fu)))
#define R_DLO(w) ((uint8_t)((w) & 0x0Fu))
/* Two-register ALU/CPSE/MUL Rr: bit 9 is Rr's high bit (datasheet §29.1.1
 * "00rd dddd rrrr" layouts), NOT bit 8 - bit 8 is Rd's high bit; and bit 9
 * reaches the nibble position via >>5 (upstream: "(opcode >> 5) & 0x10"), not
 * >>9, which would test the bit against mask 0x10 after it moved to bit 0 and
 * always yield 0 (measured: "adc r20,r21" read r5). The store-side families
 * (STS/OUT/PUSH/pointer ST) keep Rr/Rd in bits 8..4, i.e. plain R_D(w). */
#define R_R(w)   ((uint8_t)((((w) >> 5) & 0x10u) | ((w) & 0x0Fu)))
#define R_RHI(w) ((uint8_t)(16u + ((w) & 0x0Fu)))
#define IMM8(w)  ((uint8_t)((((w) >> 4) & 0xF0u) | ((w) & 0x0Fu)))
/* LDD/STD q, split over three bit groups (upstream OpCode_LD_Z and the
 * binutils round-trip agree: "ldd r20,Y+16"=0x8948 -> q=16,
 * "ldd r20,Y+33"=0xA149 -> q=33, "ldd r20,Z+5"=0x8145 -> q=5). */
#define Q7(w)    ((uint8_t)((((w) >> 8) & 0x20u) | (((w) >> 7) & 0x18u) | \
                            ((w) & 0x07u)))
/* 7-bit and 8-bit signed branch offsets (plan.md §2 RJMP/BRBS k). K7 is the
 * 7-bit two's-complement field (w>>3)&0x7F, sign bit 0x40: value = x - 0x80
 * when x & 0x40, i.e. x - 2*(x & 0x40) in pure arithmetic. */
#define K7(w)    ((int)(((w) >> 3) & 0x7Fu) - 2 * (int)(((w) >> 3) & 0x40u))
#define K8(w)    ((int)(signed char)(uint8_t)((w) & 0xFFu))
/* RJMP/RCALL carry a 12-bit signed displacement: the opcode is 1100 kkkk kkkk
 * kkkk, so k = bits 11..0 sign-extended, ±2048 words (AVR Instruction Set Manual
 * "RJMP - Relative Jump", and avr-objdump on the corpus: blocks.hex word 0x1307
 * = 0xC2BD is "rjmp .+1402" = +695 words, which the 8-bit cut read as -67 words
 * and landed in the .data at word 0x12C5, tests/board_test.c stage 5, T15). */
#define K12(w)   ((int)((w) & 0xFFFu) - 2 * (int)((w) & 0x800u))
/* IN/OUT 6-bit I/O address and SBI/CBI/SBIC/SBIS 5-bit port address. Derived
 * from binutils over the full operand range (all 64 IN/OUT addresses and all
 * 32 ports assemble and disassemble back with zero mismatches):
 *     A = ((w >> 5) & 0x30) | (w & 0x0F)      P = (w >> 3) & 0x1F
 * handoff §8.3's printed formula ((w>>6)&0x30 | w&0xF) mismatches 48 of 64
 * addresses, i.e. it is wrong; the handoff's own worked example (in r24,0x24
 * must read io[0x44]) only closes with the formula above, so the engine uses
 * the empirical one and the divergence is recorded in the ledger + commit.
 * Both then go through the +0x20 data-address alias (plan.md §6.2, OD-14). */
#define A6(w)      ((uint8_t)((((w) >> 5) & 0x30u) | ((w) & 0x0Fu)))
#define A5_P(w)    ((uint8_t)(((w) >> 3) & 0x1Fu))

/* Flag write-back. FlagsRegister.cs (translated): every flag is stored
 * independently and set_S() recomputes S = N ^ V on every change, so a handler
 * that assigns C,Z,N,V,H recomputes S and leaves T and I untouched.
 * Argument convention: -1 = leave the current value, 0 = CLEAR,
 * anything > 0 = set. (A plain >0-only test would turn every explicit
 * "clear" into a keep - measured: ADC 0+0xF+1 kept a stale C.) */
static int gbuc_flagarg(int arg, int old)
{
	if (arg < 0)
		return old ? 1 : 0;
	return arg ? 1 : 0;
}

static void gbuc_flags(struct gbuc_ctx *ctx, int c, int z, int n, int v,
                       int h, int t)
{
	uint8_t old = ctx->sreg;
	int nc = gbuc_flagarg(c, old & GBUC_FLAG_C);
	int nz = gbuc_flagarg(z, old & GBUC_FLAG_Z);
	int nn = gbuc_flagarg(n, old & GBUC_FLAG_N);
	int nv = gbuc_flagarg(v, old & GBUC_FLAG_V);
	int nh = gbuc_flagarg(h, old & GBUC_FLAG_H);
	int nt = gbuc_flagarg(t, old & GBUC_FLAG_T);

	/* gbuc_sreg_set() (not a direct ctx->sreg store): it keeps the data-space
	 * io[GBUC_SREG] mirror in sync (plan.md §6.2, measured: a direct store
	 * left io[0x5F] stale while SREG moved). S is written as N ^ V; I and T
	 * survive unless a handler touched T explicitly. */
	gbuc_sreg_set(ctx, (uint8_t)((nc ? GBUC_FLAG_C : 0) |
	    (nz ? GBUC_FLAG_Z : 0) | (nn ? GBUC_FLAG_N : 0) |
	    (nv ? GBUC_FLAG_V : 0) | (nh ? GBUC_FLAG_H : 0) |
	    (nt ? GBUC_FLAG_T : 0) | ((nn ^ nv) ? GBUC_FLAG_S : 0) |
	    (old & GBUC_FLAG_I)));
}

/* Flag formulas per group, transliterated from the upstream Simbuino opcode
 * handlers (the golden reference for this port) and equal to the datasheet
 * §29.8.1 summary. Carry/borrow terms use the arithmetic borrow identity
 * (borrow out of bit 3 = (a&0xF) < (b&0xF)+c), overflow uses the
 * two-term datasheet form reduced to (a⊕r)&(b⊕r) for adds and
 * (a⊕b)&(a⊕r) for subs - the (a⊕b⊕r) shortcut is WRONG for adds
 * (0xFF+0x01 would report V=1). _z is the final Z to write: the carry
 * family (SBC/CPC/SBCI) merges Z with its old value (upstream:
 * "Z = (R == 0) ? old_Z : 0"). */
/* r is the FULL unmasked sum (9-bit): C = carry-out = (r >> 8) & 1, the
 * flag formulas use (uint8_t)r, and cin feeds the half-carry term only.
 * (Passing cin as the C flag measured wrong: "adc 0+0xF+1" reported C=1.) */
#define ARITH_FLAGS(r, x, y, cin)                                        \
	do {                                                               \
		int _r = (r), _a = (x), _b = (y), _ci = (cin);                  \
		gbuc_flags(ctx, (_r >> 8) & 1, (_r & 0xFFu) == 0,               \
		    (_r >> 7) & 1,                                              \
		    (((_a ^ _r) & (_b ^ _r)) >> 7) & 1,                         \
		    (((_a & 0xFu) + (_b & 0xFu) + _ci) >> 4) & 1, -1);          \
	} while (0)
#define SUB_FLAGS(r, a, b, bc, z)                                        \
	do {                                                               \
		int _r = (r), _a = (a), _b = (b), _bc = (bc);                   \
		gbuc_flags(ctx, (_a < _b + _bc) ? 1 : 0, (z),                   \
		    (_r >> 7) & 1, (((_a ^ _b) & (_a ^ _r)) >> 7) & 1,          \
		    (((_a & 0xFu) - ((_b & 0xFu) + _bc)) >> 4) & 1, -1);        \
	} while (0)
/* Old-Z merge for the carry family (upstream: "Z = (R == 0) ? Z : 0"). */
#define OLD_Z(ctx)   (((ctx)->sreg & GBUC_FLAG_Z) ? 1 : 0)
/* V = S ^ C for ASR/LSR/ROR (datasheet: "V = S ^ C"); gbuc_flags() computes
 * S = N ^ V from the V we write, so passing V = n ^ c lands exactly. */
#define SHIFT_FLAGS(r, c)                                                \
	do {                                                               \
		int _r = (r), _n = (_r >> 7) & 1;                               \
		gbuc_flags(ctx, (c), _r == 0, _n, _n ^ (c), -1, -1);            \
	} while (0)
#define NEG_FLAGS(r, a)                                                  \
	do {                                                               \
		int _r = (r), _a = (a);                                         \
		gbuc_flags(ctx, _a != 0, _r == 0, (_r >> 7) & 1, (_a == 0x80),   \
		    ((0 - (_a & 0xF)) >> 4) & 1, -1);                           \
	} while (0)
/* AND/OR/EOR/ANDI/ORI: C, H and T are UNAFFECTED (datasheet; upstream
 * touches only Z, N, V=0). */
#define LOGIC_FLAGS(r)                                                   \
	do {                                                               \
		int _r = (r);                                                    \
		gbuc_flags(ctx, -1, _r == 0, (_r >> 7) & 1, 0, -1, -1);        \
	} while (0)

/* 16-bit register pairs: ADIW/SBIW index 24 + 2*d, d = (w>>4)&3
 * (upstream OpCode_ADIW: "lo = 24 + (d << 1)"). */
#define PAIR_LO(w)   ((uint8_t)(24u + ((((w) >> 4) & 3u) << 1)))
/* ADIW/SBIW 6-bit K: low nibble + bits 7-6 as K5-K4 (upstream:
 * "K = (opcode & 0x0f) + ((opcode >> 2) & 0x30)"). */
#define K6(w)        ((uint8_t)(((w) & 0x0Fu) + (((w) >> 2) & 0x30u)))
static int gbuc_pair_get(struct gbuc_ctx *ctx, uint8_t lo)
{
	return (int)((GBUC_R(ctx, (uint8_t)((lo + 1u) & 0x1Fu)) << 8) |
	            GBUC_R(ctx, lo));
}
static void gbuc_pair_set(struct gbuc_ctx *ctx, uint8_t lo, int v)
{
	GBUC_R(ctx, lo) = (uint8_t)(v & 0xFFu);
	GBUC_R(ctx, (uint8_t)((lo + 1u) & 0x1Fu)) = (uint8_t)((v >> 8) & 0xFFu);
}

/* Stack: SP decrements before the write and after the read (upstream's
 * RAM[SP.Value--] and RAM[++SP.Value] idiom; 12-bit wrap, plan.md §6.2).
 * The pushed value is PC in WORD addresses, self-consistent with the
 * word-addressed PC: RET/RETI return to the interrupted word.
 *
 * SP IS A DATA ADDRESS (plan.md §2: SRAM is 0x100..0x8FF, SP resets to RAMEND =
 * 0x8FF, and SPL/SPH are the 12-bit SP's two halves). So a stack byte lives at
 * data address SP, exactly like upstream's flat RAM array indexed by SP.Value.
 * DO NOT add GBUC_SRAM_BASE here: ctx->sram[] is only the 2 KB SRAM, so the
 * first cut's "GBUC_SRAM_BASE + SP" mapped the stack 256 bytes above RAMEND and
 * gbuc_mem_read/write's 2 KB wrap (ctx.c) folded it into SRAM 0x100..0x1FF -
 * inside the games' .data. blocks.hex/a2k.hex survived because push/pop are
 * symmetric, so a round trip through the wrong bytes still returns; braverats
 * and sndfx (tests/board_test.c stage 5) read a global that aliased a
 * saved return address and returned into the .data, where the next word is a
 * .word 0x003A (T15, plan.md §10.1 hash note: frame hashes move with engine fixes). */
/* Stack-pointer convention (plan2 §F14 add.19): the datasheet words the SP as pointing to
 * the *least recently used* location, i.e. the NEXT FREE byte, so a PUSH writes at SP and
 * then decrements it, and a POP increments first and then reads at SP. The port's first cut
 * implemented the PUSH micro-op reading ("SP <- SP-1; (SP) <- Rd"), which makes SP the last
 * written byte - one byte above, in every SP read, than the datasheet wording. That single
 * byte decides where an app's frame pointer Y (= SP after `in r28,0x3d / in r29,0x3e`)
 * points: with SP = last written, an avr-gcc `std Y+1, r22` spill lands on the frame's saved
 * r29; with SP = next free it lands on the frame's reserved `push r1` slot, free by design.
 * Both readings are self-consistent (return addresses round-trip in either), so this axis is
 * measured, not assumed.
 *   GBUC_SP_NEXT_FREE = 1 (DEFAULT since 2026-11-27, owner's promotion, plan.md §12 OD-13): the
 *     next-free reading - the datasheet wording, golden's context, and the reading that makes
 *     101STARS draw (Display object at 0x04E4 = its .bss home, panel lit=1032 from frame 1;
 *     plan2 §F14 add.20).
 *   GBUC_SP_NEXT_FREE = 0: the port's first-cut layout (SP = the last written byte), which is
 *     what every frame hash in tests/golden/hashes.txt before 2026-11-27 was measured on. It
 *     places avr-gcc frame locals one slot low, so an app that spills through `std Y+1` in a
 *     5-push prologue overwrites its own saved r29 - the 101STARS blank panel (plan2 §F14).
 * Needs a wiped object tree on both sides: the flag is not in the .d files. */
#ifndef GBUC_SP_NEXT_FREE
#define GBUC_SP_NEXT_FREE 1
#endif

static void gbuc_push8(struct gbuc_ctx *ctx, uint8_t v)
{
#if GBUC_SP_NEXT_FREE
	gbuc_mem_write(ctx, (uint16_t)(ctx->sp & GBUC_SP_MASK), v);
	gbuc_sp_set(ctx, (ctx->sp - 1u) & GBUC_SP_MASK);
#else
	uint32_t sp = (ctx->sp - 1u) & GBUC_SP_MASK;
	gbuc_mem_write(ctx, (uint16_t)sp, v);
	gbuc_sp_set(ctx, sp);
#endif
}
static uint8_t gbuc_pop8(struct gbuc_ctx *ctx)
{
#if GBUC_SP_NEXT_FREE
	uint32_t sp = (ctx->sp + 1u) & GBUC_SP_MASK;
	uint8_t v = gbuc_mem_read(ctx, (uint16_t)sp);

	gbuc_sp_set(ctx, sp);
	return v;
#else
	uint8_t v = gbuc_mem_read(ctx, (uint16_t)(ctx->sp & GBUC_SP_MASK));
	gbuc_sp_set(ctx, (ctx->sp + 1u) & GBUC_SP_MASK);
	return v;
#endif
}

/* The PC frame (F14 candidate C-D).
 *
 * Default (GBUC_PC_PUSH3 unset): 2 bytes, high pushed first, so the return word
 * sits AT SP. This is the layout the port has always used and the corpus gates
 * are measured on it.
 *
 * GBUC_PC_PUSH3=1: the ATmega328P CALL/RCALL/ICALL/INT frame is THREE bytes --
 * PCL, then PCH, then a filler, so the return word ends up at SP+1..SP+2 and
 * the filler at SP (Instruction Set Reference, CALL/RCALL/ICALL "devices with a
 * 12-bit Stack Pointer"). Push depth is then 3 per live call frame: every
 * pointer the app saves above/below a return address lands 1 byte lower per
 * frame than in the 2-byte layout, which is exactly the depth-dependent drift
 * F14 measures (a saved frame pointer's high byte reads 0x00 where a shallow
 * frame read 0x04).
 *
 * The knob exists to MEASURE that axis (see doc/simulation-flaws.md F14), not to
 * select a product behaviour: with it on, blocks.hex and moumou.ino.hex HALT at
 * new addresses, so the corpus is not neutral about it.
 */
#if defined(GBUC_PC_PUSH3) && GBUC_PC_PUSH3
static void gbuc_push_pc(struct gbuc_ctx *ctx, uint16_t pcw)
{
	gbuc_push8(ctx, (uint8_t)(pcw & 0xFFu));   /* PCL first = highest address */
	gbuc_push8(ctx, (uint8_t)(pcw >> 8));
	gbuc_push8(ctx, 0u);                       /* filler ends at SP */
}
static uint16_t gbuc_pop_pc(struct gbuc_ctx *ctx)
{
	uint16_t lo = (uint16_t)gbuc_mem_read(ctx, (uint16_t)((ctx->sp + (GBUC_SP_NEXT_FREE ? 3u : 2u)) & GBUC_SP_MASK));
	uint16_t hi = (uint16_t)gbuc_mem_read(ctx, (uint16_t)((ctx->sp + (GBUC_SP_NEXT_FREE ? 2u : 1u)) & GBUC_SP_MASK));
	uint16_t pcw = (uint16_t)(lo | (hi << 8));

	gbuc_sp_set(ctx, (ctx->sp + 3u) & GBUC_SP_MASK);
	return pcw;
}
#else
static void gbuc_push_pc(struct gbuc_ctx *ctx, uint16_t pcw)
{
	gbuc_push8(ctx, (uint8_t)(pcw >> 8));
	gbuc_push8(ctx, (uint8_t)(pcw & 0xFFu));
}
static uint16_t gbuc_pop_pc(struct gbuc_ctx *ctx)
{
	uint8_t lo = gbuc_pop8(ctx);
	uint8_t hi = gbuc_pop8(ctx);

	return (uint16_t)((unsigned)lo | ((unsigned)hi << 8));
}
#endif

static int gbuc_peek_word(struct gbuc_ctx *ctx)
{
	return (int)ctx->flash[(ctx->pc + 1u) % GBUC_FLASH_WORDS];
}

/* Pointer pairs: 0 = X (R26:R27), 1 = Y (R28:R29), 2 = Z (R30:R31). */
#define GBUC_PTR_X 0u
#define GBUC_PTR_Y 1u
#define GBUC_PTR_Z 2u
#define PTR_GET(ctx, p)    gbuc_pair_get((ctx), (uint8_t)(26u + 2u * (p)))
#define PTR_SET(ctx, p, v) gbuc_pair_set((ctx), (uint8_t)(26u + 2u * (p)), (v))

/* Skip-one semantics (handoff §8.5): the skipped instruction is measured from
 * flash (its decode-table size), PC moves past it, and the skip cycle is
 * charged here. A .word skip target is the illegal path. */
static unsigned gbuc_skip_next(struct gbuc_ctx *ctx, int *mod_pc)
{
	uint16_t nw = ctx->flash[(ctx->pc + 1u) % GBUC_FLASH_WORDS];
	uint8_t nid = gbuc_decode[nw];
	unsigned sz;

	*mod_pc = 1;
	if (nid == GBUC_OP_ILLEGAL) {
		ctx->halted = 1;
		ctx->illegal_opcode = nw;
		ctx->illegal_count++;
		ctx->illegal_tag = gbuc_illegal_is_golden(nw);
		gbuc_census_illegal(nw);
		LOGW("opcode .word 0x%04x at PC=0x%04x+1 (skip target): %s, halting",
			nw, ctx->pc % GBUC_FLASH_WORDS,
			ctx->illegal_tag ? "golden-throw" : "illegal");
		return 1;
	}
	sz = gbuc_size[nw];
	ctx->pc = (uint32_t)((ctx->pc + 1u + sz) % GBUC_FLASH_WORDS);
	/* taken = 1 + size(next) cycles (datasheet: 2 for a one-word target,
	 * 3 for a two-word one; upstream's own OpCode_CPSE charges
	 * "1 + nextOpCodeSize" - its SBRC/SBRS/SBIC/SBIS charge a flat 2,
	 * which the port does NOT copy for two-word targets). */
	return 1u + sz;
}


/* The byte at program-memory byte address z (sim-flaws §F16). In range this is the flash array;
 * at z >= 0x8000 — past ATmega328P FLASHEND, while the LPM Z operand is 16 bits — the answer is
 * what ctx->lpm_overflash selects: 0 wraps mod 32 KB (the historical behaviour, the one the gate is
 * green with), 1 answers 0xFF (erased: what the golden engine answers after F13's twin fix), 2
 * answers 0x00 (hardware: a program-memory read above FLASHEND reads zero). Default 0 leaves the
 * shipped machine byte-identical. Measured reason for the knob: 101STARS computes Z = RAM pointer +
 * 0xBB9 (§F14 addendum 3/4) and with the pointer our chain ends up with, Z = 0xA108. */
static uint8_t gbuc_pm_byte(struct gbuc_ctx *ctx, uint16_t z)
{
	uint16_t word;

	if (z < GBUC_FLASH_BYTES) {
		word = ctx->flash[z >> 1];
		return (uint8_t)((z & 1u) ? (word >> 8) : word);
	}
	if (ctx->lpm_overflash == 2u)
		return 0u;
	if (ctx->lpm_overflash == 1u)
		return 0xFFu;
	word = ctx->flash[(z >> 1) % GBUC_FLASH_WORDS];
	return (uint8_t)((z & 1u) ? (word >> 8) : word);
}
/* One instruction of group 1. Returns the cycles consumed and sets *mod_pc
 * when it wrote PC itself; a negative return means "not group 1" (T11's
 * handlers and the loud stop live in gbuc_execute). */
static int gbuc_exec_data(struct gbuc_ctx *ctx, uint16_t w, uint8_t id,
                          int *mod_pc)
{
	int i;

	*mod_pc = 0;
	switch (id) {

	/* --- register data, no flags --- */
	case GBUC_OP_MOV:
		GBUC_R(ctx, R_D(w)) = GBUC_R(ctx, R_R(w));
		return 1;

	case GBUC_OP_MOVW:
		/* d = 2*((w>>4)&0xF), r = 2*(w&0xF); copies the 16-bit pair
		 * (upstream OpCode_MOVW). No flags. */
		{
			uint8_t d = (uint8_t)((((w) >> 4) & 0x0Fu) << 1);
			uint8_t s = (uint8_t)((w & 0x0Fu) << 1);

			GBUC_R(ctx, d) = GBUC_R(ctx, s);
			GBUC_R(ctx, (uint8_t)(d + 1u)) = GBUC_R(ctx, (uint8_t)(s + 1u));
		}
		return 1;
	case GBUC_OP_LDI:
		GBUC_R(ctx, R_DHI(w)) = IMM8(w);
		return 1;

	/* --- two-operand ALU. The 4th ARITH_FLAGS arg is the CARRY-IN (the
	 * half-carry formula adds it); the ADC site must pass the OLD C, not
	 * (i >> 8) - measured: "adc r20,r21" with 0+0xF+C=1 reported H=0. */
	case GBUC_OP_ADC:
		{
			uint8_t a = GBUC_R(ctx, R_D(w)), b = GBUC_R(ctx, R_R(w));
			int cin = (ctx->sreg & GBUC_FLAG_C) ? 1 : 0;

			i = a + b + cin;
			GBUC_R(ctx, R_D(w)) = (uint8_t)i;
			ARITH_FLAGS(i, a, b, cin);
		}
		return 1;
	case GBUC_OP_ADD:
		{
			uint8_t a = GBUC_R(ctx, R_D(w)), b = GBUC_R(ctx, R_R(w));

			i = a + b;
			GBUC_R(ctx, R_D(w)) = (uint8_t)i;
			ARITH_FLAGS(i, a, b, 0);
		}
		return 1;
	case GBUC_OP_SUB:
		{
			uint8_t a = GBUC_R(ctx, R_D(w)), b = GBUC_R(ctx, R_R(w));
			uint8_t r8 = (uint8_t)(a - b);
			GBUC_R(ctx, R_D(w)) = r8;
			SUB_FLAGS(r8, a, b, 0, r8 == 0);
		}
		return 1;
	case GBUC_OP_SBC:
		{
			uint8_t a = GBUC_R(ctx, R_D(w)), b = GBUC_R(ctx, R_R(w));
			int bc = (ctx->sreg & GBUC_FLAG_C) ? 1 : 0;
			uint8_t r8 = (uint8_t)(a - b - bc);
			GBUC_R(ctx, R_D(w)) = r8;
			SUB_FLAGS(r8, a, b, bc, (r8 == 0) ? OLD_Z(ctx) : 0);
		}
		return 1;
	case GBUC_OP_AND:
		GBUC_R(ctx, R_D(w)) &= GBUC_R(ctx, R_R(w));
		LOGIC_FLAGS(GBUC_R(ctx, R_D(w)));
		return 1;
	case GBUC_OP_ANDI:
		GBUC_R(ctx, R_DHI(w)) &= IMM8(w);
		LOGIC_FLAGS(GBUC_R(ctx, R_DHI(w)));
		return 1;
	case GBUC_OP_OR:
		GBUC_R(ctx, R_D(w)) |= GBUC_R(ctx, R_R(w));
		LOGIC_FLAGS(GBUC_R(ctx, R_D(w)));
		return 1;
	case GBUC_OP_ORI:
		GBUC_R(ctx, R_DHI(w)) |= IMM8(w);
		LOGIC_FLAGS(GBUC_R(ctx, R_DHI(w)));
		return 1;
	case GBUC_OP_EOR:
		GBUC_R(ctx, R_D(w)) ^= GBUC_R(ctx, R_R(w));
		LOGIC_FLAGS(GBUC_R(ctx, R_D(w)));
		return 1;
	case GBUC_OP_CP:
		{
			uint8_t a = GBUC_R(ctx, R_D(w)), b = GBUC_R(ctx, R_R(w));
			uint8_t r8 = (uint8_t)(a - b);
			SUB_FLAGS(r8, a, b, 0, r8 == 0);
		}
		return 1;
	case GBUC_OP_CPC:
		{
			uint8_t a = GBUC_R(ctx, R_D(w)), b = GBUC_R(ctx, R_R(w));
			int bc = (ctx->sreg & GBUC_FLAG_C) ? 1 : 0;
			uint8_t r8 = (uint8_t)(a - b - bc);
			SUB_FLAGS(r8, a, b, bc, (r8 == 0) ? OLD_Z(ctx) : 0);
		}
		return 1;
	case GBUC_OP_CPI:
		{
			uint8_t a = GBUC_R(ctx, R_DHI(w)), b = IMM8(w);
			uint8_t r8 = (uint8_t)(a - b);
			SUB_FLAGS(r8, a, b, 0, r8 == 0);
		}
		return 1;
	case GBUC_OP_SBCI:
		{
			uint8_t a = GBUC_R(ctx, R_DHI(w)), b = IMM8(w);
			int bc = (ctx->sreg & GBUC_FLAG_C) ? 1 : 0;
			uint8_t r8 = (uint8_t)(a - b - bc);
			GBUC_R(ctx, R_DHI(w)) = r8;
			SUB_FLAGS(r8, a, b, bc, (r8 == 0) ? OLD_Z(ctx) : 0);
		}
		return 1;
	case GBUC_OP_SUBI:
		{
			uint8_t a = GBUC_R(ctx, R_DHI(w)), b = IMM8(w);
			uint8_t r8 = (uint8_t)(a - b);
			GBUC_R(ctx, R_DHI(w)) = r8;
			SUB_FLAGS(r8, a, b, 0, r8 == 0);
		}
		return 1;

	/* --- multiply group: result in R1:R0, C = product bit 15, Z = product
	 * zero (upstream MUL/MULS/MULSU: "(result >> 15) & 1", "result == 0") --- */
	case GBUC_OP_MUL:
		i = (int)GBUC_R(ctx, R_D(w)) * (int)GBUC_R(ctx, R_R(w));
		goto mul_done;
	case GBUC_OP_MULS:
		i = (int)(signed char)GBUC_R(ctx, R_DHI(w)) * (int)(signed char)GBUC_R(ctx, R_RHI(w));
		goto mul_done;
	case GBUC_OP_MULSU:
		i = (int)(signed char)GBUC_R(ctx, R_DHI(w)) * (int)GBUC_R(ctx, R_RHI(w));
		goto mul_done;
mul_done:
		GBUC_R(ctx, 1) = (uint8_t)((i >> 8) & 0xFF);
		GBUC_R(ctx, 0) = (uint8_t)(i & 0xFF);
		/* C = bit 15 of the product, Z = product zero; H/V/N untouched
		 * (upstream OpCode_MUL/MULS/MULSU). */
		gbuc_flags(ctx, (i >> 15) & 1, i == 0, -1, -1, -1, -1);
		return 2;

	/* --- 16-bit immediate on R25:R24 .. R31:R30, 2 cycles. Flags per upstream
	 * OpCode_ADIW/OpCode_SBIW: N = R15, V = not(Rdh7)&R15 (ADIW) /
	 * Rdh7&not(R15) (SBIW), C = not(R15)&Rdh7 (ADIW) / R15&not(Rdh7) (SBIW),
	 * Z = 16-bit result zero; H untouched.
	 *
	 * ADIW's C is the carry OUT of bit 15 (rdh7 & !r15: the pair wraps iff the
	 * old bit 15 was 1 and the result's is 0, K <= 63) and SBIW's is the borrow
	 * (!rdh7 & r15). The first cut transposed the two: it passed SBIW's borrow
	 * formula for ADIW's C too, so `adiw r24, K` left C at the BORROW value.
	 * Measured (handoff-millis-corruption.md, 2026-12-18): the Arduino core's
	 * millis() ISR does the 32-bit increment `adiw r24, 2; adc r26, r1;
	 * adc r27, r1` on the m+=2 path; a stale/inverted C corrupts byte 2 of the
	 * guest's timer0_millis by +-0x10000 (the bare millisprobe jumped
	 * 32766 -> 98304 and 131070 -> 65536, one sample each, deterministic on the
	 * counter value). Golden agrees with the fix: AtmelProcessor.js ADIW sets
	 * `C = not_R15 & Rdh7`, SBIW `C = R15 & not_Rdh7`. */
	case GBUC_OP_ADIW: {
		uint8_t lo = PAIR_LO(w);
		int p = gbuc_pair_get(ctx, lo);
		int k = K6(w);
		int r = p + k;
		int rdh7 = (p >> 15) & 1, r15 = (r >> 15) & 1;

		gbuc_pair_set(ctx, lo, r);
		gbuc_flags(ctx, rdh7 & (r15 ^ 1), (r & 0xFFFF) == 0, r15,
		           (rdh7 ^ 1) & r15, -1, -1);
		return 2;
	}
	case GBUC_OP_SBIW: {
		uint8_t lo = PAIR_LO(w);
		int p = gbuc_pair_get(ctx, lo);
		int k = K6(w);
		int r = p - k;
		int rdh7 = (p >> 15) & 1, r15 = (r >> 15) & 1;

		gbuc_pair_set(ctx, lo, r);
		gbuc_flags(ctx, r15 & (rdh7 ^ 1), (r & 0xFFFF) == 0, r15,
		           rdh7 & (r15 ^ 1), -1, -1);
		return 2;
	}

	/* --- single-operand ALU --- */
	case GBUC_OP_COM:
		/* C = 1 always, V = 0, H/T untouched (upstream OpCode_COM). */
		GBUC_R(ctx, R_D(w)) = (uint8_t)~GBUC_R(ctx, R_D(w));
		gbuc_flags(ctx, 1, GBUC_R(ctx, R_D(w)) == 0,
		           (GBUC_R(ctx, R_D(w)) >> 7) & 1, 0, -1, -1);
		return 1;
	case GBUC_OP_NEG:
		i = GBUC_R(ctx, R_D(w));
		GBUC_R(ctx, R_D(w)) = (uint8_t)(0 - i);
		NEG_FLAGS((uint8_t)(0 - i), i);
		return 1;
	case GBUC_OP_INC: {
		/* V = (old == 0x7F), C/H untouched (upstream OpCode_INC). */
		uint8_t v = (uint8_t)(GBUC_R(ctx, R_D(w)) + 1u);

		GBUC_R(ctx, R_D(w)) = v;
		gbuc_flags(ctx, -1, v == 0, (v >> 7) & 1,
		           GBUC_R(ctx, R_D(w)) == 0x80u, -1, -1);
		return 1;
	}
	case GBUC_OP_DEC: {
		/* V = (old == 0x80), C/H untouched (upstream OpCode_DEC). */
		uint8_t old = GBUC_R(ctx, R_D(w));
		uint8_t v = (uint8_t)(old - 1u);

		GBUC_R(ctx, R_D(w)) = v;
		gbuc_flags(ctx, -1, v == 0, (v >> 7) & 1, old == 0x80u, -1, -1);
		return 1;
	}
	case GBUC_OP_ASR:
		i = GBUC_R(ctx, R_D(w));
		GBUC_R(ctx, R_D(w)) = (uint8_t)((i >> 1) | (i & 0x80));
		SHIFT_FLAGS(GBUC_R(ctx, R_D(w)), i & 1);
		return 1;
	case GBUC_OP_LSR:
		i = GBUC_R(ctx, R_D(w));
		GBUC_R(ctx, R_D(w)) = (uint8_t)(i >> 1);
		SHIFT_FLAGS(GBUC_R(ctx, R_D(w)), i & 1);
		return 1;
	case GBUC_OP_ROR:
		/* New C = old bit 0 (NOT the old C - upstream: "SREG.C = Rd & 1"). */
		i = GBUC_R(ctx, R_D(w));
		GBUC_R(ctx, R_D(w)) = (uint8_t)((i >> 1) |
		            ((ctx->sreg & GBUC_FLAG_C) ? 0x80 : 0));
		SHIFT_FLAGS(GBUC_R(ctx, R_D(w)), i & 1);
		return 1;
	case GBUC_OP_SWAP:
		i = GBUC_R(ctx, R_D(w));
		GBUC_R(ctx, R_D(w)) = (uint8_t)((i >> 4) | (i << 4));
		return 1;

	/* --- flag and bit ops --- */
	case GBUC_OP_BST:
		gbuc_sreg_flags(ctx, GBUC_FLAG_T, (GBUC_R(ctx, R_D(w)) >> (w & 7u)) & 1);
		return 1;
	case GBUC_OP_BLD:
		/* Rd bit b = T; T itself is untouched (upstream OpCode_BLD). */
		if (ctx->sreg & GBUC_FLAG_T)
			GBUC_R(ctx, R_D(w)) |= (uint8_t)(1u << (w & 7u));
		else
			GBUC_R(ctx, R_D(w)) &= (uint8_t)~(1u << (w & 7u));
		return 1;
	case GBUC_OP_BSET:
		gbuc_sreg_flags(ctx, (uint8_t)(1u << ((w >> 4) & 7u)), 1);
		return 1;
	case GBUC_OP_BCLR:
		gbuc_sreg_flags(ctx, (uint8_t)(1u << ((w >> 4) & 7u)), 0);
		return 1;
	/* SBI/CBI are read-modify-writes of an I/O register, so they must go through the
	 * bus (gbuc_io_read/gbuc_io_write, plan.md §6.2) exactly like OUT does: the
	 * Gamebuino library's digitalWrite() fast path ("*port |= mask", "*port &=
	 * ~mask" in Arduino's wiring.c) compiles to SBI/CBI on PORTC, and writing
	 * io[] directly here meant the LCD's RST/CE/DC fan-out hook in src/board.c
	 * never saw a single one of them. Measured on tests/games/a2k.hex: with the
	 * direct store, gbuc_io_write never fired for PORTC in the first 60 frames, the
	 * panel sat in reset (RST = PC0 = 0) and 73789 MOSI bytes in 130 frames were
	 * ignored. Gate: tests/cpu_test.c's SBI/CBI bus-event checks. */
	case GBUC_OP_SBI:
		{
			uint8_t a = (uint8_t)(GBUC_IO_BASE + A5_P(w));

			gbuc_io_write_guest(ctx, a, (uint8_t)(gbuc_io_read(ctx, a) |
				(1u << (w & 7u))));
		}
		return 1;
	case GBUC_OP_CBI:
		{
			uint8_t a = (uint8_t)(GBUC_IO_BASE + A5_P(w));

			gbuc_io_write_guest(ctx, a, (uint8_t)(gbuc_io_read(ctx, a) &
				~(uint8_t)(1u << (w & 7u))));
		}
		return 1;
	case GBUC_OP_SBRS:
		if (GBUC_R(ctx, R_D(w)) & (1u << (w & 7u)))
			return (int)gbuc_skip_next(ctx, mod_pc);
		return 1;
	case GBUC_OP_SBRC:
		if (!(GBUC_R(ctx, R_D(w)) & (1u << (w & 7u))))
			return (int)gbuc_skip_next(ctx, mod_pc);
		return 1;
	case GBUC_OP_SBIS:
		if (ctx->io[GBUC_IO_BASE + A5_P(w)] & (1u << (w & 7u)))
			return (int)gbuc_skip_next(ctx, mod_pc);
		return 1;
	case GBUC_OP_SBIC:
		if (!(ctx->io[GBUC_IO_BASE + A5_P(w)] & (1u << (w & 7u))))
			return (int)gbuc_skip_next(ctx, mod_pc);
		return 1;
	case GBUC_OP_CPSE:
		if (GBUC_R(ctx, R_D(w)) == GBUC_R(ctx, R_R(w)))
			return (int)gbuc_skip_next(ctx, mod_pc);
		return 1;

	/* --- IN/OUT: the +0x20 data-address alias (plan.md §6.2 OD-14:
	 * "in r24,0x3D" SPL = 0x5D, probe "in r24,0x3D" = b7 8d) --- */
	case GBUC_OP_IN:
		GBUC_R(ctx, R_D(w)) = gbuc_io_read(ctx, (uint8_t)(GBUC_IO_BASE + A6(w)));
		return 1;
	case GBUC_OP_OUT:
		/* OUT's Rr lives in bits 8..4, the same field position as IN's Rd. The
		 * guest-write half of the store: TIFR/EIFR/PCIFR/ADIF are write-1-to-clear
		 * and SPSR.SPIF/WCOL are hardware-only (src/ctx.c's flag table, F13). */
		gbuc_io_write_guest(ctx, (uint8_t)(GBUC_IO_BASE + A6(w)), GBUC_R(ctx, R_D(w)));
		return 1;

	/* --- direct data-space access: 2 words, 2 cycles (plan.md §6.2 probe
	 * "lds r24,0x005D" = 80 91 5d 00; the second word is the 16-bit address) --- */
	case GBUC_OP_LDS:
		GBUC_R(ctx, R_D(w)) = gbuc_mem_read(ctx, (uint16_t)gbuc_peek_word(ctx));
		return 2;
	case GBUC_OP_STS:
		gbuc_mem_write(ctx, (uint16_t)gbuc_peek_word(ctx), GBUC_R(ctx, R_D(w)));
		return 2;

	/* --- stack, 2 cycles each --- */
	case GBUC_OP_PUSH:
		gbuc_push8(ctx, GBUC_R(ctx, R_D(w)));
		return 2;
	case GBUC_OP_POP:
		GBUC_R(ctx, R_D(w)) = gbuc_pop8(ctx);
		return 2;

	/* --- all pointer LD/ST forms (datasheet §29.3.2/§29.3.3, verified word by
	 * word against avr-objdump over the full nibble map, Rd=20 column):
	 *   bit12 set (0x9x00), nibble: 1=Z+  2=-Z  9=Y+  A=-Y  C=X  D=X+  E=-X
	 *   bit12 clear (0x8x00): LDD/STD, ptr = bit3 (Y) / Z,
	 *                         q = ((w>>8)&0x20)|((w>>7)&0x18)|(w&7)
	 * (other 0x9x00 nibbles decode to LDS/STS/LPM/POP/PUSH/.word ids and never
	 * reach this case. bit 8 is Rd's high bit, set in both halves - do NOT
	 * discriminate on it.) The register field is bits 8..4 for both LD and ST.
	 * Cycles: 2 for every form - the ATmega328P datasheet instruction summary
	 * lists 2 across the board; upstream's 1/2/3 per-variant mix is flagged
	 * "todo: timings need to be fixed" in its own source, so the port follows
	 * the datasheet and the divergence is recorded in the ledger. */
	case GBUC_OP_LDR:
	case GBUC_OP_STR: {
		uint8_t reg = R_D(w);            /* Rd (LD) / Rr (ST), both bits 8..4 */
		uint8_t p = GBUC_PTR_Z;
		uint8_t nib = (uint8_t)(w & 0x0Fu);
		uint16_t a;
		int upd = 0;                     /* +1 post-inc, -1 pre-dec, 0 none */

		if (w & 0x1000u) {
			switch (nib) {
			case 0x1: p = GBUC_PTR_Z; upd = 1; break;
			case 0x2: p = GBUC_PTR_Z; upd = -1; break;
			case 0x9: p = GBUC_PTR_Y; upd = 1; break;
			case 0xA: p = GBUC_PTR_Y; upd = -1; break;
			case 0xC: p = GBUC_PTR_X; break;
			case 0xD: p = GBUC_PTR_X; upd = 1; break;
			case 0xE: p = GBUC_PTR_X; upd = -1; break;
			default:
				return -1;               /* unreachable with a verified decode */
			}
			a = PTR_GET(ctx, p);
			if (upd < 0) {
				a = (uint16_t)(a - 1u);
				PTR_SET(ctx, p, a);
			}
		} else {
			/* LDD/STD q form; q = 0 is the plain "ld Rd,Y/Z" encoding. */
			p = (w & 0x0008u) ? GBUC_PTR_Y : GBUC_PTR_Z;
			a = (uint16_t)(PTR_GET(ctx, p) + Q7(w));
		}
		if (id == GBUC_OP_LDR)
			GBUC_R(ctx, reg) = gbuc_mem_read(ctx, a);
		else
			gbuc_mem_write(ctx, a, GBUC_R(ctx, reg));
		if (upd > 0)
			PTR_SET(ctx, p, (uint16_t)(a + 1u));
		return 2;
	}

	/* --- branches: BRBS/BRBC (and the bit-forms binutils names breq/brne/...;
	 * the families map them to the same ids). s = w & 7 in SREG bit order
	 * (C Z N V S H T I, datasheet §29.9.2); k = K7(w), target = PC + k + 1;
	 * taken = 2 cycles, not taken = 1 (upstream OpCode_BRBS/BRBC). S is the
	 * derived N ^ V bit our SREG keeps. */
	case GBUC_OP_BRBS:
	case GBUC_OP_BRBC: {
		static const uint8_t bit[8] = {
			GBUC_FLAG_C, GBUC_FLAG_Z, GBUC_FLAG_N, GBUC_FLAG_V,
			GBUC_FLAG_S, GBUC_FLAG_H, GBUC_FLAG_T, GBUC_FLAG_I
		};
		uint8_t f = bit[w & 7u];
		int set = (ctx->sreg & f) ? 1 : 0;
		int taken = (id == GBUC_OP_BRBS) ? set : !set;

		if (taken) {
			ctx->pc = (uint32_t)(((int)ctx->pc + 1 + K7(w)) % GBUC_FLASH_WORDS);
			*mod_pc = 1;
			return 2;
		}
		return 1;
	}

	/* --- jumps and calls. RJMP/RCALL: k = K12(w) (12-bit signed, ±2048 words),
	 * target = PC+k+1 (upstream). CALL/RCALL/ICALL push the return address HIGH
	 * "RAM[SP] = nextPC >> 8; RAM[SP-1] = nextPC; SP -= 2" = our two push8s in the
	 * same high-first order (see the RET comment for the stack layout, T15);
	 * 12-bit SP wrap). JMP/CALL target = second word (the k bits of word 1
	 * are above 32 KB on this device and land in the rows that carry the k16
	 * bit; the 16 KB word flash wraps them). */
	case GBUC_OP_RJMP:
		ctx->pc = (uint32_t)(((int)ctx->pc + 1 + K12(w)) % GBUC_FLASH_WORDS);
		*mod_pc = 1;
		return 2;
	case GBUC_OP_RCALL:
		{
			uint16_t next = (uint16_t)((ctx->pc + 1u) % GBUC_FLASH_WORDS);

			gbuc_push8(ctx, (uint8_t)(next >> 8));
			gbuc_push8(ctx, (uint8_t)(next & 0xFFu));
			ctx->pc = (uint32_t)(((int)ctx->pc + 1 + K12(w)) % GBUC_FLASH_WORDS);
		}
		*mod_pc = 1;
		return 3;
	case GBUC_OP_JMP:
		ctx->pc = (uint32_t)((unsigned)gbuc_peek_word(ctx) % GBUC_FLASH_WORDS);
		*mod_pc = 1;
		return 3;
	case GBUC_OP_CALL:
		{
			uint16_t next = (uint16_t)((ctx->pc + 2u) % GBUC_FLASH_WORDS);
			uint16_t target = (uint16_t)((unsigned)gbuc_peek_word(ctx) %
			                             GBUC_FLASH_WORDS);

			gbuc_push_pc(ctx, next);
			ctx->pc = target;
		}
		*mod_pc = 1;
		return 4;
	case GBUC_OP_IJMP:
		ctx->pc = PTR_GET(ctx, GBUC_PTR_Z) % GBUC_FLASH_WORDS;
		*mod_pc = 1;
		return 2;
	case GBUC_OP_ICALL:
		{
			uint16_t next = (uint16_t)((ctx->pc + 1u) % GBUC_FLASH_WORDS);

			gbuc_push_pc(ctx, next);
			ctx->pc = PTR_GET(ctx, GBUC_PTR_Z) % GBUC_FLASH_WORDS;
		}
		*mod_pc = 1;
		return 3;

	/* --- returns: the return address is the little-endian word AT SP, SP += 2.
	 *
	 * THE STACK LAYOUT (turn #T15, plan.md §10.1's "engine fixes move the frame
	 * hashes" rule). Our push8 decrements first (the ATmega328P behaviour), so a
	 * 2-byte push occupies SP and SP+1 and the byte pushed LAST ends at SP. The
	 * AVR Instruction Set Manual's CALL pseudo-code pushes the HIGH byte first
	 * ("SP <- SP-1, (SP) <- (PC)+2 15-8" then "SP <- SP-1, (SP) <- (PC)+2 7-0"), so
	 * the hardware layout is LOW at SP, HIGH at SP+1, and RET reads the word at SP.
	 * Upstream agrees on that order: AtmelProcessor.cs 443-445 (CALL), 661-663
	 * (RCALL) and 1048-1050 (ICALL) write RAM[SP] = nextPC >> 8 BEFORE
	 * RAM[SP-1] = nextPC (its SP indexes the free cell; mapped into our
	 * decrement-first SP that is the same high-first order), and RET (line 1061)
	 * reads ReadRamWord(SP + 1) with ReadRamWord = RAM[a] | RAM[a+1] << 8 (line 88)
	 * = the little-endian word at its own first free cell.
	 *
	 * Two earlier cuts of this port were self-inconsistent: the M1-b first cut
	 * popped at SP/SP+1 with a LOW-first push (byte-swapped return, caught by the
	 * blocks.hex corpus run, T12), and the second kept the low-first push but read
	 * SP+1/SP+2 - one byte PAST the pushed pair, so the high byte came from
	 * untouched SRAM above a fresh stack. tests/probe_halt.c on a corpus title
	 * showed it: the startup __init_array thunk's CALL at word 0x16D pushes return
	 * 0x16F, the constructor body at word 0xCA8 returns, and the old read gave
	 * PC = 0x6F (low byte 0x6F, high byte 0x00) into the .data, where the next word
	 * is .word 0x003A -> illegal. braverats and sndfx died on this one
	 * path (tests/board_test.c stage 5); blocks.hex and a2k.hex survived because a
	 * PUSH/POP pair read one byte high is symmetric. The interrupt frame below uses
	 * the same layout, which upstream does NOT: AtmelProcessor.cs 1486-1551 push
	 * the PC LOW first in the CheckInterrupts frames while its RETI reads its
	 * layout at SP+1/SP+2, i.e. byte-swapped. The port keeps ONE layout for
	 * CALL/RCALL/ICALL/interrupt/RET/RETI - a documented deliberate divergence,
	 * recorded in THIRD-PARTY.md and progress.txt. RETI additionally sets SREG.I. */
	case GBUC_OP_RET:
		{
			ctx->pc = gbuc_pop_pc(ctx) % GBUC_FLASH_WORDS;
		}
		*mod_pc = 1;
		return 4;
	case GBUC_OP_RETI:
		{
#if defined(GBUC_IRQ_PC3) && GBUC_IRQ_PC3
			uint16_t lo = (uint16_t)gbuc_mem_read(ctx, (uint16_t)((ctx->sp + (GBUC_SP_NEXT_FREE ? 3u : 2u)) & GBUC_SP_MASK));
			uint16_t hi = (uint16_t)gbuc_mem_read(ctx, (uint16_t)((ctx->sp + (GBUC_SP_NEXT_FREE ? 2u : 1u)) & GBUC_SP_MASK));

			gbuc_sp_set(ctx, (ctx->sp + 3u) & GBUC_SP_MASK);
			ctx->pc = (uint32_t)(lo | (hi << 8)) % GBUC_FLASH_WORDS;
#else
			ctx->pc = gbuc_pop_pc(ctx) % GBUC_FLASH_WORDS;
#endif
		}
		*mod_pc = 1;
		if (id == GBUC_OP_RETI)
			gbuc_sreg_flags(ctx, GBUC_FLAG_I, 1);
		return 4;

	/* --- LPM: Rd,Z / Rd,Z+ / plain (R0). Byte = flash word [Z >> 1]
	 * byte-selected by Z bit 0 (upstream OpCode_LPM, plan.md §2). The
	 * discriminator is the low NIBBLE (upstream: switch (opcode & 0x0f)):
	 * 8 = plain LPM 0x95C8 (R0, no post-inc - bit 9 is NOT it: 0x95C8 has
	 * bit9 clear and the first cut wrote R_D = r28), 4 = Rd,Z, 5 = Rd,Z+
	 * (the FF0E row's bit 3 is free, so nibbles C/D also match the row, but
	 * the pointer rows outrank it and claim those first). 3 cycles. */
	case GBUC_OP_LPM:
		{
			uint16_t z = PTR_GET(ctx, GBUC_PTR_Z);
			uint8_t byte = gbuc_pm_byte(ctx, z);
			unsigned nib = w & 0x0Fu;

			if (ctx->pm_census) {   /* §F16 census: the flag is 0 in the shipped machine */
				ctx->pm_reads++;
				if (z >= GBUC_FLASH_BYTES)
					ctx->pm_over++;
				if (z > ctx->pm_z_max)
					ctx->pm_z_max = z;
				if (z >= ctx->pm_win_lo && z <= ctx->pm_win_hi)
					ctx->pm_hist[(z - ctx->pm_win_lo) / 128u]++;
			}

			if (nib == 0x08u)
				GBUC_R(ctx, 0) = byte;
			else
				GBUC_R(ctx, R_D(w)) = byte;
			if (nib == 0x05u)
				PTR_SET(ctx, GBUC_PTR_Z, (uint16_t)(z + 1u));
		}
		return 3;

/* A log-once guard for the self-programming refusals: a refused operation repeats per page
 * (COMMUNIT calls the routine 231 times in 120 frames), so each refusal kind is named ONCE and
 * counted in ctx (the census src/board.c prints). The library has no log-once helper; the pattern
 * is a bit set per message id (plan.md §12 OD-26). */
static unsigned gbuc_spm_logged;
#define GBUC_SPM_LOG(id, ...) do {                                   \
			if (!(gbuc_spm_logged & (1u << (id)))) {                   \
				gbuc_spm_logged |= (1u << (id));                      \
				LOGI(__VA_ARGS__);                                    \
			}                                                          \
		} while (0u)

	/* --- SPM (plan.md §12 OD-26, owner ruling 2026-12-05 "full path"; doc/simulation-flaws.md §F20
	 * is the measurement that asked for it). With GBUC_SPM_MODEL = 1 (shipped) this is the data
	 * sheet's operation (DS40011 §7.6): SPMCSR picks the operation, RAMPZ:Z is a BYTE address, R1:R0
	 * is the data for a page-buffer load, SPMEN is cleared by hardware when the operation completes,
	 * and erase / write / fuse-lock operations owe the 4.6 ms internal write time with the CPU on
	 * standby. With the knob 0 it is the pre-OD-26 minimal shape (landing buffer, flash untouched,
	 * nothing charged), kept as the measuring stick. SPM Z+ (0x95F8) is ILLEGAL at decode and never
	 * reaches here. */
	case GBUC_OP_SPM:
		ctx->spm_writes++;
#if GBUC_SPM_MODEL
		{
			uint8_t csr = ctx->io[GBUC_IO_SPMCSR];
			uint32_t addr = ((uint32_t)ctx->io[GBUC_IO_RAMPZ] << 16) |
			                  (uint32_t)PTR_GET(ctx, GBUC_PTR_Z);
			uint8_t modes = (uint8_t)(csr & (GBUC_SPMCSR_PGERS | GBUC_SPMCSR_PGMEN | GBUC_SPMCSR_CT));

			if (!(csr & GBUC_SPMCSR_SPMEN)) {
				/* No operation was enabled: the instruction does nothing (Table 7-2). Counted, because a
				 * routine that arrives here is a routine that lost its self-timeout window. */
				ctx->spm_noenable++;
				GBUC_SPM_LOG(0, "SPM without SPMEN: SPMCSR=0x%02X at word 0x%04X\n", csr, ctx->pc);
				return 2;
			}
			if ((ctx->io[GBUC_IO_EECR] & (1u << GBUC_EE_EEPE)) != 0u) {   /* an EEPROM write is in progress */
				/* DS40011 §7.6.5: "The SPM instruction must not be executed while an EEPROM write is in
				 * progress", and SPMEE together with SELFPRMEN is not allowed. The enable bit stays armed,
				 * exactly as a write that the hardware refused. */
				ctx->spm_ee_block++;
				GBUC_SPM_LOG(1, "SPM refused, EEPROM write in progress (SPMEE rule) at word 0x%04X\n", ctx->pc);
				return 2;
			}
			if (modes == 0u) {
				/* 0x01 — Load Page Data: R1:R0 into the page buffer at the byte address. No internal write
				 * time, SPMEN stays armed (the reference routine re-arms SPMCSR for every word), and this
				 * operation is not privileged. */
				uint16_t b = (uint16_t)(addr & 0x7Fu) & ~1u;

				ctx->spm_page[b] = GBUC_R(ctx, 0);
				ctx->spm_page[(uint16_t)(b + 1u) & 0x7Fu] = GBUC_R(ctx, 1);
				ctx->spm_loads++;
				return 2;
			}
			/* Erase / write / fuse-lock are self-programming: executed only by code in the boot section
			 * (DS40011 §7.6.3). GBUC's privilege test is the PC, and SPMCSR.SELFPRMEN is recorded as
			 * UNENFORCED: measured 2026-12-05 in the corpus boot section, the routine erases with
			 * SPMCSR = 0x03 and commits with 0x05 — SPMEN and PGERS/PGMEN, no SELFPRMEN bit — so requiring
			 * the bit here would refuse the very shape the applications call. An application-section page
			 * also needs the SPM Lock bit (LMB); GBUC_SPM_LOCK models it as programmed (2026-12-05). */
			if (ctx->pc < GBUC_BOOT_START_WORD) {
				ctx->spm_priv_fail++;
				GBUC_SPM_LOG(2, "SPM refused at word 0x%04X: boot-section privilege (SPMCSR=0x%02X, boot "
				              "section starts at word 0x%04X)\n", ctx->pc, csr, GBUC_BOOT_START_WORD);
				return 2;
			}
			if (modes == GBUC_SPMCSR_CT) {
				/* 0x11 — conditional write of a fuse (RAMPZ = 0) or of the LOCK byte (RAMPZ = 1), the
				 * shape the reference boot section ends with. This is NOT a flash-page operation: its
				 * address lives in the fuse/lock byte space (DS40011 Table 7-1 — the lock bytes are the
				 * last 128 BYTES of the flash, byte addresses 0x7F80..0x7FFF, reached with RAMPZ = 1),
				 * so it must not run through the page-index math below. Measured 2026-12-05 with the
				 * first draft doing exactly that: addr = (RAMPZ<<16)|Z = 0x17FE0 -> page word 0xBFC0,
				 * outside ctx->flash[], swallowed by the range guard, and COMMUNIT's lock-byte write
				 * vanished (fuses = 0, no internal write time charged, SPMEN silently cleared).
				 * GBUC records the lock byte and charges the 4.6 ms; a fuse write is counted and NOT
				 * applied — chip configuration is not part of this machine's state (plan.md §2). */
				if (ctx->io[GBUC_IO_RAMPZ] == 1u) {
					ctx->lockbits = GBUC_R(ctx, 0);
					GBUC_SPM_LOG(5, "SPM lock-byte write: 0x%02X at word 0x%04X\n", GBUC_R(ctx, 0), ctx->pc);
				} else {
					GBUC_SPM_LOG(6, "SPM fuse write (RAMPZ=%u, Z=0x%04X): counted, not applied\n",
					              ctx->io[GBUC_IO_RAMPZ], (unsigned)PTR_GET(ctx, GBUC_PTR_Z));
				}
				ctx->spm_fuses++;
				ctx->flash_op_cycles = GBUC_SPM_PAGE_CYCLES;
				ctx->spm_cycles += GBUC_SPM_PAGE_CYCLES;
				ctx->io[GBUC_IO_SPMCSR] = (uint8_t)(csr & (uint8_t)~GBUC_SPMCSR_SPMEN);
				ctx->spm_window = 0u;
				return 2;
			}
			{
				/* The page's first flash WORD. A page is 128 BYTES (DS40011 Table 7-1), so the page index is
				 * addr >> 7 and one page is 64 words. Measured 2026-12-05 with the first draft of this line
				 * written as (addr >> 8) * 64: COMMUNIT's write_flash_page(0x7380) then erased the page at
				 * byte 0x3980 — inside the app's own code — and the run degenerated (exec=1, load=0, page=0,
				 * panel frozen at 2016 bytes). */
				uint32_t w0 = (addr >> 7) * 64u;
				uint32_t kw;

				if (w0 >= GBUC_BOOT_START_WORD && !GBUC_SPM_LOCK) {
					/* the boot section is locked to self-writes (LMB unprogrammed): the data sheet's
					 * "The SPM Lock bit ... must be programmed to allow Self Programming" */
					ctx->spm_priv_fail++;
					GBUC_SPM_LOG(9, "SPM refused: page word 0x%04X is in the boot section and LMB is\n", w0);
					return 2;
				}

				if (w0 + 64u > GBUC_FLASH_WORDS) {
					ctx->spm_noenable++;
					return 2;
				}
				if (modes == GBUC_SPMCSR_PGERS) {
					/* 0x03 — erase the page: 128 bytes to 0xFF, then 4.6 ms of standby. */
					for (kw = 0u; kw < 64u; kw++)
						ctx->flash[w0 + kw] = 0xFFFFu;
					ctx->spm_erases++;
					GBUC_SPM_LOG(3, "SPM erase: page byte 0x%05X -> word 0x%04X at PC=0x%04X\n", addr, w0, ctx->pc);
				} else if (modes == GBUC_SPMCSR_PGMEN) {
					/* 0x05 — write the page buffer into the page: from here on flash[] is MUTABLE state
					 * (GBUC_STATE_FLASH, plan2-port §4 P5 note: the save state must carry it). */
					for (kw = 0u; kw < 64u; kw++)
						ctx->flash[w0 + kw] = (uint16_t)(ctx->spm_page[2u * kw] |
						                                  ((uint16_t)ctx->spm_page[2u * kw + 1u] << 8));
					ctx->spm_pages++;
					GBUC_SPM_LOG(4, "SPM write page: byte 0x%05X -> word 0x%04X\n", addr, w0);
				} else {
					ctx->spm_noenable++;
					GBUC_SPM_LOG(7, "SPM: unmodelled SPMCSR mode 0x%02X at word 0x%04X\n", csr, ctx->pc);
					return 2;
				}
				ctx->flash_op_cycles = GBUC_SPM_PAGE_CYCLES;
				ctx->spm_cycles += GBUC_SPM_PAGE_CYCLES;
			}
			/* Hardware clears the enable bit when the operation completes, so the poll loops fall through. */
			ctx->io[GBUC_IO_SPMCSR] = (uint8_t)(csr & (uint8_t)~GBUC_SPMCSR_SPMEN);
			ctx->spm_window = 0u;
			return 2;
		}
#else
		{
			unsigned off = (unsigned)(PTR_GET(ctx, GBUC_PTR_Z) & 0x7Fu) & ~1u;

			ctx->spm_page[off] = GBUC_R(ctx, 0);
			ctx->spm_page[off + 1u] = GBUC_R(ctx, 1);
			GBUC_SPM_LOG(8, "SPM page-buffer store: Z=0x%04X (flash self-programming is not modelled, "
			              "plan.md §2; GBUC_SPM_MODEL=1 builds the data-sheet model)\n",
			              (unsigned)(ctx->r[26] | (ctx->r[27] << 8)));
		}
		return 2;
#endif

	/* --- XCH Rd,Z: legal ONLY under GBUC_LEGALITY_GOLDEN=1 (plan2-port §3 P0.5).
	 * Translated from AtmelProcessor.cs:1460-1468 (MIT): a plain exchange of Rd
	 * with the byte at Z, 1 cycle, SREG untouched — upstream's body, verbatim.
	 * The ATmega328P has no XCH (handoff §4), so the shipped build halts on it
	 * and this case is unreachable there. */
	case GBUC_OP_XCH:
		{
			uint16_t z = PTR_GET(ctx, GBUC_PTR_Z);
			uint8_t rd = GBUC_R(ctx, R_D(w));

			GBUC_R(ctx, R_D(w)) = gbuc_mem_read(ctx, z);
			gbuc_mem_write(ctx, z, rd);
		}
		return 1;

	/* --- SLEEP/WDR: accepted no-ops, 1 cycle (plan.md §6.2; upstream WDR
	 * returns 1, SLEEP throws upstream and the port accepts it).
	 * Under GBUC_LEGALITY_GOLDEN=1 SLEEP never reaches here: the golden map
	 * (this file) turns it into the golden crash path. */
	case GBUC_OP_SLEEP:
	case GBUC_OP_WDR:
		return 1;

	default:
		return -1;
	}
}

static unsigned gbuc_execute(struct gbuc_ctx *ctx, uint16_t w, uint8_t id, int *mod_pc)
{
	int r = gbuc_exec_data(ctx, w, id, mod_pc);
	if (r >= 0)
		return (unsigned)r;

	switch (id) {
	case GBUC_OP_NOP:
		return 1;
	default:
		break;
	}

	/* Unimplemented id (should be unreachable now that both handler groups
	 * are in). Handoff §9.3's rule: log once, halt, never execute a
	 * half-modelled instruction; the step loop stops (§8.6). */
	if (!ctx->halted) {
		ctx->halted = 1;
		ctx->illegal_opcode = w;
		ctx->illegal_count++;
		ctx->illegal_tag = gbuc_illegal_is_golden(w);
		gbuc_census_illegal(w);
		LOGW("opcode %s (0x%04x) at PC=0x%04x: handler lands in T11",
			gbuc_cpu_table_mnemonic(w), w, ctx->pc % GBUC_FLASH_WORDS);
	}
	return 1;
}

/* plan.md §12 OD-9 (b): the batch census, counted ONCE PER BATCH (not per instruction),
 * so it stays ~1/64 of the step rate and needs no extra knob of its own. Rows are the
 * GBUC_BATCH_END_* ids from cpu.h; GBUC_EXEC_CENSUS = 1 (probes + tests) compiles them,
 * the shipped build compiles the helpers to `(void)` no-ops. */
#define GBUC_BATCH_RUN 255
#define GBUC_BATCH_MAX_CYCLES 4u   /* the table's largest charge (RET/RETI): the cap's divisor */

#if GBUC_EXEC_CENSUS
static uint64_t gbuc_batches;
static uint64_t gbuc_batch_instr;
static uint64_t gbuc_batch_ends[GBUC_BATCH_END_ROWS];
static uint64_t gbuc_irq_checks_n;

static void gbuc_batch_census(unsigned instr, int end)
{
	gbuc_batches++;
	gbuc_batch_instr += instr;
	if (end >= 0 && (unsigned)end < GBUC_BATCH_END_ROWS)
		gbuc_batch_ends[end]++;
}

static void gbuc_batch_census_vector(void)
{
	gbuc_batch_ends[GBUC_BATCH_END_VECTOR]++;
}

static void gbuc_irq_check_census(void)
{
	gbuc_irq_checks_n++;
}
#else
#define gbuc_batch_census(i, e)   do { (void)(i); (void)(e); } while (0)
#define gbuc_batch_census_vector() ((void)0)
#define gbuc_irq_check_census()    ((void)0)
#endif

int gbuc_cpu_batch_census_on(void)
{
	return GBUC_EXEC_CENSUS ? 1 : 0;
}

uint64_t gbuc_cpu_batches(void)
{
#if GBUC_EXEC_CENSUS
	return gbuc_batches;
#else
	return 0u;
#endif
}

uint64_t gbuc_cpu_batch_instructions(void)
{
#if GBUC_EXEC_CENSUS
	return gbuc_batch_instr;
#else
	return 0u;
#endif
}

uint64_t gbuc_cpu_batch_end(unsigned reason)
{
#if GBUC_EXEC_CENSUS
	return reason < GBUC_BATCH_END_ROWS ? gbuc_batch_ends[reason] : 0u;
#else
	(void)reason;
	return 0u;
#endif
}

uint64_t gbuc_cpu_irq_checks(void)
{
#if GBUC_EXEC_CENSUS
	return gbuc_irq_checks_n;
#else
	return 0u;
#endif
}

void gbuc_cpu_batch_census_reset(void)
{
#if GBUC_EXEC_CENSUS
	gbuc_batches = 0u;
	gbuc_batch_instr = 0u;
	gbuc_irq_checks_n = 0u;
	for (unsigned i = 0u; i < GBUC_BATCH_END_ROWS; i++)
		gbuc_batch_ends[i] = 0u;
#endif
}

static unsigned gbuc_cpu_exec(struct gbuc_ctx *ctx, int *end);   /* the batch's body */

int gbuc_cpu_step(struct gbuc_ctx *ctx)
{
	uint64_t taken;
	int end;

	if (!ctx)
		return 0;

	if (!gbuc_built)
		gbuc_cpu_init();

	/* timer services are due (handoff §8.2, plan.md §6.5) */
	if (ctx->cycles >= ctx->next_timer_event)
		gbuc_timer_update(ctx);

	/* an interrupt eats the step, exactly like upstream Step() returning after
	 * CheckInterrupts (T9's dispatcher below implements the vector) */
	/* plan.md §12 OD-26: while a flash operation is in progress the CPU is on standby — no fetch, and no
	 * interrupt service (DS40011 §7.6.2). Timers are still served, so a flag that was raised during the
	 * write is taken as soon as the operation completes. */
	if (!ctx->flash_op_cycles) {
		taken = gbuc_cpu_check_interrupts(ctx);
		if (taken) {
			/* AtmelProcessor.cs:130-134: Step() re-arms the queue right after a
			 * serviced vector, before returning. plan2-port §3 P0.7. */
			gbuc_irq_rearm(ctx);
			ctx->cycles += taken;
			return 0;
		}
	}

	return (int)gbuc_cpu_exec(ctx, &end);
}

/* ---- plan.md §12 OD-9 (b) / plan2-port §2 D30: the step batch -----------------
 *
 * ONE instruction, no timer service and no interrupt check: the pair at the top of
 * gbuc_cpu_step() is exactly what the batch amortizes. *end says why the batch stops
 * here (GBUC_BATCH_RUN = keep going). Returns the cycles charged, 0 when the machine
 * was already halted. gbuc_cpu_step() is the n = 1 case of the same body, so the
 * shipped gate runs the identical code path. */
static unsigned gbuc_cpu_exec(struct gbuc_ctx *ctx, int *end)
{
	uint16_t w;
	uint8_t id, size, cycles;
	int mod;

	if (ctx->halted) {
		*end = GBUC_BATCH_END_HALT;
		return 0u;
	}

	/* plan.md §12 OD-26: a flash erase/write/fuse operation owes its 4.6 ms internal write time, and
	 * during it the data sheet has the CPU on standby (DS40011 §7.6.2): no fetch, no interrupt service,
	 * timers running. The debt is paid GBUC_SPM_SLICE (= the batch cap's divisor, 4) cycles at a time, so
	 * plan.md §12 OD-9 (b)'s budget proof keeps holding (no exec() charges more than 4 cycles) and the
	 * slice ends at the stall, which is what runs the timer service while a page is being written. */
	if (ctx->flash_op_cycles) {
		uint64_t slice = (ctx->flash_op_cycles > GBUC_SPM_SLICE)
		                     ? (uint64_t)GBUC_SPM_SLICE : ctx->flash_op_cycles;

		ctx->flash_op_cycles -= slice;
		ctx->cycles += slice;
		*end = GBUC_BATCH_END_STALL;
		return (unsigned)slice;
	}

	ctx->instr_seq++;   /* plan.md §12 OD-16: ONE id per executed instruction, so the
	                     * early-enable defer can key to an INSTRUCTION and not to a check
	                     * (gbuc_cpu_check_interrupts) or to a batch boundary (OD-9 (b)). */
	w = ctx->flash[ctx->pc % GBUC_FLASH_WORDS];
	/* plan.md §12 OD-26 (2026-12-06): the boot-section census. COMMUNIT.HEX reaches our write_flash_page
	 * shim, so "did the guest enter the boot section, how often" is printed on libretro.c's short `key:`
	 * line. One compare per executed instruction, on the fetch line that already reads flash[]. */
	if (ctx->pc >= GBUC_BOOT_START_WORD)
		ctx->boot_exec++;
	id = gbuc_decode[w];
	size = gbuc_size[w];
	cycles = gbuc_cycles[w];
	gbuc_census_exec(w);

	if (id == GBUC_OP_ILLEGAL) {
		/* handoff §8.6: halt, record, log once, stay alive — never a crash.
		 * plan2-port §3 P0.5 names WHICH side of the legality axis a halt
		 * belongs to: tag 0 = the 328P-true illegal set (handoff §4),
		 * tag 1 = golden-throw = a word upstream's own opcode map cannot run
		 * (the GBUC_LEGALITY_GOLDEN=1 build, map + census in this file). */
		ctx->halted = 1;
		ctx->illegal_opcode = w;
		ctx->illegal_count++;
		ctx->illegal_tag = gbuc_illegal_is_golden(w);
		gbuc_census_illegal(w);
		ctx->cycles += cycles;
		LOGE("%s opcode 0x%04x at PC=0x%04x (step %d)",
			ctx->illegal_tag ? "golden-throw" : "illegal", w,
			ctx->pc % GBUC_FLASH_WORDS, ctx->illegal_count);
		*end = GBUC_BATCH_END_HALT;
		return (unsigned)cycles;
	}

	mod = 0;
	cycles = (uint8_t)gbuc_execute(ctx, w, id, &mod);

	/* fetch-advance convention: the step loop owns PC when the handler did not
	 * jump; jumps set *mod (handoff §8.2). Wrap modulo flash size (plan.md §2). */
	if (!mod)
		ctx->pc = (ctx->pc + size) % GBUC_FLASH_WORDS;

	/* plan.md §12 OD-26: the 4-cycle self-timeout (DS40011 §7.6.1, "the SPM instruction must be executed
	 * within four cycles after SPMEN has been written"). It is armed by the SPMCSR write in gbuc_io_write()
	 * and spent here, by the cycles this instruction charged — so a batch cannot smuggle an `spm` past the
	 * window. Expiry clears SPMEN the way the hardware's timeout does, and is counted. */
	if (ctx->spm_window) {
		if (cycles >= (uint8_t)ctx->spm_window) {
			ctx->spm_window = 0u;
			if (ctx->io[GBUC_IO_SPMCSR] & GBUC_SPMCSR_SPMEN) {
				ctx->io[GBUC_IO_SPMCSR] = (uint8_t)(ctx->io[GBUC_IO_SPMCSR] & ~GBUC_SPMCSR_SPMEN);
				ctx->spm_window_expired++;
			}
		} else
			ctx->spm_window = (uint8_t)(ctx->spm_window - cycles);
	}

	ctx->cycles += cycles;

	/* the batch's early ends (plan.md §12 OD-9 (b)): a halt (the -1 handler path in
	 * gbuc_execute()), a SLEEP entry, and a write with a synchronous side effect today
	 * (ctx->io_sync, set by gbuc_io_write()). io_sync is served HERE on the n = 1 path
	 * and at the batch boundary on the batched one, so the flag never goes stale. */
	if (ctx->halted)
		*end = GBUC_BATCH_END_HALT;
	else if (id == GBUC_OP_SLEEP)
		*end = GBUC_BATCH_END_SLEEP;
	else if (ctx->io_sync) {
		ctx->io_sync = 0u;
		*end = GBUC_BATCH_END_SYNC;
	} else
		*end = GBUC_BATCH_RUN;

	return (unsigned)cycles;
}

void gbuc_cpu_set_step_batch(struct gbuc_ctx *ctx, int n)
{
	if (!ctx)
		return;
	if (n < 1)
		n = 1;
	if (n > 256)
		n = 256;
	ctx->step_batch = (uint16_t)n;
}

int gbuc_cpu_step_batch(const struct gbuc_ctx *ctx)
{
	return ctx ? (int)ctx->step_batch : (int)GBUC_STEP_BATCH;
}

uint64_t gbuc_cpu_run(struct gbuc_ctx *ctx, uint64_t cycles)
{
	uint64_t used = 0;
	unsigned n;

	if (!ctx)
		return 0;
	if (!gbuc_built)
		gbuc_cpu_init();

	n = ctx->step_batch;
	if (n <= 1u) {
		/* n = 1 (-DGBUC_STEP_BATCH=1 = the pre-OD-18 machine): upstream's Step() loop, one
		 * timer + interrupt service per instruction. */
		while (used < cycles) {
			int s = gbuc_cpu_step(ctx);
			if (s <= 0)
				break;          /* halted, interrupt-serviced, or no ctx */
			used += (uint64_t)s;
		}
		return used;
	}

	while (used < cycles) {
		/* The frame-slice cap (plan.md §12 OD-9 (b)): a batch covers at most n instructions
		 * AND at most the cycles the slice still has. Dividing the remaining cycles by
		 * GBUC_BATCH_MAX_CYCLES — the table's largest charge, 4 (RET/RETI), pinned by
		 * tests/cpu_test stage 11 — is what keeps plan.md §5's budget exact: a batch of
		 * floor(room/4) instructions can consume at most room cycles, so the slice still
		 * overshoots by only the tail of the instruction that crossed the boundary (<= 3),
		 * exactly as the n = 1 path does. Clamping n by `room` instructions instead would
		 * let a batch overshoot by up to 3*room (measured 2026-11-30: 192 cycles at
		 * n = 64 = 0.07 % of the frame). `lim >= 1` keeps the loop making progress. */
		uint64_t room = cycles - used;
		uint64_t cap = room / GBUC_BATCH_MAX_CYCLES;
		unsigned lim = (cap < (uint64_t)n) ? (unsigned)cap : (unsigned)n;
		unsigned i;
		int end = GBUC_BATCH_END_BUDGET;

		if (lim < 1u)
			lim = 1u;

		/* plan.md §12 OD-16b (2026-11-28): the early-enable defer is only honoured at a batch
		 * boundary, so while it is armed the batch must run ONE instruction. Measured on device
		 * (plan2-port F19 addendum 6): with a fixed batch of 64, an epilogue-dense loop arms the
		 * defer on the LAST instruction of every batch, so every boundary answers
		 * `instr_seq <= irq_arm_seq` and returns 0 — vectors per core frame fell 968.7 -> 78.8
		 * (panel 164.05 -> 9.47 B/frame, audio writes 0.537 -> 0.036) while the cycle supply per
		 * frame was unchanged. Stepping one instruction while armed reproduces the n = 1
		 * semantics exactly (the vector is taken after the next instruction, not after the next
		 * batch) and costs amortization only in the windows that arm the defer. */
		if (ctx->irq_arm_defer)
			lim = 1u;

		for (i = 0u; i < lim; i++) {
			used += (uint64_t)gbuc_cpu_exec(ctx, &end);
			if (end != GBUC_BATCH_RUN)
				break;
		}
		/* `i` is the index of the LAST instruction when the batch ended early, so the batch
		 * ran i + 1 of them; when it ran to the cap, gbuc_cpu_exec() left end == RUN and the
		 * row to record is BUDGET. Counting this straight is the whole point of the census. */
		gbuc_batch_census(end == GBUC_BATCH_RUN ? i : i + 1u,
		                  end == GBUC_BATCH_RUN ? (int)GBUC_BATCH_END_BUDGET : end);

		if (ctx->halted)
			break;

		/* one timer service + one interrupt check per batch, in upstream's order
		 * (RunTo: UpdateTimers, then CheckInterrupts, then the instruction run).
		 * OD-26: during a flash operation's standby the interrupt check is skipped, like the n = 1 path. */
		if (ctx->cycles >= ctx->next_timer_event)
			gbuc_timer_update(ctx);
		{
			int taken = ctx->flash_op_cycles ? 0 : gbuc_cpu_check_interrupts(ctx);

			ctx->io_sync = 0u;   /* the boundary serves the flag */
			if (taken) {
				gbuc_irq_rearm(ctx);
				ctx->cycles += taken;
				gbuc_batch_census_vector();
				/* Upstream's convention, kept exactly: a serviced vector ends the
				 * slice, the 4-cycle latency is charged into ctx->cycles (the
				 * authoritative clock, src/board.c) and NOT into the return value —
				 * src/board.h names that contract. */
				break;
			}
		}
	}
	return used;
}

/* ===================================================================== */
/* T9 - interrupt dispatcher (handoff §8.4, plan.md §2 vector order)      */
/* ===================================================================== */

/* One row per interrupt source the dispatcher knows (plan.md §2: priority
 * order 0x00..0x2C = RESET first, then index 1..23). Upstream
 * AtmelProcessor.CheckInterrupts() (translated) gates every source on
 * SREG.I, on its hardware flag bit living in its TIFR/EIFR/UCSR/SPCR
 * register (`if (RAM[TIFR0][TOV0] != 0)`), and services exactly one source
 * per Step() call: push PC low then high, PC = vector, SREG.I = 0, clear the
 * flag, charge 4 cycles. `internal_flag` is upstream's extra gate for the
 * timer sources (Timer0OutputCompareFlag / Timer1OutputCompareFlag /
 * Timer1OverflowFlag, set by timer.c's translated UpdateTimers).
 *
 * Vectors are WORD addresses (ctx->pc is word-addressed, plan.md §2). THE
 * GROUND TRUTH IS THE COMPILED GAMES: avr-libc places __vector_N at word
 * address 2*N (iom328p.h's `_VECTOR(n) = n*2`, and the ATmega328P gives every
 * vector a 4-byte slot, which is why the corpus games carry 4-byte JMPs at
 * words 0, 2, 4, ... 0x32). The datasheet's Table 12-1 numbers are its own
 * compressed numbering (no INT1 row, EEPROM last at 0x30); using them as word
 * addresses shifts every source from PCINT0 upward by one slot.
 * T16 evidence, tests/games/blocks.hex, the two slots it installs handlers in:
 *   word 0x16 = jmp 0x24C0 -> avr-libc __vector_11 = TIMER1_COMPA, which is the
 *     vector the Gamebuino library's own ISR uses (utility/Sound.cpp sets
 *     TIMSK1 |= (1 << OCIE1A) and OCR1A = 280);
 *   word 0x20 = jmp 0x242C -> avr-libc __vector_16 = TIMER0_OVF, the Arduino
 *     core's millis() ISR, enabled by the sketch's TIMSK0 = (1 << TOIE0).
 * With the datasheet numbers the Timer0 tick landed on word 0x1E = __vector_15
 * = __bad_interrupt = `jmp 0`, so the game restarted itself: the startup .bss
 * clear loop (blocks.hex words 0x27F-0x28B, `st X+, r0` walks) ran ~4 times per
 * frame and Display::begin() never reached SPI.transfer (found by the plan.md
 * §6.4 corpus gate, tests/lcd_test.c stage 8).
 *
 * `flag_index` is the gbuc_irq bit the raising model mirrors into
 * ctx->interrupt_flags (cpu.h contract, plan.md §6.2); clearing it here keeps
 * that mirror honest. The enable gate is TIMSK0/1/2, EIMSK, SPCR.SPIE,
 * UCSR0B and EECR.EERE, all read through ctx->io (zero at reset, so a source
 * fires only once the guest program enabled it - upstream's behaviour too).
 */
struct gbuc_irq_ent {
	uint8_t flag_index;    /* enum gbuc_irq bit in ctx->interrupt_flags */
	uint8_t priority;      /* plan.md §2 order: 1 = highest after RESET */
	uint8_t flag_reg;      /* data address of the flag register */
	uint8_t flag_bit;
	uint8_t en_reg;        /* data address of the enable register */
	uint8_t en_bit;
	uint8_t internal;      /* 1: gated by t0_ocf, 2: t1_ocf, 3: t1_ovf, 0: none */
	uint16_t vector;       /* WORD address */
};

#define GBUC_IRQ_NONE 0xFFu

/* ATmega328P interrupt table (datasheet §12.6.1 Table 12-1 "Interrupt Vector
 * Summary" + Table 12-2 priority order; iom328p.h for the register bits).
 *
 * THE Vectors (T15, the part that matters): the ATmega328P has 26 vectors and
 * avr-libc puts a 4-byte JMP entry at WORD address 2*N for vector number N
 * (avr-libc's interrupt.h "__vector_N" symbols, iom328p.h vector numbers). The
 * datasheet's Table 12-1 numbers (RESET 0x00 ... EEPROM 0x30) are exactly those
 * word addresses, so vector = the datasheet number, NOT it halved. Ground truth
 * in the corpus: a2k.hex has 26 four-byte JMP entries at words 0,2,...,50 and
 * its real ISRs sit at word 0x16 (__vector_11, Timer1 compare A) and word 0x20
 * (__vector_16, Timer0 overflow); the datasheet-number table sent the millis tick
 * to word 0x1E = __vector_15 = __bad_interrupt, and the halved table sent it to
 * word 0x0B, which is the *second word* of an entry - the middle of a JMP - and a2k
 * halted on the .word there.
 *
 * Priority = the datasheet's table order (RESET 1, INT0 2 ... EEPROM 25), lower
 * number = higher priority.
 *
 * T15: the first table used the ATmega2560/ATmega32U4 numbers (TIM0_OVF at byte
 * 0x52 -> word 0x29, INT1 and USB rows), which on a 328P point into the games'
 * .text: a2k.hex took the millis tick to word 0x29 (byte 0x52, inside its startup
 * code), executed .word 0x033C and halted (tests/board_test.c stage 5). The
 * ATmega328P has NO INT1 and NO USB interrupt (GIMSK = INT0 + PCIE0..2 + PCE,
 * iom328p.h), so those two rows are gone: EIMSK bit 1 is PCIE0, and the old INT1
 * row read it as an enable bit, so a game enabling pin-change interrupts on port B
 * armed a vector that does not exist on this chip. T16: the datasheet Table 12-1
 * numbers ("vector = the datasheet number, not halved") are the second guess, and
 * the paragraph above shows why it is wrong too. Rows for sources the M2-M4 models
 * never raise are harmless (the flag bit is never set) and keep the priority order
 * complete. */
static const struct gbuc_irq_ent gbuc_irq_table[] = {
	/* flag_index, prio, flag reg, bit, en reg, bit, internal, vector (word) */
	{ GBUC_IRQ_INT0,   2,  GBUC_IO_EIFR,   0, GBUC_IO_EIMSK,  0, 0, 0x0002 },
	{ GBUC_IRQ_PCINT0, 3,  GBUC_IO_EIFR,   4, GBUC_IO_EIMSK,  1, 0, 0x0006 },
	{ GBUC_IRQ_PCINT1, 4,  GBUC_IO_EIFR,   5, GBUC_IO_EIMSK,  2, 0, 0x0008 },
	{ GBUC_IRQ_PCINT2, 5,  GBUC_IO_EIFR,   6, GBUC_IO_EIMSK,  3, 0, 0x000A },
	{ GBUC_IRQ_STC2A,  7,  GBUC_IO_TIFR2,  1, GBUC_IO_TIMSK2, 1, 0, 0x000E },
	{ GBUC_IRQ_STC2B,  8,  GBUC_IO_TIFR2,  2, GBUC_IO_TIMSK2, 2, 0, 0x0010 },
	{ GBUC_IRQ_OVF2,   9,  GBUC_IO_TIFR2,  0, GBUC_IO_TIMSK2, 0, 0, 0x0012 },
	{ GBUC_IRQ_TOC1,  10,  GBUC_IO_TIFR1,  3, GBUC_IO_TIMSK1, 3, 0, 0x0014 },
	/* The Gamebuino frame/sound tick: TIMER1_COMPA (avr-libc __vector_11, word
	 * 0x16), enabled by the library as TIMSK1 |= (1 << OCIE1A) with OCR1A = 280,
	 * and gated by upstream's Timer1OutputCompareFlag (t1_ocf). plan.md §6.2. */
	{ GBUC_IRQ_STC1A, 11,  GBUC_IO_TIFR1,  1, GBUC_IO_TIMSK1, 1, 2, 0x0016 },
	{ GBUC_IRQ_STC1B, 12,  GBUC_IO_TIFR1,  2, GBUC_IO_TIMSK1, 2, 0, 0x0018 },
	{ GBUC_IRQ_OVF1,  13,  GBUC_IO_TIFR1,  0, GBUC_IO_TIMSK1, 0, 3, 0x001A },
	{ GBUC_IRQ_STC0,  14,  GBUC_IO_TIFR0,  1, GBUC_IO_TIMSK0, 1, 0, 0x001C },
	{ GBUC_IRQ_OVF0,  16,  GBUC_IO_TIFR0,  0, GBUC_IO_TIMSK0, 0, 1, 0x0020 },
	{ GBUC_IRQ_SPDR,  17,  GBUC_IO_SPSR,   7, GBUC_IO_SPCR,   7, 0, 0x0022 },
	{ GBUC_IRQ_UDR,   18,  GBUC_IO_UCSR0A, 7, GBUC_IO_UCSR0B, 7, 0, 0x0024 },
	{ GBUC_IRQ_STCU,  19,  GBUC_IO_UCSR0A, 5, GBUC_IO_UCSR0B, 5, 0, 0x0026 },
	{ GBUC_IRQ_TXC,   20,  GBUC_IO_UCSR0A, 6, GBUC_IO_UCSR0B, 6, 0, 0x0028 },
	{ GBUC_IRQ_ADC,   21,  GBUC_IO_ADCSRA, 4, GBUC_IO_ADCSRA, 3, 0, 0x002A },
	/* The EEPROM Ready row ("EE READY", Table 12-1 #23, vector 0x002C, priority 25).
	 * It is the only source on this chip with an ENABLE and NO FLAG BIT in any
	 * register, and the row below is the shortcut plan2-port §3 P0.7 measured: flag
	 * and enable both read EECR bit 2 (EEMPE), so the vector fires on the guest's
	 * own master-write strobe — moumou's EEPROM write is the corpus site (census
	 * `eeprom=1`). The datasheet pairing is the knob GBUC_EE_EERIE (see eeprom.h:
	 * flag = the model-raised ctx->eeardy, enable = EECR.EERIE bit 3), and the
	 * dispatcher honours it in two places — the flag/enable test and the clear. */
	{ GBUC_IRQ_EEREADY, 25, GBUC_IO_EECR,   2, GBUC_IO_EECR,   2, 0, 0x002C },
#if GBUC_TWI
	/* The TWI row (plan.md §12 OD-28, 2026-12-06): the flag is TWCR.TWINT (bit 7), its enable
	 * is TWCR.TWIE (bit 0) — the same register, the ADC/EEARDY shape — and the vector is the
	 * LAST one the ATmega328P has, word 0x30. Nothing raises the flag but src/twi.c (the model
	 * sets it when an operation completes), and nothing clears it but the dispatcher here
	 * (§12.6.2).
	 *
	 * The row is INSIDE the knob on purpose. Measured 2026-12-06: with the row unconditional and
	 * GBUC_TWI = 0, B-Rally's own `sts TWCR, 0xD1` (TWINT|TWEN|TWSTA|TWIE) arms the vector, the
	 * Wire ISR runs off the guest's byte, and the 0x0A53 pin disappears — so the knob would have
	 * stopped reproducing the machine it is the measuring stick FOR. With the row inside the knob,
	 * GBUC_TWI = 0 is the 2026-12-06 machine exactly (no row, no model, TWSTA never clears) and
	 * the pin returns; tests/twi_test.c asserts both sides. */
	{ GBUC_IRQ_TWI,    24, GBUC_IO_TWCR,   7, GBUC_IO_TWCR,   0, 0, 0x0030 },
#endif
};
#define GBUC_IRQ_ROWS ((int)(sizeof(gbuc_irq_table) / sizeof(gbuc_irq_table[0])))

/* Register bits gbuc_irq_rearm() tests, from avr/iom328p.h (the same numbers
 * the table rows above use for their flag/en bits). Named IRQ_* so they never
 * collide with src/spi.h's GBUC_SPCR_SPIE / GBUC_SPSR_SPIF. */
#define IRQ_SPIF   7u   /* SPSR bit 7 */
#define IRQ_SPIE   7u   /* SPCR bit 7 */
#define IRQ_TXC0   6u   /* UCSR0A bit 6 */
#define IRQ_UDRIE0 5u   /* UCSR0B bit 5 */
#define IRQ_EERIE  3u   /* EECR bit 3 (plan2-port §4 P2, GBUC_EE_EERIE = 1 side) */

/* The EEPROM Ready pairing knob, the same macro src/eeprom.h declares with the same
 * default: a legal C11 redefinition (6.10.2p2), the pattern timer.h/ctx.h use for
 * the shared constants. */
#ifndef GBUC_EE_EERIE
#define GBUC_EE_EERIE 0
#endif

#if GBUC_EXEC_CENSUS
static uint64_t gbuc_irq_fires[GBUC_IRQ_ROWS];
static uint64_t gbuc_irq_gated;
static uint64_t gbuc_irq_rearm_n;
static const char *const gbuc_irq_names[GBUC_IRQ_ROWS] = {
	"int0", "pcint0", "pcint1", "pcint2", "ocfa2", "ocfb2", "ovf2",
	"icf1", "oca1", "ocb1", "ovf1", "oca0", "ovf0", "spi_stc",
	"usart_rx", "usart_udre", "usart_txc", "adc", "eeprom"
#if GBUC_TWI
	, "twi"   /* the row above: the census name must stay aligned with gbuc_irq_table */
#endif
};
#endif

/* ===================================================================== */
/* plan2-port §3 P0.7 — the re-arm half of upstream's interrupt layer     */
/* (AtmelContext.UpdateInterruptFlags, AtmelContext.cs:118-141)          */
/* ===================================================================== */

/* Upstream's interrupt layer has two halves, and only one of them was ported
 * before now: CheckInterrupts() (AtmelProcessor.cs:1473-1554, our dispatcher
 * below) takes the vector, and UpdateInterruptFlags() RECOMPUTES the single
 * InterruptPending flag from the register state. The port is line for line:
 *
 *   :120-122  clear InterruptPending, UDRE_InterruptPending, SPI_InterruptPending
 *             — it is a RECOMPUTE, not a set: a flag nobody re-raises dies here
 *   :125-126  TXC0 && UDRIE0 && SREG.I == 0  -> UDRE_InterruptPending
 *   :129-130  SPIF && SPIE && SREG.I == 0    -> SPI_InterruptPending
 *   :132-141  InterruptPending = any of the two + the three timer flags
 *
 * The upstream reads are the same SFR bytes we keep in ctx->io[] (its
 * ObservableRegisters are RAM[SPSR]/RAM[SPCR]/RAM[UCSR0A]/RAM[UCSR0B]).
 *
 * The `SREG.I == 0` in both conditions is upstream's own, and it is a quirk: the
 * queue only arms from INSIDE a handler (I clear), so an SPI/UDRE flag raised by
 * a polling game with I set is never queued and upstream takes that vector only
 * for a flag raised during an ISR. We compute the same bits, and at
 * GBUC_IRQ_QUEUE = 0 nothing gates on them: the chip takes the vector from the
 * flag + enable pair whatever the queue says (plan2-port §2 D6, plan.md OD-7).
 *
 * Call sites, upstream's own (the whole reason this exists: P1's USART and P2's
 * EEPROM models call it the same way):
 *   SPI.cs:58  ReceiveByte()            -> src/spi.c gbuc_spi_receive_byte()
 *   SPI.cs:73  SPDR_OnRegisterChanged() -> src/spi.c spi_spdr_write()
 *   :132       Step(), after a vector   -> gbuc_cpu_step()
 *   USART.cs:87, :100 -> src/usart.c at plan2-port P1 (no module today)
 */
void gbuc_irq_rearm(struct gbuc_ctx *ctx)
{
	if (!ctx)
		return;

	/* plan.md §12 OD-9 (b): every upstream call site of UpdateInterruptFlags() is a
	 * MODEL reacting to a guest access (SPI.cs:58/:73, USART.cs:87/:100), i.e. a
	 * synchronous side effect that just raised (or cleared) a source. A re-arm is
	 * therefore a batch-ending event on the same axis as the SPDR/EECR/SREG writes,
	 * and it costs this one byte store. */
	ctx->io_sync = 1u;

	ctx->interrupt_pending = 0u;
	ctx->irq_pending_udre = 0u;
	ctx->irq_pending_spi = 0u;

	if ((ctx->io[GBUC_IO_UCSR0A] & (1u << IRQ_TXC0)) != 0u &&
	    (ctx->io[GBUC_IO_UCSR0B] & (1u << IRQ_UDRIE0)) != 0u &&
	    (ctx->sreg & GBUC_FLAG_I) == 0u)
		ctx->irq_pending_udre = 1u;

	if ((ctx->io[GBUC_IO_SPSR] & (1u << IRQ_SPIF)) != 0u &&
	    (ctx->io[GBUC_IO_SPCR] & (1u << IRQ_SPIE)) != 0u &&
	    (ctx->sreg & GBUC_FLAG_I) == 0u)
		ctx->irq_pending_spi = 1u;

	if (ctx->irq_pending_udre != 0u || ctx->irq_pending_spi != 0u ||
	    ctx->t0_ocf != 0u || ctx->t1_ocf != 0u || ctx->t1_ovf != 0u)
		ctx->interrupt_pending = 1u;

#if GBUC_EXEC_CENSUS
	gbuc_irq_rearm_n++;
#endif
}

int gbuc_cpu_irq_rows(void)
{
	return GBUC_IRQ_ROWS;
}

const char *gbuc_cpu_irq_row_name(unsigned row)
{
#if GBUC_EXEC_CENSUS
	return (row < (unsigned)GBUC_IRQ_ROWS) ? gbuc_irq_names[row] : "?";
#else
	(void)row;
	return "census-off";
#endif
}

uint64_t gbuc_cpu_irq_fire_census(unsigned row)
{
#if GBUC_EXEC_CENSUS
	return (row < (unsigned)GBUC_IRQ_ROWS) ? gbuc_irq_fires[row] : 0u;
#else
	(void)row;
	return 0u;
#endif
}

uint64_t gbuc_cpu_irq_gated(void)
{
#if GBUC_EXEC_CENSUS
	return gbuc_irq_gated;
#else
	return 0u;
#endif
}

uint64_t gbuc_cpu_irq_rearm_calls(void)
{
#if GBUC_EXEC_CENSUS
	return gbuc_irq_rearm_n;
#else
	return 0u;
#endif
}

void gbuc_cpu_irq_census_reset(void)
{
#if GBUC_EXEC_CENSUS
	for (int i = 0; i < GBUC_IRQ_ROWS; i++)
		gbuc_irq_fires[i] = 0u;
	gbuc_irq_gated = 0u;
	gbuc_irq_rearm_n = 0u;
#endif
}

int gbuc_cpu_check_interrupts(struct gbuc_ctx *ctx)
{
	int best = -1;

	if (!ctx)
		return 0;

	gbuc_irq_check_census();   /* plan.md §12 OD-9 (b): 37 212 504 calls in 200 frames at
	                            * n = 1 (gprof, 31.9 % of self time) is the number the
	                            * batch exists to amortize; probe_restart prints the pair. */

	/* global gate, upstream's first line */
	if ((ctx->sreg & GBUC_FLAG_I) == 0)
		return 0;

#if GBUC_IRQ_EARLY_ENABLE
	/* plan.md §12 OD-16: the "early enable" gap. A write that took I 0->1 armed this flag
	 * and the word that must execute first (gbuc_sreg_set in src/ctx.c). Keyed on the PC and
	 * not on a count of checks: with step_batch > 1 the intervening boundaries are batch
	 * boundaries, and a boundary that finds I clear returns at the global gate above WITHOUT
	 * spending a count-based defer - so the boundary that lands inside avr-libc's
	 * `cli; out SPH; out SREG; out SPL` window is left undefended. Measured 2026-11-28 in
	 * tests/cpu_test stage 16: the shipped count-based form let every batch size >= 5 vector
	 * into that gap (240/240 ISR entries at SP = 0x08AB, SPL not yet written); at n = 1 the
	 * two forms coincide, so the default machine and its §10.1 frame hashes do not move. */
	if (ctx->irq_arm_defer) {
		if (ctx->instr_seq <= ctx->irq_arm_seq)
			return 0;   /* §12.6.1's "next instruction" has not run yet */
		ctx->irq_arm_defer = 0u;
	}
#endif

#if GBUC_IRQ_QUEUE
	/* AtmelProcessor.cs:130 — `if (AtmelContext.InterruptPending &&
	 * CheckInterrupts())`. The queue is filled by gbuc_irq_rearm() alone
	 * (5 sources), so a source upstream does not know has no vector here. */
	if (ctx->interrupt_pending == 0u)
		return 0;
#endif

	for (int i = 0; i < GBUC_IRQ_ROWS; i++) {
		const struct gbuc_irq_ent *e = &gbuc_irq_table[i];
		uint8_t flag, en;

		if (best >= 0 && gbuc_irq_table[best].priority <= e->priority)
			continue;                     /* a higher-priority source is ready */
		if (e->internal == 1 && !ctx->t0_ocf)
			continue;
		if (e->internal == 2 && !ctx->t1_ocf)
			continue;
		if (e->internal == 3 && !ctx->t1_ovf)
			continue;

		flag = ctx->io[e->flag_reg];
		en = ctx->io[e->en_reg];
#if GBUC_EE_EERIE
		if (e->flag_index == GBUC_IRQ_EEREADY) {
			/* The datasheet pairing: the flag is the model's EERDY (raised by
			 * src/eeprom.c at every completed access, because the chip exposes no
			 * readable bit for it) and the enable is EERIE. The row's EEMPE pair is
			 * bypassed entirely: EEMPE is a write-protect strobe, not an interrupt
			 * enable. Measured: no title in the corpus ever writes EERIE, so at this
			 * knob value no title takes this vector — which is the moumou tail finding
			 * of plan2-port §3 P0.7, with its gate-tally consequence (flaws F2: the
			 * halt count is the user's call, so the shipped default keeps the pair
			 * the census measured). */
			if (ctx->eeardy == 0u ||
			    (ctx->io[GBUC_IO_EECR] & (1u << IRQ_EERIE)) == 0u)
				continue;
		} else
#endif
		if (((flag >> e->flag_bit) & 1u) == 0 || ((en >> e->en_bit) & 1u) == 0)
			continue;

		best = i;
	}

	if (best < 0)
		return 0;

#if GBUC_EXEC_CENSUS
	gbuc_irq_fires[best]++;
	/* Counted on the GBUC_IRQ_QUEUE = 0 side, where it is the measurement of
	 * what the 1 side's gate would drop: a source ready on its flag + enable
	 * pair, with nothing in the queue (upstream's `InterruptPending &&`). */
	if (ctx->interrupt_pending == 0u)
		gbuc_irq_gated++;
#endif

	{
		const struct gbuc_irq_ent *e = &gbuc_irq_table[best];
		uint16_t pcw = (uint16_t)(ctx->pc % GBUC_FLASH_WORDS);

		/* push PC high then low (at SP+1, then at SP): the layout the
		 * CALL/RCALL/ICALL pushes and the RET/RETI reads above agree with, see the
		 * stack-layout note. 12-bit SP wrap, SP decrements before each write
		 * (upstream's SP.Value-- array wrap). */
#if defined(GBUC_IRQ_PC3) && GBUC_IRQ_PC3
		/* The interrupt frame alone, three bytes (F14 probe: is the ISR frame the
		 * width that matters? See the note on gbuc_push_pc). */
		gbuc_push8(ctx, (uint8_t)(pcw & 0xFFu));
		gbuc_push8(ctx, (uint8_t)(pcw >> 8));
		gbuc_push8(ctx, 0u);
#else
		gbuc_push_pc(ctx, pcw);
#endif

		ctx->pc = e->vector;
		gbuc_sreg_flags(ctx, GBUC_FLAG_I, 0);   /* SREG.I = 0, upstream's exit */

		/* clear the source: hardware flag bit, the model mirror bit, and the
		 * upstream internal timer flags (RAM[TIFR][bit] = 0 in CheckInterrupts) */
		/* the flag bit is cleared by hardware when the vector is executed
		 * (datasheet §12.6.2); upstream does the same in CheckInterrupts
		 * (`RAM[TIFR0][TOV0] = 0`). Plain store: the bus veto path belongs
		 * to the IN/OUT instruction handlers, not to the dispatcher. */
#if GBUC_EE_EERIE
		if (e->flag_index == GBUC_IRQ_EEREADY) {
			/* The knob-1 side has no register bit to clear — clearing EECR bit 2
			 * here would eat the guest's EEMPE. The model's flag is the source. */
			ctx->eeardy = 0u;
		} else {
			ctx->io[e->flag_reg] = (uint8_t)(ctx->io[e->flag_reg] & ~(1u << e->flag_bit));
		}
#else
		ctx->io[e->flag_reg] = (uint8_t)(ctx->io[e->flag_reg] & ~(1u << e->flag_bit));
#endif
		ctx->interrupt_flags &= ~(1u << e->flag_index);
		ctx->interrupt_pending = 0;
		if (e->internal == 1)
			ctx->t0_ocf = 0;
		if (e->internal == 2)
			ctx->t1_ocf = 0;
		if (e->internal == 3)
			ctx->t1_ovf = 0;

		ctx->irq_taken++;   /* device-visible ISR cadence (perf line `isr=`, plan2-port F19) */

		return 4;                          /* the fixed 4-cycle latency, §8.4 */
	}
}
