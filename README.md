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
   The pak ships **two samples**: `BRAVERAT.HEX` and `MOUMOU.HEX`, copied byte-for-byte under
   **8+3 (DOS) names**, which is the device's filename limit (plan.md §12 **OD-19**). Add your own `.hex`
   files to `Roms/Gamebuino Classic (GBUC)/` on the SD card, and keep those names 8+3 too — the legacy
   catalogue of downloadable Gamebuino Classic games is
   http://legacy.gamebuino.com/classic_games/index.html, and a `.hex` from there is exactly what this core
   runs (the games belong to their authors, plan.md §4).
   Saves live in `Saves/GBUC/<rom>.SAV`, one file per game, named after the ROM (plan.md §6.6).
5. **Read-only SD card (optional, plan2-port §4 P4b).** `Emulator → Options → SD Card (Read-Only)`
   (default **On**). The core answers SD commands from **one shared image**,
   `Saves/GBUC/SDCARD.IMG` — on the device `/mnt/SDCARD/Saves/GBUC/SDCARD.IMG`, the same folder as
   the `.SAV` files. Create the folder and copy an image in; `tools/mksdimg.sh` builds an 8 MiB FAT16
   image with mtools (SdFat v1 refuses FAT12, so the cluster size matters). The tool takes flags, not
   bare paths: `--output PATH` names the image, `--import FOLDER` copies a folder of files into it
   (8+3 names — `-`, `_` and `!` are kept, `B-RALLY.DAT` stays `B-RALLY.DAT`; a card file that exists
   is **skipped** unless you pass `--overwrite`), `--new` rebuilds
   an image that already exists — without it an existing image is never reformatted. **The core never writes
   that file** — it opens it read-only, and `Off` is plan.md §6.7's shipped answer (the card stays
   silent and `MISO` answers 0xFF, so a probing game terminates). No shipped title is known to use the
   card: the corpus census is `sd cs=… active=no` on all five titles, so with no image in the slot
   nothing changes.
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
reproduces the **pre-batch** tg5040's "core cannot reach 60 fps" condition (**33-37 % of real time**, the
per-instruction machine `GBUC_STEP_BATCH = 1`; the shipped batch of 16 is over the 16 M cycles/s gate —
plan.md §10.2, §12 **OD-18**) on the host (measured on the shipped build: 22 fps wall at 41 ms/frame →
**37 %** of the audio consumed; the 735-stereo-frames batch size
is the contract on both the fast and the slow side).

## Core options (plan.md §6.10)

minarch shows **three** options under **Emulator → Options** (they persist in
`.userdata/tg5040/GBUC-gbuc/minarch.cfg`):

| Option | Values | Default (menu preselect) |
|---|---|---|
| `gbuc_lcd_contrast_ramp` | Low / Normal / High | **Low** |
| `gbuc_logging` | On / Off | Off |
| `gbuc_sd_enabled` | On / Off | **On** |

`gbuc_sd_enabled` (plan2-port §4 P4b) answers SD commands from the read-only card image
`$SAVES_PATH/GBUC/SDCARD.IMG` (`/mnt/SDCARD/Saves/GBUC/SDCARD.IMG` on tg5040, the directory
plan.md §6.6 measured; `tools/mksdimg.sh` builds the image, doc/sdcard.md). It has **no write
path**: the core opens the image `O_RDONLY` and never writes it. The row is a menu option rather
than a code default because the axis is not settled by measurement — no shipped title is known to
drive CS active (doc/sdcard.md's census), so the device A/B is what answers it.

Contrast is the panel's VOP ramp (`Low` = 0, `Normal` = 1, `High` = 2); the core's own code default stays
`Normal`, so a frontend that answers nothing still runs Normal — the preselect is what the device menu
starts with.

**That is the whole menu.** Every other axis the machine can vary is a **code default, not a menu entry**:
plan.md §12 **OD-14/OD-15/OD-17/OD-18** removed the options whose measurements had already settled the answer
(audio enable / volume / DC-block, audio pacing, the LOADER vector, step batch, gray blend, RNG seed), and each
one keeps its macro plus a build-time A/B (`-D<KNOB>=0`, named with its source file in plan.md §6.10).
`tests/run-tests.sh` stage 2b registers the shipped option count and fails if a removed key reappears in the
payload. The ruling-by-ruling history — the device `cycles/s` sweep behind step batch 16, the audio snapshot
re-freeze, the tg5040 NULL results — lives in plan.md §12, not in this README. The live speed number is
the `perf:` line of `.userdata/tg5040/logs/GBUC.txt`.

## Source layout

See `doc/plan.md` §5 for the module map and §9 for the milestones
(M0 packaging skeleton → M1 CPU + MVP → M2 gray/audio/EEPROM → M3 SD policy →
M4 robustness/options → M5 release).

Host-side, `tools/host-view.sh` renders the current build to an MP4 so a change can
be eyeballed before it goes to a device.
