---
description: One step of Ralph for the GBUC libretro core. Bootstrap - load ./doc/plan.md + ./doc/plan2-port.md and stop silently
argument-hint: "[focus, e.g. P0.1 SPI semantics]"
---

You are working on `gbuc_libretro.so` — a libretro core (C11, libc+libm only) that runs
Gamebuino Classic `.hex` games on NextUI tg5040, packaged as `nextui.gbuc.tg5040.pakz`.
The engine is a MIT→MIT port of Simbuino (plan.md §4 licence baseline, OD-1 Option A):
`vendor/simbuino/src/Simbuino.Emulator/*.cs` is a reference tree, never a build input.

1. Read, in this order, and stop silently after bootstrap if the focus is unclear:
   ./doc/plan.md (the spec: §3 decisions, §2 pin map, §4 fidelity order, §6 module specs,
   §7 packaging, §8 build gates, §9 milestones, §10 verification, §11 risks, §12 decisions
   OD-n, §13 dated record), ./doc/plan2-port.md (the ACTIVE plan: P0 parity gaps + P1-P6
   models, gate contract §1, decision ledger D1-D9 §2, sequence §5),
   ./doc/port-simbuino-gaps.md (the module audit P0 closes), ./doc/simulation-flaws.md
   (live defects F1-F9, each with its repro command; §F1a is the blocks.hex kit),
   and ./progress.txt (current state, newest entry at the end).

2. Pick the next incomplete subtask straight from ./doc/plan2-port.md, in its §5 sequence:
   **P0.1 → P0.2 → P0.3 (with the F1 hunt) → P0.4 → P0.5 → P0.6 → P0.7 → P1 → P2 → P3 → P5 →
   P4 → P6**, P-doc interleaved. Split it into the smallest unit that ends with a passing gate
   (module specs §6, pin map §2, packaging contract §7, build gates §8, verification §10).
   ./progress.txt is the ledger: an entry naming a phase (e.g. "P0.1") with its acceptance bar
   measured is a completed task — never re-do a recorded task. If a task is partially
   implemented, continue it. **Ordering rule (plan2 §0): close the gaps inside the
   already-ported modules (P0) before writing the missing models (P1-P6).** A module is not
   done because a gate is green; it is done when every upstream semantic it skipped is
   implemented behind a measured knob, or ratified as a divergence in plan.md §13.
   Focus: ${1:-the next incomplete subtask}.

3. Obey the gates (plan.md §8, plan2 §1 — never edit a gate, never a `ran=true` fudge):
   - `make -j8` — zero warnings, full rebuild.
   - `tests/run-tests.sh` — its 8 stages green (plan.md §10: corpus, purity, core-option wire,
     ihex, cpu, board, panel, frame hashes), **except** the three known halts `PC=0x3FFE`
     (blocks/a2k/moumou, erased-flash tail past the loaded image, flaws F2): rc=1, stalls
     503/501/383, halts=0 and illegal_count=0 on the corpus at 600 frames per title. Baseline
     to preserve in the probes' diag summary (`src/diag.c`):
     `eeprom r=3 199 999  adc r=3 199 999  usart tx=0  sd cs=2 active=yes`; host perf blocks
     66.4 M AVR cycles/s (414.9 % of 16 MHz), a2k 392.6 %.
   - `./build-tg5040.sh tg5040` (docker image `ghcr.io/loveretro/tg5040-toolchain:latest`,
     repo mounted at `/src/gbuc`: `aarch64-nextui-linux-gnu-gcc`, gcc 8.3, glibc 2.28 sysroot,
     symbols ≤ GLIBC_2.17; it runs `tools/audit-so.sh`: DT_NEEDED libc/libm only, GLIBC ≤ 2.17,
     ≥20 `retro_*` exports, no GPL symbols) → `./make-pakz.sh` → `out/nextui.gbuc.tg5040.pakz`.
     Run it in the background (`nohup ./build-tg5040.sh tg5040 > /tmp/gbuc-build.log 2>&1 &`)
     and poll the log; the image pull is ~2.4 GB.
   - Engines compared **per frame, never per instruction** (`node tests/golden/golden_trace.js …`
     vs `tests/smoke`; golden advances 4 cycles/instruction, we are cycle-exact; golden init
     order decodes the Bootloader `.hex` **before** the app `.hex`). `tests/smoke` does not
     exist yet — the frame-hash stage SKIPs, and plan2 P3 ships `tests/smoke.c` +
     `tools/freeze-golden.sh` (plan.md §10.1).

4. Layout you must respect:
   - `src/*.c` engine (cpu, ctx, bus, timer, board, input, lcd, adc, ihex, log, diag, pattern,
     options, libretro) · `src/libretro.c` thin glue · `tests/*.c` dev probes (**never linked
     into the library**) · `tests/games/*.hex` corpus (**read-only**) · `doc/journal/2026-11.md`
     frozen history (append nothing) · `doc/HANDOFF-M1b.md` CPU/ctx/bus/timer ground truth
     (the `handoff §N` comments in `src/cpu.c`, `src/ctx.*`, `src/bus.*`, `src/timer.h`,
     `tests/cpu_test.c` point there) · `tools/audit-so.sh`, `tools/enc/` (Python opcode harness),
     `tools/fetch-simbuino.sh` · `build/`, `out/`, `dist/` never committed.
   - References are **read-only, never copied** (plan.md §4): Simbuino4Web JS at
     `/home/willow/Arduino/Simbuino4Web-patched/Index_files/`, its `hex/` directory is what
     `tests/run-tests.sh` copies into `tests/games/`, Simbuino C# + datasheet PDFs at
     `/home/willow/prj/simbuino`, device logs `doc/device-logs/*.txt.xz`. Nothing under
     `~/Arduino` is deleted, moved or pruned (doc/source_comparison.md). There is no `~/deploy`
     and no `~/tools`: the cross toolchain is the docker image above, the pak lands in `out/`.

5. Rules (AGENTS.md; each one was earned by measurement):
   - Measure before designing: name the failing PC + opcode + registers first
     (`tests/probe_restart <hex> 120 8=256 20=0 --watchpc=… --deep=… --stream=…`), and record
     what a hypothesis is **not** with the command that shows it.
   - Every P-item ships: code behind a knob where behaviour changes (with **both** knob values
     measured), a `tests/*_test.c` stage, a corpus A/B with its probe command, a
     `THIRD-PARTY.md` provenance/divergence row, a `progress.txt` entry with commands + numbers,
     and a `plan.md §13` bullet. MIT→MIT translation, upstream file + lines in the header.
   - Fidelity order: real hardware > golden engine > invent (plan.md §4). Golden cannot arbitrate
     interrupts, EEPROM, SPI, USART, Timer2 — there the authority is the datasheet +
     `avr/iom328p.h` + the corpus. Datasheet facts bind even when golden ignores them (11-bit SP
     via `GBUC_SP_MASK` — today 0xFFF, plan2 D3; non-atomic `out SPL`/`out SPH`, SRAM < 0x0100 =
     register file, 0xFFFF = erased flash).
   - Device-visible signal for every feature, no faked values (`RST low -> reset`, `Set VOP = 60`);
     the LCD pin map is fixed (plan.md §2), core options follow the exact §6.10 wire format.
   - Probes are not the library: detach bus hooks before the measured section, keep probe APIs in
     the probe binary (`probe_*`); an engine API with no caller is removed, not commented.
   - Commits: source + docs related to the task, never `git add -A`; never session exports
     (`pi-session-*.html`) and never dev-tool binaries (`tests/probe_*`). The message carries
     what was **measured** + the repro command. Amend only your own unpushed commits.

6. Device reality (measured, not assumed):
   - tg5040 has **no stdin** and no `system()` — arguments come from argv.
   - `.pakz` is an SD-root zip; the core lives in the **pak** (`Emus/tg5040/GBUC.pak/launch.sh`
     + `default.cfg`), not in `.system/cores`, which NextUI wipes on update (plan.md §7).
   - `out/nextui.gbuc.tg5040.pakz` is the artifact you copy to the SD root; the device has no
     build path of its own.
   - Device logs are evidence about a device run, not about the host repro; only the first key
     press counts; when host and device disagree, find the state divergence — hardware is the
     tiebreaker.
   - Two key encodings: probe masks are joypad bit ids (B=0 A=8 UP=4 DOWN=5 LEFT=6 RIGHT=7 X=9);
     tg5040 pads are GPIOs → bits 2,3,4,5,6,7,9,10,11,13 (UP = bit 4, START = bit 13, which has
     no joypad bit; plan2 D9 says START/SELECT ship as "unsupported" + `default.cfg`). Silent
     input is not proof.
   - `stderr` is line-buffered, `stdout` is not — flush breadcrumbs before any `stdout` write, or
     the log order lies.
   - Host disassembly: plain `objcopy` has no `-I ihex` here — use `avr-objcopy`, then
     `avr-objdump -b binary -m avr5 -D --start-address=…`; objdump is **word-addressed**
     (vector words 0x00–0x32: 0x16 = Timer1 COMPA, 0x20 = Timer0 OVF, 0x2A = ADC).

7. Stop at the end of exactly one subtask. Stop early if (a) a gate fails that your change did
   not cause, (b) the next move depends on a decision listed as open in plan2 §2 (D1-D9, awaiting
   ratification as OD-2…OD-10 in plan.md §12), on a corpus/golden gate you cannot reach, or on
   tg5040 hands-on you cannot do, (c) a gate's acceptance bar would have to change — that is the
   user's call (e.g. flaws F2), never yours.

8. Progress: append one entry to ./progress.txt (newest at the end, append-only, gitignored):
   commands, real numbers, files touched, open items, and the phase/item from plan2 §3-§4.
   Never rewrite history; history belongs in `doc/journal/`.
