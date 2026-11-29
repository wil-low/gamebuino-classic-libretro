# Gamebuino Classic (GBUC) — NextUI emulator pak

`gbuc_libretro.so`: a libretro core (C11, libc + libm only) that runs Gamebuino
Classic game images (`.hex`) on NextUI tg5040 (Trimui Smart Pro / Trimui Brick),
shipped as `nextui.gbuc.tg5040.pakz`.

Spec: [`doc/plan.md`](doc/plan.md) · interview record: [`doc/GRILL-ME.md`](doc/GRILL-ME.md)
· progress ledger: `progress.txt` (not committed)

**Current status: M1-b engine complete — the ATmega328P interpreter executes the
corpus (blocks.hex/a2k.hex 10000 steps, illegal_count 0; plan.md §6.2, handoff §8-§9).**
The core decodes a `.hex` into the 32 KB flash image, validates it (record types, the
`0x7800` boot region, the reset vector) and reports a CRC32 + size for the save-state
header (§6.11); `struct gbuc_ctx` now owns flash/RAM/EEPROM/IO with the bus hook tables
and the timer scheduling constants (handoff §6/§7). It still draws the fixed 84x48 test
card, reports the §6.10 core-options menu, polls input, and emits 735 audio samples per
frame from the OCR2B duty stream (plan.md §6.5, plan2-port §4 P3 unit 1, `src/audio.c`), handed
to the frontend as 735 **stereo** frames (`L = R =` the sample — libretro's batch unit is a pair of
`int16_t`, plan2-port **D28**):
the ATmega decoder (`src/cpu.c`) is the rest of this M1 unit.

| | |
|---|---|
| Console | [Gamebuino Classic](http://legacy.gamebuino.com/Main_Page.html) — the 2014 board: ATmega328P @ 16 MHz, Nokia 5110 / PCD8544 84x48 (its legacy wiki is linked; plan.md §2) |
| Core name / tag | `gbuc` / `GBUC` |
| Content | `.hex` (Intel HEX), loaded at flash `0x0000`, no bootloader |
| Screen | 84x48, 7:4, square pixels, no border, 60 fps |
| Audio | mono 44.1 kHz — 735 samples per frame, from the OCR2B duty stream (§6.5) |
| Licence | MIT, Copyright (c) 2026 Andrii Ivushkin, derived from [Simbuino](https://github.com/Myndale/Simbuino) (MIT) — see [`NOTICE`](NOTICE), [`THIRD-PARTY.md`](THIRD-PARTY.md) |
| Names / brands | Gamebuino, NextUI/tg5040/Trimui, libretro, Simbuino and the LGPL Gamebuino library belong to their owners; the shipped samples are the core author's own games — [**Names and brands**](#names-and-brands-whose-name-is-whose) / [`THIRD-PARTY.md` §7](THIRD-PARTY.md) |

## Install

<!-- BEGIN INSTALL -->
### Install (NextUI tg5040 — Trimui Smart Pro / Trimui Brick)

1. Copy `nextui.gbuc.tg5040.pakz` to the **root** of the SD card (not into a folder).
2. Reboot the device. NextUI's boot script unzips every `*.pakz` on the SD root,
   writes its log to `.userdata/tg5040/logs/GBUC.txt`, and deletes the archive.
3. Games appear under `Games → tg5040 → Gamebuino Classic (GBUC)`.
   The pak ships **two samples**: `BRAVERAT.HEX` and `MOUMOU.HEX` — the test-corpus titles
   `braverats.ino.hex` / `moumou.ino.hex`, copied byte-for-byte under **8+3 (DOS) names**,
   which is the device's filename limit (plan.md §12 **OD-19**). Add your own `.hex` files to
   `Roms/Gamebuino Classic (GBUC)/` on the SD card, and keep those names 8+3 too — the legacy catalogue of
   downloadable Gamebuino Classic games is http://legacy.gamebuino.com/classic_games/index.html, and a
   `.hex` from there is exactly what this core runs (the games belong to their authors, plan.md §4). The other
   corpus titles (`blocks.hex`, `a2k.hex`, `sndfx.ino.hex`) are **gate titles, not shipped**
   (plan.md §10.4): the shipped samples are no longer the corpus.
   **Updating from an older pak:** NextUI's boot script merges the archive, it does not delete, so
   remove the old `blocks.hex`, `a2k.hex`, `sndfx.ino.hex`, `braverats.ino.hex`, `moumou.ino.hex`
   from `Roms/Gamebuino Classic (GBUC)/` yourself — a game's EEPROM file is named after the ROM
   (plan.md §6.6, `Saves/GBUC/<rom>.SAV`), so the renamed titles start from a fresh
   `Saves/GBUC/BRAVERAT.SAV` / `MOUMOU.SAV`, and the old save files (`*.eeprom`, the name this core
   used before 2026-11-29, and the long-named ones) are left behind unread.
4. Exit a game with the **Menu** button (NextUI handles the exit; the core adds
   nothing, plan.md §3 turn #18).

**Manual install (faster iteration):** copy `Emus/tg5040/GBUC.pak/` and
`Roms/Gamebuino Classic (GBUC)/` straight onto the SD card root and restart
NextUI — no reboot round-trip.

**Uninstall:** delete

```
/mnt/SDCARD/Emus/tg5040/GBUC.pak
/mnt/SDCARD/Roms/Gamebuino Classic (GBUC)
/mnt/SDCARD/.userdata/tg5040/GBUC-gbuc
/mnt/SDCARD/.userdata/tg5040/GBUC
```

### v1 caveats (verbatim, plan.md §1/§7)

- **No SD card emulation (read *and* write).** Deferred by decision (plan.md §12 **OD-8**, 2026-11-26):
  no shipped title drives the card-select pin (PB2) active, and the `.SAV` files a card would hold are the
  LOADER's EEPROM dumps — the app that writes them is not part of this pak. Game saves are covered by the
  per-ROM `.SAV` file and by savestates. What the core does today with PB2 is **count** it (the
  `sd cs=… active=…` column of its log line); §6.7's freeze notice is specified but not built. Design and
  the reopen triggers: `doc/sdcard.md`.
- No battery/ADC telemetry, no I2C/TWI, no USART, no backlight control
  (brightness is NextUI's).
- tg5040 only: no tg5050 / h700 builds.
- No `.media` box art, no overlays, no shader presets, no Pak Store submission.
- Savestates are refused across games (the state header carries the ROM CRC/size).
- **No Start and no Select** — the Gamebuino has 7 switches: 4-way + A + B + C.
  A→A, B→B, C→X (`default.cfg` binds them explicitly). The pak's Control page declares
  **L1, R1, L3, R3 as `NONE`** (no function: the console has no such switch) and keeps
  L2/R2 bound-but-unused (plan.md §6.9).

### Names and brands (whose name is whose)

- **Gamebuino** is the trade name of **Papillon Ingénierie SAS** (Saint-Étienne, France) — the company
  that designs and sells the Gamebuino consoles, "exercant son activité sous le nom commercial
  « GAMEBUINO »" per its legal notice (https://shop.gamebuino.com/en/content/2-legal-notice; the French
  text governs). This pak is an **independent emulator**: **not affiliated with, endorsed by, sponsored
  by, or approved by** Gamebuino / Papillon Ingénierie SAS, and no endorsement is suggested. The name is
  used nominatively, only to say which console the core emulates (the tag `GBUC`, the folder
  `Roms/Gamebuino Classic (GBUC)/`, the words "Gamebuino Classic").
- "Gamebuino Classic" here names the **2014 board**: ATmega328P @ 16 MHz, 84x48 Nokia 5110 / PCD8544
  panel (plan.md §2), the machine documented at the legacy wiki http://legacy.gamebuino.com/Main_Page.html
  (the same site whose Memory page defines the `.SAV` convention this core follows, plan.md §6.6). It is
  **not** the 128x64 ST7565 machine that carries the same name today.
- **NextUI**, **tg5040**, **Trimui Smart Pro** and **Trimui Brick** are the device ecosystem's names,
  trademarks of their respective owners; GBUC is a community pak for tg5040, not an official NextUI part.
- **libretro** is the API of the libretro / RetroArch team; `src/libretro.h` is their MIT header copied
  verbatim with its notice intact (`THIRD-PARTY.md` §2).
- **Simbuino** is Mark Feldman's (Myndale) emulator — MIT, and the engine this core translates
  (`THIRD-PARTY.md` §1, `LICENSE.TXT`).
- The **Gamebuino library** the games are compiled against is **LGPL-3.0, © Aurélien Rodot** (its tree
  ships `lgpl-3.0.txt`). GBUC links **no** library code (libc + libm only, the §8 audit) and a `.hex` is
  a program *compiled from* that library, not a link of it (`THIRD-PARTY.md` §4/§5).
- The two sample games in this pak — **`BRAVERAT.HEX` and `MOUMOU.HEX` — are the core author's own games**
  (Andrii Ivushkin, plan.md §12 **OD-19**). They were published by their author on **GitHub only** — never
  on gamebuino.com — so the site's shared-creation terms (legal notice Art. 9) attach to nothing here, and
  shipping them in this pak is the author's own permission. The other corpus titles (`blocks.hex`,
  `a2k.hex`, `sndfx.ino.hex`) belong to their respective authors, are gate titles (plan.md §10.4) and are
  **not shipped**.

## AI-assisted development

**This project was developed primarily with AI coding agents, under human direction and review.**
In plain terms: the source code was written by agents, not typed by hand by the author — and the author
is the one who decided what it does, and is responsible for it.

- **The author's part** is everything that determines the software: the target behaviour and the hardware
  facts, the architecture and module boundaries, every technical decision (each one is written down with a
  number in `doc/plan.md` §12), the toolchain, the gates, the **testing on the real device** (tg5040 runs,
  log captures), the reproduction and diagnosis of failures, and the acceptance of every change.
- **The agents' part** is the production of code and prose: implementation, refactoring, debugging drafts,
  documentation drafts.
- **No agent output was treated as authoritative.** A change lands only after it is measured: the gate
  (`tests/run-tests.sh` — 23 stages, frame hashes, per-title exit codes, warning-free build) and, for
  device behaviour, a run on real hardware. The measurement rules the project follows are in `doc/`.
- The author is the maintainer and the liable party for this code, its licence notices and its bugs.
  Issues and pull requests are handled under the same rule; contributors stay responsible for what they
  submit, AI-assisted or not.

We do not enumerate the models, tools or prompt counts: the disclosure that matters is who is responsible
and how the result was verified.
<!-- END INSTALL -->

## Building

```sh
make -j$(nproc)          # host: build/gbuc_libretro.so (+ tests/smoke when present)
./tests/run-tests.sh     # corpus + purity + frame hashes (plan.md §10)
./tools/audit-so.sh build/gbuc_libretro.so
./build-tg5040.sh        # cross: build/cross/tg5040/gbuc_libretro.so + §8 audits
./make-pakz.sh           # out/nextui.gbuc.tg5040.pakz
```

Cross builds use NextUI's toolchain image
`ghcr.io/loveretro/tg5040-toolchain:latest` (aarch64, glibc 2.28 sysroot, gcc 8.3).
Build gates (plan.md §8, enforced by `tools/audit-so.sh`): DT_NEEDED is libc/libm
only; highest `GLIBC_*` symbol ≤ 2.17; ≥ 20 exported `retro_` functions.

The `.hex` gate games are third-party binaries: `tests/run-tests.sh` copies them
from a local Simbuino4Web checkout (`GBUC_HEX_SRC` overrides the source path) and
they are never committed. Of that corpus only the two titles the **author wrote**
(`braverats.ino.hex`, `moumou.ino.hex`) ship in the pak; `blocks.hex`, `a2k.hex`,
`sndfx.ino.hex` are gate-only. `vendor/simbuino/` is a pinned, read-only C# reference —
never compiled, never shipped (`tools/fetch-simbuino.sh`).

### Preview on the host (dev tool, needs ffmpeg)

A libretro core draws nothing by itself, so `tools/host-view.sh` plays the minarch
role on the host: `tests/hostview.c` `dlopen()`s `build/gbuc_libretro.so`, supplies
the environment/video/audio/input callbacks, runs frames and writes each one as a
scaled PPM; the script encodes `out/hostview/gbuc.mp4` (+ `--gif`) and can play it
(`--play`). It is not in `make all`, it ships in nothing, and it gates nothing.

```sh
./tools/host-view.sh                                   # 180 frames of the M0 card
./tools/host-view.sh -n 240 -r tests/games/a2k.hex -s 8 --gif --play
./tools/host-view.sh --opts "gbuc_logging=On" \
                     --opts2 "gbuc_logging=On;gbuc_lcd_contrast_ramp=High" \
                     --switch-frame 100               # proves the options pipeline
```

Printed summary: core name/version, base geometry, aspect, fps, sample rate, the
accepted pixel format, wall fps, the audio RMS per frame, and the **audio delivery census** — the batch
sizes in stereo frames (`min`/`max`), how many ms of audio the run delivered against the wall time it
spent, and whether `L != R` anywhere. `--dwell MS` spends wall time per frame on purpose, which
reproduces the tg5040's "core cannot reach 60 fps" condition on the host (measured on the shipped
build: 22 fps wall at 41 ms/frame → **37 %** of the audio consumed; the 735-stereo-frames batch size
is the contract on both the fast and the slow side).

## Core options (plan.md §6.10)

minarch shows these under **Emulator → Options** (persisted in
`.userdata/tg5040/GBUC-gbuc/minarch.cfg`):

| Option | Values | Default (menu preselect) |
|---|---|---|
| `gbuc_lcd_contrast_ramp` | Low / Normal / High | **Low** |
| `gbuc_logging` | On / Off | Off |

The value labels are capitalized, and the menu's preselect is `Low` (plan.md §6.10, 2026-11-29). The
contrast **index** is the same value the old labels used (`Low`=0, `Normal`=1, `High`=2) and the core's own
code default stays `1` = Normal: a frontend that answers nothing (`tests/smoke --settings=defaults`, the gate)
still runs Normal, measured — `tests/smoke tests/games/moumou.ino.hex 60 --settings=defaults` is
`fbhash=D86D3F69 halts=0` with the old labels and with the new ones. What moves is the **device** preselect,
which minarch takes from `default_value`: the shipped machine now starts at Low.

No frameskip, no CPU % / turbo option in the shipped menu, no **Step batch** row (plan.md §12
**OD-18**, owner's ruling 2026-11-28: "make 16 as define in code, remove Step batch emulator option") and —
since plan.md §12 **OD-17** (same ruling day) — no **LCD gray blend** and no **RNG seed** row: a monochrome panel
has no gray to blend (the library's 4-shade appearance *is* fast black/white switching, so the
option moved nothing on screen), and the seed has no player-facing answer. Both stay in the code:
`gbuc_opt.gray_blend = 3` (§6.10's recorded depth, inert — `src/lcd.c` composes 1-bit and nothing
consumes the field until the M2 temporal blend lands) and `gbuc_opt.rng_mode = 1` = **random**,
which is what a real console does (it seeds `random_register()` from ADC noise). They are seeded by
`gbuc_options_set_defaults()` and `gbuc_options_read()` never asks the frontend for them, so a stale
`minarch.cfg` entry for a removed key cannot move the machine.

**The step batch is a code default of 16 (plan.md §12 OD-9 (b) + **OD-18**, plan2-port §2 D30).**
The batch amortizes the timer + interrupt service over n instructions; `n = 1` is the licence source's own loop
(`AtmelProcessor.cs:125-153` `Step()`) and stays the `-DGBUC_STEP_BATCH=1` side. Simbuino4Web amortizes over 64
(`AtmelProcessor.js:179-193`). Measured, host, `tests/probe_batchspeed` (board path, `--batch=<n>`, 120 frames):
n = 1 → **146 M** AVR cycles/s, 8 → 151, 16 → 151 (mean batch 12.1 instructions), 32 → 151, 64 → 151,
128 → 148, 256 → 146 — the curve saturates (the early ends cap a batch at ~24 instructions) and the marginal
gains are ×1.18 at 16, ×1.07 at 32, ×1.05 at 64, ≤ ×1.02 past that. Measured on tg5040 (moumou, 30 `perf:`
samples per value, 2026-11-27/28): **8 = 64 % of the 16 M gate (worst case 92 % of real time), 16 ≈ 103 %,
32 ≈ 106 %, 64 = 109 %**, `halts=0 stalls=0` at every value, 101STARS unchanged at 64. Above real time tg5040
does not throttle, so the surplus is gameplay tempo, not a lower bill: **16 is the smallest value that clears
the gate in its worst case**, which is the choice rule. What it costs, measured: an interrupt is taken up to
n-1 instructions late, so the picture/audio phase moves — 101STARS on 43 of 120 frames **already at n = 8**;
the 266 666-cycle frame budget stays exact at every n (the batch is capped inside the slice, overshoot ≤ 3
cycles, `tests/cpu_test` stage 11), and the gate rows (cycle totals, panel bytes, `isr=`) are identical at
1, 16 and 64 on all five titles. The A/B is the build knob `-DGBUC_STEP_BATCH=<n>` (wipe the object tree) plus
`tests/probe_batchspeed … --sweep=1,8,16,32,64,128,256`, which measures any value 1..256 with no rebuild.

**Five switches left the menu on 2026-11-30 (plan.md §12 **OD-14** and **OD-15**) and two more on
2026-11-28 (plan.md §12 **OD-17**); the menu carries no axis whose answer the machine has already
settled:**

| Axis | Where the default lives | Shipped value | The A/B is a build |
|---|---|---|---|
| Speaker enable | `GBUC_AUDIO_ENABLED`, `src/audio.h` | 1 = the frame's 735 samples are emitted | `-DGBUC_AUDIO_ENABLED=0` (host: `tests/smoke --audio=0`) |
| Speaker level | `GBUC_AUDIO_VOLUME`, `src/audio.h` | 100 = unity gain | `-DGBUC_AUDIO_VOLUME=80` (host: `--vol=N`) |
| Speaker DC-block | `GBUC_AUDIO_DCBLOCK`, `src/audio.h` | 1 = enabled | `-DGBUC_AUDIO_DCBLOCK=0` |
| Audio pacing | the delivery contract itself, `src/libretro.c` | 735 stereo frames per frame | removed (one shape) |
| LOADER vector at word `0x3FFE` | `GBUC_LOADER_SHIM`, `src/board.h` | 1 = shim (our own `ret`) | `-DGBUC_LOADER_SHIM=0` |
| Step batch (**OD-18**) | `GBUC_STEP_BATCH`, `src/ctx.h` | 16 instructions per timer+interrupt service | `-DGBUC_STEP_BATCH=1` = the licence source's loop; `tests/probe_batchspeed` measures any n 1..256 |

The speaker pair (**OD-15**, owner's ruling 2026-11-30: "remove emulator options: Audio, Audio Volume,
keep defaults in code: enabled and 100") is on at full drive: the core emits the model's own level
(`sample * 100 / 100`), and the mapping's ±8192 scale (plan.md §6.5) means no level can clip. The
mute axis came back a **NULL** on the device — the tg5040 buzzed with the speaker off as with it on
(flaws **F11** items 2-3) — so neither axis had a player-side answer left to give. `100` is 25 % louder
than the `80` the menu shipped before, and the plan.md §10.1 snapshot is **re-frozen on it**
(2026-11-30): `tests/golden/hashes.txt` now reads `audio_rms` 2093 / 2041 / 2093 / 2081 / 7142 (erased)
and 2093 / 2041 / 2093 / 2081 / 7235 (page), with every panel, EEPROM, cycles and halts value identical
to the previous snapshot — 6010 of its 6020 rows moved, all of them in the audio column (plan.md §12
OD-15 carries the measurement; the approval is the file's `# APPROVAL:` line).

The DC-block (flaws **F11**, decision **D27**) subtracts the running mean of every level the model
has played; `-DGBUC_AUDIO_DCBLOCK=0` plays the mapped duty as-is, which is what the golden engine's
own `AudioPlayer` emits. The device A/B of that axis came back a **NULL** — the tg5040 buzzed on both
sides — and the frame-shape measurements are in `src/audio.h`, so the axis is a fidelity question for
the code, not a taste question for the player (`tests/board_test` stage 16 A12 witnesses both sides).

Audio pacing (decision **D28**) was the delivery-axis switch: `on` spread each frame's samples over
the frame's measured wall time, which raised the audio the frontend consumes from 37 % to 95 % at the
reproduced tg5040 rate, and the owner's device verdict was that **`off` sounds more accurate**
(flaws **F11** item 11). The shipped delivery is therefore `off`'s stream alone — exactly 735 stereo
frames per frame, plan.md §5 — and the wall-time spread is gone from the code with it.

The LOADER vector (plan.md §12 **OD-10/OD-11**) answers the library's `icall` to flash word `0x3FFE`
(the C key on a title screen). GBUC ships and reads no bootloader, so game switching is the frontend's
job and the vector only has to answer: `shim` = our own `ret`, the case the library's own "No SD card
or no LOADER.HEX" screen covers. `off` — the erased vector, where a loader call lands the way an
app-only image would leave it — is the measuring stick, kept as the build knob.

**The gray-blend depth and the RNG mode (plan.md §12 OD-17, owner's ruling 2026-11-28: "the LCD gray
blend option shows no difference; gray on a monochrome panel is simulated by fast switching between
black and white, there is nothing to improve — remove it, and remove the RNG seed line too, keeping
`random` in code").** The option was honest about an unshipped feature: the §6.4 temporal blend is the
M2 unit, so every value of `gbuc_lcd_gray_blend` composed the same 1-bit picture, and the panel's
4-shade look comes from the library's own dithering, which the core renders exactly. The fields stay in
`gbuc_options` (blend depth 3, RNG mode `random`) so the M2 blend and the ADC-noise seed have their
named home; they have **no build knob**, because with no consumer there is nothing to A/B — the A/B is
the implementation, not a flag. `tests/run-tests.sh` stage 2b registers 2 options and fails if any
removed key (gray, rng, step batch) reappears in the payload.

**Measured on tg5040 (plan.md §10.2):** 5.26-5.97 M AVR cycles/s = **33-37 %** of the
16 MHz the emulated ATmega328P runs at (braverats, `perf:` log lines, frames 120-240;
host for comparison: 40-80 M). The device is therefore ~3x slower than real time,
which is audible: the speaker buzzes, because the audio FIFO starves while the core
burns its frame budget. Half of what the tg5040 buzzed on was ours — the core delivered
mono samples to a contract that counts stereo frames, i.e. half the frame's audio on the
wire (found 2026-11-26, flaws **F11**, decision **D28**); that is fixed, the frame-rate
deficit is not, and the frame's 735 stereo frames are the contract on both the fast and the slow side
(the pacing mitigation measured 37 % → 95 % and was shipped as `off`, then removed with its menu entry,
plan.md §12 OD-14). The cycles/s number authorises
the turn #51 contingency
(`gbuc_cpu_speed` 10/25/50/75/100 % + `gbuc_turbo` on L2, plan.md §6.10, risk **R1**);
it is not implemented yet, so every game currently plays at ~1/3 speed. The core's
own panel/audio state is unaffected by the option menu: read the `perf:` line in
`.userdata/tg5040/logs/GBUC.txt` for the live number.

## Source layout

See `doc/plan.md` §5 for the module map and §9 for the milestones
(M0 packaging skeleton → M1 CPU + MVP → M2 gray/audio/EEPROM → M3 SD policy →
M4 robustness/options → M5 release).

Host-side, `tools/host-view.sh` renders the current build to an MP4 so a change can
be eyeballed before it goes to a device.
