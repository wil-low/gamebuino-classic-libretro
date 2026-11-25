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
| Console | Gamebuino Classic (ATmega328P @ 16 MHz, Nokia 5110 / PCD8544 84x48) |
| Core name / tag | `gbuc` / `GBUC` |
| Content | `.hex` (Intel HEX), loaded at flash `0x0000`, no bootloader |
| Screen | 84x48, 7:4, square pixels, no border, 60 fps |
| Audio | mono 44.1 kHz — 735 samples per frame, from the OCR2B duty stream (§6.5) |
| Licence | MIT, derived from [Simbuino](https://github.com/Myndale/Simbuino) (MIT) — see [`NOTICE`](NOTICE), [`THIRD-PARTY.md`](THIRD-PARTY.md) |

## Install

<!-- BEGIN INSTALL -->
### Install (NextUI tg5040 — Trimui Smart Pro / Trimui Brick)

1. Copy `nextui.gbuc.tg5040.pakz` to the **root** of the SD card (not into a folder).
2. Reboot the device. NextUI's boot script unzips every `*.pakz` on the SD root,
   writes its log to `.userdata/tg5040/logs/GBUC.txt`, and deletes the archive.
3. Games appear under `Games → tg5040 → Gamebuino Classic (GBUC)`.
   The pak ships the test corpus as samples: `blocks.hex`, `braverats.ino.hex`,
   `moumou.ino.hex`, `sndfx.ino.hex`, `a2k.hex`. Add your own `.hex` files to
   `Roms/Gamebuino Classic (GBUC)/` on the SD card.
   `a2k.hex` is the 2026-11-21 rebuild of `/home/willow/Arduino/A2K` with
   `arduino-cli compile --fqbn arduino:avr:uno` (plan.md §10.4): the 2015 binary in
   the Simbuino4Web hex folder drives none of this console's panel lines, so it
   rendered an empty screen on device and in Simbuino alike; the rebuild shows its
   title and plays. Sample set = corpus, plan.md §7.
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
  per-ROM `.eeprom` file and by savestates. What the core does today with PB2 is **count** it (the
  `sd cs=… active=…` column of its log line); §6.7's freeze notice is specified but not built. Design and
  the reopen triggers: `doc/sdcard.md`.
- No battery/ADC telemetry, no I2C/TWI, no USART, no backlight control
  (brightness is NextUI's).
- tg5040 only: no tg5050 / h700 builds.
- No `.media` box art, no overlays, no shader presets, no Pak Store submission.
- Savestates are refused across games (the state header carries the ROM CRC/size).
- **No Start and no Select** — the Gamebuino has 7 switches: 4-way + A + B + C.
  A→A, B→B, C→X (`default.cfg` binds them explicitly).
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

The `.hex` test games are third-party binaries: `tests/run-tests.sh` copies them
from a local Simbuino4Web checkout (`GBUC_HEX_SRC` overrides the source path) and
they are never committed. `vendor/simbuino/` is a pinned, read-only C# reference —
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
./tools/host-view.sh --opts "gbuc_logging=enabled" \
                     --opts2 "gbuc_logging=enabled;gbuc_lcd_contrast_ramp=high" \
                     --switch-frame 100               # proves the options pipeline
```

Printed summary: core name/version, base geometry, aspect, fps, sample rate, the
accepted pixel format, wall fps, the audio RMS per frame, and the **audio delivery census** — the batch
sizes in stereo frames (`min`/`max`), how many ms of audio the run delivered against the wall time it
spent, and whether `L != R` anywhere. `--dwell MS` spends wall time per frame on purpose, which
reproduces the tg5040's "core cannot reach 60 fps" condition on the host (measured: 22.1 fps wall at
41 ms/frame → 37 % of the audio consumed, 95 % with `gbuc_audio_pace=on`).

## Core options (plan.md §6.10)

minarch shows these under **Emulator → Options** (persisted in
`.userdata/tg5040/GBUC-gbuc/minarch.cfg`):

| Option | Values | Default |
|---|---|---|
| `gbuc_audio_enabled` | enabled / disabled | enabled |
| `gbuc_audio_volume` | 0…100 (steps of 5) | 80 |
| `gbuc_audio_dcblock` | enabled / disabled | enabled |
| `gbuc_audio_pace` | off / on | off |
| `gbuc_lcd_gray_blend` | off / 2 / 3 / 4 | 3 |
| `gbuc_lcd_contrast_ramp` | low / normal / high | normal |
| `gbuc_rng_seed` | fixed / random / per-game | fixed |
| `gbuc_logging` | enabled / disabled | disabled |

No frameskip, and no CPU % / turbo option in the shipped menu.

`gbuc_audio_dcblock` is the device-visible side of the running-mean DC-block (flaws
ledger **F11**, decision **D27**): `enabled` subtracts the mean of every level the
model has played, `disabled` plays the mapped duty as-is, which is what the golden
engine's own `AudioPlayer` emits. Switching sides resets that mean (`src/audio.h`).

`gbuc_audio_pace` is the delivery-axis switch (decision **D28**, flaws **F11**): `off` = exactly 735 stereo
frames per frame (plan.md §5); `on` = the frame's samples spread over the frame's measured wall time, so a
core that cannot reach 60 fps stops starving the frontend's audio ring (measured on the host at the
reproduced tg5040 rate: 37 % → 95 % of the audio consumed; inert at full speed). Pitch is preserved,
tempo stretched — it is a delivery knob, not a model one.

**Measured on tg5040 (plan.md §10.2):** 5.26-5.97 M AVR cycles/s = **33-37 %** of the
16 MHz the emulated ATmega328P runs at (braverats, `perf:` log lines, frames 120-240;
host for comparison: 40-80 M). The device is therefore ~3x slower than real time,
which is audible: the speaker buzzes, because the audio FIFO starves while the core
burns its frame budget. Half of what the tg5040 buzzed on was ours — the core delivered
mono samples to a contract that counts stereo frames, i.e. half the frame's audio on the
wire (found 2026-11-26, flaws **F11**, decision **D28**); that is fixed, the frame-rate
deficit is not, and `gbuc_audio_pace` is the mitigation that costs no fidelity. The cycles/s number authorises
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
