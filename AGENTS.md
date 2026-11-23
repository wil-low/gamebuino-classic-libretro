# GBUC — Gamebuino Classic (ATmega328P + PCD8544) libretro core + NextUI `.pakz` for tg5040.

Goal now: **complete the Simbuino port** — Phase P0 closes the semantics missing in the modules
already ported, then P1-P6 add the models that have no C file at all (`audio.c eeprom.c sd_stub.c
state.c` do not exist). The licence baseline is OD-1 Option A: MIT→MIT translation of
`vendor/simbuino/src/Simbuino.Emulator/`, no GPL code in the build.

## Routing — read in this order

- **`doc/plan.md`** — source of truth: scope, corpus, hardware facts, toolchain, module specs,
  numbered decisions, dated record (§13). Cite as `plan.md §N`; **sections are never renumbered**,
  code comments cite them. Chat decisions count only once written here.
- **`doc/plan2-port.md`** + **`doc/port-simbuino-gaps.md`** — the porting plan (P-doc done, P0 →
  P1-P6, exit gates per phase) and the C# audit it implements. Decisions D1-D9 are **open** until
  ratified into `plan.md §12`.
- **`progress.txt`** — journal of the *current* state (gitignored, append-only, newest at the end,
  never committed). History is frozen in **`doc/journal/2026-11.md`**.
- **`doc/simulation-flaws.md`** — live defect ledger F1-F9, each with its repro command; §F1a is
  the blocks.hex kit (probes, key encodings, gotchas). Logs of our core on tg5040:
  `doc/device-logs/*.txt.xz`.
- **`doc/HANDOFF-M1b.md`** — CPU/ctx/bus/timer port ground truth; the `handoff §N` comments in
  `src/cpu.c`, `src/ctx.*`, `src/bus.*`, `src/timer.h`, `tests/cpu_test.c` point here.
- **`doc/source_comparison.md`** — which host Gamebuino tree is which version, the binary
  fingerprint that dates each corpus `.hex`, and the rule that nothing under `~/Arduino` is
  deleted, moved or pruned. Corpus build root: `~/Arduino/libraries/Gamebuino`
  = `Rodot/Gamebuino @ 599123a` (2015-07-29).
- Layout: `src/*.c` engine · `src/libretro.c` thin glue · `tests/*.c` dev probes (never linked into
  the library) · `tools/packdev` host tar, `tools/tg5040` device pack · `build/` + `out/` never
  committed · corpus `tests/games/*.hex` **read-only**.
- References are **read-only, never copied** (plan.md §4): Simbuino4Web JS at
  `~/Arduino/Simbuino4Web-patched/Index_files/` (driven by `tests/golden/golden_trace.js`),
  Simbuino C# + datasheet PDFs at `~/prj/simbuino`, gbsim/simavr behaviour notes only.
- Device toolchain: `no_std/no_std.h` + `examples/hello_world` (pack format); cross
  compiler/binutils under `~/deploy` and `~/tools`.

## Rules earned by measurement here

- **Gates:** `make -j8` (warning-free) then `tests/run-tests.sh`; `rc=0` all games full speed,
  `rc=1` halt lines + tally. Today the only expected failures are the three `PC=0x3FFE` halts
  (blocks/a2k/moumou — erased-flash tail past the loaded image). Never weaken a gate to get green;
  changing what a gate accepts is the user's call.
- **Measure, then design:** name the failing PC + opcode + registers first
  (`tests/probe_restart <hex> 120 8=256 20=0 --watchpc=… --deep=… --stream=…`), and record what a
  hypothesis is **not** with the command that shows it.
- **Commits:** source + docs related to the task, never `git add -A`; never session exports
  (`pi-session-*.html`) and never dev-tool binaries (`tests/probe_restart`). The message carries
  what was **measured** + the repro command. Amend only your own unpushed commits.
- **Compare engines per frame, never per instruction** (golden advances 4 cycles per instruction,
  we are cycle-exact). Golden init order is part of the model: decode the Bootloader `.hex`
  **before** the app `.hex`.
- **Device logs** are evidence about a device run, not about the host repro; only the first key
  press counts; when host and device disagree, find the state divergence — hardware is the
  tiebreaker.
- **Two key encodings:** probe masks are joypad bit ids (B=0 A=8 UP=4 DOWN=5 LEFT=6 RIGHT=7 X=9);
  tg5040 pads are GPIOs → bits 2,3,4,5,6,7,9,10,11,13 (UP = bit 4, START = bit 13, which has no
  joypad bit). Silent input is not proof.
- **tg5040 has no stdin and no `system()`** — arguments come from argv.
- **stdio:** `stderr` is line-buffered, `stdout` is not; flush breadcrumbs before any `stdout`
  write, or the log order lies.
- **Probes are not the library:** detach bus hooks before the measured section, keep probe APIs in
  the probe binary (`probe_*`); an engine API with no caller is removed, not commented.
- **New features get a device-visible switch** (`RST low -> reset`, `Set VOP = 60`); wire only real
  signals.
- **Fidelity order:** real hardware > golden engine > invent. Unmodelled says so in code and docs;
  datasheet facts bind even when golden ignores them (11-bit SP via `sp_mask()`, non-atomic
  `out SPL/SPH`, SRAM < 0x0100 = register file, 0xFFFF = erased flash).
- **Host disassembly:** plain `objcopy` has no `-I ihex` here — use `avr-objcopy`, then
  `avr-objdump -b binary -m avr5 -D --start-address=…`; objdump is **word-addressed**; vector words
  0x00–0x32 say which ISR a reset lands in (0x16 = Timer1 COMPA, 0x20 = Timer0 OVF, 0x2A = ADC).
