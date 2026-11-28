# HANDOFF-M1b — the ATmega328P engine reference (CPU/ctx/bus/timer port ground truth)

**Status 2026-11-30: M1-b is closed, so this file is no longer a handoff and §1/§10 are not a
resume recipe.** It is kept as the **engine reference the sources cite**: §2-§4, §6-§9 and §11
describe what `src/cpu.c`, `src/ctx.*`, `src/bus.*`, `src/timer.h` and `src/spi.*` implement and
why. The name is kept because the filename is the citation key (plan.md's rule: sections are never
renumbered, and the sources cite `handoff §N`). **Measured 2026-11-30: 83 `handoff §N` citations in
20 files** — `src/cpu.c` ×30, `src/ctx.h` ×10, `src/ctx.c` ×8, `tests/cpu_test.c` ×6,
`src/{timer.h,libretro.c,bus.h}` ×3 each, `src/{cpu.h,bus.c}` ×2 each, and ×1 each in
`src/{board.c,spi.c,spi.h,eeprom.c,eeprom.h}`, `tests/probe_irq.c`, `tests/cpu/prog10.s`,
`tools/enc/{table_scan.py,table-rules.txt,harness.py,table_apply.py}`. Sections with **no**
citation — §1, §5, §9, §10 — are marked **EXPIRED** (task state of 2026-11-20) or **DEAD** (formulas
measured wrong, kept as the anti-trap).

**Restored 2026-11-23.** The original `doc/HANDOFF-M1b.md` (written 2026-11-20) was deleted from
the tree and never committed; the text below is reconstructed from the journal entries of
2026-11-20 in `doc/journal/2026-11.md` ("M1-b handoff doc + binutils ground-truth tooling",
"M1-b checkpoint #2" and its addendum). It exists because **61 comments in the shipped sources
cite it by section** (the 2026-11-23 census; see the 2026-11-30 count above for the current one).
Section numbers below match those citations.
Where a measurement after 2026-11-20 superseded a line here, a **SUPERSEDED** note names the
authority (`plan.md §13`, `THIRD-PARTY.md` D-rows, `src/cpu.c`); do not re-derive from this file
without reading them.

Task at the time (plan.md §9 M1, item 2): port Myndale/Simbuino's C# engine (`cpu.c`, `ctx.c`,
`bus.c`, `timer.c`) so M1-b can be resumed with zero shared context. Rule (plan.md §4, OD-1
Option A): MIT→MIT translation of `vendor/simbuino/src/Simbuino.Emulator/`, no GPL code.

## §1 Task and resume recipe — **EXPIRED 2026-11-30 (M1-b closed; not a resume recipe)**

*Historical: the order the M1-b port was done in, and the record of the flash-ownership move that
§7.5 specifies. To resume engine work now read `doc/plan2-port.md` (P0 → P6) and
`doc/simulation-flaws.md`, not this section.*

Order that worked: bus API shape (as `timer.c` was already written for) → `src/timer.h` with the
data-address constants → re-check `ctx.c` against the amended `ctx.h` → Makefile gains
`ctx.c/bus.c/timer.c/cpu.c` → `ctx.h` field additions → `src/cpu.c` → the decode-diff harness →
gates → commit with the `THIRD-PARTY.md` rows → M1-c (`tests/smoke.c`, golden freeze, perf spike).
Flash ownership moves from `libretro.c`'s `g_flash[]` into `ctx->flash` via
`gbuc_ctx_load_flash()` (§7.5).

## §2 Cycle counts = the golden reference's own numbers

Extracted from every `static int OpCode_*` method in `vendor/…/AtmelProcessor.cs` (83 methods):
`PUSH/POP 2`, `LDS/STS/LDD/STD 2`, `LD 1` (plain Z/Y) `2` (X+/Y+/Z+, −X/−Y/−Z) `3` (32-bit `q(Z)`),
`LPM 3`, `MUL/MULS/MULSU 2`, `ADIW/SBIW 2`, `CALL 4`, `JSR` (no method), `ICALL 3`, `IJMP 2`,
`RET/RETI 4`, `RCALL 3`, `RJMP 2`, `JMP 3`, branches `2` taken / `1` not, `SBIC/SBIS/SBRC/SBRS 2/1`,
`BSET/BCLR 1`, `NOP 1`, `WDR 1`, everything else `1`. Sizes are per word, not per id, because one
id spans several costs (`table_scan.py` stores `gbuc_size[]`/`gbuc_cycles[]`).

Upstream's own unimplemented set (`grep -n "throw new NotImplementedException" AtmelProcessor.cs`):
`BREAK 405, DES 594, EICALL 600, EIJMP 606, ELPM1 612, ELPM2 618, ELPM3 624, FMUL 644, FMULS 650,
LAC 715, LAS 721, LAT 727, LDS16 841, STS16 1382, SLEEP 1271, SPM 1277`; `XCH` has a real body;
`WDR`'s throw is commented out (it is a NOP). **SUPERSEDED/ADVANCED:** we implement
`LDS16/STS16/SPM/SLEEP` where upstream throws, and mark the non-328P forms illegal
(plan.md §6.2, `doc/plan2-port.md` P0.5).

**Corrected 2026-11-24 (plan2-port P0.5, measured by stripping C# comments before the grep,
progress.txt):** the list above is a raw-grep list. With comments stripped, upstream has **14 live
throws** — 405 594 600 606 612 618 624 644 650 715 721 727 1271 1277 — and the `LDS16 841` /
`STS16 1382` entries are **commented-out** stubs for the ATmega103 16-bit displacement forms
(1010 KKKK dddd KKKK). Upstream implements `lds` (828-834) and `sts` (1367-1376), the 2-word forms
this part has and the corpus runs (blocks.hex: 2 430 884 LDS + 52 380 STS in the 600-frame key
sequence). So "ahead of golden" holds for `SPM`/`SLEEP` only, never for LDS/STS. The legality axis
is a build knob (`GBUC_LEGALITY_GOLDEN`, `src/cpu.c`), the halt records which side it came from
(`ctx->illegal_tag`), and the corpus census of the axis is `GBUC_EXEC_CENSUS=1`.

## §3 Encoding ground truth

Oracle = GNU `as`/`objdump` (Binutils 2.45.50.20251209) with `-mmcu=atmega328p`.
`tools/enc/map-scan.py` assembles every word `0x0000..0xFFFF` as `.word`, disassembles, groups by
mnemonic, prints mask + popcount-descending = the decode priority. Result: **107 families,
65 408 decoded words** (65 536 − 128 second words of 2-word instructions);
`tools/enc/families.txt` is that snapshot.

The nibble rule: a row with **more fixed bits** (higher mask popcount) is strictly more specific,
so first-match-wins over a popcount-descending list reproduces binutils' own priority. Ties resolve
by mask descending, then pattern ascending; `gbuc_cpu_init()` asserts that order at build time.

## §4 ATmega328P legality

binutils 2.45 decodes instructions this part does not execute: `FMUL/FMULS/FMULSU` (the 328P has
`MUL/MULS/MULSU`), `LAC/LAS/LAT/XCH`, `DES`, `EIJMP/EICALL`, `ELPM*`, `SPM Z+ (0x95F8)`, `BREAK`,
and the 32-bit LD/ST displacement forms (`q ≥ 64`). Those rows carry `GBUC_OP_ILLEGAL` (§8.6).
`MUL/MULS/MULSU/MOVW/ADIW/SBIW` stay legal. `tests/cpu_test.c` §4 stage asserts the list.

## §5 Field formulas — **DEAD, DO NOT USE (4 of them are measured wrong; see SUPERSEDED below)**

*Nothing cites this section. Its original title read "fitted, probe-verified"; 4 of its rows are
superseded (IN/OUT mask, RJMP/RCALL width, pointer cycles, TST/CLR). The live formulas are in
`tools/enc/table-rules.txt` + `tools/enc/families.txt`, which generate the decode table (§8.1), and
in `src/cpu.c`; `tools/enc/harness.py` is the oracle that keeps them honest (§9).*

*Not a contradiction of plan.md §12's frozen-scope row (`plan.md §6.2` + `doc/HANDOFF-M1b.md`
§1-§8): the **scope** of the port is frozen, and the SUPERSEDED rows inside this section are its
corrections, not a re-opening.*

`ADIW/SBIW`: `K6 = ((w>>6)&0x30)|(w&0xF)`, pair `= 24 + 2*((w>>4)&3)`. `MOVW` pairs.
`LDD/STD 6-bit q = (w&7) | (((w>>10)&3)<<3) | (((w>>13)&1)<<5)`, verified `q = 0..63` on Y and Z.
`LDS16` mask `0xFFF0` pattern `0x9000`, `STS16` `0x9200` (2 words, 2 cycles) — they must be tested
**before** the pointer families (nibbles 1/2/8/9/A/C/D/E). Pointer LD/ST nibble table
(`ld r20,X+ = 0x914D`, `st Y+ = 0x9349`, `ld Z = 0x8140`). `BRBS 0xF000` / `BRBC 0xF400` mask
`0xFC07`, cond `= w&7`, `k = sign7((w>>3)&0x7F)`. `JMP 0x940C`, `CALL/JSR 0x940E` (2 words),
`BSET 0x9400`, `BCLR 0x9480`, `BST/BLD/SBRS/SBRC` mask `0xFE08`.

**SUPERSEDED (measured later, checkpoint #2 decisions 1–3, THIRD-PARTY.md D1/D2, plan.md §13):**
IN/OUT `A = ((w>>5)&0x30)|(w&0xF)` (this doc's `((w>>6)&0x30)` mismatches 48 of 64);
`RJMP/RCALL` carry a **12-bit** signed displacement, not the 7-bit branch field; pointer
`LD/ST/LDD/STD` are uniformly **2 cycles** (upstream's 1/2/3 mix is self-flagged "todo: timings");
`TST = AND Rd,Rd`, `CLR = EOR Rd,Rd`.

## §6 Data-space map (VERIFIED, DO NOT CHANGE)

`ctx->io[]` is indexed by **data-space** address `0x00..0xFF`. The alias rule `cpu.c` implements:
`IN/OUT` add `0x20` to their 6-bit I/O address (`TCCR0A = _SFR_IO8(0x24)` = data `0x44` = one
register); `LDS/STS/LDD/STD` pass data addresses unchanged; data `< 0x20` is the register file;
`≥ 0x100` is SRAM.

SP is the SPL/SPH pair, **SPL = data 0x5D (I/O 0x3D), SPH = data 0x5E (I/O 0x3E)**,
`SREG = data 0x5F`. `SPSR` the SPI register is **data 0x4D (I/O 0x2D) — a separate register, no
address sharing with SPH.** A mid-session note claiming SPL 0x5C / SPH 0x5D with a shared SPSR is
the **ATmega8 legacy layout and is recorded here as WRONG, not as a to-do.**

Field list this doc asked `ctx.h` to add (all in the plan.md §6.11 payload):
`timer0/timer1` (the fractional cycle accumulators), `t0_ocf/t1_ocf/t1_ovf`, `clock_prescale`,
`spm_page[256]`, `lockbits`. Deliberately NOT added: `eear/eedr/eecr` copies — `EEARL 0x41`,
`EEARH 0x42`, `EEDR 0x40`, `EECR 0x3F` live in `io[]` and the EEPROM model reads/writes them
through bus hooks (a second source of truth is the bug this avoids).

## §7 Port decisions

**§7.1 Bus API.** `gbuc_bus_attach_write/attach_read(ctx, addr, fn, user)` +
`hook(user, ctx, addr, old, new)`; the hook tables live **inside `struct gbuc_ctx`**, not in
`bus.c` statics: the I/O bus is per-machine state, it belongs in the §6.11 payload, and global
tables break multi-instance tests. Simbuino's events are multicast; this is **one slot per
address**, which is the seam `doc/plan2-port.md` P0.2 closes. Veto shape (T4): a model rejects a
guest write by writing its own value through `gbuc_io_write()` from inside the hook — that
re-stores and re-raises the same hook, so a veto must be idempotent (fan-out depth 1).

**§7.2 Timer scheduler.** `UpdateTimers` port of `AtmelProcessor.cs:1560-1631` with the
`NextTimerEvent` horizon, the `LastTimerUpdate` delta, the 1-second minimum horizon
(`ClockSpeed = 16 000 000`), prescaler tables `ClockSelect = {0,1,8,64,256,1024,1,1}` and
`ClockTable[CLKPR] = 2^CLKPR` (a divide factor, default 1 — **not** the delta cycles), the
`WGM = (TCCRA & 3) | ((TCCRB >> 1) & mask)` decode, the phase-correct/fast-PWM branches as
upstream's documented no-ops, and the `OCR1A == 280` Gamebuino millis-tick special case.
**SUPERSEDED numbers (checkpoint #2 decision 9):** CTC horizon is `OCR1A - tcnt1` (not
`0x10000 - tcnt1`); `wgm1 = (TCCR1B >> 1) & 0x0C`; the timer0/timer1 `+= cycles` accumulators are
required; the frame tick is the **Timer1 COMPA** row (`plan.md §13`).

**§7.3 ctx re-check.** `gbuc_ctx_reset` mirrors `AtmelContext.Reset()`'s field list (registers,
`pc`, cycles, timers, flags — **not** EEPROM: upstream clears EEPROM in its constructor only).
`SPL/SPH/SREG` keep `ctx->sp`/`ctx->sreg` as the single source of truth; the `io[]` bytes are
mirrors, and reads serve the mirrors.

**§7.5 Flash ownership.** `ctx->flash[]` is word-addressed; `gbuc_ctx_load_flash()` packs the
32 KB image low byte at the even address; `libretro.c` no longer owns a flash array.

## §8 CPU task spec

**§8.1 Decode table.** Generated, never hand-typed: `tools/enc/families.txt` (binutils snapshot) +
`tools/enc/table-rules.txt` (engine rows: canonical X/Y/Z pointer + stack forms with `Rd/Rr ≥ 16`,
`LDS16/STS16`, the legal `q ≤ 63` halves, exact LPM/SPM words), merged + sorted + emitted by
`tools/enc/table_scan.py`, spliced into `src/cpu.c` by `tools/enc/table_apply.py` (a strict
splicer that refuses to eat non-row lines). No strings at dispatch time — the mnemonic field is
for verification only; dispatch switches on ids. A 2-word instruction's second word is **data**
read by `gbuc_peek_word()`: the first cut's `GBUC_OP_SECOND` marking corrupted 300+ legal opcodes
and was removed (checkpoint decision 8).

**§8.2 step/run.** halted gate → timer-due gate (`cycles >= next_timer_event` →
`gbuc_timer_update`) → interrupt gate (taken: charge cycles, return 0 — Simbuino's `Step()`
convention) → fetch `flash[pc % GBUC_FLASH_WORDS]` → word-indexed decode/size/cycles → ILLEGAL
(§8.6) → execute → `pc += size` only when the handler did not jump → charge the handler's cycles.

**§8.3 Handler-level layouts.** `Rd = bits 10..4`, `Rr = bits 4..0`, `K = bits 7..0`, pointer
`q = ((w & 0x2000) >> 2) | ((w & 0x0C00) >> 7) | ((w & 0x0070) >> 4)` (`q ≤ 63` legal); canonical
X/Y/Z and stack forms encode `Rd ≥ 16`, so the nibble-C rows cover only `Rd ≥ 16` (avr-as always
encodes them that way). Stack: pushes write `SP-1` then `SP-2`, pops read `SP` then `SP+1`.
**SUPERSEDED (D1, checkpoint decision 4):** one hardware layout everywhere — CALL/RCALL/ICALL and
the interrupt frame push high-then-low, `RET/RETI` read the little-endian word at `SP` (upstream's
interrupt frame is byte-swapped against its own RETI); the first cut's SP/SP+1 pop was byte-swapped
and sent blocks.hex into erased flash.

**§8.4 Interrupt dispatcher.** Static priority table; fire = `SREG.I` && the internal timer flag
&& the hardware flag bit && the enable bit; service = push PC low/high (SP wrap), `PC = vector`,
`SREG.I = 0`, clear flag + model mirror + `interrupt_pending`, charge 4 cycles.
**SUPERSEDED — twice (T15/T16, `plan.md §13`, THIRD-PARTY.md D3):** the first table used the
ATmega2560/32U4 numbers (halved), the second used the datasheet Table 12-1 numbers as word
addresses; the ground truth is **avr-libc numbering, vector word = 2·N**, the 328P has no INT1 and
no USB, and the corpus games put real ISRs at word `0x16` (`__vector_11`, Timer1 COMPA) and word
`0x20` (`__vector_16`, Timer0 overflow = Arduino's `millis()` ISR).

**§8.5 Skip-one semantics.** The skipped instruction is measured from the following instruction;
a taken skip costs `1 + size(next)` (datasheet 2/3; upstream `CPSE` agrees; upstream's
`SBRC`-family flat 2 is not copied for 2-word targets).

**§8.6 Illegal opcode = halt, not crash.** `halted = 1`, `illegal_opcode`, `illegal_count++`, log
once with the PC, the loop exits cleanly, the core keeps producing frames (plan.md §9 M4).
Upstream's equivalent is an exception (`throw new NotImplementedException`).

**Flag convention (checkpoint decisions 6–7, 10).** `gbuc_flags` args: `-1` = keep, `0` = clear,
`> 0` = set. ARITH flags take the **full** sum (`C` = carry-out, `H` uses the carry-in; `ADC`
passes the old `C`); AND/OR/EOR leave `C`/`H`; `COM` sets `C = 1`; `INC/DEC` set `V` on
`old == 0x7F/0x80`; `SBC/CPC/SBCI` merge `Z` with its old value; `ROR`'s new `C` = old bit 0;
`BSET/BCLR` write SREG bits directly (incl. `S`), formula writes recompute `S = N ^ V`, `BLD`
preserves `T`.

## §9 Verification harness (host-side, never shipped) — *no `handoff §9` citation; live tooling, see `tools/enc/README.md`*

`tools/enc/harness.py`: binutils encodes, **our engine decodes** (zero formula drift); 10 probe
sources, 191 instructions, 0 mismatches. `tools/enc/engine_probe.c` + `tools/enc/model.py`
(an independent model of the upstream semantics) diff regs/SREG/PC/SP/cycles/io/SRAM/spm_page on
`tests/cpu/prog10.s` (99 instrs) + `prog11.s` (39 instrs) — 0 lines. The census oracle is
`build_wordoracle()` (every word its own decode start); the per-word diff that earlier "0
divergences" came from was dead code and was fixed. Census: 139 rows, popcount monotonic,
63 433 legal decode starts, 1 959 illegal (1 279 binutils `.word` leftovers in 129 ranges).
Nothing in `tools/enc` is built, linked, shipped or packed; no binutils code enters `src/`.

## §10 Resume list (as it stood, 2026-11-20) — **EXPIRED 2026-11-30 (M1-b closed)**

*Superseded as a plan of record by `doc/plan2-port.md` §0 (phase gates) and plan.md §9.*

bus API → `timer.h` → ctx re-check → Makefile → `ctx.h` fields → `cpu.c` → harness decode-diff →
gates → commit with `THIRD-PARTY.md` rows → M1-c: `tests/smoke.c` + `tools/freeze-golden.sh` +
golden freeze + perf spike. (`tests/smoke.c` and `tools/freeze-golden.sh` had **not** landed by
2026-11-23 — they are scheduled inside `doc/plan2-port.md` P3.)

## §11 Divergences from upstream recorded at that point

- SP width modelled 12-bit (`GBUC_SP_MASK 0xFFF`, `GBUC_SPH_MASK 0x0F`, `-DGBUC_SP_16BIT`)
  because RAMEND = 0x8FF: deviation from the datasheet's 11-bit `SP`. **Measured 2026-11-22:**
  11-bit does not fix the blocks crash and is worse (`SP 0x075..0x496`) — flaws F4, `plan2` D3.
- One stack layout everywhere (D1) — upstream's CALL/RET pair agrees with hardware, its interrupt
  frame does not.
- Lock bits and flash self-programming are counted, not modelled (`ctx->spm_writes`,
  `ctx->lockbits`, `spm_page[]` never touches flash).
- Corpus games start with the 2-word `jmp` reset vector (the loader's reset-vector gate).
- `src/board.c` (M1-c) owns the pin map, the open-collector + pull-up PIN rule, the frame budget
  (266 666 cycles in 4 096-cycle slices) and the graceful halt.
