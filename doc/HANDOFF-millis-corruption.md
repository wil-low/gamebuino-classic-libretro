# Handoff: GBUC core corrupts the guest's millis() counter (AI-turn stalls on device)

Status: **RESOLVED 2026-12-18 (host)** — root cause pinned to one instruction: the
port's `GBUC_OP_ADIW` carry formula was transposed (SBIW's borrow used for ADIW's C).
Fixed in `src/cpu.c`, regression-gated by `tests/cpu_test` stage 17; both probes and
the MJP AIBATTLE run are monotonic, gate rc=0, golden hashes unmoved. See the
Resolution section at the end. Everything below is measured with `tests/hostview`
(4096 frames = 68.3 s of emulated time) on the host build of `build/gbuc_libretro.so`, not
estimated. The MJP-side context (why this matters for that game) is
`/home/willow/prj/mr_jack_pocket/doc/ai-turn-stalls-handoff.md` — note that
document's stalls were measured on Simbuino4Web (a different codebase); the
device stalls described here are a GBUC-core-only failure mode.

Read first: this repo's `doc/plan.md` (§6.2 timer model, §10.1 golden frame
hashes), `doc/HANDOFF-M1b.md`, and the `irq_arm_defer` notes in `src/cpu.c`
(OD-16). The MJP repo's `progress.txt` has the session log that produced this.

## 1. Symptom

On the NextUI tg5040 device running the GBUC core, Mr. Jack Pocket (MJP, a
Gamebuino sketch) shows "AI turn looks stuck for ~10 s" — its AI-key playback
(`aiStepDue()` fires one step when `millis() >= aiStepNextMs`, and the appeal /
game-over auto-dismiss use the same comparison) misfires whenever `millis()`
jumps. Never stuck indefinitely — it always resumes. The human side is fine.

The same malfunction is visible headlessly: a sketch that only logs
`millis()` shows a **non-monotonic counter** — backward jumps of ~−62…−65 s and
forward jumps of ~+66 s between consecutive log lines.

## 2. Repro (two probe sketches, both in the MJP repo)

Both log `millis()` every loop iteration; the Gamebuino variant also logs the
raw wiring.c counter (`extern "C" volatile unsigned long timer0_millis`),
`gb.frameCount`, `TCNT0`, `TIFR0`:

- `/home/willow/prj/mr_jack_pocket/src/gamebuino/millisprobe/millisprobe.ino`
  (Gamebuino library active: timer1 CTC OCR1A=280 buzzer ISR, gb.update())
- `/home/willow/prj/mr_jack_pocket/src/gamebuino/millisprobe-bare/millisprobe-bare.ino`
  (**no library at all** — no timer1, no buzzer ISR, no display; 1844 B flash)

Build + run (host):

```sh
arduino-cli compile --fqbn arduino:avr:uno --build-path /tmp/mb <sketch-dir>
cd /home/willow/prj/nextui/gamebuino-classic-libretro
tests/hostview build/gbuc_libretro.so <sketch>.hex 4096 /tmp/out 1 2>/tmp/hv.log
sed -n 's/.*usart tx: //p' /tmp/hv.log > /tmp/mjp.log   # core mirrors log to stderr
```

Analysis: parse `T=<millis> raw=<timer0_millis> …` lines; flag backward steps
and |Δ|>100 jumps. The bare probe yields ~95k samples per run; both probes
jump within every run.

## 3. Measurements (bare probe, 95k samples; Gamebuino probe agrees)

| Observation | Value |
|---|---|
| Forward jump | 32766 → 98304 (+65538), one sample-to-sample |
| Backward jump | 131070 → 65536 (−65534), one sample-to-sample |
| Determinism | identical jump values across runs of different lengths; keyed to the counter VALUE (~2¹⁵/2¹⁷ scale), not to time or frame ticks |
| Real corruption, not read tearing | subsequent cli-protected `millis()` reads confirm the counter really sits at the jumped value (e.g. 98307, 98308, … after the +65538) |
| Self-cancel | +65538 then −65534 ≈ net +4 over the run; post-jump the counter tracks true time again (65536 at ~65.5 s in; final T=68264 ms for 68.3 s of frame clock) |
| Overall rate | correct (~1.0×): final T=68264 ms for 4096 frames × 16.67 ms |
| Burst re-delivery ruled out | 65536 ISR executions would need ~4M cycles; the jump is one sample-to-sample, neighbors show smooth +1 progression |
| Library/timer1 NOT required | the bare probe (no Gamebuino code running) reproduces identically → the bug is in the core's timer0/millis path, not the guest side |
| Secondary artifact | unprotected 32-bit guest reads can also tear (a raw-only +256 spike that self-heals within one sample) — read-side, separate from the corruption above |

## 4. Diagnosis

**Confirmed:** the core corrupts the guest's 32-bit `timer0_millis` SRAM cell
(bare build: `avr-nm` → `0080014b 00000004 b timer0_millis`, i.e. SRAM 0x014B;
re-check per build). The guest-side counter width is not the issue — wiring.c
uses `volatile unsigned long`, and the core's own accumulators are uint32
(`ctx->timer0/timer1`) / uint64 (`cycles`, horizons).

**Hypothesis (to pin down):** the ISR's read-modify-write of `timer0_millis`
(`m = timer0_millis; … m += 1; timer0_millis = m;` — 4×LDS / ADW / 4×STS on
AVR) is re-entered or re-vectored at a batch boundary, so a second execution
loads a half-updated counter and stores back a mixed value (±65536-scale
when a 16-bit half wraps). This is the same class of window the core already
defends once: the `irq_arm_defer` machinery in `gbuc_cpu_check_interrupts`
(`src/cpu.c:2493`, gate at :2518, arming via `gbuc_sreg_set` in `src/ctx.h`/
`cpu.c:2027` `instr_seq`) exists because — per its own comment — "the shipped
count-based form let every batch size >= 5 vector into that gap (240/240 ISR
entries at SP = 0x08AB, SPL not yet written)" (tests/cpu_test stage 16,
measured 2026-11-28). That defense covers the ISR **prologue**
(`cli; out SPH; out SREG; out SPL`); the **epilogue** (POP registers + RETI,
"RETI additionally sets SREG.I", `src/cpu.c:1604`) and the ISR **body's RMW
window** are the unaudited suspects.

Key code map:

- `gbuc_timer_update` (`src/timer.c`) — TCNT0/TCNT1 advance, `t0_ocf`/`t1_ocf`
  raised, CTC horizon. Note the single-flag-per-update design: multiple
  overflows inside one update collapse to one `t0_ocf` (rate is correct in the
  probes, so this is probably not the jump source, but audit it anyway).
- `gbuc_cpu_check_interrupts` (`src/cpu.c:2493`) — I-gate at the top
  (`(ctx->sreg & GBUC_FLAG_I) == 0 → return`), flag/enable scan, vector entry
  (push PC, `SREG.I = 0`, clear source flags incl. `t0_ocf` at :2623).
- `gbuc_cpu_step_batch` (`src/cpu.c:2113`) — batch loop; IRQ check at :2192
  (gated on `flash_op_cycles`), per-step check at :1981, batch-boundary defer
  check at :2164-2169.
- Callers of the counter corruption surface: any guest using `millis()`/
  `micros()` — which is most Gamebuino titles (the library's frame pacing,
  `Gamebuino.cpp:160`, is millis()-based) and MJP's AI playback.

## 5. Suggested investigation order for the fix

1. **Instrument the corruption directly.** Add a dev-only SRAM watch (or a
   bus hook) on the `timer0_millis` cell (0x014B in the bare build) logging
   every write with `ctx->cycles`, `ctx->pc`, `ctx->instr_seq`, and the
   previous value; run the bare probe under hostview; capture the exact
   instruction sequence around a jump. A twin probe at the jump values
   (0x7FFE, 0x1FFFE scale — the counter is deterministic there) makes the
   window small.
2. **Audit the ISR epilogue window.** Can a batch boundary vector into the
   POP+RETI sequence (I restored but registers/stack not yet settled), or
   deliver a second TIMER0_OVF while the first ISR's RMW is mid-flight? The
   I-gate should make mid-ISR delivery impossible — verify the SREG the gate
   reads is always current (the `io_sync`/mirror history at `src/cpu.c:871`
   suggests this class of staleness has bitten before).
3. **Audit `t0_ocf` collapse + horizon.** Single flag per update: if a batch
   can span >16384 cycles (timer0 overflow period at prescaler 64), overflows
   are lost. Rate measurements say this is not the jump source, but it is a
   correctness gap worth closing (count overflows instead of flagging once).
4. **Regression-test the fix with the probes**: both probe sketches must show
   a monotonic counter over ≥ 4096-frame hostview runs (the bare probe is the
   fast one: ~12 s wall).

## 6. Verification constraints (this repo's bar)

- `make all` + `make hostview` clean; `tests/cpu_test` (the stage-16-style
  IRQ/batch tests are the precedent for this class of bug) and
  `tests/board_test`/`ihex_test` green.
- **Golden frame hashes (plan.md §10.1) must not move** for the shipped
  corpus titles — the fix changes IRQ/timing mechanics, so run the golden
  check (`tools/freeze-golden.sh` flow) before/after; a behavior change that
  moves hashes needs an explicit decision.
- End-to-end check: the MJP `AIBATTLE=1 SP=1 SERIAL=1 LEVEL=2 SEED=1` build
  (MJP repo, `src/gamebuino/Makefile`) under hostview must produce a
  monotonic `T=` series in `tools/mjp_serial_analyze.py`-parsable form
  (`sed -n 's/.*usart tx: //p'`) with no impossible frame deltas.

## 7. Impact

Any guest that reads `millis()`/`micros()` can see ±65536 ms-scale time
glitches on this core — on-device stalls for time-driven playback/UI logic
(MJP's AI turns), mis-timed frame pacing, and corrupted `micros()`-derived
durations. The corruption is rare per sample (3 jumps in 95k samples ≈ one per
~22 s of emulated time) but lands exactly on the values time-driven logic
compares against, which is why MJP's playback wedges visibly.

## Appendix — raw jump windows (bare probe, /tmp runs 2026-12-18)

```
i= 49253 T=  32765 raw=  32765 t0=  0
i= 49254 T=  32766 raw=  32766 t0=  0
i= 49255 T=  98304 raw=  98304 t0=  1  <== +65538
i= 49256 T=  98304 raw=  98305 t0=  0
i= 49257 T=  98305 raw=  98305 t0=  0

i= 91119 T= 131069 raw= 131069 t0=  0
i= 91120 T= 131070 raw= 131070 t0=  0
i= 91121 T=  65536 raw=  65536 t0=  0  <== -65534
i= 91122 T=  65536 raw=  65537 t0=  0
i= 91123 T=  65537 raw=  65537 t0=  0
```

Gamebuino-probe windows (same values, plus the frame-tick coincidence and the
self-healing raw-only +256 read artifact) are in the MJP repo's
`progress.txt` ("AI-stall root cause FOUND" entry, 2026-12-18).

## Resolution (2026-12-18) — the ADIW carry was transposed

**Root cause.** `src/cpu.c`'s `GBUC_OP_ADIW` passed SBIW's borrow formula for its
C flag: `gbuc_flags(ctx, (rdh7 ^ 1) & r15, ...)` — i.e. `C = not(Rdh7) & R15` —
instead of the carry OUT of bit 15, `C = Rdh7 & not(R15)`. (SBIW's own C, the
borrow `not(Rdh7) & R15`, was correct; the comment above the case even quoted the
correct pair — the code transposed them.) Real hardware and the golden engine both
agree with the fixed side: AtmelProcessor.js ADIW sets `C = not_R15 & Rdh7`, SBIW
`C = R15 & not_Rdh7`. The port was the deviation.

**Why it corrupts `millis()`.** The Arduino core's millis() ISR does the 32-bit
increment `adiw r24, 2; adc r26, r1; adc r27, r1` on its `m += 2` path (the
fract accumulator's carry path; the bare probe's `__vector_16`, words 0x1C8-0x201).
With C inverted at the ADC, byte 2 of the guest's `timer0_millis` is off by one
whenever the true carry disagrees with the formula — exactly the ±0x10000-scale,
value-keyed jumps of §3:

- jump 1: cell 0x7FFE, `adiw` gives 0x8000, true C=0, formula C=1 → `adc r26` adds
  1 → cell 0x18000 (+65538);
- jump 2: cell 0x1FFFE, `adiw` gives 0x10000, true C=1, formula C=0 → `adc r26`
  adds 0 → cell 0x10000 (−65534).

**How it was pinned (§5.1's order, followed).** A dev-only SRAM watch
(`GBUC_MEM_WATCH=1` build knob over the `timer0_millis` cell — temporary, removed
after the diagnosis) logged every read/write of the window with cycles/pc/seq plus
every vector entry. The trace shows the ISR's four LDS reading the CORRECT bytes
(e.g. `memr addr=0x013b val=0x00` at the jump-1 execution) and the four STS writing
`r26` one higher/lower than read — between them only `adiw` + `adc r26, r1` /`adc
r27, r1`. **The re-entrance hypothesis of §4 is NOT the mechanism**: the `vecin`
trace shows one clean vector entry per ISR and I=0 through the whole RMW window;
no batch boundary vectors into the ISR. The corruption is purely the arithmetic
flag. (The watch also re-confirmed §3's "real corruption, not read tearing": every
STS writes the jumped value.)

**The fix.** One line in `src/cpu.c` (`rdh7 & (r15 ^ 1)` for ADIW's C) + the comment
recording the measurement. `tests/cpu_test` **stage 17** pins it: the flag table
(5 ADIW + 3 SBIW cases, C/N/V/Z/S + H/T untouched, one instruction at a time) and
the ISR idiom end to end (the objdump-verified program over both measured starting
values, published cells read back: 0x00007FFE+2 → 0x00008000 and
0x0001FFFE+2 → 0x00020000). Stage 17 fails 5 checks on the old formula and passes
on the fixed one (cpu_test 475/0).

**Verification (all host, `build/gbuc_libretro.so`).**

- bare millisprobe, 4096 frames: 99,968 samples, **0 jumps** (pre-fix: 95,023
  samples with the two appendix windows), final T=68264 ms — rate still correct.
  (Sample count moved because the guest's own 32-bit arithmetic — `Serial.print`
  long formatting — was perturbed by the same inverted carry; the fixed core runs
  the guest as the real machine does.)
- Gamebuino millisprobe (library active), 4096 frames: 59,228 samples, **0 jumps**,
  final T=68263 ms.
- MJP `AIBATTLE=1 SP=1 SERIAL=1 LEVEL=2 SEED=1` (MJP repo Makefile), 4096 frames:
  `tools/mjp_serial_analyze.py` rc=0 — impossible frame deltas 0, replay
  step-sequence mismatches 0, late steps (>250 ms) 0, max step drift 74 ms (normal
  scheduling jitter), T= series monotonic (118 values, 0 backward).
- `./tests/run-tests.sh` rc=0; **golden frame hashes unmoved** ("all golden hashes
  match", both machines — the corpus never hits the divergent ADIW case); step-batch
  invariance green; cpu_test/board_test/ihex_test/lcd_test/sd_test/twi_test/spm_test
  green.

**§5.3's t0_ocf collapse, audited — unreachable, left as-is.** One flag per update
can only lose an overflow if a single `gbuc_timer_update` spans two overflow
periods: a batch is ≤ 256 instructions × ≤ 4 cycles = 1024 cycles (plus the 4-cycle
vector latency) against timer0's 16384-cycle period at prescaler 64, and the horizon
re-arms at every overflow; the n=1 path checks after every instruction. The rate
measurements (§3: ~1.0×) agree. No code change.

Recorded as flaws-ledger entry **F23** (`doc/simulation-flaws.md`).