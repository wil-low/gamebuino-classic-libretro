# Routing — read in this order

- **`doc/plan.md`** — the single source of truth: scope, corpus, hardware facts, toolchain, numbered
  decisions, and the dated record (§13). Cite it as `plan.md §N`; decisions made in chat count only
  once they are written there.
- **`doc/plan2-port.md`** + **`doc/port-simbuino-gaps.md`** — the implementation plan (phases P0-P6)
  and the C# module audit it implements: what is ported, what is partial, what is missing.
- **`progress.txt`** — the working journal (gitignored, never committed): date-ordered entries with
  the commands and measured numbers behind the *current* state; newest at the end. History is frozen
  in `doc/journal/2026-11.md` (2026-11-20 … 2026-11-22) — read it for the older ground truth.
- **`doc/source_comparison.md`** — the host's Gamebuino sources: which library tree is which version,
  the whole A/B/C delta, the binary fingerprint that dates each corpus `.hex`, and the standing rule
  that nothing under `~/Arduino` is deleted, moved or pruned (its 75 source-less app `.hex` make
  deletion provenance roulette). The corpus build root is `~/Arduino/libraries/Gamebuino`
  = `Rodot/Gamebuino @ 599123a` (2015-07-29), 0.5.1 generation.
- **`doc/simulation-flaws.md`** — the live defect ledger (F1-F9), each with its repro command;
  §F1a is the blocks.hex investigation kit (probes, key encodings, gotchas). Device logs of **our
  core on tg5040** are in `doc/device-logs/` (xz-compressed; `xzcat` to read).
- **`doc/HANDOFF-M1b.md`** — the CPU/ctx/bus/timer port ground truth that the `handoff §N` comments
  in `src/cpu.c`, `src/ctx.*`, `src/bus.*`, `src/timer.h`, `tests/cpu_test.c` cite.
- Gates: `make -j8` then `tests/run-tests.sh`. Corpus: `tests/games/*.hex` (read-only).
- Code map: `src/*.c` engine · `src/libretro.c` thin glue · `tests/*.c` dev probes (never linked into
  the library) · `tools/packdev` host tar · `tools/tg5040` device pack · `build/` objects and `out/`
  packs (both never committed).
- Reference engines are **read-only, never copy code** (plan.md §4): Simbuino4Web JS at
  `/home/willow/Arduino/Simbuino4Web-patched/Index_files/`, driven by `tests/golden/golden_trace.js`;
  Simbuino C# + datasheet PDFs at `~/prj/simbuino`.
- What the corpus means: the Gamebuino library at `~/Arduino/libraries/Gamebuino` (`settings.c` pin
  map, `battery.cpp`, `Gamebuino.cpp`) — the corpus .hex files are compiled from it.
- Device toolchain: `no_std/no_std.h` and `examples/hello_world` (pack format) on the device; the
  cross compiler/binutils live under `~/deploy` and `~/tools` on the build host.

## Working rules earned by measurement on this project

**Gates.** `make -j8` (must be warning-free) then `tests/run-tests.sh`. `rc=0` = every game ran at
full speed; `rc=1` = per-game halt lines + the final tally. The stage-8 by-design halts (`PC=0x3FFE`
in blocks/a2k/moumou — jumped into erased flash past the loaded image, the 0xFFFF tail word of a
4-word `jmp`) are the only expected failures. Never weaken a gate to get green: no artificial
`ran=true`, no gate edits. Changing what a gate accepts is the user's decision, not a fix.

**Commits.** Source + docs only, files related to the task, never `git add -A`. Never commit
session exports (`pi-session-*.html`, gitignored) and never commit dev-tool binaries
(`tests/probe_restart` binary is gitignored; its `.c` is tracked). Commit messages record what was
**measured** plus the repro command — a claim without its command is not a finding. Amend only
your own unpushed commits; shared history stays as is.

**Measure, then design.** Name the exact failing instruction (PC + opcode + register state) before
writing a fix: `tests/probe_restart <hex> 120 8=256 20=0` with `--watchpc=<word list>`,
`--deep=<addr>`, `--stream=from,to`. Hypotheses are cheap to hold and expensive to trust: several
"confirmed" ideas died to one measurement (SP width — the 12-bit and 16-bit models crash identically;
the key map — identical to the golden engine's; `std/ldd` sign — blocks.hex contains zero negative
displacements). Record what a hypothesis is **not**, with the command that shows it.

**Compare engines per frame, never per instruction.** Simbuino4Web's `RunTo` advances
`Clock += 4` per instruction, so a golden frame is ~66 666 instructions vs our cycle-exact
~133 000; the streams are not 1:1. `tests/golden/golden_trace.js` runs the golden engine's own JS
**read-only** (never copy it into `src/` — plan.md §4) and prints the same per-frame LCD-hash line
on both sides. Its init order is part of the model: decode the Bootloader .hex **before** the app
.hex, and it decodes its own .hex files (the app's `.bin` is not its input).

**Device logs.** Multiple last key presses are presses to leave the
emulator. A log line is evidence about a device run, not about the host repro; when the two
disagree, find the state divergence — real hardware is the tiebreaker, it runs the same code.

**Key encodings are two systems.** Probe masks are **joypad bit ids** (B=0 A=8 UP=4 DOWN=5 LEFT=6
RIGHT=7 X=9, plan.md §6.9); tg5040 pads are 10 GPIOs mapped to bits 2,3,4,5,6,7,9,10,11,13, so UP
= bit 4 (probe bit 3 is dead) and START = bit 13 has no joypad bit at all. Silent input is not
proof: a pad wired to a bit no consumer reads presses invisibly.

**Host tools on tg5040.** No stdin (`fgets()` returns immediately and the program falls through),
no `system()`. Arguments come from argv; packs generate them in `main.c`. A tool that needs file
paths must take them on the command line.

**stdio discipline.** `stderr` is line-buffered, `stdout` is not: when a `stdout` writer (an LCD
dump) ends with `write()` to fd 1, flush every `fprintf(stderr, ...)` breadcrumb **before** it, or
the log order lies (`src/log.c`'s breadcrumb mirror exists for this).

**Dev tools are not the library.** Probes attach bus hooks — detach them
(`gbuc_bus_attach_*(ctx, addr, NULL, NULL)`) before the measured section runs, and add probe APIs
as `probe_*` in the probe binary, never as engine APIs. An engine API with no caller is removed,
not commented (the dead `gbuc_turbo` precedent, plan.md §13).

**New engine features get a device-visible switch.** A feature whose effect shows in the device log
(the RST/CE/DC wiring: `RST low -> reset`, `Set VOP = 60`) separates wiring from behavior; a silent
feature is unverifiable. Wire a feature only when its signal is real — wiring the LCD CE for a panel
with no real 4-wire timing would produce frames the panel rejects.

**Model fidelity, in order:** real hardware, then the golden engine, then invent. When a feature is
unmodeled, say so in code and docs, and prefer the golden engine's hard-coded values (battery,
ambient light) over invented ones. Datasheet facts the golden engine ignores still bind us: the
11-bit SP with wrap (`sp_mask()` in `src/cpu.c` is the single mask point), `out SPL`/`out SPH` is
non-atomic, SRAM below 0x0100 is the register file, 0xFFFF = erased flash.

**Host disassembly.** This binutils has no `-I ihex` in plain `objcopy`; use
`arm-linux-gnueabi-objcopy`/`avr-objcopy`, then
`avr-objdump -b binary -m avr5 -D --start-address=0x… --stop-address=0x… file.bin`. The vector
table (words 0x00–0x32) is how you find which ISR a reset lands in; slots are word addresses
(0x16 = Timer1 COMPA, 0x20 = USART RX, 0x2A = ADC).
