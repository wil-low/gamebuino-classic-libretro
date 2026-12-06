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
  `doc/device-logs/*.txt.xz`. How to record the next one, the log-size budget and the parked status
  (at 35–37 % of real time a 60 s wall run is ~22 s of gameplay): **`doc/device_runs.md`**. For the
  braverats freeze read **`doc/braverats_freeze_handoff.md`** first (§F12's handoff: repros, ruled-out
  list, candidates C-A/C-B, patch plan).
- **`doc/sdcard.md`** — the SD-card design study and the **deferral** (plan.md §12 **OD-8**): what a `.SAV`
  really is (the LOADER's EEPROM dump of *another* game), the Simbuino C#/JS comparison (both read-only),
  the accepted shape **shared `Saves/GBUC/sdcard.img`, not a folder, not per-ROM**, the P4a/b/c split, the
  CS census that decided it and the reopen triggers. Read it before any `sd` work.
- **`doc/HANDOFF-M1b.md`** — CPU/ctx/bus/timer port ground truth; the `handoff §N` comments in
  `src/cpu.c`, `src/ctx.*`, `src/bus.*`, `src/timer.h`, `tests/cpu_test.c` point here.
- **`doc/source_comparison.md`** — which host Gamebuino tree is which version, the binary
  fingerprint that dates each corpus `.hex`, and the rule that nothing under `~/Arduino` is
  deleted, moved or pruned. Corpus build root: `~/Arduino/libraries/Gamebuino`
  = `Rodot/Gamebuino @ 599123a` (2015-07-29).
- Layout: `src/*.c` engine · `src/libretro.c` thin glue · `tests/*.c` dev probes (never linked into
  the library) · `./build-tg5040.sh` + `./make-pakz.sh` + `tools/audit-so.sh` (§8 audit) +
  `tools/enc/` (Python opcode harness) · `build/` + `out/` + `dist/` never committed · corpus
  `tests/games/*.hex` **read-only**.
- **Publishing is a separate repo (`../nextui-gbuc-pak`) and the `.so` is always a hand build.**
  `./publish.sh` copies a *verified* artifact set there (`pak.json`, generated `README.md`, licence set,
  `pak/{launch.sh,default.cfg}`, `GBUC.pakz` + `.sha256` as **release assets**) and **compiles nothing**;
  it refuses to copy an archive it cannot tie to the audited core. Never hand-copy into the publishing
  repo. Contract + references: `doc/publishing.md` Part 2, plan.md §7/§13.
- References are **read-only, never copied** (plan.md §4): Simbuino4Web JS at
  `~/Arduino/Simbuino4Web-patched/Index_files/` (driven by `tests/golden/golden_trace.js`),
  Simbuino C# + datasheet PDFs at `~/prj/simbuino`, gbsim/simavr behaviour notes only.
- Device toolchain: the docker image `ghcr.io/loveretro/tg5040-toolchain:latest` that
  `./build-tg5040.sh` runs (repo mounted at `/src/gbuc`, `aarch64-nextui-linux-gnu-gcc` 8.3,
  glibc 2.28 sysroot, symbols ≤ GLIBC_2.17) → `build/cross/tg5040/gbuc_libretro.so` →
  `out/nextui.gbuc.tg5040.pakz`. NextUI's pack shape: `no_std/no_std.h` + `examples/hello_world`
  (read-only reference). No `~/deploy`, no `~/tools`.

## Rules earned by measurement here

- **Gates:** `make -j8` (warning-free) then `tests/run-tests.sh`; `rc=0` all games full speed,
  `rc=1` halt lines + tally. Ratified 2026-11-26 (plan.md §12 OD-11): **`rc=0` with `halts=0` on all five gate
  titles and all golden frame hashes matching** — the old "three `PC=0x3FFE` halts (blocks/a2k/moumou)" expectation is
  dead text (`GBUC_LOADER_SHIM=1` answers the vector). The frame-hash stage SKIPs
  (`tests/smoke` + `tools/freeze-golden.sh` land with plan2 P3). Baseline numbers: plan2 §0.
  Never weaken a gate to get green; changing what a gate accepts is the user's call.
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
- **Two key encodings:** probe masks are joypad bit ids (B=0 A=8 UP=4 DOWN=5 LEFT=6 RIGHT=7 X=9) —
  **given as `1<<id` in argv**: A is `256`, UP is `16`, B is `1`;
  tg5040 pads are GPIOs → bits 2,3,4,5,6,7,9,10,11,13 (UP = bit 4, START = bit 13, which has no
  joypad bit). Silent input is not proof.
- **A probe mask is a bitmask, not an id: `A = 256`, `UP = 16`, `B = 1`.** Measured 2026-11-28 on
  braverats: `tests/probe_restart <hex> 1200 60=8` presses **nothing** (bit 3 = START, and
  `src/input.c` `pad_key[3] = -1`), so the title screen never starts and every `--watchpc` on the
  game code reports 0 hits — that reads exactly like "the code is never reached". Write `60=256`.
  Before believing any 0-hit/watchpc/panel measurement, prove the press landed: use `60=256 62=0`
  and confirm a state change (title → game) in the panel or in a watched PC.
- **tg5040 has no stdin and no `system()`** — arguments come from argv.
- **stdio:** `stderr` is line-buffered, `stdout` is not; flush breadcrumbs before any `stdout`
  write, or the log order lies.
- **Probes are not the library:** detach bus hooks before the measured section, keep probe APIs in
  the probe binary (`probe_*`); an engine API with no caller is removed, not commented.
- **Clean dev binaries by exact name, never with a `tests/probe_*` glob.** Measured the cost on 2026-11-30:
  `rm -f tests/probe_*` deletes the **tracked `tests/probe_*.c` sources** (the gate then reports 13 `D` entries;
  they came back with `git checkout -- tests/probe_*.c`). Dev tools are rebuilt by name (`make tests/probe_restart`),
  so delete them by name too, and check `git status --short` after any cleanup glob.
- **New features get a device-visible switch** (`RST low -> reset`, `Set VOP = 60`); wire only real
  signals. Narrowed by plan.md §12 **OD-14** (2026-11-30): an axis whose measurements already settled the answer
  ships as a **code default** with its A/B as a build knob (`GBUC_AUDIO_DCBLOCK`, `GBUC_LOADER_SHIM`), not as a
  menu entry — the shipped menu is **2 options** (`gbuc_lcd_contrast_ramp`, `gbuc_logging`), and
  `tests/run-tests.sh` stage 2b fails if a settled axis's key
  (`gbuc_audio_dcblock`, `gbuc_audio_pace`, `gbuc_loader`, `gbuc_audio_enabled`, `gbuc_audio_volume`,
  `gbuc_lcd_gray_blend`, `gbuc_rng_seed`, `gbuc_step_batch`, `gbuc_twi`) reappears in the payload. Count history: 8 → 7 (OD-14) → 5
  (OD-15) → **3** (plan.md §12 **OD-17**, 2026-11-28: gray blend and RNG seed left the menu, the blend depth
  stays 3 in code — inert, no consumer — and the RNG mode stays `random`; `gbuc_options_read()` asks for
  neither key, so a stale `minarch.cfg` cannot move the machine) → **2** (plan.md §12 **OD-18**, 2026-11-28:
  the step batch left the menu as `GBUC_STEP_BATCH = 16` in `src/ctx.h`, because the measured curve saturates
  and 16 is the smallest value the device anchors put over the 16 M cycles/s gate) → **3** (plan2-port §4 P4b,
  2026-12-05: `gbuc_sd_enabled` joined the menu — the one axis the measurements have **not** settled, so it is a
  switch and not a code default; no shipped title is known to drive CS active) → **3** (plan.md §12
  **OD-28**, 2026-12-06: the TWI master ships as the code default `GBUC_TWI = 1` with `-DGBUC_TWI=0` as the
  measuring stick — the answer is hardware-derived (a bus with no subscriber NACKs every address phase), so
  it is not a player-facing axis; `gbuc_twi` is in the forbidden list above and the menu stays 3).
  Adding an option moves stage 2b's count constant, and an axis with no consumer gets no knob either
  (there is nothing to A/B).
- **The TWI master is modelled with NO subscribers (plan.md §12 OD-28, flaws §F22):** `src/twi.c` answers
  Table 20-7 (`0x08`/`0x10`/`0x20`/`0x30`/`0x48`/`0x58`/`0xA0`), self-clears `TWSTA`/`TWSTO`, raises
  `TWINT`, and the dispatcher's TWI row (word `0x30`, flag `TWCR.7`, enable `TWCR.0`) sits **inside the
  knob** — with the row unconditional the guest's own `sts TWCR, 0xD1` arms the vector and `GBUC_TWI=0`
  stops reproducing the machine it measures. `B-RALLY.HEX` is the title that proved it: knob 0 pins on
  word `0x0A53` (the Wire bus-wait) with `sd cmd0=0`, knob 1 has 0 hits there and drives the card
  (`cmd0/8/16/55/ACMD41` + 34×`CMD17`). An ADXL345 device model is **not** built (tg5040 has no
  accelerometer; golden has no TWI device at all and the corpus ships a WIREON-off B-Rally build).
- **No bootloader, no loader (plan.md §12 OD-11, menu closed by **OD-14**):** the core ships and reads **no**
  `gamebuino_boot.hex`; word `0x3FFE` is answered by our own `ret` — `GBUC_LOADER_SHIM = 1` in `src/board.h` is the
  machine's default (the erased-vector measuring stick is `-DGBUC_LOADER_SHIM=0`, gated by `tests/board_test`
  stage 20), so GBUC *is* a console with no card and no
  `LOADER.HEX` (the library's own documented fallback: pressing C shows "No SD card or no LOADER.HEX"). SPM
  self-programming, the WDT reset, the `SP=RAMEND-9` repoint and SD/FAT16 are out of scope and stay named as such.
  SD work: **P4b (read-only card) is built** (plan2-port §4 P4b, 2026-12-05: `src/sd.c`, the shared
  `Saves/GBUC/SDCARD.IMG`, the `gbuc_sd_enabled` menu row, `tools/mksdimg.sh`, `tests/sd_test`), **P4c
  (writes) and P5 (the loader's `.SAV` path) stay closed** — do not restart them without the owner. The
  The **CE-axis ruling is RATIFIED** (plan.md §12 **OD-25**, 2026-12-05: "One SPI bus, now two
  subscribers — make changes to support both lcd and sd card"): each device gates itself on its own
  chip select — panel on CE/PC1 (`GBUC_LCD_CE_GATE = 1`), card on CS/PB2 — with D5's record shape kept
  as `-DGBUC_LCD_CE_GATE=0` and asserted on both knobs. MISO contention with both selects active is
  unmodelled and named (`tests/sd_test` leg 14d).
- **Fidelity order:** real hardware > golden engine > invent. Unmodelled says so in code and docs;
  datasheet facts bind even when golden ignores them (11-bit SP via `GBUC_SP_MASK`, today 0xFFF —
  plan2 D3; non-atomic `out SPL/SPH`, SRAM < 0x0100 = register file, 0xFFFF = erased flash).
- **Host disassembly:** plain `objcopy` has no `-I ihex` here — use `avr-objcopy`, then
  `avr-objdump -b binary -m avr5 -D --start-address=…`; objdump is **word-addressed**; vector words
  0x00–0x32 say which ISR a reset lands in (0x16 = Timer1 COMPA, 0x20 = Timer0 OVF, 0x2A = ADC).
- **Compile-time knobs need a wiped object tree — and the cross build has its OWN tree.** Measured
  2026-11-28: `./build-tg5040.sh` writes `build/cross/tg5040/obj`, so `rm -rf build/obj` does **not**
  wipe it; a knobbed cross build over those objects produced a `.so` with the shipped side's md5, and
  the device rule A/B compared one machine against itself. `build-tg5040.sh` now wipes
  `build/cross/tg5040/obj` itself when `GBUC_EXTRA_CFLAGS` is set **or** `GBUC_WIPE=1`; always verify a
  knobbed device side by the inner `.so` md5 (`unzip -o -d /tmp/x out/<side>.pakz && md5sum
  /tmp/x/Emus/tg5040/GBUC.pak/gbuc_libretro.so`), never by the `.pakz` md5 alone.
- **…the host half of that rule.** `CFLAGS ?= ... ; CFLAGS += $(EXTRA_CFLAGS)` means
  `make EXTRA_CFLAGS=-D<KNOB>=1` reuses `build/obj/*.o` (no flag in the `.d` files) and probe rules write to
  `tests/`, not `BUILDDIR`. `rm -rf build/obj` (plus the probe binaries) **before and after** any flag
  experiment; a "knobbed" measurement identical to the default means stale objects, not an inert knob.
