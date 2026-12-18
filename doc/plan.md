# Gamebuino Classic (GBUC) — NextUI emulator pak: implementation plan

Plan under design: *implement nextui emulator pak for Gamebuino Classic using libretro API*
Console tag: **GBUC** · content extension: **.hex** · target platform: **tg5040** (Trimui Smart Pro / Trimui Brick)
Design source: `/grill-me` interview, 51 resolved turns, recorded in `doc/GRILL-ME.md`
Status: **design complete.** OD-1 (engine + licence) is **resolved — Option A: port
Simbuino C# → C11, core ships MIT.** No code written yet.

---

## 1. Goal and scope

Ship `nextui.gbuc.tg5040.pakz`: a NextUI emulator pak containing a libretro core
(`gbuc_libretro.so`) that runs Gamebuino Classic game images (`.hex`) on Trimui Smart
Pro / Brick, bundled core-inside-pak so it survives NextUI updates.

**v1 in scope** (interview turns #10, #28, #31, #33)

| Area | v1 behaviour |
|---|---|
| Content | Intel HEX `.hex` loaded into flash at `0x0000`, no bootloader emulation |
| CPU | ATmega328P @ 16 MHz, cycle-timed, interrupts, timers |
| Video | 84x48 1-bit PCD8544, reported natively, 7:4, square pixels, no border |
| Grayscale | 4-level appearance by temporal blending of the library's dithered frames (see §6.4) |
| Audio | Mono 44.1 kHz from Timer2/OC2B duty reconstruction + light low-pass |
| EEPROM | 1 KB persistent per ROM, `$SAVES_PATH/GBUC/<rom>.SAV` |
| Save states | Full state serialize (`retro_serialize`) with version + ROM CRC header |
| Input | dpad + left stick, GB A/B/C, `RETRO_DEVICE_JOYPAD` |
| Core options | the §6.10 menu as shipped (2026-11-29): **2 options — LCD contrast, debug logging**; the audio triple, audio pacing, the LOADER vector, the step batch, the gray-blend depth and the RNG seed are code defaults with build-knob A/B (§12 **OD-14/OD-15/OD-17/OD-18**); CPU % + turbo only as the §11/R1 perf contingency (turn #51) |
| Packaging | `.pakz` with core inside the pak + README install section |

**Out of scope for v1** (turns #10, #11, #16): SD card (read **and** write),
battery/ADC telemetry, I2C/TWI, USART, backlight/brightness, tg5050/h700 builds,
`.media` art, overlays, presets, Pak Store submission.

---

## 2. Target hardware (established facts, with evidence)

| Item | Value | Evidence |
|---|---|---|
| MCU | ATmega328P, 32-pin | `reference/` BOM in Myndale/Simbuino clone: `U1 ATMEGA328P_32PIN`; legacy.gamebuino.com/Hardware |
| Clock | 16 MHz crystal (`X1 16MHz`) | BOM; Simbuino `AtmelProcessor.ClockSpeed = 16000000` |
| Memories | 32 KB flash (word addressed), 2 KB SRAM, 1 KB EEPROM | ATmega328P datasheet; Simbuino `FlashSize = 32*1024/2`, `EEPROMSize = 1024` |
| Display | Nokia 5110 module, PCD8544 controller, 84x48 monochrome, SPI | BOM `SCREEN Nokia 5110 LCD`; `Gamebuino-Classic/utility/Display.h` (`LCDWIDTH 84`, `LCDHEIGHT 48`) |
| Audio | magnetic speaker, single PWM stream, 4 software-mixed channels | legacy Hardware page; `utility/Sound.cpp` (`analogWrite(3,1)`, "timer 2 prescaler 1 -> 30 kHz PWM on pin 3") |
| Input | 4-way + A + B + C = 7 switches, active-low with pull-ups | legacy Hardware page; Simbuino `Buttons.cs`; gbsim `keydefs` |
| Storage | micro SD on SPI, CS = **PB2**, read-only in Simbuino | schematic text (`PB2/SS/OC1B → SD ENABLE`); Simbuino `SdDevice.cs:17` |
| Backlight | PWM on **PD5** (`OC0B`) | schematic (`PD5/T1/OC0B → BACKLIGHT`) |
| Sensing | battery on ADC ch6, ambient light on ADC ch7 | Simbuino `ADC.cs` (`adc==6 → BatteryLevel 0x308`, `adc==7 → AmbientLightSensor`) |
| I2C | PC4/PC5 (SDA/SCL) | schematic |

**Authoritative pin map** (schematic `reference/Gamebuino_r2_schematics.pdf` in the Simbuino
repo, cross-checked against Simbuino `Buttons.cs`/`LcdDevice.cs`/`SdDevice.cs` and gbsim `main.c:226-245`):

| AVR pin | Arduino | Function | Direction in games |
|---|---|---|---|
| PB0 | D8 | BTN LEFT | input, pull-up, closed→GND |
| PB1 | D9 | BTN UP | input, pull-up, closed→GND |
| PB2 | D10 / SS | SD CARD ENABLE (CS) | output |
| PB3 | D11 / MOSI | SPI MOSI (LCD + SD) | output |
| PB4 | D12 / MISO | SPI MISO (SD DO) | input |
| PB5 | D13 / SCK | SPI SCK | output |
| PD2 | D2 | BTN B | input, pull-up |
| PD3 | D3 / OC2B | SOUND PWM | output (analogWrite) |
| PD4 | D4 | BTN A | input, pull-up |
| PD5 | D5 / OC0B | BACKLIGHT PWM | output |
| PD6 | D6 | BTN DOWN | input, pull-up |
| PD7 | D7 | BTN RIGHT | input, pull-up |
| PC0 | A0 | SCR RST | output |
| PC1 | A1 | SCR CE/CS | output |
| PC2 | A2 | SCR D/C | output |
| PC3 | A3 | BTN C | input, pull-up |
| PC4 | A4 | SDA / ambient light | — |
| PC5 | A5 | SCL | — |

Note: the legacy wiki says "arrows + A B C" with no Start/Select — the core exposes **no**
Start/Select to libretro.

**One control-line map, measured 2026-11-21, cross-checked 2026-11-22.** The panel's RST/CE/DC lines
are PC0/PC1/PC2 in every source we can check: the R2 schematics (above), **all three** Gamebuino
library trees' `settings.c` (`/home/willow/Arduino/libraries/Gamebuino/` = `Rodot/Gamebuino` commit
`599123a` (2015-07-29), 0.5.1 generation + 2 local flags — the corpus build root;
`/home/willow/Arduino/Gamebuino-Classic/` = 0.5.2; `/home/willow/Arduino/Gamebuino-master/` = the
`599123a` tree itself; the panel lines are byte-identical in all three, LGPL in all three:
`SCR_RST A0`, `SCR_CS A1`, `SCR_DC A2`; `doc/source_comparison.md` §3), and Simbuino's own model
(`LcdDevice.cs` / `Lcd.js` hardcode `RESET_BIT 0`, `SCE_BIT 1`, `DC_BIT 2` on port C with **no
fallback** for any other wiring; its only `PORTD` use is the backlight `& 0x20`). So the core models one map and ships no
pin-map core option (§6.10). A binary that drives none of these lines is a **build** problem, not
a core-option problem: the 2015 `a2k` binary holds `PORTC = 0x18` for the whole transfer window
(PC0 low => panel in reset; PC2 low => every MOSI byte a command) and paints nothing in our core
*and* in Simbuino4Web; the arduino-cli rebuild of the same source paints on these pins (§10.4).

---

## 3. Interview decisions this plan implements

Turn numbers cite the interview order; the canonical text of every question, its recommended
answer and the chosen answer is in `doc/GRILL-ME.md` (51 turns).

| # | Topic | Decision |
|---|---|---|
| 6, 10 | Feature scope | LCD (1-bit) + 4-shade appearance + Timer2 audio + 1 KB EEPROM. No SD, ADC, I2C, USART, backlight |
| 7, 11 | SD | No SD emulation; report card-absent → refined to **freeze + on-screen notice** (#31) |
| 8, 27 | Grayscale | Blend subframes/frames into 4 levels at 60 fps; mechanism corrected (§6.4) |
| 9, 12, 38, 51 | Core options | audio enable+volume, LCD gray ramp, RNG seed, debug logging; **no** frameskip, and CPU%/turbo only via the turn #51 perf contingency |
| 2, 3 | Boot | Direct load at `0x0000`, no bootloader |
| 9, 30 | Input | GB A = East/A, GB B = South/B, GB C = X, dpad + left stick |
| 10, 29 | Saves | `retro_serialize` + EEPROM file with periodic flush; state carries version + ROM CRC32 |
| 7, 13 | Geometry | Native 84x48, 7:4, square pixels, no border, minarch scales |
| 11, 34 | Audio | 44.1 kHz mono, duty reconstruction, light RC/speaker low-pass |
| 12 | Content types | `.hex` only |
| 14, 31, 32 | Acceptance | v1: all 6 local test games full speed (SD-touching titles get substituted). MVP: `blocks.hex` + `a2k.hex`, 1-bit, input, full speed, on device |
| 15, 39, 40 | Verification | tg5040 device available; real Gamebuino available; host build + headless frame-hash snapshots |
| 17, 42 | Naming | `GBUC.pak`, `gbuc_libretro.so`, core name "Gamebuino Classic" |
| 18 | Exit | NextUI Menu button exits; core adds nothing |
| 19, 41 | Packaging | Local `.pakz` + README only |
| 25, 37, 50 | Engine | **OD-1 = Option A**: port Myndale/Simbuino's C# `Simbuino.Emulator` to C11; no simavr, no gbsim code in the build |
| 26, 39, 50 | Licence | MIT core derived from MIT Simbuino: keep its `LICENSE.TXT` + a `NOTICE` attribution; GPL sources (simavr, gbsim) stay out of the tree |
| 51 | Perf contingency | CPU % + turbo knobs are added **only** if the M1 aarch64 spike shows tg5040 cannot sustain 16 MHz |
| 44 | Next step | Start coding MVP |

---

## 4. Licensing and code provenance — **OD-1 resolved: Option A (MIT)**

Measured facts (verified this session, evidence in §13):

| Source | Licence | What it gives us | Trap |
|---|---|---|---|
| **simavr** (buserror/simavr; vendored copy inside gbsim) | **GPL-2.0+/GPLv3** (`COPYING` = GPLv3; per-file headers GPLv3; Debian packaging confirms) | Mature ATmega328 CPU + ioport/timer/SPI/EEPROM/ADC/UART models | Linking it into `gbuc_libretro.so` makes **the whole core GPLv3** |
| **gbsim** (33d/gbsim) | GPLv3 | ~716 lines of PCD8544 + keypad glue, `avr_ioport` pull-up hack | GPLv3; and it is 2017-era, ELF input, no audio/SD/EEPROM |
| **Myndale/Simbuino** (C#/WPF, Mark Feldman 2014-2015) | **MIT** (`LICENSE.TXT` in repo root, verified verbatim) | `Simbuino.Emulator`: 4134 lines C# — full opcode set (118 decorated handlers: `adc…xch`), cycle-accurate timers via `NextTimerEvent`, observable-register bus, EEPROM, SPI, LCD device, SD device, ADC, USART, HexDecoder; plus `reference/*.pdf` (ATmega328P datasheet, instruction set, **Nokia5110 datasheet**, **Gamebuino R2 schematics**, SD card spec) | It is C#/.NET 4.5 WPF — not runnable on tg5040; must be **ported to C** |
| **Simbuino4Web** (JS, our local `-patched` copy) | MIT — it is the HTML5 port of the same engine, shipped inside the MIT-licensed Simbuino repo | Human-readable reference of the C# engine (`AtmelProcessor.js` 1934 lines, `Lcd.js`, `SdDevice.js`, `AudioPlayer.js`), runnable in a browser as a golden reference | Same C#-engine limits (below) |

**Corrected assumption:** earlier turns assumed simavr was BSD-3 and Simbuino unlicensed.
Both were wrong: simavr is GPLv3, Simbuino is MIT. This flips the licence calculus —
the "MIT core" decision (#26) is compatible with a **Simbuino-derived** core, and
incompatible with a **simavr-linked** core.

Simbuino engine coverage/limits (from `README.TXT`, `TODO.TXT`, code inspection):

- Implemented: full documented opcode set incl. aliases, flash/SRAM/EEPROM,
  cycle-accurate Timer0/Timer1, interrupts (single pending-flag design), observable
  IO registers, SPI master (`SPDR`/`SPCR`/`SPSR`), PCD8544 LCD (commands, addressing,
  RST/CE/DC hooks), read-only SD (CMD0/8/16/17/23/55/58), ADC (hard-coded battery
  0x308 / ambient 0), USART, buttons (active-low).
- Not implemented: Timer2 PWM modes (audio is taken from **OCR2B register writes**),
  SD **writes**, watchdog/sleep/power management, external interrupts, I2C, flash
  self-programming semantics (`spm` decoded, behaviour minimal), bootloader.

Engine options:

**The five options considered (2026-11-20), now all closed except A.** A = port the Simbuino C#
(→ C11, per-instruction interpreter + observable bus, **MIT**, most work, medium speed risk);
B = port Simbuino4Web's JS (same engine, MIT, slightly less work); C = simavr + clean-room glue
(**GPLv3** core, least work); D = simavr CPU + Simbuino peripherals (**GPLv3**, the pre-OD-1
interview choice, turns #8/#25); E = clean-room CPU (MIT, most work, no licence benefit over A).
A wins because v1 needs exactly what the Simbuino engine already models — CPU, ioport + pull-ups,
SPI + LCD, OCR2B audio, EEPROM, stubbed SD/ADC — so **Option A removes the GPL question entirely**
and its LCD/SD/audio semantics are Gamebuino-calibrated, which is what the acceptance bar measures.
The rejected rows stay in the git history of this file (and in `doc/GRILL-ME.md` turns #8/#25/#50).
For their recorded speed notes see `§10.2` + the measured numbers in `§11` R1/R4.

**OD-1 — RESOLVED (turn #50): Option A.** Port Myndale/Simbuino's C#
`Simbuino.Emulator` to C11 behind the thin `board.h` interface; the core ships **MIT**.

Consequences that are now binding:

- **No GPL code in the tree.** simavr and gbsim are not vendored, not linked, not
  translated, and not used as a header/ABI dependency. They stay read-only behaviour
  references (§13: pin-map cross-check and PCD8544 command-model cross-check), and
  Option A means we have no reason to need them as a source at all.
- **Attribution obligations (MIT):** ship Simbuino's `LICENSE.TXT` verbatim, a
  `NOTICE` file naming the derived work ("Portions derived from Simbuino,
  Copyright (c) 2014-2015 Mark Feldman / Simbuino contributors, MIT"), and a
  `THIRD-PARTY.md` provenance table mapping each ported module to its C# source file.
  `src/cpu.c`, `src/bus.c`, `src/timer.c`, `src/lcd.c`, `src/audio.c` and `src/eeprom.c`
  carry MIT derived-work headers naming Simbuino as the upstream.
  The core's **own** copyright line names the author of the translation (§12 **OD-20**,
  2026-11-29): `LICENSE` = `Copyright (c) 2026 Andrii Ivushkin (gbuc_libretro.so)`, and
  the per-file headers read `MIT — Gamebuino Classic (GBUC) libretro core, Copyright (c)
  2026 Andrii Ivushkin.` Naming the core's holder removes no upstream notice — MIT's
  condition runs backwards, so the bullets above are exactly what the obligation means.
- **Translation is allowed, not just re-derivation.** Turn #26's "clean-room"
  constraint is superseded for the Simbuino path: a MIT→MIT port may be a
  file-by-file translation (turn #39's pragmatic strictness now applies to
  *GPL* sources only, which we do not touch). Simbuino4Web (JS) is the same engine
  and serves as the executable golden reference.
- **Reference copy kept out of the build:** `vendor/simbuino/` holds the C# sources
  for diffing. It is never compiled, never linked, and is excluded from the `.pakz`.
- **Names and brands are a separate obligation from the licence, and it is met by wording, not by code.**
  "Gamebuino" is the trade name of **Papillon Ingénierie SAS**
  ([legal notice](https://shop.gamebuino.com/en/content/2-legal-notice), French text governs); the core uses
  the name **nominatively** (the machine it emulates) and the README states in words that it is **not
  affiliated, endorsed, sponsored or approved**. The same page's Art. 9 non-endorsement wording is the shape
  the README follows. The Gamebuino **library** is LGPL-3.0 (Aurélien Rodot) and stays out of the build (§5),
  and a `.hex` is a program compiled *from* it by its author. Census of every name used here:
  **`THIRD-PARTY.md` §7**; the shipped sample ROMs' authorship is §4a.
- **Option C/D (simavr) is closed**, together with risk **R3** (simavr API drift).
  If the M1 performance spike fails (§9/§10.2), reopening the engine question reopens
  the licence question — that trade is recorded as risk **R1** and contingency **turn #51**.

---

## 5. Architecture

```
                    +-----------------------------+
 .hex  -----------> | ihex.c  -> flash[]          |
                    +-----------------------------+
                    +-----------------------------+
 retro_run() -----> | cpu: run N cycles (slice)   |
                    |  ioport/watch hooks         |
                    +---+--------+--------+-------+
                        |        |        |
             +----------+  +-----+----+   +-------------+
             |            |            |               |
        lcd-pcd8544    audio-oc2b   eeprom      sd-stub(=freeze)
        (PC2/PC1/PC0   (PD3 duty)   (1 KB)      (PB2 CS seen -> freeze)
         + SPI bytes)
             |            |            |
             +------------+------------+
                        |
                 state.c (serialize/deserialize + CRC gate)
                        |
                 libretro.c (video 84x48 RGB1555, audio 44.1k, input, core options)
```

Repo layout (turn #37 = self-contained, no submodules; OD-1 Option A adds
`vendor/simbuino/` as a **reference-only** copy that is never compiled or shipped):

```
gamebuino-classic-libretro/
  README.md
  LICENSE                  # our MIT, + NOTICE/LICENSE.TXT third-party notices (OD-1 A)
  LICENSE.TXT              # Simbuino MIT text (verbatim, from upstream)
  NOTICE                   # derived-work attribution (turn #50)
  THIRD-PARTY.md           # per-file provenance: C# source -> C module mapping
  Makefile                 # host + cross targets, platform= flags
  build-tg5040.sh          # docker ghcr.io/loveretro/tg5040-toolchain:latest
  make-pakz.sh             # assemble out/nextui.gbuc.tg5040.pakz
  src/
    libretro.c  libretro.h # API glue
    ihex.c/.h              # Intel HEX loader
    cpu.c/.h               # port of Simbuino AtmelProcessor / AtmelContext / FlagsRegister
    ctx.c/.h               # flash (word-addressed) + SRAM + EEPROM address spaces
    bus.c/.h               # observable IO bus: io_hook[256] replacing C# register events
    timer.c/.h             # NextTimerEvent port (Timer0/1) + OCR2B write hook
    board.h                # opaque board handle used by libretro.c
    board.c                # pin map, glue wiring, frame/step budget
    lcd.c/.h               # PCD8544 command/data model + framebuffer
    audio.c/.h             # OCR2B duty -> 44.1 kHz
    eeprom.c/.h            # 1 KB + file persistence
    sd_stub.c/.h           # CS-detected freeze
    input.c/.h             # libretro joypad -> AVR pins
    state.c/.h             # serialize format v1
    options.c/.h           # core options table
    log.c/.h               # $LOGS_PATH/GBUC.txt (host: stderr)
    diag.c/.h              # counters + breadcrumbs (added M1-c, not in the original layout)

Module status measured 2026-11-23 (`ls src/*.c`): written = `ihex cpu ctx bus timer board lcd input
adc options log diag pattern libretro`; **not written = `audio.c` `eeprom.c` `sd_stub.c` `state.c`**
(their §6.5/§6.6/§6.7/§6.11 specs are intact and become plan2 phases P3/P2/P4/P5). `adc.c` exists
(2026-11-22, §6.8) and is not in the tree sketch above.
  vendor/
    simbuino/              # Myndale/Simbuino C# sources + LICENSE.TXT (reference only,
                           # never compiled/linked, not shipped in the .pakz, gitignored;
                           # pinned by upstream commit + URL in THIRD-PARTY.md, fetched by
                           # tools/fetch-simbuino.sh)
  tests/
    smoke.c                # headless: load hex, run N frames, print FNV-1a hashes
    golden/hashes.txt      # snapshot hashes (turn #40)
    games/                 # the 6 .hex test games, copied by run-tests.sh from
                           # Simbuino4Web-patched/hex (gitignored: third-party binaries)
    run-tests.sh
  dist/
    Emus/tg5040/GBUC.pak/{launch.sh, gbuc_libretro.so, default.cfg}
    "Roms/Gamebuino Classic (GBUC)/"   # the 5 corpus titles as samples
  doc/
    plan.md                # this file
```

Frame budget (16 MHz AVR, 60 fps output):

- `266,666` AVR cycles per libretro frame.
- Run in slices: `step(4096)` loop until slice budget exhausted, draining LCD/audio
  side-effects as they occur (hooks fire during stepping, so no post-pass is needed).
- Audio: `735` samples per frame at 44.1 kHz (44100/60), handed over as **735 stereo frames**
  (`num_frames` counts pairs of `int16_t`, left then right — docs.libretro.com "Batch audio"); the machine is
  mono (one OC2B line), so `L = R =` the sample (plan2-port D28).
- Video: push 84x48 RGB1555 every frame from `lcd.framebuffer`, applying the gray
  temporal filter over the last `N` frames (N from the gray-ramp option).

`retro_run()` pseudo-code:

```
budget = cycles_per_frame * (turbo_active ? OVERCLOCK : 1)   /* no turbo in v1: budget = 266666; turn #51 adds turbo only if the M1 perf spike fails */
while (budget > 0) { n = min(budget, 4096); cpu_run(n); budget -= n; drain_audio(); }
if (sd_hit_freeze) draw_notice_and_return();
lcd_compose(contrast_ramp, blend_depth);
retro_video(pixels, 84*48*2);
retro_audio(pairs, 735);   /* 735 stereo frames = 1470 int16_t, L = R = the mono sample */
eeprom_maybe_flush(now);
```

---

## 6. Module specifications

### 6.1 `ihex.c` — Intel HEX loader
- Accept record types `00` data, `01` EOF, `02` extended segment address, `04` extended
  linear address, `05` start linear address; ignore `03`/`0x04` EEPROM-type segments
  (file type 1 = EEPROM at 0x000000F0 in Arduino exports) — only flash is loaded.
- Target flash 32768 bytes; reject data records that fall in the boot region
  (`>= 0x7800`) with a warning (Arduino appends the Gamebuino/Uno bootloader).
- Fill gaps with `0xFF`; require the reset vector bytes at `0x0000`/`0x0002` to be
  non-`0xFF`; otherwise fail with a clear message to log + `retro_set_environment`
  message: "not a Gamebuino game .hex".
- Compute `CRC32` of loaded flash + size for state validation (§6.11).
- No libelf (turn #12; also keeps the core libc/libm-only).

### 6.2 CPU (`src/cpu.c` + `src/bus.c`) — OD-1 Option A (MIT, Simbuino-derived)

Port of Myndale/Simbuino `Simbuino.Emulator` to flat C11. Mechanical translation is
permitted (§4); the C is ours, the behaviour and opcode semantics are Simbuino's.

- Required semantics (as upstream provides them): full documented ATmega328 opcode
  set incl. aliases (118 decorated handlers, `adc…xch`), 2-cycle pipelining model with
  3/4-cycle multibyte ops, `SREG` flags via `FlagsRegister`, `RCALL`/`ICALL`/`JMP`/
  `BRK`/`WDR`, SRAM wrap, `IN`/`OUT` on an observable IO bus, single-pending-flag
  interrupt handling with 7/8-cycle vector latency, `SLEEP`/`WDR` treated as NOP
  (no power management), `spm` decoded with minimal behaviour.
- Flat C design replacing the C# object model:
  - `cpu.c`: `uint8_t r[32]` (with the `R0`/`X`/`Y`/`Z` alias views), `SREG` as a byte
    union with the flag bitfield, `uint32_t pc`, `uint32_t sps`, `uint64_t cycles`.
  - `ctx.c`: `uint8_t sram[2048]`, `uint16_t flash[16384]` (word addressed, matching
    Simbuino `FlashSize = 32*1024/2`), `uint8_t eeprom[1024]`.
  - `bus.c`: `io_write_hook[256]` / `io_read_hook[256]` function tables replacing
    Simbuino's `ObservableRegister` / `MemoryMappedRegister` events, plus
    `port_hook[3]` for `PINx`/`PORTx`/`DDRx` writes (so §6.3 pull-up semantics work).
  - `timer.c`: port of Simbuino's `NextTimerEvent` scheduling (Timer0/Timer1
    cycle-accurate, single next-event link) and the OCR2B write hook used by §6.5.
- Data space above RAMEND (`ctx.c:gbuc_mem_read/write`, turn #53): the ATmega328P decodes
  SRAM at `0x0100..0x08FF` and nothing above it, so an access to `0x0900..0xFFFF` reads `0x00`
  and writes nowhere. Simbuino4Web's sparse JS array returns `undefined` there and this core used
  to *wrap* (`0x100 + ((addr - 0x100) & 0x7FF)`), which fed the games' own `.data` back to them:
  avr-libc's `__epilogue_restores__` (blocks.hex word `0x22D4`) restores 18 registers from
  `Y+1..Y+18`, and a wild `Y` (the app's own, measured `Y = 0x9482` with a healthy `SP = 0x892`)
  then read the middle of `.data` instead of zeros. `-DGBUC_SRAM_WRAP=1` keeps the old mirror for
  A/B measurement. Measured: gates unchanged (rc=1, the three §10.4 `PC=0x3FFE` halts),
  `blocks.hex`'s press-A restart unchanged — this is fidelity, not the crash fix.
- Dispatch: priority-ordered bit-pattern table (as Simbuino does) built at
  `cpu_init` into a flat `opcode_fn[]` array — no strings, no reflection, no boxing.
- `board.c` (not the CPU) owns the pin map, LCD/SPI/audio/EEPROM wiring, and the
  frame/step budget; the CPU only sees hooks. This keeps §6 modules engine-agnostic
  and makes a future engine swap (contingency, turn #51) a `board.c`-sized change.
- Performance gate (§10.2): ≥ 16 M AVR cycles/s sustained on host **and** on tg5040.
  Ported C# idioms must be removed during the port, not after: no `BigInteger`,
  no LINQ, no per-register heap objects, no virtual dispatch in the inner loop
  (risk **R4**).

### 6.3 `board.c` — pin map, keys, pull-ups
- Buttons: implement as open-collector switches to GND on PB0/PB1/PD2/PD4/PD6/PD7/PC3.
  Drive the pin's *input* level to `0` only when the game configured the pin as input
  (`DDR=0`); respect pull-ups (`PORT=1` → internal pull-up) so games that poll
  `PIND` with pull-ups see released=1/pressed=0. Never force a level into an output pin.
- gbsim's documented quirk: simavr's `avr_ioport_update_irqs` combines pull-up value
  with input state; the equivalent in a C port is to compute `PIN = (DDR ? OUT :
  (PORT ? (pull && !key) : !key))`. Verify against a real game in M1 (risk R5).
- Frame pacing reference: the library's `Gamebuino::update()` paces with
  `millis()`/`timePerFrame` (timer0) — so the AVR's own clock must run at real
  16 MHz for game pacing to feel right (§5).

### 6.4 `lcd.c` — PCD8544 / Nokia 5110
- Inputs: `CE(PC1)` low window, `D/C(PC2)` level, `RST(PC0)` low = reset, bytes from
  SPI MOSI (`SPDR` writes while `SPE=1`; SPI_MODE3, MSB first, divider 8 → ~2 MHz).
- Command decode (per `reference/Nokia5110.pdf` + `Display.h` constants):
  - `0x2x` Function Set: TD (bit2 → all pixels on), PD (bit1 power down),
    V/V (bit0 extended instruction set)
  - `0x4x` Set Y (page) address, `0x8x` Set X (column) address
  - `0x0x` Display control: `0x04` normal, `0x05` inverted, `0x01` all on, `0x00` blank
  - Extended set: `0x8x` **Set VOP** (contrast, 7 bits), `0x1x` temp, `0x14` bias,
    `0x04/0x06` OCP1/OTC — used by the library's gray/brightness tricks
  - Data writes: `84 x 6` page RAM; auto-increment in the current addressing mode
    (horizontal: page rows; vertical: column pages)
- Frame detection: the library sends the full buffer each `Display::update()`
  (6 pages of 84 bytes + `SETYADDR`), so a frame = the byte group between
  `SETXADDR 0`/`SETYADDR 0` sequence and the trailing `SETYADDR`; fall back to
  wall-clock frame emission at 60 fps if a game uses custom streaming.
- Output: `84x48` 1-bit → RGB1555 (black `0x0000` / white from the contrast ramp),
  honouring invert/all-on/blank modes.
- **Grayscale (mechanism correction, this session):** the Classic library's
  `ENABLE_GRAYSCALE` "GRAY" is **dithering** — `g = y ^ frameCount` with
  `(sx ^ g) & 1` checkerboard placement, and the bitmap encoder's 4 shades encoded as
  1-of-4 / 2-of-4 / 3-of-4 pixel density. It is *not* VOP-weighted subframe
  modulation. Therefore:
  - v1 renders the 1-bit stream exactly (that is what the real panel shows).
  - The 4-level appearance comes from a **temporal blend** of the last N rendered
    frames per pixel (N = 2..4, from the "LCD gray ramp" core option) emulating panel
    persistence + eye integration, plus VOP-driven brightness mapping when a game
    changes contrast per frame (e.g. fade effects).
  - Interview turn #27 ("blend subframes") is kept as the *visual goal*; this section
    defines the mechanism that actually matches the hardware/library.

### 6.5 `audio.c`
- Signal source: Timer2 fast-PWM 8-bit on **OC2B = PD3** (library: `analogWrite(3,1)`
  then `TCCR2B` prescaler 1). Carrier = `16e6 / 256 = 62.5 kHz` (the library comment
  says 30 kHz; the core derives the real value from `TCCR2A/B`+`OCR2A/B` and never
  hard-codes it).
- v1 synthesis (turn #34): on every `OCR2B` write, reconstruct duty `d = OCR2B/256`
  (mode-dependent, incl. inverted COM2B1 polarity and non-PWM → static level),
  emit samples between successive writes using cycle deltas from the CPU clock, then:
  `y += (target - y) * k` first-order low-pass emulating the RC filter + speaker
  bandwidth, DC-block, normalize to 16-bit, resample to 44 100 Hz.
- Volume/enable core options; mute when audio disabled; no stereo.
- Known-good reference: Simbuino's `AudioPlayer` model (`(val-128)/512`), used as the
  golden comparison for timbre, then calibrated on the real unit (turn #16).

- **Status (plan2-port P3 unit 2, 2026-11-25): the mode-aware duty and the RC are built.**
  `gbuc_audio_wave()` decodes `WGM22..0` (`TCCR2A` bits 0/1 + `TCCR2B` bit 3), `COM2B1:0` and
  `CS22..0` into TOP, the carrier and a Q16 duty, and the model subscribes to the whole Timer2
  group (`gbuc_timer_attach_ocr2()`, the five registers upstream wires a device to) plus
  `DDRD`/`PORTD` for this section's "non-PWM → static level". Carrier derived, never hard-coded:
  the corpus's `TCCR2A = 0x21`/`TCCR2B = 0x01` decodes to **31 250 Hz** (phase-correct, TOP = 0xFF,
  P = 1), the `16e6/256` formula above is the FAST-PWM row and this corpus does not select it.
  `GBUC_AUDIO_MODE = 1` (shipped, this section's words) / `= 0` (unit 1's raw `OCR2B/256`);
  `GBUC_AUDIO_RC = 0` (shipped, inert — §10.5 forbids guessing the time constant) / `= 14 490`
  measured (`1 − exp(−1/4)`, 90.7 µs, a 1.75 kHz corner). Measurements and the `mode=/d=/f=/dw=/frz=`
  diag columns: §13.

### 6.6 `eeprom.c`
- 1 KB array: port of Simbuino `EEPROM.cs` (honour `EEARH/EEARL` address registers and
  `EECR` write-enable/ready handshake so erase-then-write timing is realistic).
- File: `<the frontend's save directory>/<rom basename>.SAV` (turn #29; the **extension is the
  legacy wiki's own convention** — the loader "saves the contents of EEPROM into a &lt;GAME NAME&gt;.SAV
  file on the SD card" and, before loading a game, "checks for a &lt;GAME NAME&gt;.SAV file, and writes the
  contents to EEPROM if it is found", legacy.gamebuino.com/Memory §"How Game Switching Works"; renamed
  from `.eeprom` 2026-11-29, §13, so our per-ROM dump carries exactly the name the loader gave the same
  1024 bytes). On tg5040 minarch
  reports that directory as `$SAVES_PATH/$EMU_TAG` (measured, every device log: `save dir:
  /mnt/SDCARD/Saves/GBUC`, and EMU_TAG is `GBUC`), which is why the path reads
  `$SAVES_PATH/GBUC/<rom>.SAV`: **no extra subdirectory is added by the core and none is
  created by `launch.sh`** (§7). `gbuc_eeprom_path()` is `dir` + `/` + the ROM basename with
  non-`[A-Za-z0-9]` dropped + `.SAV` (the constant is `GBUC_EE_EXT` in `src/eeprom.h`); it returns 0
  when the frontend serves no save directory,
  and then nothing is persisted (log line says so). Create on first write; `0xFF`-initialised if
  absent. **A `.eeprom` file left by an older pak is NOT read, and there is deliberately no migration
  read** — measured 2026-11-29: a 1024 B `moumou.ino.eeprom` sitting at the derived path reports
  `no file at /tmp/gbuc-ee-old/moumou.ino.SAV — the array keeps the reset fill (erased 0xFF)`, and the
  same bytes copied to `moumou.ino.SAV` load (`loaded 1024 B … fnv1a 0x315C6DC5`).
- Flush: on `retro_unload_context`, on `retro_serialize`, and every ~10 s of
  gameplay; write via temp file + rename.
- EEPROM is *not* stored in the state file body twice: it is part of the state (so
  savestates work) and flushed to the file (so power cycles work).
- **Status (plan2-port P2 unit 1, 2026-11-24)**: the model is in — `src/eeprom.c` with four
  measured knobs (`GBUC_EE_GOLDEN`, `GBUC_EE_DELAY`, `GBUC_EE_RESET_ZERO`, `GBUC_EE_EERIE`),
  the erased-0xFF fill, the `EEMPE`+`EEPE` guard, EERDY as model state, and
  `tests/board_test` stage 14.
- **Status (plan2-port P2 unit 2, 2026-11-25): the file above is built.** `gbuc_eeprom_file_open`
  / `_file_save` / `_maybe_flush` in `src/eeprom.c`, wired in `src/libretro.c` at the four flush
  points named above (unload, serialize, reset + game switch, and the ~10 s tick of `retro_run`,
  counted on the machine clock: `GBUC_EE_FLUSH_CYCLES = 160 000 000` cycles = 600 frames) and in
  `tests/probe_restart` as `--savedir=`. Path = `<save dir minarch serves>/<rom basename>.eeprom`
  (only the last extension dropped, sanitised so a ROM path cannot escape the directory; tg5040
  serves `/mnt/SDCARD/Saves/GBUC`, measured). Created on the first write, read back after every
  load **and after `retro_reset`** (the machine reset erases the array, so the file is the only
  source — that is §9 M2's "survives reboot" on the core's own path), written `<path>.tmp` +
  `rename(2)`, with a `mkdir` retry when `launch.sh`'s directory is missing. Knob `GBUC_EE_FILE`
  (1 shipped, 0 measured), the unit stage is `tests/board_test` **stage 15**, the corpus A/B is
  `tests/probe_restart tests/games/moumou.ino.hex 600 <key sequence> --savedir=/tmp/gbuc-ee-ab`:
  run 1 = 13 writes → 1024 B file (fnv1a `0xEEC126D2`), run 2 = 1 write + `lit = 614` vs `571`
  (the saved score is on screen); knob 0 reproduces run 1 twice and creates nothing. Numbers:
  §13. **Open:** the tg5040 "high score survives reboot" run (§9 M2, a device hand-off).

### 6.7 `sd_stub.c`
- Watch `PB2` (SD CS). If a game drives CS active, the core sets `sd_freeze = 1`
  (turn #31): stop stepping the CPU, render `SD not emulated` +
  `press Menu to return` into the framebuffer, log one line to
  `$LOGS_PATH/GBUC.txt`, and emit silent audio.
- No SD commands are answered; MISO reads return `0xFF` so probing loops
  (e.g. Fat16 `SDInit` retry loops) terminate predictably before the freeze notice.
- Early M1 task: audit which of the 6 corpus games touch PB2 (§10.4) so the
  acceptance bar can substitute SD-dependent titles (turn #31).
- **Status (2026-11-26, plan.md §12 OD-8): the card model is DEFERRED; this section's freeze stays the
  planned answer to a title that enables the card.** The design study — what a `.SAV` really is, the
  Simbuino C#/JS comparison, the shared-image `Saves/GBUC/sdcard.img` shape vs a folder, the P4a/P4b/P4c
  split, and what the guest's own card driver demands (CMD9/CMD24/ACMD23) — is written in
  **`doc/sdcard.md`**. Its measurements: no shipped title drives CS active (`sd cs=170..183 active=no`,
  five titles, 120 frames), the OS apps are `active=no` too (`LOADER.HEX` 62, `SETTINGS.HEX` 316,
  `PHYSICS.HEX` 36), a `.SAV` is the **LOADER's** 1024-byte EEPROM dump of *another* game (the §6.6 file
  in a second representation), and `LOADER.HEX` does not run on this core (`DDRC=00`, panel held in reset,
  `lit=0`). Nothing here is built; §6.7's text is unchanged, and the persistence need a card would serve is
  served by §6.6's file + §6.11's state. Reopen triggers: §12 OD-8.
  **Closed as scope 2026-11-26 (§12 OD-11):** with `change_game()` out of the product the card has no in-game
  consumer (the 2015 library has **no SD code at all** — `grep -n "sd\." Gamebuino.cpp` = the printed strings at
  `:136` and `:516`), so P4 is closed, not deferred. **This section's freeze is the shipped answer**, unchanged.

### 6.8 ADC / backlight / I2C / USART stubs
- ADC (**implemented 2026-11-22, `src/adc.c` + `tests/board_test.c` stage 10**): answer channel 6
  with the fixed battery code (`0x308` = Simbuino `ADC.js` `BatteryLevel` = 5001 mV at
  `Battery.cpp:35`, i.e. the user's "battery probe = max, no sampling"), channel 7 with `0`
  (ambient), any other channel `0`; a conversion start (`ADCSRA.ADSC` written with `ADEN` on)
  completes immediately — `ADSC` self-clears, `ADIF` is set, the dispatcher is woken (it raises the
  conversion vector only when `ADIE` is set, so polling games stay quiet), `ADEN` off starts
  nothing. No sampling = no added cycles, which is the tg5040 rule. Corpus measurement
  (`tests/probe_restart tests/games/blocks.hex 120 8=256 20=0`, `diag: adc w=8 r=8 conv=0`):
  none of the five titles ever sets `ADSC` — the eight `ADCSRA` writes are Arduino's
  `ADEN`/`ADPS` startup writes — so the model changes no corpus frame today; it removes the
  `ADSC` busy-wait hang risk §6.8 was written for. `diag.c` reported `ADSC=1` for every title
  because its bit number was 0 (`ADPS0`); `ADSC` is bit 6 (`avr/iom328p.h`), fixed with the model.
- Backlight (PD5/OC0B): accept and ignore PWM writes (no brightness API needed,
  NextUI owns brightness).
- I2C (PC4/PC5) and USART (PD0/PD1): pin writes accepted, no device attached;
  USART TX may log to `$LOGS_PATH/GBUC.txt` when the debug-logging option is on.

### 6.9 `input.c`
- `RETRO_DEVICE_JOYPAD` port 0, standard IDs. Mapping (turn #30):

| libretro ID | Gamebuino | AVR pin |
|---|---|---|
| `JOYPAD_UP/DOWN/LEFT/RIGHT` + `LEFT_STICK` cardinal | dpad | PB1, PB0, PD6, PD7 |
| `JOYPAD_A` (East) | **A** | PD4 |
| `JOYPAD_B` (South) | **B** | PD2 |
| `JOYPAD_X` (North) | **C** | PC3 |
| `JOYPAD_START`, `JOYPAD_SELECT` | none (no such button on Gamebuino) | — |

- Poll `retro_input_state` once per frame; left stick deadzone 30%; sticky
  `RETRO_DEVICE_FRONT_OVERLAY` (NextUI Menu) is not consumed.
- `default.cfg` in the pak ships the binds explicitly (A/DPAD_UP… + `X` for C) so the
  GB C button is reachable on devices whose default binding differs.
- **The pak's `default.cfg` is the Control page** (owner's ruling, host 2026-11-28): the frontend lists one row per label the
  pak declares, and `bind <label> = NONE` is the way to **remove a function** from that page — minarch's
  `Config_readControlsString` reads the value against its function table whose entry 0 is `NONE`, and index 0 means
  binding `-1` (unbound); the optional `:<hint>` after the function names the physical button for display only.
  A label the pak does NOT mention falls back to minarch's own device mapping, so a deleted row keeps the function
  (the owner's device report is the evidence: `L3`/`R3` showed rows on the Control page although this file never named them).
  GBUC therefore declares `L1`, `R1`, `L3`, `R3` **as `NONE`** (the Gamebuino has 7 switches, all seven are bound;
  plan.md §2) and keeps `L2`/`R2` bound-but-unused (risk **R1**'s `gbuc_turbo` seat). `L3`/`R3` had to be declared
  explicitly: they are the stick clicks, which minarch maps by default. The function names are the device's own
  table, read out of `minarch.elf` (`/tmp` extraction of `MinUI.zip`, `.system/tg5040/bin/minarch.elf`, the array at
  `0x498140` that `Config_readControlsString` strcmps the cfg value against): `NONE UP DOWN LEFT RIGHT A B X Y START
  SELECT L1 R1 L2 R2 L3 R3 L4 R4 MENU+UP … MENU+R4`, terminated by NULL; `MENU+<button>` is the frontend's own
  `Supports single button and MENU+button.` shape. Caveat (not measured on device): the frontend
  persists control rows per game in `.userdata/tg5040/GBUC-gbuc/`, so a `<game>.cfg` written by an older pak can keep an
  old shoulder binding — that directory is in §7's uninstall list, delete it when testing this change.
- The MASK is read when the frontend advertises bitmasks, and the 14 per-bit ids are polled **only when the MASK reports
  nothing** (the owner ratified this **"middle"** shape 2026-11-30; `src/libretro.c`, `retro_run`). Rationale measured, not
  assumed: tg5040's minarch answers `GET_INPUT_BITMASKS -> 1` and its MASK **does** carry the presses — both 101STARS logs
  print `keys: B=00 C=00 D=10 -> PINB=DF PINC=FB PIND=E7` (6× in `GBUC-2026-11-26-101stars-notitle-new-emu2.txt`, whose
  build read the MASK only, 9× in `…-new-emu3.txt`), so the A press reached the keypad model and the app's `PIND` read in
  **both** builds (flaws §F6). `pad=0x0000` in the perf lines is a **sampling artifact**: a perf line prints once per
  `GBUC_PERF_LOG_FRAMES = 60` frames (`src/libretro.c:64`) and reports the pad at that instant, so a short press usually
  misses it — read presses from the `keys:` change lines. Cost: 3 `input_state` calls/frame while a key is pressed, 17 only
  in no-key frames, and **no phantom key** while the MASK is authoritative. Host tools (`tests/hostview` gained `--mask
  on|off` and `--bits-stub=VAL`): `blocks.hex`, 120 frames, scripted key cycle → `--mask on` and `--mask off` give the same
  eight key states (`B=01 B=02 C=08 D=04 D=10 D=40 D=80`); with `--mask on --bits-stub=64` (a spurious LEFT the MASK never
  reports) **no line shows two keys at once** (24× `D=10`, 24× `D=00`, 12× each of `B=01/B=02/C=08/D=80`, 12× `D=40` in the
  idle frames = the fallback working); with `--mask off --bits-stub=64` the LEFT lands, which is the hedge.
  START (pad bit 13) stays unmapped by design (§2/§6.9) in every shape.

### 6.10 Core options (turns #28, #38, #51)
Exposed via `RETRO_ENVIRONMENT_SET_CORE_OPTIONS` (v1 API) so minarch builds the
in-game **Emulator → Options** menu. Persisted by minarch in
`.userdata/tg5040/GBUC-gbuc/minarch.cfg` (per-game override: same folder,
`<game name>.cfg`).

| Option | Values | Menu preselect |
|---|---|---|
| `gbuc_lcd_contrast_ramp` | Low / Normal / High (white level mapping) | **Low** |
| `gbuc_logging` | On / Off | Off |

**Labels and the preselect, 2026-11-29 (host).** The two rows are written with capitalized values and the
contrast row's `default_value` is `Low`; the old spelling was `low / normal / high` (default `normal`) and
`enabled / disabled` (default `disabled`). Two facts the rename does **not** change, both measured:
the *index* semantics are untouched (`Low`=0, `Normal`=1, `High`=2 — `gbuc_options_read` maps the string to
the index, `src/options.c:293`), and the core's own code default `gbuc_opt.contrast_ramp = 1` (Normal,
`src/options.c:183`) is untouched, so a frontend that answers no `GET_VARIABLE` — `tests/smoke
--settings=defaults`, i.e. everything the frame/perf gates run — is the same machine as before:
`moumou.ino.hex frames=60 fnv1a=3F7DF22B fbhash=D86D3F69 halts=0` and `blocks.hex fnv1a=36D04B81
fbhash=3CF54A3D halts=0`, identical on both builds (wiped `build/obj` each time, per the AGENTS rule).
What *does* move is the device: minarch seeds the row from `default_value`, so the shipped console now
starts at **Low**, and every persisted `minarch.cfg` that stores the old spelling resolves to the fallback
index (Normal) rather than to the label it was written with.

**The menu is 2 options.** `gbuc_lcd_gray_blend` and `gbuc_rng_seed` left it on the owner's ruling of
2026-11-28 (§12 **OD-17**), and both are code defaults in `src/options.c`: `gbuc_opt.gray_blend = 3`
(the depth §6.10 recorded; **inert** — `src/lcd.c` composes 1-bit and nothing consumes the field, because
the §6.4 temporal blend is the unshipped M2 unit, and every value of the old option composed the same
picture) and `gbuc_opt.rng_mode = 1` = **random**, which is the console's behaviour (§6.8: the library
seeds `random_register()` from ADC noise). Neither is read from the frontend any more, so a stale
`minarch.cfg` entry for a removed key cannot move the machine — measured, in §12 OD-17.

`gbuc_step_batch` left the menu on the owner's ruling of 2026-11-28 (§12 **OD-18**: "make 16 as define in code,
remove Step batch emulator option"), on the same host day as §12 **OD-9 (b)**'s curve measurement (plan2-port **D30**).
The machine now runs `GBUC_STEP_BATCH = 16` (`src/ctx.h`): the curve saturates (marginals from n = 1 are ×2.72 at 8,
×1.18 at 16, ×1.07 at 32, ×1.05 at 64, ≤ ×1.02 past that — the early ends cap a batch at ~24 instructions), and 16 is
the smallest value the measured device anchors put over §10.2's 16 M cycles/s (8 ≈ 92 % of real time, 16 ≈ 103 %,
32 ≈ 106 %, 64 = 109 %, and above real time tg5040 does not throttle, so a surplus is gameplay tempo, not a saving).
There is therefore no player-facing answer left on this axis, and its A/B is the build knob
`make EXTRA_CFLAGS=-DGBUC_STEP_BATCH=<n>` (object tree wiped) + `tests/probe_batchspeed`, which measures any value
1..256 without a rebuild. The measured effect, the cost of the axis and the exactness of the frame budget are
written at OD-9 (b), OD-18 and `src/cpu.c`'s batch comment.

**Not menu options — the axes whose default the owner and the measurements settled (§12 **OD-14**,
**OD-15** — both 2026-11-30 —, **OD-17** and **OD-18**, 2026-11-28).** Each is a named constant in the code with
its measurement cited at
its definition, and each keeps its A/B as a build knob (`make EXTRA_CFLAGS=-D<KNOB>=0`, object tree
wiped per the AGENTS.md rule) — except the two of **OD-17**, which have no consumer and therefore no
knob: with nothing reading the field there is nothing to A/B, so their A/B is the implementation
(the M2 blend, the ADC-noise seed), not a flag:

| Axis | The default is | Shipped | The A/B build |
|---|---|---|---|
| Speaker enable (§6.5, **OD-15**) | `GBUC_AUDIO_ENABLED` (`src/audio.h`), seeded into `gbuc_opt.audio_enabled` | 1 = the frame's 735 samples are emitted | `-DGBUC_AUDIO_ENABLED=0`, and the harness's `tests/smoke --audio=0` |
| Speaker output level (§6.5, **OD-15**) | `GBUC_AUDIO_VOLUME` (`src/audio.h`), seeded into `gbuc_opt.audio_volume`, applied as `sample * volume / 100` | 100 = unity gain (the model's own level, undiminished; the mapping's ±8192 scale cannot clip) | `-DGBUC_AUDIO_VOLUME=80` (the old menu default), `--vol=0` for silence |
| Speaker DC-block (§6.5, **D27**, §F11) | `GBUC_AUDIO_DCBLOCK` (`src/audio.h`), seeded into `a->dcblock` by `gbuc_audio_reset()` and carried by §6.11 state | 1 = enabled | `-DGBUC_AUDIO_DCBLOCK=0` = golden's unblocked output |
| Audio pacing (**D28**, §F11) | the delivery contract itself (`src/libretro.c`): 735 **stereo** frames per frame, never a function of wall time | the `off` stream | none: the wall-time spread is removed with the option |
| LOADER vector at word `0x3FFE` (§6.1, **OD-10/OD-11**) | `GBUC_LOADER_SHIM` (`src/board.h`), applied by `gbuc_board_load_flash()` to every image | 1 = shim (our own `ret`) | `-DGBUC_LOADER_SHIM=0` = the erased vector, the measuring stick |
| LCD gray-blend depth (§6.4, **OD-17**) | `gbuc_opt.gray_blend` (`src/options.c`, `gbuc_options_set_defaults()`) | 3, **inert** — no consumer; the panel composes 1-bit | none: the axis needs the M2 blend implemented before it can be measured |
| RNG seed mode (§6.8, **OD-17**) | `gbuc_opt.rng_mode` (`src/options.c`) | 1 = `random`, the console's own ADC-noise shape | none: `ctx->rng_seed` has no consumer yet (see the RNG note below) |
| Step batch (§6.2, **OD-9 (b)**, **OD-18**) | `GBUC_STEP_BATCH` (`src/ctx.h`), seeded into `gbuc_opt.step_batch` and pushed by `src/libretro.c` | 16 instructions per timer+interrupt service | `-DGBUC_STEP_BATCH=1` = the licence source's per-instruction loop (the pre-OD-18 machine); `tests/probe_batchspeed … --sweep=1,8,16,32,64,128,256` |

Why they left the menu, per axis: the DC-block device A/B came back a **NULL** (§F11 item 6, the buzz
was on both sides), so it is a fidelity question for the code, not a taste question for the player;
audio pacing shipped `off` because the owner's device verdict was that `off` sounds **more accurate**
than `on` (§F11 item 11), so one delivery shape is the whole contract; the LOADER vector has one
shipped answer since OD-11 removed the loader feature, so the only live value of `off` is a
measurement; and the two audio axes of **OD-15** left the menu on the owner's ruling of 2026-11-30
with the mute axis measured NULL on the device (§F11 items 2-3) and the volume axis a plain gain —
the shipped pair is `enabled` + `100`, i.e. the console's own speaker at full scale.
The gates that watch this: `tests/run-tests.sh` stage 2b registers **2** options (`gbuc_lcd_contrast_ramp`,
`gbuc_logging`) and fails if any of
`gbuc_audio_dcblock` / `gbuc_audio_pace` / `gbuc_loader` / `gbuc_audio_enabled` /
`gbuc_audio_volume` / `gbuc_lcd_gray_blend` / `gbuc_rng_seed` / `gbuc_step_batch` reappears in the payload
(the step-batch key joined the list with **OD-18`; `tests/cpu_test` stage 11 is the batch's unit gate, and a
reset machine must report the compiled `GBUC_STEP_BATCH`); `tests/board_test` stage 16 A12 witnesses the DC-block
side this build is on and stage 20 the vector this build writes, and stage A5 measures the volume
maths (`0` = silence, linear scaling, `>100` clamps) on explicit arguments, so it is the same on
every build.

Not shipped, with the evidence recorded (§2): an **LCD pin map** option — considered on
2026-11-21 for the a2k title, measured against the schematics, both Gamebuino libraries and
Simbuino's model, and rejected: there is only one panel wiring, and the title's fix is its own
rebuild (§10.4). The `gbuc_lcd_pinmap` code and its tests were removed the same day.

**Not a core option, and said so in code (§12 OD-12, 2026-11-26): the `SETTINGS_PAGE`.** Contrast, backlight,
ambient light, volume, the start-menu timer, the battery thresholds and the username are **machine state** in the
Gamebuino model — they live in app-space flash at byte `0x7780`, where every corpus ROM's `readSettings()` reads them
(`settings.c:48`, `Gamebuino.cpp:527-547`). Since 2026-11-26 `retro_load_game()` writes our own authored defaults page
there (the owner's shape: defaults **in RAM**, no `.page` file, no `.hex`, no core option), so the console behaves as a
flashed console: `settingsAvailable()` is true and the title's own settings menu shows real values. The contrast axis
is now the page's: the panel's VOP comes only from the guest's own extended-command byte (`src/lcd.c:309-310` stores the
7-bit value and logs `Set VOP = %u`), so a page carrying 30 / 60 / 80 makes the machine run 30 / 60 / 80 — measured in
board_test stage 21. There is **no contrast core option** in the §6.10 menu and no forced-VOP knob in `src/lcd.h`: the
`gbuc_vop` named in the OD-12 ruling text above is that ruling's vocabulary, not a shipped lever (the menu's
`gbuc_lcd_contrast_ramp` is the white-level mapping, a different axis). The page's cycle cost and its measured effect on
the frame hashes are recorded in §12 OD-12.

`gbuc_audio_dcblock` and `gbuc_audio_pace` sat in this table from 2026-11-26 to 2026-11-30, and
`gbuc_audio_enabled` / `gbuc_audio_volume` from the first menu of turn #28 to the same day; the LCD gray
blend and the RNG seed sat in it from turn #28 to 2026-11-28. Their
measurements, the F11 ladder and the device verdicts are §12 **OD-14** / **OD-15** and §13, and the axes
now live in the code (the table above names where).

Explicitly **not** shipped (turns #38, #51): frameskip, and CPU % / turbo **unless** the
M1 aarch64 perf spike shows tg5040 cannot sustain 16 MHz — turn #51 authorises adding
`gbuc_cpu_speed` (10/25/50/75/100 %) and `gbuc_turbo` (bound to L2) in that case only.
Until the spike says otherwise, the **three** options in the table above are the whole menu. See risk **R1**.

**Frontend contract (measured on device, 2026-11-21):** minarch.elf (tg5040) requires
`struct retro_core_options_v2.categories` to be **non-NULL**; `OptionList_v2_init`
dereferences `categories[0].key` at function entry with no NULL test, so `categories =
NULL` segfaults the frontend (every ROM closes back to the game list). The encoding of
"no categories" that both RetroArch and minarch accept is a non-NULL array terminated by
`{ NULL, NULL, NULL }` — the shipping ZXS core sends exactly that. Registered option
count is verified on host by `tests/run-tests.sh` stage 2b against a minarch-parity
handler in `tests/hostview.c` (versions 2, 1, 0).

RNG note: the Classic library seeds `random_register()` from ADC noise; with ADC
stubbed, seeds would repeat every run. That is why the code default is **`random`**
(`gbuc_opt.rng_mode = 1`, plan.md §12 **OD-17**): `fixed` was only ever interesting as a
menu lever for a seed the core does not consume yet — `grep -rn rng_seed src/` finds the
`ctx->rng_seed` field, the §6.11 serialization of it and no reader. When the seed gets a
consumer (the P-series RNG/ADC unit), `random` derives the seed from the first
`retro_input_state` transition timestamps.

### 6.11 `state.c` — serialization (turn #30)
Layout (little-endian), single blob for `retro_serialize_size` / `_serialize` / `_unserialize`:

```
magic "GBUC" (4) | version u32 = 1 | rom_crc32 u32 | rom_size u32
cpu: R[32] GPR, SREG, PC(u32), SPS(u32), cycle_counter(u64), clkpr, mcucr
sram: 2048 B | flash: 32768 B | eeprom: 1024 B
io: pin/port/ddr for B, C, D; spi spcr/spsr/spdr; adc admux/adcsr/adch/adcl
timer: tccr0a/b tcnt0 ocr0a/b, tccr1a/b tcnt1 ocr1a/b, tccr2a/b tcnt2 ocr2a/b
lcd: page RAM 84x6, x, y, extended, powerdown, invert/blank mode, vop, dc, ce, rst
audio: last ocr2b, low-pass state, resampler phase
input: none (transient)
```
- ROM bytes are included (§4 decision: no, they are **not** included — the header
  carries `rom_crc32` + `rom_size` and `retro_unserialize` refuses a mismatch
  with a log line + `retro_set_environment` message).
- Size estimate: ~35 KB uncompressed; `retro_serialize_size` reports that.
- Reject states from future versions with a clear message (no forward compat promise).

**Status (2026-11-25, plan2-port §4 P5): implemented, measured, shipped.** The sketch above is not the
layout — it names `clkpr`/`mcucr`/`ocr0a/b`/`ocr1a/b`/`ocr2b` (none exists in `struct gbuc_ctx`) and omits
SP/SPS, the timer0/1 cycle accumulators, `next_timer_event`, the EEPROM *model* (in-flight write +
`eecr/eear/eeddr`), the pins/DDR, the LCD census counters, the audio queue/DC/RC, SPI's
`SPSR`/`SPDR`/`read_buffer`/subscribers, USART and `randn/rndh/eardy/sleeping/active`. `src/state.c` ships
12 blocks — header, cpu, io, sram, **flash only on the `GBUC_STATE_FLASH` axis**, eeprom (array + model),
eemod (the §6.6 flush tick), lcd, audio, spi, usart, board — measured **7 890 B** at `GBUC_STATE_FLASH = 0`
(the shipped value, so the §6.11 flash bullet wins over the block list: the header's `rom_crc32` +
`rom_size` is the identity gate, risk R10) and **40 658 B** at `= 1`; `GBUC_STATE_VERSION = 2` (version 1 is
the header-only state that was in the tree, refused with a message naming it). A restore re-attaches the
hooks and re-syncs the EEPROM file. Numbers, gates and the five-title corpus A/B: §13 2026-11-25.

### 6.12 `libretro.c` — API surface
- `retro_get_system_info`: `"gbuc"` / `"Gamebuino Classic"`, `need_no_game = false`,
  `valid_extensions = "hex"`.
- `retro_get_av_info`: 84x48, `aspect_ratio = 84.0f/48.0f`, `fps = 60.0`.
- Pixel format: request `RETRO_PIXEL_FORMAT_0RGB1555` (minarch's native format);
  fall back to RGB8888 conversion if the env refuses.
- Geometry change: not used (fixed).
- `retro_set_controller_port_device`: accept and report port 0 = JOYPAD only.
- Environment callbacks: `SET_PIXEL_FORMAT`, `SET_CORE_OPTIONS`,
  `GET_LOG_INTERFACE` (mirrors `$LOGS_PATH/GBUC.txt`), `SET_ROTATION` (no),
  `SYSTEM_DIRECTORY` (for EEPROM/save path discovery), `MESSAGE`,
  `GET_SERIALIZATION_SIZE`, `SET_SUPPORT_ARCADE_OPTIONS?` no, `CHEATS: none`,
  `PERFORMANCE_LEVEL` reported, `SET_INPUT_DESCRIPTORS` (A/B/C/Dpad).
- `retro_run` per §5. No threads, no file watches, no dynamic allocation per frame
  after `retro_init`; libc + libm only (§8 audit).

---

## 7. Pak packaging

`dist/Emus/tg5040/GBUC.pak/launch.sh` (turns #4, #17 — core inside the pak because
`.system/` is wiped on update):

```sh
#!/bin/sh
EMU_EXE=gbuc
CORES_PATH=$(dirname "$0")
EMU_TAG=$(basename "$(dirname "$0")" .pak)
ROM="$1"
mkdir -p "$BIOS_PATH/$EMU_TAG" "$SAVES_PATH/$EMU_TAG" "$CHEATS_PATH/$EMU_TAG"
# No extra save subdirectory: the core writes <the save directory minarch reports>/<rom>.eeprom,
# and minarch reports $SAVES_PATH/$EMU_TAG (§6.6, measured on device).
HOME="$USERDATA_PATH"
cd "$HOME"
minarch.elf "$CORES_PATH/${EMU_EXE}_libretro.so" "$ROM" > "$LOGS_PATH/$EMU_TAG.txt" 2>&1
EXIT_CODE=$?
if grep -q "GBUC: loader: missing" "$LOGS_PATH/$EMU_TAG.txt" 2>/dev/null; then
	if command -v show.elf >/dev/null 2>&1; then
		show.elf "GBUC: this game calls the Gamebuino LOADER; put gamebuino_boot.hex in Bios/GBUC" 2
	fi
fi
exit $EXIT_CODE
```

**OD-10 shape of this file (2026-11-28):** there is deliberately **no pre-launch BIOS check** — needing the LOADER
is a per-ROM fact the core measures (plan.md §12 OD-10: blocks/a2k/101STARS carry the call, braverats/sndfx do
not), and the sentence is emitted **after** the run, gated on the core's own `GBUC: loader: missing` log line and
on `show.elf` existing (its argument shape is unmeasured on device). Which modes make that line appear:
`gbuc_loader=bios` and `require` (the two that look for the file). **Only `require` asks the frontend to exit**
(`RETRO_ENVIRONMENT_SHUTDOWN` after one complete frame, plus `SET_MESSAGE`); `bios` logs and keeps running, and
the default `shim` never mentions a file at all. Exit is therefore the user's choice of option, not a pak rule.
**Superseded 2026-11-26 (§12 OD-11):** `gbuc_loader` is `shim|off` only, so **no mode produces
`GBUC: loader: missing` any more** — the `grep` + `show.elf` sentence above is removed from `launch.sh`, and
`Bios/GBUC/` is no longer the place a bootloader file is expected. `shim` answers word `0x3FFE` with our own `ret`,
which is the library's own "no SD card or no LOADER.HEX" case, so the C key shows that screen and nothing else.

`make-pakz.sh` → `out/nextui.gbuc.tg5040.pakz` (zip rooted at SD root, exec bit kept):

```
Emus/tg5040/GBUC.pak/launch.sh                      (0755)
Emus/tg5040/GBUC.pak/gbuc_libretro.so
Emus/tg5040/GBUC.pak/default.cfg
Roms/Gamebuino Classic (GBUC)/BRAVERAT.HEX        (sample set = **three** titles, renamed to
Roms/Gamebuino Classic (GBUC)/MOUMOU.HEX           8+3 (DOS) names — §12 **OD-19**, 2026-11-28;
Roms/Gamebuino Classic (GBUC)/TOP_CAP.HEX          sources `tests/games/braverats.ino.hex` and
                                                   `moumou.ino.hex`, copied byte-for-byte;
                                                   TOP_CAP.HEX — §12 **OD-29**, 2026-12-18 — is the
                                                   owner's Gamebuino port of Top Cap, read from its
                                                   build output `~/prj/top_cap/src/gamebuino/bin/`,
                                                   `GBUC_TOPCAP_HEX` overrides)
Bios/GBUC/            (created by launch.sh; empty by default — **§12 OD-11, 2026-11-26: no file is expected
                      here; the shim is the machine's own default `GBUC_LOADER_SHIM = 1` (§12 OD-14 removed the
                      `gbuc_loader` menu entry) and the core reads no bootloader)**
```

Install/verify:
- Copy `.pakz` to SD root → reboot → boot script unzips it, logs in
  `.userdata/tg5040/logs/GBUC.txt`.
- Manual install for iteration: copy `Emus/tg5040/GBUC.pak/` and `Roms/...` directly
  (faster than the pakz round-trip).
- Uninstall: delete `Emus/tg5040/GBUC.pak`, `Roms/Gamebuino Classic (GBUC)`,
  `.userdata/tg5040/GBUC-gbuc/`, `.userdata/tg5040/GBUC/`.
- README must state the v1 caveats verbatim: **no SD card**, no battery/I2C/serial,
  no tg5050/h700 build, no resume-from-savestate cross-game, `Menu` button exits.

**Publishing (2026-11-28, §13):** `./publish.sh` copies a *verified* artifact set from this repo into the
publishing repo `../nextui-gbuc-pak` (`pak.json`, generated `README.md`, the licence set, `pak/launch.sh`,
`pak/default.cfg`, `GBUC.pakz` + `.sha256` as **release assets**). It compiles nothing — the `.so` stays a hand
build — and it refuses to copy an archive it cannot tie to the audited core (version string in the `.so`,
§8 audit, archive freshness, §7 contract + md5, payload == tracked sources). Store contract and the three
reference paks: `doc/publishing.md` Part 2. Pak Store submission stays out of v1 scope (§1).

---

## 8. Build

Host (development, x86_64):

```sh
make -j$(nproc)                # build/gbuc_libretro.so + tests/smoke
./tests/run-tests.sh           # frame hashes + perf gate
```

tg5040 cross build (`build-tg5040.sh`, same shape as
`/home/willow/prj/nextui/zxspectrum/build-fuse-tg5040.sh`):

```sh
docker run --rm -v "$PWD/build":/root/workspace \
  ghcr.io/loveretro/tg5040-toolchain:latest /bin/bash -lc '
    set -e; cd /root/workspace/src
    make CC=aarch64-nextui-linux-gnu-gcc \
         CFLAGS="-O2 -march=armv8-a+crc -fno-plt -fPIC" \
         LDFLAGS="-shared -Wl,--no-undefined -Wl,-O1" \
         libretro
    aarch64-nextui-linux-gnu-strip gbuc_libretro.so'
```

Hard gates checked by the script (fail the build on violation):

```sh
readelf -d  gbuc_libretro.so | grep NEEDED     # only libm.so.6 / libc.so.6
readelf -V  gbuc_libretro.so | grep -o 'GLIBC_[0-9.]*' | sort -V | tail -1   # must be <= GLIBC_2.17
nm -D --defined-only gbuc_libretro.so | grep -c ' T retro_'                  # >= 20
```

Constraints: no libelf, no SDL, no pthreads requirement, no `gettimeofday`-driven
threads (minarch supplies timing), no `/mnt/SDCARD` hard-coding (paths come from
`$SAVES_PATH`), no GPL code in an MIT core (OD-1 resolved: Option A, so simavr/gbsim are
not linked and not translated — the audit list below is the enforcement).

---

## 9. Milestones

Status 2026-11-23 (measured gates): **M0 ✅** (pakz installs, minarch shows the card, log file
created). **M1 ✅** host: 600-frame corpus green, `blocks.hex` 66.4 M AVR cycles/s (415 %),
`a2k.hex` 62.8 M (393 %); device: 1-bit picture + dpad/A/B/C confirmed, speed **33–37 %**
(R1/R4 → turn #51 contingency authorised, knob not yet built). **M2 ⏳ not started** — gray blend
not shipped (the panel composes 1-bit; the blend depth is a code default with no consumer since §12 **OD-17**,
and `src/libretro.c` says so at the compose call), `audio.c` and
`eeprom.c` do not exist. **M3 ⏳** SD freeze not implemented (only `diag` counters). **M4 ◐**
core options wired + device-verified; state format is header-only; README compat table pending.
**M5 ⏳.** The work is sequenced in `doc/plan2-port.md`.

**M0 — skeleton + packaging proof (½ day)**
Repo + git init, `LICENSE`, `THIRD-PARTY.md`; `libretro.c` with static test-pattern
framebuffer; `Makefile` host + docker cross; `build-tg5040.sh`; `make-pakz.sh`;
`launch.sh`. *Acceptance:* cross `.so` passes the §8 audits, `.pakz` installs on
tg5040, minarch shows the pattern, log file is created.

**M1 — MVP core (2-4 days, turn #43) + perf spike (turn #51 gate)**
`ihex.c`, Simbuino→C CPU port (`cpu.c`/`bus.c`/`timer.c`), ioport + keys, SPI→LCD,
frame/step budget, input, logging; `tests/smoke` with frame hashes; and a **perf spike**
on aarch64 (cross-built, on-device): report AVR cycles/s for `blocks.hex` + `a2k.hex`.
*Acceptance:* `blocks.hex` + `a2k.hex` at full speed on tg5040 with working dpad/A/B/C
(1-bit picture), and host smoke test green (no audio, no gray yet).
*Perf decision:* cycles/s ≥ 16 M on device → ship the §6.10 four-option menu as-is;
below that → add the `gbuc_cpu_speed` + `gbuc_turbo` contingency (turn #51) and record
the measured shortfall in the README.

**M2 — gray + audio + EEPROM (2-3 days)**
Temporal blend + contrast ramp, OCR2B audio path, EEPROM file persistence.
*Acceptance:* gray/appearance matches the real Gamebuino on a gray demo,
`sndfx.ino.hex` audible and recognisable, EEPROM survives
reboot (high score kept).

**M3 — SD policy + full corpus (1-2 days)**
SD CS detection + freeze notice, SD-usage audit of the corpus, substitute SD-dependent
titles, EEPROM/state cross-check, state save/load across games refused.
*Acceptance:* 6 corpus games at 100% speed on tg5040 with picture + gray + input +
audio + EEPROM (turn #31), SD-touching game shows the freeze notice.

**M4 — robustness and options (1-2 days)**
Core options wired to minarch menu, state format finalised, log verbosity, error
messages for bad `.hex`, graceful handling of `SLEEP`/watchdog/reset loops, README
compatibility table.
*Acceptance:* options change behaviour live; a non-game `.hex` reports an error
without crashing minarch.

**M5 — release (½ day, turn #41)**
`nextui.gbuc.tg5040.pakz` + README (install, caveats, compatibility list,
build-from-source), version tag, source published per licence obligations.

Dependencies: M1 gates everything; M2/M3 can overlap once M1 is device-verified.
OD-1 is answered (Option A), so M0/M1 can start immediately; the M1 perf spike decides
whether the turn #51 speed contingency fires.

---

## 10. Verification and testing

**10.1 Host harness (`tests/smoke.c`)**
Load a `.hex`, run N frames with a fixed synthetic input script, print per-frame
FNV-1a over the 84x48 framebuffer + checksum of EEPROM + audio RMS. Compare with
`tests/golden/hashes.txt` (turn #40: snapshots frozen after eyeball approval).
Exit non-zero on any mismatch; print the diff frame index.

**Two baselines, both frozen (owner's ruling 2026-11-26: "do C", §12 OD-12).** The gate compares
**two machines** of the same corpus, because the core has two shapes and only one of them is on the
device:

| machine | how it is run | what it is | frozen rows / blocks |
|---|---|---|---|
| **erased** | `tests/smoke <rom> 600` | the harness's own shape — the machine every plan.md corpus number was measured on, and the shape the golden JS engine (`tests/golden/golden_trace.js`, §10.4 secondary reference: it decodes the app `.hex` and nothing else) is in | unprefixed summary rows + `@<game>` blocks |
| **page** | `tests/smoke <rom> 600 --settings=defaults` | **the device machine**: the SETTINGS_PAGE defaults page written at load, what `retro_load_game()` builds on tg5040 (§12 OD-12) | `page:<game>` rows + `@page:<game>` blocks |

`tests/run-tests.sh` stage 4 checks the summary row of each title in **both** machines (10 rows);
`tools/freeze-golden.sh --check` compares every frame of both (600 × 5 × 2, rc=0, measured
2026-11-26). Generated by the same tool, never hand-written; the 2026-11-24 erased rows, blocks and
approval are preserved byte-for-byte in the file and its header. Measured difference between the
two machines: four titles hash identically, and `sndfx.ino.hex` moves its summary hash because it
reaches the **same picture one frame earlier** (its page site is inside the boot: `lit=465`,
`fb=CC32F84F` at frame 3 erased, frame 2 with the page; every `fb=` after it is the same value, and
the per-frame art is pixel-identical at frames 30 and 599 — the running hash folds frame order), its
`audio_rms` moving 5713 → 5787 on the gain-80 rows, 7142 → 7235 on the unity-gain rows re-frozen
2026-11-30 (§12 **OD-15**). Nothing was weakened to get green: the erased rows are the 2026-11-24
snapshot and the page rows were **added**.

**10.2 Performance gate (turns #38/#51: no speed knobs by default → measurement is load-bearing)**
Report `avr_cycles_emulated / wall_seconds` vs 16 000 000 target:
`speed = cycles/16e6*100%` per game, host and tg5040. v1 requires ≥ 100% on tg5040
for all 6 corpus games; record the numbers in README. Measured in the M1 perf spike
(Simbuino-derived interpreter, `blocks.hex`/`a2k.hex`) **before** LCD/audio polish, and
again at M3 on the full corpus. A shortfall below 100% on tg5040 fires the turn #51
contingency: add `gbuc_cpu_speed` + `gbuc_turbo` (§6.10) and document the measured
percentage in README; frameskip remains out of scope.

**10.3 Device checklist (tg5040)**
`.pakz` install → boot → ROM list shows games → each game: boots, picture centred,
dpad/A/B/C responsive, audio audible, savestate save/load, exit with Menu,
EEPROM value survives reboot, log file readable, no brightness/volume side effects.

**10.4 Corpus and SD audit**
Corpus: `blocks.hex`, `a2k.hex`, `braverats.ino.hex`, `moumou.ino.hex`,
`sndfx.ino.hex` (turn #14, copied from
`/home/willow/Arduino/Simbuino4Web-patched/hex`).

**Substitution (2026-11-21):** `a2k.hex` is the arduino-cli rebuild of
`/home/willow/Arduino/A2K/A2K.ino` (`arduino-cli 1.4.1 compile --fqbn arduino:avr:uno
--libraries "$HOME/Arduino/libraries"`, same route as `braverats.ino.hex`), installed over the
2015 binary in that hex folder (kept as `a2k.hex.legacy-2015-pre-r2`). It is not a pin-map
question (§2): the legacy binary drives no panel line of this console, so it renders in no
emulator, ours or Simbuino's. Rebuilt it paints: host lit=686 over 9 `Display::update()` frames,
confirmed on tg5040 (title + play, no freeze).
SD audit method: instrument the PB2 (SD CS) line in the core; log any active-CS
event during a 120 s scripted run per game; anything that touches SD is
substituted (turn #31) and recorded in the README compatibility table.
Secondary reference: run the same game in Simbuino4Web (browser) as the golden
behaviour reference and compare the LCD page RAM state, not pixels.

**10.5 Real-hardware calibration (turn #16)**
Gray ramp, audio timbre and volume curve, and frame pacing are
photographed/recorded on the real Gamebuino and matched on the axis's own lever —
the menu's `gbuc_lcd_contrast_ramp`, and for the audio axes the build-time constants
`GBUC_AUDIO_VOLUME` / `GBUC_AUDIO_ENABLED` (plan.md §12 **OD-15**: the volume entry left
the menu on 2026-11-30, so the calibration A/B is two builds, `--vol=N` on the host).
No hard-coded guessing.

---

## 11. Risk register

| ID | Risk | Impact | Mitigation |
|---|---|---|---|
| **R1** | **MEASURED, REAL (2026-11-21).** tg5040 runs `braverats.ino.hex` at 5.26–5.97 M AVR cycles/s = **33–37 % of 16 MHz** (device log `doc/device-logs/GBUC-2026-11-21-braverats-freeze.txt.xz`, 4 perf lines at frames 120/180/240) | Core runs at ~1/3 speed on device, no user remedy shipped yet | Turn #51 contingency is now **authorised by measurement**: ship `gbuc_cpu_speed` (10/25/50/75/100 %) + `gbuc_turbo` on L2 and record the measured percentage in README (frameskip stays out). Not yet built: `doc/plan2-port.md` §7. **Re-dated with the moumou device log
  (`doc/device-logs/GBUC-2026-11-23-moumou.txt.xz`, P2 build): 6.00 / 5.81 / 5.68 M AVR cycles/s =
  37 / 36 / 35 % at frames 120/180/240, `stalls=0 halted=0` on every perf line** — moumou plays
  correctly on device, at the same 1/3-speed shape as braverats, so this is the device axis and not
  a title fault. Consequence the owner measured by hand: **a 60 s wall run is ~22 s of gameplay, not
  enough to finish moumou**, so the §9 M2 device leg is parked with the run protocol
  (`doc/device_runs.md`); the §6.10 speed menu + `gbuc_turbo` is the answer, and its bar is a
  measured device percentage per setting.
  **CLOSED on device 2026-11-27, shipped 2026-11-28 (§12 OD-18): the step batch is the remedy, not the speed
  menu.** `n = 64` measured **17.00-18.30 M = 106-114 % of 16 MHz** on moumou
  (`doc/device-logs/GBUC-2026-11-27-moumou-batch64.txt.xz`, 30 `perf:` samples, `halted=0 stalls=0`), the shipped
  `16` sits at **~103 % of real time** (interpolated between the `n = 1` and `n = 64` device anchors, §12 OD-9 (b)
  fact 3), so tg5040 is **over §10.2's gate**: the README's v1 caveats now read "keeps up with real hardware — and
  can run slightly fast", not 1/3. `gbuc_cpu_speed`/`gbuc_turbo` stay unimplemented and measurement no longer
  asks for them; the open leg is the device 8/16/32 A/B (§12 OD-18), owner's correction 2026-11-29 |
| **R2** | Licence provenance: simavr/gbsim are GPLv3, Simbuino is MIT; core ships MIT (OD-1) | Mixing GPL code into an MIT core | Resolved by OD-1 = Option A: no simavr/gbsim code in the build; ship Simbuino `LICENSE.TXT` + `NOTICE` attribution and a `THIRD-PARTY.md` provenance table |
| **R3** | **closed** by OD-1 (simavr is not used) | none | n/a (kept for the audit trail) |
| **R4** | **MEASURED, REAL.** Host 66.4 M AVR cycles/s (`blocks.hex`, 415 % of 16 MHz) vs device 33–37 % **at `n = 1`** (post-batch the device is over 16 M, see R1): the device/host ratio was ~7-8x | R1 | Opcode dispatch is lean (generated word-indexed table, no C# object indirection); the shortfall is the device, so the answer is R1's axis — it came out as the step batch (§12 **OD-18**), not the interpreter and not the speed menu |
| **R5** | Pull-up/input semantics mismatch (gbsim's documented "pull-up hack") | Games read stuck buttons | Explicit PIN computation rule (§6.3); verify with `blocks.hex` dpad on device |
| **R6** | Gray appearance mismatch (temporal blend vs real panel) | Visibly wrong art | Calibrate on the real unit (§10.5). The shipped renderer is **pure 1-bit** and the blend depth is a code default with no consumer (`gbuc_opt.gray_blend`, §12 **OD-17**: the menu row showed no difference because every value composed the same 1-bit picture), so a calibration is a code change with a device A/B, not a menu pick |
| **R7** | Audio timbre/level off (RC filter + piezo unknown) | Quiet/harsh sound | Calibrate against real hardware; use Simbuino's mapping as the reference curve |
| **R8** | Games that need SD become unplayable (no SD in v1) | Compatibility loss | Freeze + notice (§6.7), README table, corpus substitution (turn #31); SD read-only as the natural M6 follow-up. **Re-dated 2026-11-26 (OD-8):** the card model is deferred and the corpus audit is done — no shipped title drives CS active (`sd cs=170..183 active=no` ×5, 120 frames), so the loss is confined to titles outside the corpus that save to the card themselves |
| **R9** | `.hex` files that embed the Arduino/Gamebuino bootloader confuse the loader | Blank screen / bad vectors | Loader rules §6.1 + explicit error messages |
| **R10** | State files exchanged across games silently corrupting a save | Data loss | CRC + size gate in header (§6.11) |
| **R11** | **CLOSED on device (2026-11-21).** `GBUC-gbuc` option dir works; the real frontend failure was `categories == NULL` in `SET_CORE_OPTIONS_V2`, root-caused and fixed (log `doc/device-logs/GBUC-2026-11-21-crash.txt`), reproduced in `tests/hostview.c` stage 2b | Options not applied | Device-verified: "core options registered: SET_CORE_OPTIONS_V2 (version 2), 6 options" |
| **R12** | Simbuino lacks Timer2/`spm`/watchdog semantics (its own TODO list) | Games using them misbehave | Stub deterministically (§6.8), log, list in README |

---

## 12. Open decisions and immediate next actions

**OD-1 — RESOLVED (turn #50): Option A** — port Myndale/Simbuino's C# `Simbuino.Emulator`
to C11; core ships **MIT** with Simbuino attribution. Rejected: B (JS port, same engine
but further from the maintained upstream), C/D (GPLv3 propagation via simavr),
E (clean-room CPU, highest cost, no licence benefit over A).

**Open decisions (2026-11-24): D1-D4 and D6-D13 of `doc/plan2-port.md` §2** — parity-first ordering, the
opcode-legality knob (D2: measured 2026-11-24 — the 328P-true set kept as the model,
`GBUC_LEGALITY_GOLDEN=1` ships upstream's own executable set, the upstream throw set is the
comment-stripped census of 14 live throws, the corpus executes none of the delta rows, §13), SP width (D3: measured 2026-11-24 — the 12-bit default kept, the datasheet's
11-bit reading shipped as the `GBUC_SP_11BIT` knob, both sides measured, §13; the datasheet line is
self-contradictory, see §13), the idle-PIN level (D4: measured 2026-11-24 — the hardware level kept,
`GBUC_PIN_IDLE_LOW` ships upstream's zeroed-register-file level, 131 072 DDR/PORT/key cases per port
swept against upstream's own rules, §13), EEPROM write timing, SD scope, START/SELECT, what clears `SPSR.SPIF` (D10: shipped as upstream's
read-clears-SPIF with the datasheet side behind `GBUC_SPIF_CLEAR_ON_READ`, measured 2026-11-23,
§13), and the bus chain bound + `Active` widening (D11: chain bound 4 with an idempotent re-attach
and a counted refusal; `ctx->active` ported verbatim at `SPI.cs:45` and widened to the ADC
conversion start, measured 2026-11-24, §13), and the interrupt queue gate + the re-arm (D6:
shipped as `GBUC_IRQ_QUEUE`, default 0 = the chip's flag + enable rule, measured 2026-11-24,
§13 — resolved below as **OD-7**). Ratify each here as OD-n; until then they are
proposals and the phases do not start on them. D11 is exercised by shipped code (P0.2 ran with
both knob values measured); it stays open only for ratification. (D5, the LCD CE gate, is
**resolved below as OD-6**, and D6, the interrupt enable gate, **as OD-7**, both 2026-11-24, and D8, the SD
card scope, **as OD-8** — deferred, 2026-11-26.)

**OD-6 — RESOLVED (2026-11-24, plan2-port P0.6; was D5 of plan2-port §2): the LCD CE gate is a
record, not a gate.** The panel takes every MOSI byte whatever `PC1` says and counts the CE-high
ones in `bytes_ce_high`. Rationale (§13, measured 2026-11-24): the console's Nokia 5110 module ties
SCE low, both Gamebuino libraries pulse the MCU's CS around each `SPI.transfer()`, and on today's
corpus the gate upstream applies (`LcdDevice.cs:238`) drops **nothing** — `ce_high = 0` on all five
titles (`tests/probe_restart tests/games/<title>.hex 120 8=256 20=0`, the `panel census:` line). Pinned by
`tests/lcd_test` stages 1, 3 and 6(iii); carried as divergence **D8** in `THIRD-PARTY.md` §6. No
knob, no code change: a ratified divergence from the reference engine, with its census.

**OD-7 — RESOLVED (2026-11-24, plan2-port P0.7; was D6 of plan2-port §2): the interrupt
enable gate stays hardware-first; upstream's queue ships as the measured knob
`GBUC_IRQ_QUEUE`.** Our dispatcher (src/cpu.c, handoff §8.4) fires on `SREG.I` + the flag bit
in its TIFR/EIFR/UCSR/SPSR/ADCSRA/EECR register + that source's enable bit (TIMSK0/1/2, EIMSK,
SPCR.SPIE, UCSR0B, EECR), which is the chip's rule; upstream gates on `SREG.I` + five internal
flags (three timer flags + its UDRE/SPI queue bits) and never reads TIMSK, so INT0, PCINT0..2,
Timer2, the ADC, EEPROM and USART RXC/TXC have no vector there. The re-arm half
(`UpdateInterruptFlags`) is ported verbatim and is called from upstream's sites, so the queue is
real and gateable: at `GBUC_IRQ_QUEUE = 1` the `InterruptPending &&` test of
`AtmelProcessor.cs:130` decides. Rationale (§13, measured 2026-11-24): on the 600-frame corpus
run the only source the queue suppresses is the EEPROM-ready vector — `gated = 1` on blocks and
moumou, 0 on a2k/braverats/sndfx — and suppressing it moves moumou's state (159 999 807 vs
159 999 808) and keeps it out of the `PC=0x3FFE` tail; the axis is inert at 120 frames. The
0 side stays the model because a game that enables a vector on the chip gets the vector. Pinned
by `tests/cpu_test` stage 9 (both sides, knob-aware); carried as divergence **D14** in
`THIRD-PARTY.md` §6, with **D15** for upstream's `SPI.SPCR[SPIF] = 0` (`:1548`, clears SPCR.SPIE
where the flag lives in SPSR). The EEPROM row's flag/enable shortcut it exposed is scheduled to
P2 (`doc/plan2-port.md` §4).

**Open (measured 2026-11-24, plan2-port P1): D16 of `doc/plan2-port.md` §2 — the USART0
transmitter's register semantics, and the cost of a character.** The model is shipped with the
register live (reset `UCSR0A = 0x20`: UDRE0 1, TXC0 0, DS40011 §19.10.2; write-1 clears TXC0;
U2X0/MPCM0 pass through; RXC0 never set — plan.md §6.8) and upstream's constant read (`USART.cs:66`)
+ empty write handler (`:70-79`) behind `GBUC_USART_GOLDEN = 1`, both sides measured (§13). What is
**not modelled on either side** is the transfer time: the chip spends 10 bit times per character
(UBRR0 = 103 → 9600 baud → 10 420 cycles, U2X0 halves it), our model completes it on the spot, so
an interrupt-driven `Serial` print lands early by ~10 420 cycles per character. Ratify as OD-n:
the choice is whether the corpus needs a 10-bit-time transmitter at all (the corpus transmits
nothing: `usart tx = 0` on all five titles, 600 frames).

**Open (measured 2026-11-24, plan2-port P2 unit 1): D7 of `doc/plan2-port.md` §2 — the EEPROM
write takes 3.3 ms or it takes none, and moumou's halt is the measurement that says which one the
corpus wants.** The model ships the instant write (`GBUC_EE_DELAY = 0`, upstream's own state:
`EEPROM.cs:9` "need to add a delay"), and the datasheet side is the knob at `52 800` cycles
(DS40011 Table 7-2, 26 368 calibrated RC cycles, 3.3 ms typ.). Both sides are measured
(`tests/board_test` 287 checks 2 failures at 0, 290 checks **3** failures at 52 800;
`tests/probe_restart tests/games/moumou.ino.hex 600` + board_test's key-driven stage 5): at 0
moumou runs 600 frames clean (159 999 869 cycles, PC 0x0016, halts = 0), at 52 800 it is back in the
`PC=0x3FFE` tail with `stalls = 383` — the pre-P2 number, because the 3.3 ms window puts the save
loop's polls into the frame budget. Ratifying the 0 side is ratifying "the corpus runs, and a write
that real hardware needs 3.3 ms for lands on the spot"; the 52 800 side is what a title that
measures the write (a `sbic` loop counting cycles) would see. Same shape as D7's own framing: the
instant default, the datasheet as a measured knob.

**Open (same measurement): the EEPROM Ready row's pairing, `GBUC_EE_EERIE`.** P0.7 measured that the
only source `GBUC_IRQ_QUEUE = 1` suppresses on this corpus is our EEPROM-ready vector, and that the
vector is what moves moumou out of the tail. The chip gives that source an enable (`EERIE`) and no
flag bit, so the flag is model state (`ctx->eeardy`). The shipped row keeps P0.7's pairing
(`EEMPE` as flag **and** enable); the knob at 1 pairs `ctx->eeardy` with `EERIE`, which is the
datasheet's. The corpus cannot decide it: **no title on this corpus writes EERIE**
(`ee_eerie = 0` on all five, 600 frames + keys, and the `0x1f` scan of all five `.hex`), so at 1 the
only vector seen is the unit probe's (`tests/board_test` stage 14: vectors 0 → 1, one handler
execution, EERIE cleared in the handler to end the datasheet's constant-interrupt condition).
Ratify as OD-n with that evidence: the pairing is unobservable on this corpus, so it is a
fidelity choice, not a corpus choice.

**Open (measured 2026-11-25, plan2-port P3 unit 3): D25 of `doc/plan2-port.md` §2 — the golden
audio comparison protocol, and what it says about the engines.** The harness side is a choice, so it
is written down: the engine's `onaudioprocess` is called once per frame boundary (its real cadence is
a 4096-sample buffer = 1 484 352 cycles = **5.56 frames**, so a frame's stream is a slice, and the
measured `pad` on blocks is `filled_sum=22519 pad_sum=65801`), and the engine emits 736 samples per
266 666-cycle frame against our 735 (362 cycles/sample against 362.81, D17's 0.22 %). Ratifying this
protocol ratifies the parity claim it produced: with the four parity knobs (`GOLDEN=1 DCBLOCK=0
MODE=0 RC=0`) our frame's 735 samples equal the engine's first 735 **sample for sample** on a scripted
write stream (`tests/board_test` stage 18), so every remaining corpus difference is engine state, not
the audio model — a2k/braverats/moumou 87 of 120 frames identical, blocks the F1 restart axis (854
writes against golden's 441), sndfx the instruction-cost axis (112 of 120 frames differ in transition
positions). Recommend: keep the protocol, keep the shipped knobs, and treat the corpus residue as F1/
cycle-cost evidence.

**Open (2026-11-25, plan.md §13 + flaws §F10): the golden-side re-audit.** `tests/golden/golden_trace.js`
decoded no app before this date, so F1 item 8, §F8's `lit` numbers and §0's golden repro lines are
bootloader runs; with the app in flash golden's blocks `lit` is **986 = ours** and its Timer1 vector
fires (`v16=1`, PC=0x16). No gate, no corpus number and no ratified decision of ours depends on those
claims — the evidence is removed, not contradicted — and re-opening F1/F2/F8 on the fixed harness is
open work, listed in flaws §F10.

**OD-8 — RESOLVED (2026-11-26; was D8 of plan2-port §2): SD emulation is deferred; §6.7's freeze stays the
planned v1 answer to a title that enables the card, and no card model is built.** The measurement that
decides it (`tests/probe_restart <hex> 120 8=256 20=0`, the diag `sd:` column): the five corpus titles write
PB2 170–183 times in 120 frames and **none drives CS active**; the three OS apps are `active=no` too
(`LOADER.HEX` 62, `SETTINGS.HEX` 316, `PHYSICS.HEX` 36). What a card would hold is already explained and
already covered: a `.SAV` is the **LOADER's** 1024-byte EEPROM dump of *another* game
(`examples/4.Utilities/Loader/saveeeprom.ino:15,46-56` + `list.ino:61-63`), i.e. §6.6's `.eeprom` file in a
second representation, while the games' own "Save for later" goes to EEPROM (moumou `ui.cpp:925-949`,
braverats `ui.cpp:731`). The app that owns the card is not shipped and does not run on this core today
(`DDRC=00`, panel held in reset, `lit=0` — `tests/probe_lcdpins /tmp/LOADER.hex 20`). Both Simbuino engines
are **read-only** (no CMD24/25, no ACMD23, no CMD12/13, no CSD), so a write path is our own invention.
**Ratified shape, recorded for the day it reopens (all of it in `doc/sdcard.md`):** a shared
`Saves/GBUC/sdcard.img` — one card per machine, block-addressed, the guest keeps owning FAT16 — **not** a
folder, not a per-ROM file. Reopen triggers: a corpus title that drives CS **active** and saves by itself
(the owner's note: some old games save to SD without the loader); a decision to ship `LOADER.HEX`/
`SETTINGS.HEX`; the LOADER `DDRC`/reset finding fixed. Design, comparison and repro commands:
`doc/sdcard.md`; the dated record is §13.

**Closed 2026-11-26 by OD-11 — this is now closed, not deferred.** `change_game()` is out of scope and the library tree
contains no SD code (`grep -n "sd\." Gamebuino.cpp` = the two printed strings at `:136` and `:516`), so a card has no
in-game consumer; the accepted `Saves/GBUC/sdcard.img` shape and the trigger list stay as the reopen record only.

**OD-9 — IMPLEMENTED 2026-11-30, shipped default `GBUC_STEP_BATCH = 1` (the per-instruction gate; host gates
`make -j8` warning-free + `tests/run-tests.sh` **rc=0**, `halts=0` on all five titles, all golden frame hashes
matching). (b) is measured below and `tests/cpu_test` **stage 11** pins it; `n = 64` is NOT gate-clean (it fails
`tests/board_test` stage 21's pinned page-vs-erased census), so no default moves. **The device leg landed
2026-11-27** (`doc/device-logs/GBUC-2026-11-27-moumou-batch64.txt.xz`, moumou, 1800 f, `batch=64` applied from
the menu while running): **17.00-18.30 M AVR cycles/s, median 17.47 = 106-114 % of 16 MHz** against the
pre-batch device baseline **6.00/5.81/5.68 M = 37/36/35 %** - a **3.0x** rise, and the first device run over
§10.2's 16 M gate, with `halted=0 stalls=0` in all 30 `perf:` samples. Moving the default is the owner's
call and it moves a gate (`doc/device_runs.md` carries the run record). **Measured 2026-11-30, the
price of that call:** `n = 8` and `n = 32` keep `halts=0` and the panel identical on 5/5 gate titles and are
faster than golden JS on this host, but they break **all ten §10.1 hash rows** (cycle totals −26 … +42 per
600 frames, panel `fbhash` moves on 3 rows, `audio_rms` on 2), so only `n = 1` is gate-clean and any default
change costs re-freezing §10.1 + the stage-21 census (§13 2026-11-30). *(Re-measured on the OD-15 re-frozen
snapshot of the same day, the gate at `n = 1` is again **10/10 green** — the re-freeze moved only the audio
column, so the `n > 1` verdict stands unchanged: the cycle and panel deltas it measured are the batch's, not
the gain's.)* The owner's ruling of 2026-11-28 (D30 of plan2-port §2): the
step loop batches; the golden engine is the reference for the axis and for semantics, never for its timing.**
Two halves.

**(a) What is ported from where — the axis statement.** The machine side (CPU/ctx/bus/timer/ioport/opcode
legality) is **translation-complete and frozen**: plan.md §6.2 + `doc/HANDOFF-M1b.md` §1-§8, and the flaws the
corpus produced closed on app-side causes (F1, F2, F3, F4, F6, F9, F13 — `doc/simulation-flaws.md`). The model
layer (the open rows F5 audio, F7/F12 SPI, F8 EEPROM, F10 SD, F14 input/pacing) is closed by **literal
translation of the MIT vendor C#**, generalizing the OD-7 precedent (`UpdateInterruptFlags` ported verbatim,
the *gate* made a knob): `LcdDevice.cs`→`src/lcd.c`, `AudioPlayer.cs`→`src/audio.c`, `EEPROM.cs`→`src/eeprom.c`,
`SdDevice.cs`→`src/sd.c`, `USART.cs`→`src/usart.c`, the RNG bytes → `src/ctx.c`; one upstream class per C file,
`VendorFile.cs:line` comments at each translation site, the golden JS used **only where the C# is silent** (the D20
precedent: `AudioPlayer.js:52-62`'s backward fill, because `AudioPlayer.cs` has no body for it).
What is **never** ported is the reference engine's *timing*: its OCR write is 16 cycles late (the chip's compare
latency is DS40011 §18.2.2's own fact — `src/audio.c:63-64` cites the datasheet, not golden), its frames run
**21/78/100 cycles past** the 266 667-cycle budget (measured, §13 2026-11-28), its frame hashes are the semantic
target (P3 unit 4's picture/EEPROM/rms, never its sample instants). A new model row therefore starts by quoting
the C# class and ends by naming, in `THIRD-PARTY.md` §6, every place our number is the chip's and not
upstream's.

**(b) The batch (the owner's ruling: "we'll need that batching, our performance is low compared to JS").**
Measured, `tests/games/101STARS.HEX` × 200 frames = 53 333 400 emulated cycles: our core `tests/hostview
build/gbuc_libretro.so tests/games/101STARS.HEX 200 /tmp/hv` → **1.580 s = 33.8 M cycles/s**; the golden JS
`node tests/golden/golden_trace.js tests/games/101STARS.HEX -1 -1 200` → **0.611 s = 87.3 M cycles/s**, i.e. the
JS engine runs **2.6×** our C core; on the device the core emits 6.00/5.81/5.68 M cycles/s = **37/36/35 %** of
real time (`doc/device_runs.md`), which is below §10.2's ≥ 16 M gate, so §11's turn #51 contingency is
authorised and this is the lever tried **before** `gbuc_cpu_speed`/`gbuc_turbo` (which sacrifice the clock).
Where the time is, measured with gprof (`make EXTRA_CFLAGS="-pg -O1" && make tests/probe_restart
EXTRA_CFLAGS="-pg -O1"`, 200 frames, 1.30 s sampled, 37 212 504 `gbuc_cpu_step` calls = one per instruction,
1.43 cycles/instruction): **`gbuc_cpu_check_interrupts` 31.9 % of self time at 37 212 504 calls (one per
instruction)**, `gbuc_cpu_step` 32.7 %, `gbuc_flags` 4.6 % (19 273 274 calls), `gbuc_sreg_set` 2.3 %.
The licence source has no batch: `vendor/simbuino/src/Simbuino.Emulator/AtmelProcessor.cs:125-153` `Step()`
executes **one** instruction and does its timer + interrupt work inside that call. The batch is Simbuino4Web's
own performance decision (`Index_files/AtmelProcessor.js:179-193`): `do { if (Clock >= NextTimerEvent)
UpdateTimers(); CheckInterrupts(); for (i=0;i<64;i++) InstrTable[PC](); } while (Clock < lastCycle)`, with
`InstrTable` a **per-PC** handler array built once by `InitInstrTable` (`:85-95`) — the second lever, same class.

Design the implementation must keep: knob **`GBUC_STEP_BATCH = n`**, default **1** = today's per-instruction gate
(all gates unchanged), `n = 64` = golden's batch; device-visible core option `gbuc_step_batch` (§6.10 pattern).
Inside a batch: execute instructions, then one `gbuc_timer_update()` + `gbuc_cpu_check_interrupts()` pair. A
batch ends early on a taken vector, on a halt (illegal opcode/erase-flash tail), on a `SLEEP`/idle entry, and
on any I/O write whose side effect is synchronous today (SPI transfer → panel, EEPROM strobe, SREG write).
The **frame slice stays exact**: the batch is capped by the frame's cycle budget in `gbuc_cpu_run`, so we batch
*inside* the frame and never overshoot it — golden overshoots by 21-100 cycles (measured), our frame contract
(§5's budget, §10.5's 735 samples) does not. Cost statement to keep in the code comment: at `n` an interrupt is
taken 0..n-1 instructions late and a timer flag lands up to ~(n-1)·1.4 cycles late (n = 64 → ≤ ~90 cycles =
0.034 % of a frame), while the check calls drop 37.2 M → 582 k in 200 frames.
Bar before any default changes: five titles × 120 frames at `8=256 20=0` with `n = 1` vs `n = 64` — cycles, panel
byte stream (`--panelhash`), audio rms/peak, halts, the `probe_irq` vector census; then `make -j8` +
`tests/run-tests.sh` on both values; then a device A/B run recording `cycles/s`. The axis is a **divergence from
the licence source's loop** and is recorded as such (`THIRD-PARTY.md` §6 **D30**).

**Measured 2026-11-30 — the bar, run on the libretro path.** `tests/hostview build/gbuc_libretro.so
tests/games/<t>.hex 120 <out> 4 --opts gbuc_logging=disabled;gbuc_step_batch=N`; AVR cycles/s =
120 · 266 666 / wall; "panel differ" = frames of 120 whose PPM differs from the `n = 1` run:

| title | n=1 | n=8 | n=32 | n=64 M cycles/s | panel differ 8 / 32 / 64 | mean RMS 1 / 8 / 32 / 64 |
|---|---|---|---|---|---|---|
| blocks.hex | 44.0 | 115.9 | 141.0 | 150.9 | 0 / 0 / **25** | 3246 / 3241 / 3246 / **3937** |
| a2k.hex | 46.0 | 113.1 | 122.1 | 173.0 | 0 / **24** / **24** | 2836 / 2836 / 2980 / 2980 |
| 101STARS.HEX | 49.5 | 127.0 | 153.1 | 161.6 | **43 / 43 / 43** | 3743 / 3742 / 3567 / **3069** |
| braverats.ino.hex | 47.9 | 132.2 | 166.7 | 128.0 | 0 / 0 / 0 | 3541 / 3539 / 3526 / 3526 |
| moumou.ino.hex | 50.2 | 122.6 | 117.6 | 163.3 | 0 / 0 / 0 | 3514 / 3512 / 3509 / 3509 |

Five facts this measurement fixes:

1. **The speed is real and the check-call is what buys it.** Census build (`-DGBUC_EXEC_CENSUS=1`,
   `build/census/gbuc_libretro.so`), blocks × 120 frames: interrupt services **18 399 155 at n = 1** (one per
   instruction) → **2 558 525 at n = 8** → **573 089 at n = 64** (32×), and at every n>1 `checks == batches`,
   i.e. exactly one timer+interrupt pair per batch. 44 M → 151 M cycles/s on this title (3.4×).
2. **The early ends, not `n`, set the batch length.** On every gate title the `budget` row is **0**: no batch ever
   uses its cap. blocks at n = 64: 573 089 batches, mean **31.9** instructions = 466 480 sync ends + 115 319
   vector ends. The synchronous model writes are the binding constraint, so the effective granularity on a panel
   game is ~32 instructions ≈ 55 cycles, not 64.
3. **The batch is not free of timing cost.** The panel is unchanged on blocks/a2k/braverats/moumou at n = 8, and
   101STARS diverges at 43 of 120 frames **already at n = 8**; its mean RMS moves 3743 → 3069 by n = 64. That is
   the axis doing what it says (an interrupt 0..n-1 instructions late), stated in `src/cpu.h`.
4. **The frame budget stays exact, and only because of the cap's divisor.** `gbuc_cpu_run()` clamps a batch by
   `remaining_cycles / 4` (the table's largest charge, `GBUC_BATCH_MAX_CYCLES`, pinned by `tests/cpu_test`
   stage 11), so a batch consumes at most what the slice has and the slice overshoots by ≤ 3 cycles at every n,
   exactly as the n = 1 path does. Clamping by `min(n, remaining_cycles)` instructions instead — the first
   version — overshoots up to 192 cycles at n = 64 (0.07 % of the frame).
5. **`tests/probe_restart` cannot measure this axis**: it drives `gbuc_cpu_step()` per instruction and never enters
   `gbuc_cpu_run()`'s batched path (census says `batches=0` at every `--batch=` value). Its `--batch=N` flag and
   `batch:` census line are for the *state* A/B (halts, panel hash, IRQ census), which stayed identical on all
   five titles; the speed/A/V numbers above come from the libretro path only.

Gates: default (`GBUC_STEP_BATCH=1`) — `tests/run-tests.sh` **rc=0**, five titles 600 frames `halts=0`, all
golden hashes match, `cpu_test` 302 checks 0 failures (313 on the census build, incl. the census legs).
`-DGBUC_STEP_BATCH=64` on a wiped object tree — rc=1: `tests/board_test` **stage 21** fails, the page-vs-erased
census moves the **panel** stream on all five titles where the pinned census says 4 of 5 identical (audio moves on
4, cycles -66/-2/-36/-30/+38). The shipped default stays **1**; the batch is available as the §6.10 core option
`gbuc_step_batch` (1/8/32/64) and as `-DGBUC_STEP_BATCH=<n>`.

**Measured 2026-11-28 — the curve has a knee at 16 and a ceiling at 64, so the choice is not a CPU choice.**
The instrument is the new dev probe `tests/probe_batchspeed.c` (board path, outside `all`, never a gate:
`run_frame` + `compose` + `audio_frame` per frame with the 4096-cycle slices, `--sweep=… --repeats=N --panelhash`,
median reported). It exists because the §6.10 menu **cannot carry any other value**: `src/options.c`'s `batch_n[]`
maps the four menu strings, so `--opts gbuc_step_batch=2|4|16|128` are **rejected and the machine silently runs
n = 1** (measured: `batches=0` in the census at every such value — a sweep must check `checks == batches` before
believing a number). 120 frames, shipped build, median-of-3, no key presses, AVR cycles/s:

| title | n=1 | 8 | 16 | 32 | 64 | 128 | 256 |
|---|---|---|---|---|---|---|---|
| blocks.hex | 47.8 | 135.0 | 158.1 | 172.7 | 180.5 | 182.2 | 182.2 |
| a2k.hex | 48.8 | 133.0 | 156.9 | 163.2 | 177.3 | 177.9 | 179.7 |
| 101STARS.HEX | 48.8 | 123.2 | 147.3 | 157.5 | 169.0 | 176.3 | 178.1 |
| braverats.ino.hex | 51.3 | 142.4 | 170.7 | 180.2 | 190.5 | 192.1 | 192.9 |
| moumou.ino.hex | 53.4 | 144.3 | 165.4 | 174.1 | 183.9 | 186.3 | 181.5 |

1. **The CPU axis saturates.** Marginal gain over the five titles: 1→8 **×2.72**, 8→16 ×1.18, 16→32 ×1.07,
   32→64 ×1.05, 64→128 ×1.02, 128→256 ×1.00. Core CPU per frame (blocks): 5.59 → 1.98 → 1.69 → 1.54 → 1.48 →
   1.46 ms — 65 % of the n = 1 cost is gone **at n = 8**, and from 32 on every doubling buys ≤ 5 %. Why: the
   early ends, not `n`, set the batch length — census mean instructions/batch 6.3 (n=8) → 11.0 (16) → 17.7 (32)
   → **23.7 (64) → 24.1 (128) → 24.4 (256)**, ends at n = 64 = 115 386 vector + 477 318 sync + 285 375 budget,
   and interrupt services per 1000 instructions 1005 → 158 → 91 → 57 → 42 → 42 → 41. 101STARS is the one title
   with long sync-free runs, and the only one whose mean batch keeps growing (27.4 / 34.7 / 36.0 at 64/128/256)
   and whose speed keeps growing with it. **Conclusion: 64 is the ceiling; 128/256 are not worth a menu row.**
2. **The fidelity axis is where the values differ, and its first step is at 16.** Panel (FNV-1a of the composed
   84×48 frame, summed): identical for n = 1…128 on all five titles, moves at 256 on all five (lit pixels are
   identical at every n — too coarse to see it). Audio, mean per-frame RMS: within 0.1 % of the n = 1 value up to
   n = 8 on every title; the first move is at **n = 16** on a2k/braverats/moumou (3132.5→3253.3, 3132.9→3251.0,
   3135.3→3254.7, +3.9 %) and at **n = 32** on blocks/101STARS (3135→3253, 3966→3836); n = 256 moves it on all
   five (blocks 3932.9, moumou 4111.6). The with-input panel divergences stay §13's rows (43 of 120 on 101STARS
   already at n = 8, flat to 64): this probe presses no keys, so its panel axis is the title screen.
3. **Device mapping (anchored, not guessed).** The two measured moumou device points are 45.5 ms/frame at n = 1
   (6.00 M = 37 % of real time) and 15.31 ms/frame at n = 64 (17.47 M = 109 %); host ms/frame is 4.99 → 1.45,
   so the host/device factor is 9.12 at n = 1 and 10.56 at n = 64. Interpolating log-linearly reproduces the
   n = 64 anchor exactly (15.3 ms) and predicts **8 ≈ 18.1 ms = 92 % (under §10.2's gate), 16 ≈ 16.2 ms = 103 %,
   32 ≈ 15.8 ms = 106 %**, 64 = 109 % (measured).
4. **The decision rule this yields: the smallest `n` whose worst-case device sample clears 16 M cycles/s, not the
   largest `n`.** Above real time tg5040 does **not** throttle (measured 65.3 fps at n = 64), so a surplus is
   gameplay tempo — 109 % = the games run ~9 % fast, the mirror image of the 37 % deficit at n = 1 — and it is
   *not* a lower CPU bill: the core is saturated either way. So "keeps up with least CPU" is answered by the
   plateau (any n ≥ 32 costs the same within ≤ 5 % per doubling, and above real time the surplus is throttled
   away, not saved), and the values are separated by the fidelity axis of fact 2. Candidate default: **16** —
   the first value predicted over the gate, RMS-identical to n = 1 on 2 of 5 titles, panel-identical on all 5;
   **32/64** buy 3-6 % more cycles/s at the audio cost above. Adding `16` to the menu is a **value** in the
   existing row, not a new option: `GBUC_NOPTS` and stage 2b's constant 3 do not move.
   Next: the device 8/16/32 A/B on moumou + 101STARS recording **min** cycles/s per 30 `perf:` samples
   (`doc/device_runs.md`), because §10.2's gate is a floor and the measured n = 64 spread is 17.00-18.30.

Gates of this measurement: `make -j8` warning-free; `tests/run-tests.sh` = `board_test` **519 checks / 1 failure**
= parity with `HEAD` (the pre-existing stage-21 owner's-call row), `ihex_test`/`cpu_test`/`lcd_test` green; the
probe is outside `all` and links no engine API that the shipped build does not already export.

**OD-10 — IMPLEMENTED 2026-11-28, host gates green (`make -j8` warning-free, `tests/run-tests.sh` **rc=0**:
481/481 board checks with **0 failures**, golden hashes of all five corpus titles match — the first rc=0 this
project has had): the LOADER call at flash word **0x3FFE**. GBUC ships and embeds **no byte** of the Gamebuino
bootloader; the two shapes are the **user's file** (`gbuc_loader=bios`) and **our own 2-byte `ret`**
(`shim`, the default).

**Why the core decides, not `launch.sh`.** The call site is the library's `void (*func_ptr)(const char*) =
(void*)0x3FFE;`, which compiles to a recognizable idiom — words `EFEE E3FF 9509` = `ldi r30,0xFE /
ldi r31,0x3F / icall`. Scanned per ROM (`gbuc_board_find_loader_call`, `src/board.c`; addresses are byte
addresses in the loaded app): **blocks 0x1CD0, a2k 0x1774, 101STARS 0x471A carry it; braverats and sndfx do
not**; moumou reaches 0x3FFE by another path. "Needs the LOADER" is therefore a **per-ROM** property, invisible
to a shell script that sees only a pak — a pre-launch BIOS check would nag on braverats, which runs app-only.
`launch.sh` (§7) keeps only the core's own evidence line.

**What the vector is on real hardware.** With `bootlen=2048` the ATmega328P's **reset vector is word 0x3FFE**
(byte 0x7FFC). In golden's `Bootloader.js` and in the board package's `gamebuino_boot.hex` — **byte-identical
over 0x7800..0x7FFF, 2048/2048 measured** — it holds `1A CD`, which `avr-objdump -m avr5` decodes as
`rjmp .-1484` → **byte 0x7A32** (word `0x3D19`; corrected 2026-11-26 by OD-11 — this row said `0x7A0A`), inside `load_game()`. A plain app `.hex` leaves it `0xFFFF`; our CPU halts
on that illegal word, which is the whole of §F12's freeze and of the three by-design `PC=0x3FFE` stalls the gate
has carried since 2026-11-21. `gamebuino_boot.hex` is a **full 0x0000..0x7FFF image** (its low half is an
application carrying the `"LOADER"`/`"GRAY"` strings at 0x48B6, ~20.5 KB non-0xFF), so the merge order matters:
**decode the loader first, the app over its own decoded window** — the app's window wins **including its own
0xFF bytes** (measured the opposite: "non-0xFF wins" corrupted every 0xFF byte of the app and made blocks and
braverats go `lit=0`).

**The three shapes, and the bar (600 frames each, `tests/hostview build/gbuc_libretro.so
tests/games/<rom> 600 /tmp/hvout 8 --opts gbuc_loader=<mode>`; host system dir `/tmp/gbuc-hostview`, on device
`$BIOS_PATH/GBUC` = the directory minarch reports):**

| ROM | `shim` (default) | `bios` (user's file overlaid) | `off` (pre-OD-10) |
|---|---|---|---|
| blocks.hex | lit=439, no halt | lit=439, no halt | **halt**, lit=223 |
| a2k.hex | lit=439, no halt | lit=439, no halt | **halt**, lit=223 |
| moumou.ino.hex | lit=504, no halt | lit=504, no halt | lit=504, no halt |
| braverats.ino.hex | lit=931, no halt | lit=931, no halt | lit=931, no halt |
| sndfx.ino.hex | lit=440, no halt | lit=440, no halt | lit=440, no halt |
| 101STARS.HEX | lit=0, no halt | lit=0, no halt | lit=0, no halt |

`shim` == `off` for the three ROMs that never reach the vector within 600 frames, and fixes the two that do
(blocks, a2k).

**Causal line, measured (it is narrower than the first draft said).** The landings at `PC=0x3FFE` do **not** need
the idiom: moumou carries no idiom and lands there, and in 600 frames no ROM ends a frame with `PC` inside the
boot region (`0x7800..0x7FFF`) in any mode — so the idiom is a *present-in-the-image* fact (the call the library
compiles), not the proven path of these halts. With the user's file overlaid (`bios`), `blocks` does **not** halt
at all and ends at `lit=223` (the same census the `off` halt produced), where `shim` gives `lit=439`: the vector's
own `rjmp` (word `0xCD1A`) hands control to the loader code, which has no SD to read (OD-8 P4), and the app's
panel stream stops there. **The shim is the better default for this corpus, and that is a measurement, not a
taste call.**

**`require` — the 4th menu value (added the same day, at the owner's request "I expect the emulator to exit").**
`shim/bios/require/off`. `require` behaves like `bios` (overlay the user's file) and, when the file is absent,
additionally: logs `GBUC: loader: missing …`, sends `RETRO_ENVIRONMENT_SET_MESSAGE`
("GBUC: needs Bios/GBUC/gamebuino_boot.hex") and, after one complete frame, asks the frontend to exit with
`RETRO_ENVIRONMENT_SHUTDOWN`. Measured host-side (`tests/hostview … --opts gbuc_loader=require`, file absent):
`core message: GBUC: needs Bios/GBUC/gamebuino_boot.hex` + `core requested RETRO_ENVIRONMENT_SHUTDOWN`
(hostview prints the request); `bios` with the same file absent prints the log line only and **stays running** —
`require` is the only mode that asks to exit, the default `shim` never does, and `retro_load_game` still never
refuses a ROM. **What tg5040's minarch does with `SHUTDOWN`, and whether `SET_MESSAGE` renders, are unmeasured;
the `require` setting is the device probe for both.**

**A bug the `bios` mode measured and fixed the same day:** `ihex_load()` keeps a **local** census struct, so the
`keep_boot = 1` the caller set on its own `ihex_stats` was ignored — the boot section was silently dropped
(`gamebuino_boot.hex` overlaid **18496** of its 20472 non-0xFF bytes, and word `0x3FFE` came out `0xFFFF` even
with the file loaded). `keep_boot` is now an **input** flag: `ihex_load` seeds its local census from
`out->keep_boot` (`src/ihex.c`, `src/ihex.h`'s contract line), the overlay is **20472** bytes and the vector reads
**`0xCD1A`** = the loader's own `rjmp`. Gate: `tests/ihex_test` keeps 4 bytes at `0x7FFC` with `keep_boot=1`,
drops them with 0, and pins `bytes_written`/`max_addr` as app-only → **129 checks, 0 failures** (was 123).

**Licence line.** The image is GPL-2.0+ (Optiboot-derived; the notice is in
`~/Arduino/hardware/gamebuino/bootloaders/gamebuino_boot/src/gamebuino_boot.c`), so it is **input, never
payload**: no bytes of it in `gbuc_libretro.so`, none in the `.pakz` (OD-1 Option A baseline). The `shim` word
`0x9508` is authored here (MIT-clean) and is the shape the library itself handles — its own
"No SD card or no LOADER.HEX" path. Recorded as `THIRD-PARTY.md` §6 **D31**.

**Open inside OD-10 (not closed by this implementation):** (i) `bios` mode executes the loader and the loader
wants SD + self-programming (P4/OD-8) — 101STARS stays `lit=0` in all three modes, and the cycles it spends
inside 0x7800..0x7FFF are not measured yet; (ii) `show.elf`'s argument shape and `RETRO_ENVIRONMENT_SET_MESSAGE`
rendering are unmeasured on tg5040, so §7's message is guarded by `command -v show.elf`; (iii) the gate's
expected-failure list (three `PC=0x3FFE` stalls) is now **dead text** — with `shim` as default the stalls do
not occur, and the two golden-hash rows for blocks/a2k match: ratifying that as the new gate baseline is the
owner's call. **Closed 2026-11-26 by OD-11: rc=0 with halts=0 on all five titles, all golden hashes match, is the
ratified baseline.**

**OD-11 — RATIFIED 2026-11-26 (owner: "we won't support change_game() — everything is on libretro, including
`.eeprom` read/write"): the core answers the LOADER vector with its own `ret` and never reads a bootloader file.
`gbuc_loader` becomes `shim` (default) | `off`; `bios`, `require` and the `gamebuino_boot.hex` input are removed.**

Measured basis for it (host runs on this date, `make -j8` warning-free, `tests/run-tests.sh` **rc=0 with halts=0 on
all five titles**, `tests/probe_restart <rom> 600 --watchpc=<word>`; key knob `5=512` = joypad bit 9 = Gamebuino **C**,
which `src/libretro.c:314` maps to `RETRO_DEVICE_ID_JOYPAD_X`):

| ROM | idiom word (byte) | hits with **no key** | hits with **C** | after the shim `ret` |
|---|---|---|---|---|
| blocks.hex | `0x0E68` (`0x1CD0`) | 0 in 600 frames | yes | `lit=439`, panel streams |
| a2k.hex | `0x0BBA` (`0x1774`) | 0 | 2 | `lit=439` |
| moumou.ino.hex | **no idiom** (reaches `0x3FFE` by `icall`, `Z=3FFE`) | 0 | 1 | `lit=439` |
| 101STARS.HEX | `0x238D` (`0x471A`) | 0 | **0** — §F14 keeps it inside frames 0-1 | n/a |
| braverats / sndfx | none in the image | 0 | 0 | — |

- **C is the only door to the vector.** The library's only caller of `changeGame()` is the title-screen loop
  (`Gamebuino.cpp:150-151` `if(buttons.pressed(BTN_C)) changeGame();`), and `changeGame()` is the only caller of the
  `load_game` macro. No key, no landing: the games run app-only.
- **`write_flash_page` (the other jump-table entry, word `0x3FFD` = `0x7ffa/2`) is never called**: zero call sites in
  all six corpus ROMs (byte-idiom census `FD EF FE FF 09 95`) and no caller inside the library. We do not need it.
- **The library contains no SD code at all**: `grep -n "sd\." ~/Arduino/libraries/Gamebuino/Gamebuino.cpp` returns two
  printed strings only — `:136` the title screen's `"\27SD"` glyph (no card detection) and `:516` "No SD card or no
  LOADER.HEX". With `change_game()` out of scope the card model has **no in-game consumer left**, so **OD-8's P4 is
  closed, not deferred** — `.SAV` was the LOADER's product and dies with it. Persistence stays §6.6's per-ROM
  `.eeprom` (the gate's moumou row: `eeprom w=123 r=41 ok=13`), which is unaffected by this decision.
- **Drop the file, keep the word.** With `gbuc_loader=off` (vector erased) blocks and a2k halt at `PC=0x3FFE`
  (`lit=223`) and moumou lands there with no idiom at all; `shim` gives `lit=439` and the panel keeps streaming, at
  the default setting. So "no bootloader" must mean "no **file**", never "no answer at `0x3FFE`".
- **Gate baseline ratified** (this closes OD-10's open item (iii)): rc=0, halts=0 on all five titles, all golden frame
  hashes match. The "three `PC=0x3FFE` halts" expected-failure text is dead and is removed from `AGENTS.md`.
- **Number correction to OD-10 / plan2 §2 D31 / THIRD-PARTY §6 D31:** the `1A CD` at word `0x3FFE` is `rjmp` with
  `imm7 = -742` → word `0x3D19` = **byte `0x7A32`**, not byte `0x7A0A`. Two independent proofs:
  `avr-objdump -b binary -m avr5 -D --start-address=0x7F5E …/gamebuino_boot.bin` prints
  `7ffc: 1a cd rjmp .-1484 ; 0x7a32`, and byte `0x7A32` disassembles as `load_game()`'s own body —
  `cli / clr r1 / X=0x08F7 (FILENAME_LOCATION) / copy 9 filename bytes / EEAR=0x08F6 = RAMEND-9 / rcall load_file
  (0x7C8E) / rjmp reboot (0x7A04)`, matching `gamebuino_boot.c:709-723`.

**What GBUC is, stated.** With `shim` the core is a console **with no card and no LOADER.HEX** — exactly the case the
library's own message covers. On hardware `load_game()` is terminal: `cli` → `SP=RAMEND-9` → SD/FAT16 read → SPM page
program of app flash (the loader's own guard refuses `addr > 0x7800-2*SPM_PAGESIZE`, `prog_flash.c:68-73`, so the
settings page and the boot section survive) → `WDTCSR`=16 ms + `sei` + `while(1)` → **reset**. Here the call returns
with the app's own stack and its interrupts alive, the app prints "No SD card or no LOADER.HEX / :Exit" and waits for
A. Out of scope from this date, and stated in code and docs as unmodelled: SPM/RWW self-programming, the WDT reset,
the `SP` repoint, SD/FAT16. **(Narrowed by §12 OD-26, 2026-12-05: self-programming is modelled — see the OD-26 entry and
`doc/simulation-flaws.md` §F20 addendum 2. The WDT reset, the `SP=RAMEND-9` repoint and the loader's SD/FAT16
path stay out of scope, and stay named as such.)** Device-visible consequence, kept as is: pressing C shows that library screen.

**Implemented 2026-11-26, the same date as the ruling (gates re-run after it):** `src/options.{h,c}` —
`GBUC_LOPT_SHIM=0`, `GBUC_LOPT_OFF=1`, the `bios`/`require` constants and their strings deleted, the menu
row now `shim / off` (the option **count** stays 9); `src/libretro.c` — `loader_overlay_bios()`, the
`GBUC_LOADER_FILE` reader and the `g_loader_shutdown` `RETRO_ENVIRONMENT_SHUTDOWN` probe in `retro_run()`
removed (84 lines out), the load path is now "flash starts erased, the app decodes its own window", and the
evidence line is `shim` / `off` only; `gbuc_board_set_loader_shim()` takes `loader_mode == SHIM`; the
`bytes_kept_boot` log no longer names a mode; `dist/…/launch.sh` — the `grep "GBUC: loader: missing"` +
`show.elf` sentence is deleted with its now-impossible trigger; `make-pakz.sh` keeps the `Bios/GBUC/` pak
directory as the pak convention and says the core reads nothing in it; `tests/run-tests.sh` — the option-
count comment plus a **new check**: the printed `gbuc_loader` menu line must contain `shim` and `off` and
must contain no `bios`/`require`, on all three wire-format versions.

**Gates after the code (2026-11-26):** `make -j8` warning-free; `tests/run-tests.sh` **rc=0** — ihex **129/0**,
cpu **278/0**, board **489/0** (stage 20 unchanged: the idiom census blocks `0x1CD0` / a2k `0x1774` /
101STARS `0x471A` + the braverats/sndfx negatives + the shim trio at word `0x3FFE`), lcd pass, the
`gbuc_loader = shim/off` menu check green for v2/v1/v0, five titles **halts=0**, **all golden frame hashes
match**; cross build in the tg5040 image **0 warnings** + `tools/audit-so.sh` **AUDIT PASS**; the
`strings build/gbuc_libretro.so | grep -i gamebuino_boot` census is **empty**, which is the licence line
proven on the shipped object. Behaviour bar unchanged by the removal (`tests/hostview … 600
--opts gbuc_loader=<mode>`): `off` → `PC=0x3FFE halted=1 stalls=503 lit=223`; `shim` → `halted=0`,
`lit=439/986`, 52 M AVR cycles/s.

**OD-12 — OPEN 2026-11-26, owner's ruling requested: the `SETTINGS_PAGE` reads (this is what "everything is on
libretro" must answer).** Every corpus ROM reads app-space flash page `0x7780..0x77A6` — contrast, backlight min/max,
ambient light, volume max/default, start-menu timer, four battery thresholds, username (`settings.c:48`
`SETTINGS_PAGE = 0x7800-128`, read in `Gamebuino.cpp:527-547`), measured as the `ldi r30,0x80 / ldi r31,0x77` pair at
101STARS `0x49EA`, a2k `0x1BAC`, blocks `0x2600`, braverats `0x30BC`, moumou `0x2C66`, sndfx `0x0DF2`. That page is
written by **`SETTINGS.HEX` (an app)**, not by the bootloader, so OD-11 removes nothing here. Our images leave it
erased → `pgm_read_word(0x7780) = 0xFFFF ≠ SETTINGS_TOKEN 0xC001` → `settingsAvailable()` false → every game runs on
its compiled defaults, and `gbuc_vop` (§6.10) is the only contrast lever we expose. Ruling needed between **(a)**
accept "erased settings page" as the machine and say so in code + docs; **(b)** a 128-byte settings-page overlay
(`.page` file under the core's system dir, **pure data** — the same "input only, ships zero bytes" line as D31 —
copied into `0x7780` at load); **(c)** core options (contrast/backlight/volume/battery/username) materialised into
that page at load. Not started: no measurement exists of what the titles visibly do with (b)/(c), so this is a ruling,
not a build.

**OD-12 — IMPLEMENTED 2026-11-26, owner's shape: "no bootloader, no settings; just put defaults into RAM" (the
chat ruling of the day, chosen over (b) and (c)).** The core **authors a 128-byte SETTINGS_PAGE image in our own
source** (`src/settings.c`, byte offsets from `settings.c:24-35` transcribed as data, the MIT-clean line of §12 OD-1),
and `retro_load_game()` writes it into the flash image at word `0x3BC0` = **byte `0x7780`** *after* the app decode, so a
`.hex` record there still wins and we ship **zero bytes** of the app `SETTINGS.HEX`.

Geometry, verified in this repo (not by analogy): `ctx->flash` is a **word** array — `src/ctx.h:264`
`uint16_t flash[GBUC_FLASH_WORDS]` with `GBUC_FLASH_WORDS = 16384`, the full 32 KB — filled from the loaded byte image
by `src/ctx.c:402` (`flash[i] = bytes[i*2] | bytes[i*2+1] << 8`), and the guest reaches it through LPM, which this core
defines as `flash[(Z >> 1) % GBUC_FLASH_WORDS]`, byte selected by Z bit 0 (`src/cpu.c:1566`, upstream `OpCode_LPM`). So
the library's `pgm_read_word(SETTINGS_PAGE = 0x7780)` reads **word index 0x3BC0**, which is where
`gbuc_settings_apply()` writes (`GBUC_SETTINGS_WORDS = 0x7780/2`). Using the PROGMEM address `0x7780` as an array index
is not a factor-2 unit slip: `0x7780 >= GBUC_FLASH_WORDS` is a write **past the array** — board_test stage 21 C2 pins
that bound (`PROGMEM 0x7780` is a valid flash address, word `0x3BC0` of `0x4000`, and not a valid index) so the shape
cannot come back.

*Correction, recorded because it is the kind of error this project's rules exist to catch:* the first write-up of this
entry cited `src/flash.c:22-23` (a byte-image window, `image[address*2]`), an overlap with the `FUSES`/calibration
records at index `0xEF00`, a twin slip at `lcd.c:433` and comments in `probe_sd.c`/`probe_settings.c`. **None of that
exists in this repo**: `find . -name flash.c` is empty, `src/lcd.c` renders page RAM (`src/lcd.c:436-440`), not flash,
and those probe files are not in the tree. Re-verified 2026-11-26 before committing.

Page contents, each value traceable to its own source line, never a copy of the app binary:

| field | value | source |
|---|---|---|
| token | `0xC001` | `settings.c:49` `#define SETTINGS_TOKEN 0xC001` |
| contrast | 60 | `settings.c:44` `#define SCR_CONTRAST 60` — and the panel gets it through the guest's own `Set VOP` write (`src/lcd.c:310` logs it; stage 21 F: page 30/60/80 → `Set VOP` 30/60/80) |
| backlight | 0 / 255 | `settings.c:95-96` `BACKLIGHT_MIN`/`BACKLIGHT_MAX` |
| ambient | 800 / 980 | `settings.c:101-102` `AMBIENTLIGHT_MIN`/`AMBIENTLIGHT_MAX` |
| volume | 1 / 1 | `settings.c:78` `VOLUME_GLOBAL_MAX 1`, which is exactly the compiled fallback for **both** fields: the else-branch assigns `sound.volumeMax = VOLUME_GLOBAL_MAX` and `sound.globalVolume = VOLUME_GLOBAL_MAX` (`Gamebuino.cpp:558-559`); `Sound.cpp:595` `globalVolume = volume % (volumeMax+1)` is the clamp that makes a 0 `volumeMax` mute |
| start-menu timer | 255 | `settings.c:45` `#define START_MENU_TIMER 255` (`:45`'s own comment: "0 = no start menu, 255 = start menu until you press A") |
| battery crit/low/med/full | 3500 / 3550 / 3700 / 3900 | `settings.c:84-87` `BAT_LVL_CRITIC/LOW/MED/FULL` — the same four the erased-page fallback compiles (`Gamebuino.cpp:563-566`). **Authored from the decimal value** through `GBUC_SET_LO/GBUC_SET_HI` (`src/settings.c`), so the pair is computed: a byte-typed first cut wrote `A4 0D`/`CE 0D` = 3492/3534, and stage 21 A is the check that sees it |
| username | "John Smith" | `examples/4.Utilities/Settings/restoreSettings.ino:3` `strcpy(userName, "John Smith")` — the name SETTINGS.HEX writes on a fresh console; `USERNAME_LENGTH 10` (`settings.c:52`), so its NUL lands on offset 21 |

**Gates after the code (2026-11-26):** `make -j8` warning-free (host and cross); `tests/run-tests.sh` **rc=0** —
ihex **129/0**, cpu **278/0**, board **523/0** (new **stage 21**), lcd pass, five titles **halts=0**,
**all golden frame hashes match**; `tools/audit-so.sh` **AUDIT PASS** on `build/cross/tg5040/gbuc_libretro.so`.
Stage 21 proves: the token reaches the word the guest's LPM resolves (`(0x7780 >> 1) = 0x3BC0`, and offset 1 is that
word's **high** half — the byte-select rule of `src/cpu.c:1566`); `token+2 > 128` catches the page bounds (the app's own
`+2` read; the twelve fields all sit at offsets 22..39); the page reaches `settingsAvailable()` and `getContrast()`
(the guest's own reads, proven through the SPI/LCD path: `Set VOP` = 30 / 60 / 80 for page 30 / 60 / 80) and the battery
words (an LPM census over the corpus: 3160 battery-threshold reads, 207 username reads, 0 backlight/ambient/volume/timer
reads in 600 frames — the axes a page can move are contrast, battery and the name); a page with `volumeMax = 0` mutes
the **machine** at the source (60 frames of OCR2B writes span 0..1, and the 1 is `Sound.cpp:61` `analogWrite(3,1)`, `begin()`'s PWM prime: `globalVolume = volume % (volumeMax+1) == 0`
for every volume, so no game can un-mute itself); and the per-ROM site census is **13 sites** at the same 13 addresses
in all five ROMs (the token test at `0x7780` + the twelve field reads `0x7796..0x77A6`; an earlier cut of this stage
asserted "exactly one" — it was counting only the token test), with **no** `getDefaultName()` site (`K = 0x8B`) in any
of them. `tests/smoke` gained `--settings=defaults|erased` for the baseline question below.

**The measured cost of the page (this is the finding, and it needs the owner's ruling).** `readSettings()` costs
cycles: with the token accepted the library runs its thirteen LPM reads and twelve stores inline; with the token
rejected it takes the branch blocks.hex shows at `0x260e` (`breq` not taken → `rjmp .+1402`) into the
compiled-fallback block. So a page whose every value equals the compiled fallback is **not a no-op**: it moves the phase
of everything after `gb.begin()`. Stage 21 census, 600 frames per title, shipped machine vs erased machine —
**panel stream identical on 4 of 5** (blocks, a2k, braverats, moumou; **sndfx MOVED**, its page site word `0x6F9` =
byte `0xDF2` is the earliest in the corpus, inside the boot), **audio stream moves on 4 of 5** (per-frame phase; blocks'
audio is identical), **PC stream moves on 5 of 5**, total cycles `−29 … +62` per 600 frames. At the frozen-hash level
(`tests/smoke … 600`, the §10.1 axes) the effect is smaller: **four titles' hashes are bit-identical** with the page
(`blocks 6E9BD7DC/2079`, `a2k 97A3D24C/1632`, `braverats BA310F22/1674`, `moumou E56275F1/1664`); **sndfx moves**:
`fbhash 31FBC756 → 1543BF09`, `audio_rms 5713 → 5787`. Open sub-decision for the owner: re-freeze §10.1 for the page
machine (`tests/smoke --settings=defaults`, one title's numbers change) **or** keep §10.1 as the erased-machine
baseline and record that the device machine is the page machine.

**Closed 2026-11-26 by the owner ("do C"): both baselines are frozen — §10.1 is now a two-machine gate.** The erased
rows/blocks/approval of 2026-11-24 stand unchanged (byte-for-byte), and `tools/freeze-golden.sh` runs the harness twice
per title (`--settings=defaults` for the page machine), emitting `page:<game>` summary rows and `@page:<game>` per-frame
blocks; `tests/run-tests.sh` stage 4 compares 10 rows and `--check` compares all 600 frames of both machines. Frozen
page-machine numbers: `blocks 6E9BD7DC/2079`, `a2k 97A3D24C/1632`, `braverats BA310F22/1674`, `moumou E56275F1/1664` —
**all four identical to the erased rows** — and `sndfx 1543BF09/5787`. The sndfx move is now named exactly: it reaches
the **same picture one frame earlier** (`lit=465`, `fb=CC32F84F` at frame 3 erased vs frame 2 with the page; every `fb=`
after it is the same value; the eyeball art is pixel-identical at frames 30 and 599), because its page site sits inside
the boot — the running hash folds frame order, so the summary moves while the pictures do not. Gate after it:
`tests/run-tests.sh` **rc=0** with all ten rows matching, `tools/freeze-golden.sh --check` rc=0. The gate is untouched by this: `tests/smoke` builds
its board without the page, so the frozen hashes keep proving the erased machine.

Immediate next actions, in order (`doc/plan2-port.md` §5):

1. `git init` (done); `LICENSE` (our MIT) + `LICENSE.TXT` (Simbuino, verbatim) + `NOTICE` +
   `THIRD-PARTY.md` (incl. the pinned Simbuino commit + fetch URL); `tools/fetch-simbuino.sh`
   to populate the gitignored `vendor/simbuino/`; `tests/run-tests.sh` copies the 6 test
   `.hex` from `/home/willow/Arduino/Simbuino4Web-patched/hex` into gitignored
   `tests/games/`.
2. **M0 spike** (½ day): static-pattern core → host `.so` → docker cross `.so` → `.pakz`
   → tg5040. Proves packaging, the §8 GLIBC_2.17/NEEDED gates, and `GBUC-gbuc` options
   dir naming before any engine work.
3. **M1 CPU port + perf spike** (gate for everything else): `cpu.c`/`ctx.c`/`bus.c`/
   `timer.c` from `vendor/simbuino/`, then measure AVR cycles/s on host **and** on
   tg5040 with `blocks.hex`/`a2k.hex` (risks **R1**/**R4**). If the device number is
   < 16 M, fire the turn #51 contingency before writing LCD/audio polish.
4. M1 acceptance on device: 1-bit picture + dpad/A/B/C + full speed.

---

**OD-13 — RATIFIED 2026-11-27 (owner: "promote rule 2 as the shipped default"). Shipped reading = **rule 3**:
`(b & 0x28) != 0` — bit 5 (Adafruit_PCD8544.cpp's Display-Control group) OR bit 3 (Gamebuino `Display.h`'s
`DISPLAYCONTROL` base `0x08`) — **with Function Set checked first**, so `0x21` (H=1, the byte `begin()` uses to enter the
extended set, and the byte a real ATmega328P/PCD8544 acts on) is never swallowed as display control. Rules 1 and 2
without that guard are measured to break `tests/lcd_test` ("Function Set 0x21 enters the extended set", and the
512-case addressing-axis census: 2 divergences → 97), which is why the ratified rule ships with the guard; the guard
changes nothing on the titles (rule 2 and rule 3 census identical).

Why this one, measured (`tests/probe_panelstream`, 40 frames of 101STARS, 12 of blocks, 20 of a2k):

| rule | filter | 101STARS | blocks | a2k |
|---|---|---|---|---|
| 0 (was shipped) | `(b & 0xF0) == 0` — accepts `0x00..0x0F` | blank 38 / normal 2 | 12/12 normal | 20/20 normal |
| 1 (reference driver only) | `b & 0x20 == 0x20` | blank 3 / normal 37 | **12/12 BLANK** | **20/20 BLANK** |
| 2 | `(b & 0x28) != 0` | **blank 1 / normal 39** | **12/12 normal** | **20/20 normal** |
| **3 (shipped now)** | rule 2 **and** not Function Set (`(b & 0xF8) != 0x20`) | **blank 1 / normal 39** | **12/12 normal** | **20/20 normal** |

Device evidence that set it up: the same run, same ROM, two builds — `GBUC-2026-11-26-101stars-notitle-new-emu5.txt.xz`
(rule 0): every census row `lcd blank lit=0 sent=504 dc_hi=504 byte=0x00`, owner saw an empty screen;
`...new-emu6.txt` (`-DGBUC_LCD_STRICT=1`): `lcd normal lit=0 sent=504 dc_hi=504 byte=0x0C`, owner saw **"empty screen,
white"** = LCD on, segments driven, nothing drawn. D/C and the page delivery were never the problem (`dc_hi=504`).

Gate with rule 3 (`GBUC_LCD_STRICT 2` first, then 3 after the Function-Set guard was measured): `make -j8`
warning-free, `tests/run-tests.sh` **rc=0 with `halts=0` on all five titles, all ten golden frame hashes matching**;
`tests/lcd_test` passes with the new default and witnesses rule 3 explicitly (0x21 → extended, 0x28 blank, 0x2C on,
0x24 ignored, `0x00`/`0x03` non-instructions).

Consequences, said plainly: **101STARS' `0x00`/`0x02`/`0x03` bytes are not Display-Control instructions** (they carry
neither bit), so the app no longer blanks its own panel — the shipped panel state for that title is **normal, white**,
because the page it streams at frame 0 is all zeros and no page is streamed after frame 1 (§F14's content axis, unchanged
by this ruling). `--nop00=nop` (the §F17 NOP experiment) is inert under rule 2. `GBUC_LCD_STRICT` keeps the same name
(device builds), `gbuc_lcd_set_dc_rule()` and `--strict=0|1|2` are the runtime levers, `tests/lcd_test` stage 5 witnesses
all three readings, gate rc=0 with all ten golden frame hashes.

- **2026-11-30 (l) [host] — §F14 addendum 5: the content axis is NOT the drawing.** `tests/probe_draw --fbnz=0x50d,0x700`
  (new twin census) counts non-zero bytes of an SRAM range at every frame END: ours frame 0/1/2/3 = **94 / 274 / 126 / 10**
  non-zero (frame 1 sum 33 957, span 0x513..0x6E0) against golden's **324 / 0 / 0** for the same range — i.e. the app's
  draw loop (`0x1EEB..0x1F2D`) runs on our core and writes the glyph bytes (`92 F2 62` at 0x549 vs golden's `9F 9F 96 10`),
  and what is missing is the **consume** step (golden streams 502 bytes at frame 1 and clears the buffer; ours keeps the
  same 126 bytes from frame 2 on, `sent=504` only in frame 0). The `TCCR1B` operand counter `0x08F0..0x08F3` is
  `00 00 00 00` in **both** engines at frames 1/2/5, so §F17's "golden's TCCR1B=9" is loader state, not that counter.

- **2026-11-30 (m) [host + device] — the seed knob measured on tg5040, and the hardware baseline named.** Device
  `GBUC-2026-11-26-101stars-notitle-seed.txt` (`-DGBUC_SEED_F1=1`): the log prints `seed: 0x712=8A 0x713=04 at frame 1`
  and every perf row from frame 60 to 360 reads `lcd normal lit=0 sent=1008 dc_hi=1008 byte=0x0C` (control: `sent=504`)
  — the device streams **2 pages then stops**, exactly as the host probe does; `keys: B=00 C=00 D=00` in all 376 rows,
  so no press reached the app in that run. Owner's hardware fact, on the record: **a real Gamebuino Classic with a card
  plays 101STARS normally and shows its title** — the title is a hardware fact, and our loader-less core (OD-11) is the
  machine that does not show it; golden agrees on the outcome, not the path (§F14 addendum 4). Tick census after the
  seed (`tests/probe_irq --pokeframe1=`): Timer1 COMPA `vec=0x16` **120/frame** in frames 2-4 (unseeded: 0 after
  frame 1); golden: **944-953/frame**, re-streaming the title page every 4 frames. Remaining axis: the app's own "send
  the next page" gate — 120 ticks/frame do not satisfy it (sim-flaws §F14 addendum 6).

- **2026-11-27 (n) [host] — §F14 addenda 7/8: the send window is tick-driven, and with the tick open the app streams
  with D/C LOW.** New census `tests/probe_restart --spdrstream=N` (first N `out SPDR` writes with PORTC/PC). Seeded
  101STARS, 60 frames: SPDR writes f0 522, f2 517, f3 361, **f4+ = 0**; with `--pokeframe1=0x81=9` (TCCR1B=0x09,
  prescale 1, the loader-era value) the window stays open: f2 517, f3 1034, f4 517, f5 1013, f6 397 — ~3 000 bytes —
  **but every one of those writes carries `PORTC=0x03`, i.e. D/C low**, so the panel counts them as commands
  (`data=504 cmd=43446 ignored=36793`, `lit=0`); frame 0's page was sent with `PORTC=0x05` (D/C high, 504 bytes)
  and its 18 commands with `0x01`. All 522 writes of frame 0 come from ONE site (word `0x1C00`, the SPI spin; page
  = 6 groups of 84 bytes); the per-frame stream is reached through the dispatch `0x1C17/0x1C18 → 0x1C00` (the app's
  computed-goto idiom), not through `0x2059` (that is the LCD init call). App frame-advance cluster `0x22C2..0x22C6`:
  golden 37 landings/frame, ours (seeded) 18 landings in 8 frames; Timer1 ticks 120 vs 944-953/frame — §F17's
  inherited-state axis again. Device lever: `-DGBUC_SEED_T1=1` (default 0, no code) seeds `TCCR1B=0x09` at the
  frame-0/frame-1 boundary and logs `seedT1:`; host prediction for the device census: `cmd` grows by ~3 000/frame,
  `data` stays 504, panel stays white. Gate rc=0, 54 ok lines, ten golden hashes.

- **2026-11-27 (O) [owner ruling, ratified] — §12 OD-13: the stack-pointer convention is promoted to
  `SP` = the **next free** slot (`GBUC_SP_NEXT_FREE = 1` is the shipped default, `src/cpu.c`).**
  What was measured (`doc/simulation-flaws.md` §F14 add. 19-20, `tools/dev/spknob-ab.sh`, both trees wiped per rule):
  the app's frame pointer Y = `in r28,SPL; in r29,SPH; sbiw 0x3D` = SP−61 **in both readings**, so the axis is the
  convention, not that sequence. With `=0` (last written byte, the port's first cut) Y = `0x018A` → Display fields at
  `0x01E4` (in `.data`, 0x0100-0x0223, above crt0's copy source), `dcport/dcpinmask` read 0 → `DCPin=5` = SD CS → panel
  blank (`lit=0`). With `=1` (next free) Y = `0x048A` → fields at `0x04E4` (in `.bss`, 0x0224-0x071B, zeroed),
  `dcport/dcpinmask` = 27/4 = PORTD/DDRD → **D/C pin 11, the Classic wiring** → **101STARS draws: frame 1
  `fb=74AD4F25 lit=1032` (its title screen), frame 599 `fb=7962D8A7 lit=325`, `halts=0`** — measured with the gate's
  own harness, `tests/smoke tests/games/101STARS.HEX 600` (`^F <frame>` lines). The old layout on the same command
  gives `fb=CB600A45 lit=0` at frames 1, 2 and 599 (one composed hash, never changes). Panel-side twin
  (`tests/probe_restart tests/games/101STARS.HEX 60 8=256 20=0 --panelhash`): `=1` → `data=10584 cmd=278 ignored=0
  frames=25 lit=184`; `=0` → `data=504 cmd=43446 ignored=36793 ce_high=43428 lit=0` (the byte stream read as commands,
  §F14/§F17's blank signature). The reading matches golden's context
  (`SP--` before the write) and the datasheet wording. Gate: `rc=0`, `halts=0`, ten golden hashes; only **`blocks.hex`
  moved** (fbhash `6E9BD7DC→A879BF66`, fnv `8908F7E9→04313651`), the other four titles byte-identical, so the change is
  near-inert on the corpus. Baseline regenerated by `tools/freeze-golden.sh --approve=...` (never hand-written, §10.1);
  the old hashes are reproducible with `-DGBUC_SP_NEXT_FREE=0` + wiped objects. `101STARS.HEX` is not in the frozen
  five-title corpus — adding it to the corpus list is an open owner call (plan2 §F14 add. 21).

- 2026-11-27 (O) [owner, device] — **OD-13 confirmed on hardware; four titles reported working.** Owner's device
  runs (no log recorded — evidence level = owner report, `doc/device_runs.md`): **101STARS works**, **the braverats
  freeze is gone** (§F12, closed above by the host A/B), **BUB and BUB-2023 work**. Host twin on the promoted build:
  `~/Arduino/hex/BUB.HEX` and `~/Arduino/gb/bub/bub-2023/BUB-2023.HEX` are the **same image**
  (md5 `9e504bb9c0f8949d77c6499b433934b7`; 600 f `halts=0 fbhash=811C6379`, panel `lit=903 data=99792 cmd=2579
  ignored=0`); the 2014 build `~/Arduino/gb/bub/BUB.HEX` (md5 `e1f0506334eb7123cbdc3222e0808420`) runs 600 f
  `halts=0 fbhash=FDF98F9E`, panel `lit=929 data=86184 cmd=2228 ignored=0`. None of these four is in the frozen
  corpus; adding `101STARS.HEX` + the BUB pair to `GAMES` in `tests/run-tests.sh` and `tools/freeze-golden.sh`
  (§10.1 freeze + eyeball procedure) is the owner's call.

**OD-14 — RATIFIED 2026-11-30 (owner: "Remove exposed emulator options, keep default values in code:
Speaker DC block (default=enabled), Audio pacing (default=off), LOADER vector (default=shim)").**
The **menu is 6 options** (`gbuc_audio_enabled`, `gbuc_audio_volume`, `gbuc_lcd_gray_blend`,
`gbuc_lcd_contrast_ramp`, `gbuc_rng_seed`, `gbuc_logging`); the three axes named by the ruling are
**defaults in the code**, each with its measurement cited at its definition and each keeping its A/B
as a build knob (`make EXTRA_CFLAGS=-D<KNOB>=0`, object tree wiped per the AGENTS.md rule). *(The count is 7
since the same day's OD-9 (b): `gbuc_step_batch` joins it as the one axis whose measurements have **not**
settled an answer, which is exactly the ruling's own test; §6.10 carries the row and
`tests/run-tests.sh` stage 2b's constant moved 6 → 7 as its comment requires.)*

| Axis | Where the default lives | Shipped | A/B build | History of the axis |
|---|---|---|---|---|
| Speaker DC-block | `GBUC_AUDIO_DCBLOCK` (`src/audio.h`), seeded into `a->dcblock` by `gbuc_audio_reset()`, carried across save/load by §6.11 state | 1 = enabled | `-DGBUC_AUDIO_DCBLOCK=0` = golden's unblocked output | §6.5, **D27**, §F11, menu `gbuc_audio_dcblock` 2026-11-26 → 2026-11-30 |
| Audio pacing | the delivery contract itself (`src/libretro.c`): one batch of **735 stereo frames** per frame, never a function of wall time | the `off` stream | none (the wall-time spread is removed with the option) | **D28**, §F11 items 6-11, menu `gbuc_audio_pace` 2026-11-26 → 2026-11-30 |
| LOADER vector at word `0x3FFE` | `GBUC_LOADER_SHIM` (`src/board.h`), applied by `gbuc_board_load_flash()` to every image | 1 = shim (our own `ret`) | `-DGBUC_LOADER_SHIM=0` = the erased vector (the measuring stick) | **OD-10**, **OD-11**, menu `gbuc_loader` 2026-11-28 → 2026-11-30 |

What left the code with them: `gbuc_audio_set_dcblock()` (`src/audio.c/.h`, no caller) and
`gbuc_board_set_loader_shim()` (`src/board.c/.h`, no caller) — an engine API with no caller is
removed, not commented; the pacing path in `src/libretro.c` (`gbuc_audio_emit_frames()`,
`GBUC_AUDIO_EMIT_MAX`, the `g_pace_*` census and the `mono_seconds()` clock it measured with) is
gone, and the frame's wall-time EMA stays only as the perf line's `dt=` field. The `options:` log
line now prints the menu values **plus** the code defaults (`dcblock=1 loader=shim pacing=off (735
stereo frames/frame)`), so a device log still names the machine. **Log-format change for device-log
readers:** the perf line loses its `stretch=` field (it counted the stretched batches) and reads
`av=735 stereo frames/frame (1470 int16) dt=%.2fms`; `dt=` is measured on **every** frame now, where the
paced era carried it only with the option on.

**A stale constant measured on the way:** `GBUC_NOPTS` was **10** with only **9** `set_opt()` calls,
so `defs[9]` / `defs_v1[9]` / `vars[9]` were zeroed and carried `key == NULL` in the middle of every
wire payload — each frontend stops at the first NULL key, which is why `tests/hostview` counted 9 and
nothing looked wrong. It is now 6 with 6 entries; the count is asserted in stage 2b.

Measured on the shipped build (`make -j8` warning-free, objects wiped before and after each knob run):

- Gate `tests/run-tests.sh` **rc=0, 54 ok lines, `halts=0` on all five titles, all ten golden frame
  hashes match** (erased + page machines). Baseline unchanged, which is the point: the three removed
  options' defaults **are** the shipped behaviour, so no hash moves.
- Stage 2b: `6 options registered` for v2/v1/v0, and the stage now fails if
  `gbuc_audio_dcblock`, `gbuc_audio_pace` or `gbuc_loader` reappears in the payload, or if a loader
  mode name (`bios`/`require`) is advertised. Audio contract row unchanged (`min 735 max 735`,
  `L!=R in 0 of 88200`).
- Measuring stick (`-DGBUC_LOADER_SHIM=0`): `tests/board_test` **517 checks, 1 failure — a2k.hex HALTED
  at frame 600 `PC=0x3FFE` opcode=0xFFFF `stalls=501`** (the shim build is 523/0). The core's own line
  reads `GBUC: loader: off (GBUC_LOADER_SHIM=0), word 0x3FFE = erased flash and this ROM calls it`, and
  stage 20 witnesses the erased vector. `tests/hostview … blocks.hex 600` (the A/UP/DOWN/LEFT/RIGHT/A/B/C
  cycle) is **identical on both sides** (`lit=380 stalls=0 PC=0x8A9` at frame 600): on the OD-13 machine
  this key cycle never reaches the vector, so the 2026-11-26 halt census (`lit=223`, `stalls=503`) is
  **not** reproducible with that command any more; `board_test`'s own leg is, and stage 20 is the gate.
- DC-block side (`-DGBUC_AUDIO_DCBLOCK=0`): `tests/board_test` **523 checks, 2 failures** — both are
  stage 16/17 expectations written for the DC side (`a.peak == lvl200` at `board_test.c:2302`, the
  filter-state check at `:2904`); the same command on `HEAD` (pre-OD-14) gives **4** failures, so
  making stage 16 A12 side-aware strictly improved the knob build. Cleaning stages 16/17 for the raw
  side is an open item, not a gate change (the gate runs the shipped side).
- Host pacing twin (`tests/hostview blocks.hex 120 --dwell 41`): **37 %** of the audio the frontend
  consumes at 22 fps wall, `735 frames/batch (min 735 max 735)` — the shipped side of the axis that
  measured 95 % with pacing `on`; the owner's device verdict ("off sounds more accurate") is §F11.11.

Consequences, said plainly: the player has **no** switch for an axis whose device answer is already
measured, which is the same rule OD-12 applied to the `SETTINGS_PAGE`; the F11 ladder rows in
`doc/device_runs.md` and the §F11 A/B commands in `doc/simulation-flaws.md` that flip a menu option are
**historical** (the A/B is two builds now). The §F11 axis itself is unaffected: the DC-block's shape
measurement (`chg`, `dc_n`, peak) and the delivery census (`av=735 stereo frames/frame`, `dt=`) are
printed by the same log lines as before.

**OD-15 — RATIFIED 2026-11-30 (owner: "remove emulator options: Audio, Audio Volume, keep
defaults in code: enabled and 100").** The **menu is 5 options** (`gbuc_lcd_gray_blend`,
`gbuc_lcd_contrast_ramp`, `gbuc_rng_seed`, `gbuc_logging`, `gbuc_step_batch`); the two audio axes
are **defaults in the code**, `GBUC_AUDIO_ENABLED = 1` and `GBUC_AUDIO_VOLUME = 100`
(`src/audio.h`, with this ruling cited at the definitions), seeded into `gbuc_opt` by
`gbuc_options_set_defaults()` and **never read from the frontend again** — `gbuc_options_read()`
asks for no audio key, so a saved `minarch.cfg` that still carries `gbuc_audio_volume=0` cannot
silence the console. Same shape as OD-14 one ruling earlier the same day, and the same reason:
the player has no switch for an axis whose answer is already fixed. `100` is the **unity gain**
(`sample * 100 / 100`), i.e. the model's own level, undiminished — the mapping's full scale is
±8192 of int16 (plan.md §6.5), so 100 cannot clip and is the console's speaker at full drive.

| Axis | Where the default lives | Shipped | A/B build | History of the axis |
|---|---|---|---|---|
| Speaker enable | `GBUC_AUDIO_ENABLED` (`src/audio.h`) → `gbuc_opt.audio_enabled` (`src/options.c`) | 1 = emit the frame's 735 samples | `-DGBUC_AUDIO_ENABLED=0`; host `tests/smoke --audio=0` | menu `gbuc_audio_enabled` turn #28 → 2026-11-30; device A/B NULL (§F11 items 2-3) |
| Speaker level | `GBUC_AUDIO_VOLUME` (`src/audio.h`) → `gbuc_opt.audio_volume` | 100 = unity | `-DGBUC_AUDIO_VOLUME=80` (the old menu default); host `--vol=N` | menu `gbuc_audio_volume` (0…100, step 5, default 80) turn #28 → 2026-11-30; device A/B NULL (§F11 item 2) |

What left the code with them: the 21-entry volume menu (`VOL_STEPS`, `vol_label[][]`,
`vol_values[]` in `src/options.c`), the two `set_opt()` rows, the `GET_VARIABLE` legs for both keys,
and `clampi()` (no caller — an engine API with no caller is removed, not commented).
`GBUC_NOPTS` is **5** with **5** `set_opt()` calls, so no wire payload carries a `key == NULL`
element in the middle (the OD-14 stale-count finding is not repeated). **Log-format change for
device-log readers:** the `options:` line leads with the menu now —
`options: gray=3 contrast=1 rng=0 logging=0 batch=1 | code defaults: audio=1 vol=100 dcblock=1
loader=shim pacing=off (735 stereo frames/frame)` — so a device log still names the machine.

Measured on the shipped build (`make -j8` warning-free after `rm -rf build/obj`):

- `tests/run-tests.sh` stage 2b: **5 options registered** for v2/v1/v0, payload minarch-safe,
  `min 735 max 735` + `L!=R in 0 of 88200` unchanged; the stage's removed-key loop now also fails on
  `gbuc_audio_enabled` and `gbuc_audio_volume`.
- `tests/ihex_test` **129/0**, `tests/cpu_test` **302/0**, `tests/board_test` **519/0**, `tests/lcd_test` green.
  board_test is volume-independent by construction: every `gbuc_audio_frame()` call in it passes its
  own `enabled`/`volume` arguments (stage A5 measures `0` = silence, linear scaling, `140` clamps to
  `100`), so the menu removal moves no check there.
- Stage 4 (plan.md §10.1, the frozen hashes) is the stage this ruling **must** move, and it moved
  exactly one column: on all **10** rows (5 titles × {erased, page}) `fnv1a`, `fbhash`, `eeprom`,
  `cycles` and `halts` are **identical to the frozen values** and only `audio_rms` differs, by the
  exact 100/80 gain. **Every number in this ruling is measured on the frozen corpus census the
  snapshot's `# L` lines record** (`GBUC_HEX_SRC=` pinning it); the owner is rebuilding
  `braverats.ino.hex` in the corpus tree today, so the unpinned gate follows that work —
  `dist/Roms/Gamebuino Classic (GBUC)/*.hex` reproduces the frozen census byte-for-byte
  (`A3FB9B70` for braverats) and is the pin that makes this ruling reproducible:

  | Title | frozen (`vol 80`) | shipped (`vol 100`) | ratio |
  |---|---|---|---|
  | blocks (both machines) | 1674 | 2093 | 1.250 |
  | a2k (both) | 1632 | 2041 | 1.251 |
  | braverats (both) | 1674 | 2093 | 1.250 |
  | moumou (both) | 1664 | 2081 | 1.251 |
  | sndfx erased | 5713 | 7142 | 1.250 |
  | sndfx page | 5787 | 7235 | 1.250 |

  So the gate is **rc=1 on the audio column only, `halts=0` everywhere** — no picture, no EEPROM,
  no cycle moves. The knob side proves where the delta comes from: `make EXTRA_CFLAGS=-DGBUC_AUDIO_VOLUME=80`
  (objects wiped before and after, per the AGENTS.md rule) reproduces **10/10 frozen `audio_rms` values**
  (1674/1632/1674/1664/5713/5787), i.e. the whole delta is the 80 → 100 gain and nothing else moved.
  **RE-FROZEN the same day on the owner's go-ahead** (`GBUC_FRAMES=600 tools/freeze-golden.sh --approve="…"`,
  the approval recorded in the file): the regenerated snapshot is **6010 rows moved in the audio column and
  0 in any other** (10 summary rows + 6000 per-frame rows, all 6020 rows compared column by column), the
  eyeball art of every title/machine frame 1/30/last is in `/tmp/gbuc-eyeball/`, and the gate is back to
  **rc=0, 56 ok lines, `halts=0` on all five titles, all ten rows matching**, with
  `tools/freeze-golden.sh --check` green (600 frames compared per title per machine, no diff frame).
  Re-freezing `tests/golden/hashes.txt` is the owner's call per plan.md §10.1
  (`tools/freeze-golden.sh --approve="…"`, eyeball approval recorded in the file); it was cheap here
  precisely because the pictures are measurably unchanged — the 10 panel hashes above are the frozen ones.

Consequences, said plainly: the shipped console is louder by exactly 25 % than every number frozen
before this ruling, and `doc/device_runs.md` / `doc/simulation-flaws.md` rows that flip a menu
`Audio`/`Audio volume` entry are **historical** (the A/B is two builds, or `tests/smoke --audio=0 /
--vol=N` on the host, from now on). The in-game **Gamebuino settings** volume (`VOLUME_GLOBAL_MAX`,
the SETTINGS_PAGE pair `1/1`, plan.md §12 OD-12) is untouched: that is the guest's own volume, it is
applied at the OCR2B source, and board_test stage 21 G1-G3 keeps it measured.

**OD-16 — RATIFIED 2026-11-28 (owner: "absolutely", on the F18 evidence below).** Ship the datasheet's
**"early enable of global interrupt"** rule: *DS40011 §12.6.1 — "if the I-bit in SREG is set, the next
instruction is executed before the interrupt is served".* Our dispatcher samples the sources between
every instruction, so it took vectors in the one-instruction gap that avr-libc's
`__pro_saves`/`__pro_restores` leave open (`cli; out 0x3e,SPH; out 0x3f,SREG; out 0x3d,SPL` — SPH first,
then the `cli` undone, then SPL), i.e. with a **half-updated SP** = `(new SPH)<<8 | (old SPL)`.

| Axis | Where the default lives | Shipped | Measuring stick |
|---|---|---|---|
| Early enable of I (interrupt arming) | `GBUC_IRQ_EARLY_ENABLE` (`src/ctx.h`, next to the `ctx->irq_arm_defer` + `ctx->irq_arm_seq` fields it drives) | 1 = a write that takes SREG.I 0→1 delays the vector until **one instruction has executed** | `-DGBUC_IRQ_EARLY_ENABLE=0` = the pre-OD-16 dispatcher |
| Executed-instruction clock | `ctx->instr_seq` (`src/ctx.h`, bumped once in `gbuc_cpu_exec`) | the anchor OD-16's defer keys to | `-DGBUC_IRQ_EARLY_ENABLE=0` compiles the anchor out of the dispatcher (the counter keeps running) |

**OD-16a — AMENDED 2026-11-28 (owner: "step batch > 1 doesn't work correctly with GBUC_IRQ_EARLY_ENABLE").**
The first form of the defer **counted checks**: `if (ctx->irq_arm_defer) { ctx->irq_arm_defer = 0; return 0; }`.
That is the rule at `step_batch = 1` (there is a check after every instruction, so "one check" and "one
instruction" are the same thing), and it is **not** the rule at any larger batch. A batch boundary is not
an instruction: the check at a boundary where `I == 0` returns at the global gate *above* the defer block
and therefore **spends nothing**, so the boundary that lands inside the avr-libc window arrives with the
defer already consumed. Measured on `tests/cpu_test` **stage 16** (the idiom publishes its own position
to SRAM `0x0200` and each pass pre-loads `SPL = 0xAB`, so a vector entered in the gap pushes its PC frame
at `SP = 0x08A9` and one entered after the SPL write at `0x085D`): with the count-based form **every
batch size ≥ 5 vectorised inside the gap — 240 of 240 entries at SP = 0x08A9**, n = 1..4 clean. The anchor
is now an executed instruction: `ctx->instr_seq` is bumped once per `gbuc_cpu_exec()`, `gbuc_sreg_set()`
records `irq_arm_seq`, and the dispatcher blocks while `instr_seq <= irq_arm_seq`. Same sweep with the
anchor: **gap entries = 0 at every n = 1..64**, `tests/cpu_test` **418/0** (rule ON) and **330/0** (rule
OFF). The shipped machine (`GBUC_STEP_BATCH = 1`, plan.md §12 OD-9 (b)) is **unchanged**: `--panelhash`
over 600 frames of blocks / a2k / moumou / sndfx is byte-identical between the two forms, so no §10.1
hash moves and nothing needs re-freezing. The batch's own phase (a boundary can land *before* the window,
where the SP is the value the app left) is OD-9 (b)'s coarseness, not an OD-16 violation.

**OD-16b — RATIFIED 2026-11-28 (owner: "we need batch > 1 and corruption-free memory in braverats").**
The anchor made the defer *correct* per batch, but it was still only ever **honoured at a boundary**, and a
boundary is not an instruction: in epilogue-dense code the arming `out SREG` lands on the **last** instruction
of a batch, so every boundary answers `instr_seq <= irq_arm_seq` and returns 0 — the vector is deferred at
*every* boundary, for as long as the loop keeps re-arming. Measured on device with the `isr=` column (F19
addendum 6, `out/gbuc-isrprobe.pakz`): braverats in one session, option 1 → 64 at frame 1140 —
**`isr/frame 968.7 → 78.8` (12.3×) while the cycle supply per frame is unchanged** (18.64 M cycles/s ×
14.28 ms = 266 300 cycles), with panel 164.05 → 9.47 B/frame, SPI transfers 168.28 → 9.71/frame and audio
writes 0.537 → 0.036/frame; panel bytes *per vector* stay the same order (0.1694 → 0.1202), i.e. the panel
and sound losses are downstream of the missing interrupts. The device batch = 1 measured 968.7 vectors/frame
against the host baseline of **968**, which is what makes that column evidence.

**The rule, in one line:** *while `ctx->irq_arm_defer` is armed, the batch runs ONE instruction.* Implemented
in `gbuc_cpu_run()` (`src/cpu.c`) as an override of `lim` after the `room/4` clamp, so the deferred vector is
taken after the **next instruction** — the n = 1 semantics exactly — instead of after the next boundary. It
costs amortization only inside the windows that arm the defer (avr-libc prologue/epilogue), never in the
shipped `GBUC_STEP_BATCH = 1` machine, whose path (`gbuc_cpu_step`) this edit does not touch. Host after the
change, braverats 3600 frames `--runframe`: `cycles=959999401`, `panel_bytes=591192`, `isr=3486513`
identical at n = 1, 2, 8, 16, 32, 64 — the fix is invisible on host, as F19 addendum 6 predicts (the probe's
`--runframe` is the board path, not the `retro_run` path), so **the device is the gate for this one**:
`isr/frame` must stay ≈968 and `sent/frame` ≈164 at batch 64, with no '?' on braverats.

Armed in `gbuc_sreg_set()` (`src/ctx.c`) — the single funnel every SREG write goes through
(`out`/`sbi`/`cbi` via `gbuc_io_write`, `sei`/`bset`/`cli` via `gbuc_sreg_flags`, `reti`'s exit, and the
flag-formula path in `gbuc_flags`) — and spent at the top of `gbuc_cpu_check_interrupts()`
(`src/cpu.c`), after the global I gate and before the table walk. It arms only on a 0→1 transition, so
the per-ALU-op SREG writes are not a brake, and it is cleared by `gbuc_ctx_reset()`.

**Why it is a hardware fact and not a quirk we invented:** the owner's instrumented `braverats` build
(5 NOPs on the `hasInvalidCard` branch of `UI::drawGameOver`, `lcg_seed(RANDOM_SEED)` inside
`new_game()`) is **deterministic and never shows the '?'** on a real DIY Gamebuino, and Simbuino4Web
never shows it either — the golden takes **no interrupts at all** (§F8), so it cannot take this vector.
Our core, with the rule off, shows it: 119 NOP visits, first at **frame 1441** (game 4), and the write
that does it is an ISR frame pushed at **SP = 0x08CA** (measured `f=1381`) inside main's *live* 147-byte
by-value `GameState` temp (0x0866..0x08F9), which main's 147-iteration `ld r0,Z+ / st X+,r0` copy then
hands to `gameState` as `_rounds[1]._cards[1] = 102`, `_rounds[2] = (161,164)`. Full audit in
`doc/simulation-flaws.md` **F18**.

Measured (host 2026-11-28, `make -j8` warning-free after `rm -rf build/obj`, and the AGENTS.md
knob rule — objects wiped before and after each flag build):

- Repro, one A press at frame 60 (`60=256 62=0`, the mask rule), 1800 frames, `--watchpc=0x1f06`:
  **knob 1 → 0 visits; knob 0 → 119 visits, first f=1441**. ISR entries landing inside the live temp
  (`--watchpc=0x167c --watchfrom=1375`): **knob 1 → 0; knob 0 → 1** (f=1381, SP=0x08CA).
- Sound-off A/B (`tests/probe_restart --ioforce=0x6F=0`, TIMSK1 cleared every frame, so the app's own
  `gb.begin()` re-arm cannot defeat it): **119 → 0** NOP visits with the rule off — the Timer1 COMPA
  (sound) vector is the payload that fills the gap; the gap itself is ours.
- `tests/cpu_test` **316 checks / 0 failures** on **both** knob values, incl. the new **stage 12**
  (SEI's write spends one check; the `__pro_restores` window replayed instruction by instruction at
  SP 0x08CC→0x085F; an SREG write that does not move I arms nothing).
- Gate: **rc=1**, 2 failures, both in board_test **stage 21** and both **named, not tuned**:
  (a) *pre-existing* — the SETTINGS_PAGE site census pins braverats at word `0x185E` and measures
  `0x171D`. It reproduces **identically at `-DGBUC_IRQ_EARLY_ENABLE=0` on the pinned corpus**
  (`GBUC_HEX_SRC="dist/Roms/Gamebuino Classic (GBUC)"`, whose braverats is the owner's instrumented
  build, md5 `c973ca9dd20a09312ea44482e6263cd6` = 1 failure), so the frozen constant belongs to the
  pre-instrumentation build; re-freezing that pinned word is the owner's call (§13 2026-11-30, corpus
  drift row).
  (b) *caused by this ruling* — the shipped-vs-erased census asserts `same_panel == 4 && moved_audio == 4`
  and now measures **panel 4/5 identical** (unchanged) with **audio moved on 3 of 5**: blocks and moumou
  audio became *insensitive* to the settings page (their deltas collapse to 0/±few cycles). Per-title
  cycles (page − erased): blocks −21, a2k +9, braverats +43, moumou +62, sndfx −5; sndfx stays the one
  title whose panel moves (its `readSettings()` sits early in the boot).
  No corpus run halted, none lost a frame: stage 5 is `halts=0` on all five titles at ~160 M cycles on
  both corpora, and `tests/cpu_test` is 316/0 on both. The frame-hash stage is the frozen §10.1 snapshot,
  which this ruling moves — **re-freezing §10.1 (and the stage-21 census constants) is the owner's call,
  per §10.1**; this commit does not touch `tests/golden/hashes.txt`.

**OD-17 — RATIFIED 2026-11-28 (host clock, `date` = Sat 2026-11-28 EET; the same dating note OD-16's row
carries — the §13 rows around it are the project's 2026-11-30 dates) (owner: "LCD gray blend option doesn't
show any difference. Gray color on
a monochrome display is simulated by fast change between black and white, and there is nothing to improve.
Remove this line from emulator options. Also remove RNG seed option, keep `random` default in code").**
The **menu is 3 options** (`gbuc_lcd_contrast_ramp`, `gbuc_logging`, `gbuc_step_batch`); the gray-blend
depth and the RNG seed mode are **defaults in the code**, seeded by `gbuc_options_set_defaults()`
(**`gbuc_opt.gray_blend = 3`**, **`gbuc_opt.rng_mode = 1` = `random`**) and **never read from the frontend
again** — `gbuc_options_read()` asks for no gray/RNG key, so a saved `minarch.cfg` that still carries
`gbuc_lcd_gray_blend=off` cannot move the machine. Same shape as OD-14/OD-15, same reason: no switch for
an axis the machine has already answered.

| Axis | Where the default lives | Shipped | The A/B |
|---|---|---|---|
| LCD gray-blend depth (§6.4) | `gbuc_opt.gray_blend` (`src/options.c`), §6.10's recorded depth | 3, **inert** — the panel composes 1-bit | none: the axis needs the §6.4 temporal blend (M2/P6) implemented before anything exists to measure |
| RNG seed mode (§6.8) | `gbuc_opt.rng_mode` (`src/options.c`) | 1 = `random` = the console's ADC-noise shape | none: `ctx->rng_seed` has no reader yet |

**Why the option showed nothing — the code fact behind the owner's eye, read out before the change.**
`grep -rn gray_blend src/` is three hits: the default in `src/options.c`, the `options:` log line in
`src/libretro.c`, and nothing else. The compose call takes only the contrast ramp
(`gbuc_board_compose(&g_board, g_fb, gbuc_options_white_level())`), so **every value of the option
composed the same 1-bit picture** — which is exactly "doesn't show any difference". The gray the owner
describes is already in the source: the library draws its 4 shades as dithered 1-bit frames and the core
renders that stream exactly (§6.4, `src/lcd.c`); the temporal blend that would consume a depth is the
unshipped M2 unit. `grep -rn rng_seed src/` is the same story — the `ctx->rng_seed` field,
its §6.11 serialization in `src/state.c`, **no reader** — so a seed option could not change a run, and
`fixed` (the old menu default) is the one value the real console never has: it seeds `random_register()`
from ADC noise (§6.8), which is why **`random` is the code default**.

What left the code with them: the two `set_opt()` rows, the `blend[]`/`seed[]` value tables and the two
`GET_VARIABLE` legs in `gbuc_options_read()`. `GBUC_NOPTS` is **3** with **3** `set_opt()` calls — counted,
per the OD-14 stale-constant finding, so no wire payload carries a `key == NULL` element in the middle.
No engine API was removed: `gray_blend` and `rng_mode` stay fields of `gbuc_options` as the named home of
the M2 blend depth and of the seed mode, marked **NOT a menu option** at `src/options.h:42-44`.

**Log-format change for device-log readers:** the line is now
`options: contrast=1 logging=1 batch=1 | code defaults: gray=3 rng=random audio=1 vol=100 dcblock=1
loader=shim pacing=off (735 stereo frames/frame)` — the two removed axes moved to the code-defaults half
(where they belong), and `rng=%d` became the constant text `rng=random`, so a device log still names the
machine in one line.

Measured (host `make -j8` warning-free after `rm -rf build/obj`, objects wiped before and after; cross via
`./build-tg5040.sh tg5040`):

- `tests/hostview build/gbuc_libretro.so tests/games/blocks.hex 5 … --core-options 2` prints the menu as
  `gbuc_lcd_contrast_ramp` / `gbuc_logging` / `gbuc_step_batch` and `core options seen: 3`.
- Inertness proof for the removed keys (the OD-15 leg, the reason no cfg cleanup is required): the same
  harness with `--opts "gbuc_logging=enabled;gbuc_lcd_gray_blend=off;gbuc_rng_seed=fixed"` prints
  `options: contrast=1 logging=1 batch=1 | code defaults: gray=3 rng=random …` — the served values for the
  dead keys change nothing.
- Gate, pinned corpus (`GBUC_HEX_SRC="dist/Roms/Gamebuino Classic (GBUC)"`, per §13's corpus-drift row):
  stage 2b **3 options registered** on v2/v1/v0, payload minarch-safe, `min 735 max 735` +
  `L!=R in 0 of 88200` unchanged, and the stage's removed-key loop now fails on `gbuc_lcd_gray_blend`
  and `gbuc_rng_seed` as well as on the five OD-14/OD-15 keys. `ihex_test` **129/0**, `cpu_test` **418/0**,
  `lcd_test` green, stage 5 **`halts=0` on all five titles**, frame-hash stage SKIPs (plan2-port P3).
- **Parity with HEAD, measured in the same tree and corpus:** `HEAD` (`f3883d9`, built in a git worktree,
  same pinned corpus, same `tests/games/101STARS.HEX`) prints `board_test: 519 checks, 1 failures` and so
  does this build, with the identical stage-21 census sentence OD-16 (b) names. **Nothing moved** — no
  frame hash, no panel byte count, no census constant — because the two removed switches were read by
  nobody. `rc=1` is that pre-existing owner's-call failure, not this ruling.
- Cross build: warning-free, §8 audit **PASS** (`NEEDED = libc.so.6 libm.so.6`, max symbol version
  GLIBC_2.17, 25 `retro_*` exports, no simavr/gbsim symbols),
  `md5sum build/cross/tg5040/gbuc_libretro.so = a6384a6443027d2894ea49ec5c6baea9`.

Consequences, said plainly: the player keeps a switch only where a measurement is open (OD-14's test, the
rule §6.10 now states), so a **gray calibration (risk R6) is a code change with a two-build device A/B**,
and the RNG seed gets a consumer only when a named unit asks for it. The §6.4 blend stays the M2/P6 unit of
`doc/plan2-port.md` §4, with its depth constant named here.

**OD-18 — RATIFIED 2026-11-28 (host clock, `date` = Sat 2026-11-28 EET) (owner: "ok, make 16 as define in code,
remove Step batch emulator option").** The step batch (§12 **OD-9 (b)**, plan2-port **D30**) becomes a **code
default of 16** and leaves the menu: `GBUC_STEP_BATCH = 16` in `src/ctx.h`, `GBUC_NOPTS = 2`
(`gbuc_lcd_contrast_ramp`, `gbuc_logging`), the `set_opt()` row, the `batch[]`/`batch_n[]` tables and the
`GET_VARIABLE` leg are gone, and `gbuc_opt.step_batch` stays as the field `gbuc_options_set_defaults()` seeds
from the constant (`src/options.h` marks it NOT a menu option) — the same shape as OD-14/OD-15/OD-17, so a stale
`minarch.cfg` "Step batch" line cannot move the machine, and `src/libretro.c`'s `apply_step_batch()` keeps
pushing it after every reset/flash load.

Why 16, in one line: the measured curve (§12 OD-9 (b), 2026-11-28, `tests/probe_batchspeed`) saturates
(×2.72 at 8, ×1.18 at 16, ×1.07 at 32, ×1.05 at 64, ≤ ×1.02 past that), and 16 is the smallest value the
measured device anchors put over §10.2's 16 M cycles/s (8 ≈ 92 % of real time, 16 ≈ 103 %, 32 ≈ 106 %,
64 = 109 %); the fidelity cost is also at its first step (per-frame RMS identical to n = 1 up to n = 8,
+3.9 % at 16 on three of five titles). Above real time tg5040 does not throttle, so more speed is gameplay
tempo, not a saving: **the rule is the smallest n whose worst case clears the gate.**

What this ruling moves, measured (host, `rm -rf build/obj`, `make -j8` warning-free):

- `core options seen: 2`, and stage 2b prints `2 options registered` on v2/v1/v0 with
  `gbuc_step_batch` added to its removed-key list (the gate is **strengthened**, not weakened).
- `ihex_test` green, `cpu_test` **418 checks / 0 failures** (stage 11's reset leg now reads the compiled 16),
  stage 5 corpus-with-keys **`halts=0` on all five titles**, stage 5's step-batch invariance
  (cycles / panel bytes / `isr=` identical) holds at 1, 16 **and** 64 on all five titles.
- `tests/board_test` **519 checks / 1 failure** — check-count parity with `HEAD`, the same pre-existing
  owner's-call row (stage 21). **Its census sentence moves**, as this ruling must: page-vs-erased at 600 frames
  is now panel **IDENTICAL on 5 of 5** (was 4 of 5: sndfx's panel no longer moves) and audio **MOVED on 5 of 5**
  (was 4), cycles −34/−25/+6/−17/+13 (was −21/+9/+1/+62/−5). The pinned 4/5-and-4/5 census was the n = 1
  machine's, so re-freezing it and the §10.1 rows is the owner's call, per §10.1 — untouched here.
- Cross build `./build-tg5040.sh tg5040`: warning-free, §8 audit **PASS** (`libc.so.6 libm.so.6`, max
  GLIBC_2.17, 25 `retro_*`).
- Device-visible shape: no menu row; the perf line keeps `batch=<n>` (`src/libretro.c`), so a
  `-DGBUC_STEP_BATCH=<n>` pakz A/B is read from the log (`doc/device_runs.md`). The measured device legs
  remain: 16's own `cycles/s` run, and 8/32 as the knob sides.

Consequences, said plainly: the menu answers only two questions the player can answer (contrast, logging);
the batch is the machine's decision, made from the measurement written at OD-9 (b). The shipped default is
**no longer the licence source's per-instruction loop** — that loop remains the `-DGBUC_STEP_BATCH=1` side,
named in `src/cpu.c`, and `THIRD-PARTY.md` §6 D30 records the divergence.


**OD-19 — RATIFIED 2026-11-28 (host clock, `date` = Sat 2026-11-28 EET) (owner: "leave braverats.ino.hex and
moumou.ino.hex in Roms output, rename to BRAVERAT.HEX and MOUMOU.HEX"; "yes, max 8+3 filename (DOS)").** The
shipped **sample set is two titles**, staged under **8+3 (DOS) names**: `BRAVERAT.HEX` from
`tests/games/braverats.ino.hex` and `MOUMOU.HEX` from `tests/games/moumou.ino.hex`, copied byte-for-byte
(md5 `e984eacd…` / `5754c87c…`, same as the sources). `blocks.hex`, `a2k.hex`, `sndfx.ino.hex` are **not shipped**.

What this does **not** change: the **gate corpus** (§10.1/§10.4) stays 5 titles + 101STARS, so **sample set ≠ corpus**
from now on — §7's old sentence "sample set = the corpus" is dead text, and README's `a2k.hex` rebuild caveat leaves
with the title (the pre-R2 wiring fact stays here, §10.4). 8+3 is why the rename exists: `braverats.ino` is 13 chars
and `moumou.ino` 10, over the 8-char base the owner states as the device's filename limit. The core is name-agnostic
(§6.1 loads whatever path it is given); the only in-core consequence is the save name, `Saves/GBUC/<rom basename>.eeprom`
(§6.6, `src/eeprom.c:445` drops the last extension): the two titles now write `BRAVERAT.eeprom` / `MOUMOU.eeprom`, so an
existing `braverats.ino.eeprom` from an older pak is **not** picked up. Not measured on device.

**Amended 2026-11-29 (§6.6, §13):** the save extension is now **`.SAV`**, the legacy wiki's name for the
loader's per-game EEPROM dump, so the shipped pair writes **`BRAVERAT.SAV` / `MOUMOU.SAV`** — 8+3, matching
the ROM names above. The non-pickup consequence of a rename is unchanged: `BRAVERAT.eeprom` / `MOUMOU.eeprom`
files from an older pak are not read (measured on host, §6.6).

**Amended 2026-11-29 (§13, owner: "two sample games are written by me … they weren't shared anywhere except
GitHub"): the two shipped samples are the core author's own games.** `braverats.ino.hex` and
`moumou.ino.hex` — i.e. `BRAVERAT.HEX` / `MOUMOU.HEX` — are written by **Andrii Ivushkin**, who is also
`LICENSE`'s copyright holder (§12 **OD-20**). They are in the pak **by their author**, they were published
**on GitHub only** (never on gamebuino.com), so the site's shared-creation terms
([legal notice](https://shop.gamebuino.com/en/content/2-legal-notice), Art. 9: credit, licence link, mark
modifications, share-alike, no suggested endorsement) attach to nothing here, and no third-party licence is
involved. The remaining gate titles (`blocks.hex`, `a2k.hex`, `sndfx.ino.hex`) stay third-party and stay
**unshipped**. Recorded in `THIRD-PARTY.md` §4a; the brand side of the same statement is §7.

`make-pakz.sh` carries the ship list as `<source>:<shipped name>` pairs and gained a **Roms whitelist** mirroring the
pak-file rule (§7 hygiene): every file in the staging dir not on the ship list is deleted before packing, so a
previously staged sample cannot ride along in later `.pakz` files. Verified: staging `a2k.hex` + `blocks.hex` by hand
and re-running prints `removing non-contract rom` for exactly those two, and the archive holds 9 entries
(`BRAVERAT.HEX`, `MOUMOU.HEX`, the 4 pak files, dirs). `.gitignore` gains `dist/Roms/**/*.HEX` — the 8+3 names are
uppercase, so the old case-sensitive pattern would have made third-party binaries committable (§10.4).

Device consequence, said plainly: NextUI **merges** the unzipped `.pakz` onto the SD root and never deletes, so an
upgrade from a 5-sample pak leaves `blocks.hex`, `a2k.hex`, `sndfx.ino.hex`, `braverats.ino.hex`, `moumou.ino.hex`
in `Roms/Gamebuino Classic (GBUC)/` next to the new names (two games, two save names each). README tells the user to
delete the old files; the uninstall list already deletes the whole `Roms` dir.

**OD-20 — RATIFIED 2026-11-29 (host clock, `date` = Sun 2026-11-29 EET) (owner: "can I use my name instead of
Gamebuino Classic libretro contributors" → "name is Andrii Ivushkin, keep the scope marker").** The core's own
MIT copyright line names its **author**: `LICENSE` is now `Copyright (c) 2026 Andrii Ivushkin (gbuc_libretro.so)`
and the 62 per-file headers read `MIT — Gamebuino Classic (GBUC) libretro core, Copyright (c) 2026 Andrii Ivushkin.`
(26 `src/`, 18 `tests/`, 2 `tools/`, `Makefile`, `build-tg5040.sh`, `make-pakz.sh`, `publish.sh`).
`NOTICE` gains a **Core copyright** block; `THIRD-PARTY.md` §1 gains a **Core copyright** row; README's Licence row
names the holder.

Why this is licence-neutral, stated so nobody re-litigates it: MIT's condition runs **backwards** — the obligation
is to keep the *upstream* notice in copies of the derived work, and every upstream notice is untouched:
`LICENSE.TXT` (verbatim, `(c) 2014-2015 Mark Feldman`, sha256 `caab91ab…` pinned in `THIRD-PARTY.md`), `NOTICE`,
`THIRD-PARTY.md`, and the per-file upstream citations (`src/cpu.c` AtmelProcessor/OpCode, `src/spi.h` SPI.cs,
`src/eeprom.h` EEPROM.cs, …). **OD-1 Option A (MIT→MIT, no GPL in the build) is unchanged.** "contributors" was a
fiction here: `git log --format='%an <%ae>'` is one human (185 + 2 spellings of one address), so naming the author
is the accurate form. Two caveats written with the decision: (a) if this work were made in the scope of employment
the holder is the employer, not the author — the owner states sole personal authorship; (b) a future outside
contribution gives that contributor copyright on their part, at which point the single-name line needs the
owner's call (MIT carries no contributor licence). `doc/plan.md:176`'s "Simbuino contributors" is **upstream's**
name and stays; `doc/journal/2026-11.md` keeps the old spelling as frozen history. `publish.sh` copies `LICENSE`
verbatim into the publishing repo (its `pak.json author` already comes from `git config user.name`), so the name
propagates to the Pak Store source tree with no script change.

**OD-21 — RATIFIED 2026-11-29 (host clock, `date` = Sun 2026-11-29 EET) (owner: "now update name in
~/prj/nextui/nextui-gbuc-pak/" + "I changed version to 1.0.0").** The **published version is `1.0.0`**, and the
chain is single-sourced: `src/libretro.c:54 GBUC_CORE_VERSION` `0.1.0-m1` → **`1.0.0`**. Everything else follows
that string by measurement, not by editing: `publish.sh` gate 1 reads it out of `src/libretro.c`, checks the store's
SemVer regex, and requires the string to be **present in the cross `.so`**; `pak.json`'s `version`, the git tag, the
release asset name (`GBUC.pakz` = `release_filename`) and the changelog key are all generated from it
(`publish.sh:125-140`, `:343`), and its `author` comes from `git config user.name` (`publish.sh:212` →
`"Andrii Ivushkin"`). The epilogue commands the owner quoted (`git push origin <version>` +
`gh release create <version> GBUC.pakz GBUC.pakz.sha256`, publish.sh:369-372) are **not hard-coded** — they print
`$VERSION`/`$NAME`, so the `0.1.0-m1` text was the old core string, and no script line needed changing for the bump.
`0.1.0-m1` stays in the frozen records (`doc/journal/2026-11.md`, the device logs, §13's 2026-11-28 row) and in
`doc/publishing.md`'s live version row, which names `1.0.0` now. Consequences said plainly: the `1.0.0` tag names
the first **published** release (not M0/M1 completion), the `.so` banner/`retro_get_system_info`/log line all read
`1.0.0` (the §9 M0 device checklist item "`gbuc_libretro 0.1.0-m1`" is history), and the pak repo's hand-edited
`pak.json` is **regenerated** by `publish.sh` — a manual version edit there is not a source of truth and is
overwritten by the next stage. OD-20 (the author's name in the licence set) rides into the publishing repo in the
same stage.

**OD-22 — RATIFIED 2026-11-29 (host clock, `date` = Sun 2026-11-29 EET) (owner: "I want README.md in publishing branch
be independed from the current one" → "Make the publishing repo's README.md owned by the publishing repo
(hand-maintained)").** The publishing repo's `README.md` is **owned by that repo** and is no longer generated on
every stage. `publish.sh` gains **gate 6**: it *validates* the publishing repo's `README.md` and refuses on drift;
it **never overwrites** it. Bootstrap/refresh is explicit — `./publish.sh --seed-readme` runs the generator once
(= the old behaviour, from the core README's `BEGIN/END INSTALL` section, now writing an `OWNED BY THIS REPOSITORY`
marker at the top), and from then on the file is hand-maintained in `nextui-gbuc-pak`.

Why it was generated before, and why that is now the wrong rule: generation existed to kill **dead citations**
(a slim publishing tree cannot cite `plan.md §N` without saying where `plan.md` lives) and to keep the install text
identical to the `README.txt` inside the pak. Both are satisfiable by *checks* on a hand-owned file; generation
made the storefront README a build artifact of the engineering README, so a storefront rewrite (the text users read in
the Pak Store) required a core-repo edit and a re-stage.

Gate 6 refuses on: no `[latest release](<repo_url>/releases/latest)` link; the archive name != `release_filename`,
or `<name>.sha256` unmentioned; a Licence row that does not name the holder **`LICENSE` names** (the holder string is
read out of `LICENSE`, so README and licence set cannot disagree), or missing `Simbuino` / `NOTICE` /
`THIRD-PARTY.md`; incomplete v1 caveats (`v1 caveats`, `SD card emulation`, `tg5050`, case-insensitive); no `plan.md`
citation note / no pointer to the source repository; a footer whose version != the version being published
(= version == tag == asset == footer); and a `README.md` that is not tracked in the publishing repo's git.
A footer naming a stale `core commit` is a **WARN**, not a refusal — the artifact gates already prove the artifact.

Measured 2026-11-29 (five refusals + one warning + one accept, all on a copy at `--pakrepo /tmp/pak-test`):
footer `0.9.9` → REFUSE "the footer says '0.9.9', this run publishes '1.0.0'"; caveats heading removed → REFUSE;
holder deleted from the Licence row → REFUSE; source-repo URL replaced by prose → REFUSE; `git rm --cached README.md`
→ REFUSE "not tracked"; `core commit deadbee` → **WARN** + the run continues; the real repo → `validated as the
publishing repo's own file: holder 'Andrii Ivushkin', caveats, licence set, footer 1.0.0`, `--dry-run` all gates pass.
Found and fixed on the way: `publish.sh`'s **documented space-form flags** (`--pakrepo PATH`, `--changes "text"`,
`--version V`, `--name N`) were dead — the argument loop's `*)` catch-all rejected the value before the second loop
could consume it (`publish: unknown argument '/tmp/pak-test'`); the loop now takes a value after those four flags,
with `prev` initialised (`set -u` had made it `prev: parameter not set`).

**Amended 2026-11-29 (owner: "do we need this line? Looks excessive" → "Drop the whole footer line"): gate 6 has
no footer leg.** The generated footer `Published version: … · core commit … · archive ….sha256` is gone from the
seed generator and its checks from gate 6. Why it is safe to drop: the version is already the
`pak.json == tag == release_filename` chain (gate 1 + the store's daily `verify_releases`), the archive name and its
`.sha256` are required by leg 1 in the download paragraph, and `core commit <sha>` cites a repository a reader may
not be able to open (the source repo may stay private — §13 2026-11-29). What is **lost**, said plainly: a
hand-owned README naming a stale version is no longer caught by our gate. Measured: a README reading
`Published version: 0.0.1 · core commit deadbee` now passes gate 6, while removing the download link still
REFUSEs; the real repo's README (footer deleted) validates with no WARN.

**OD-23 — RATIFIED 2026-11-29 (host clock, `date` = Sun 2026-11-29 EET) (owner: "let's add a disclaimer into
README about AI usage", with the ChatGPT export `/tmp/ChatGPT-Announcing AI Usage-20261129-0843.md` as the
reference material).** GBUC **discloses its development model in the README**: a section
`## AI-assisted development`, placed **inside `<!-- BEGIN INSTALL -->` … `<!-- END INSTALL -->`** so it travels
with the text that is published — `make-pakz.sh` extracts the same block into the pak's on-device `README.txt`,
and `publish.sh --seed-readme` feeds it into the storefront README.

The wording is the *factual, non-headlining* shape the owner's reference material recommends (OpenSSF *Securing
Open Source in the Age of AI*; GitHub *best practices for repositories* — repo-level disclosure in the README, not
per-file): **"developed primarily with AI coding agents, under human direction and review"** — i.e. *AI-developed,
human-directed*, with the author's part spelled out (behaviour and hardware facts, architecture, the numbered
decisions of §12, toolchain, gates, **device testing**, reproduction/diagnosis, acceptance), the agents' part
spelled out (implementation, refactoring, debugging and documentation drafts), the verification rule (no agent
output is authoritative: the gate + real hardware), the responsibility statement (the author is the maintainer and
the liable party; contributors stay responsible for what they submit), and the explicit refusal to enumerate models,
tools and prompt counts. Deliberately absent: "vibe-coded", percentage-of-AI claims, and tool marketing.

Why inside the INSTALL block and not at the top of the core README: that block is the **published surface**
(device README.txt + storefront README via the seed); an AI disclosure that lives only in a repo nobody can open
(the core repo may stay private — §13 2026-11-29) discloses nothing.

**OD-24 — OPEN 2026-11-29: `CONTRIBUTING.md` / a PR-level AI policy.** The reference material separates
*AI-assisted development* (what OD-23 discloses) from *AI-generated contributions* (what a project accepts from
others); GBUC has no `CONTRIBUTING.md` and accepts no PRs yet (§8 "Pull requests: not accepted in this private
phase"), so the disclosure sentence in the README is all there is for now. Add a `CONTRIBUTING.md` policy when
the repo opens for contributions.

**OD-25 — RATIFIED 2026-12-05 (owner: “One SPI bus, now two subscribers - make changes to support both lcd and sd card”): the CE axis is a per-device chip-select gate, and the shipped machine gates.**
plan2-port **D5** ratified "CE is a record, not a gate" (2026-11-24) in a machine with **one** SPI
subscriber; plan2-port **D8** pinned it in `tests/lcd_test` (lines 118/121/328/1061). P4b put a second
subscriber on the same bus (`src/board.c` subscribes `gbuc_sd_mosi()`, the shape `SdDevice.cs:227`
attaches). A card session therefore runs while the panel's CE is high, and the PCD8544 datasheet
behaviour is that a high CE makes the chip ignore MOSI: measured on the P4b app (`sd_read_test.hex`,
120 frames), the record-only shape feeds the card's stream to the panel decoder
(`ce_high=2156`, `cmd=2928` vs `cmd=772`, 0x21 = Power Down among them) and the panel's final frame
moves; the gated shape leaves the panel clean. `src/lcd.h` carries `GBUC_LCD_CE_GATE` for the axis
(**1 = gate**, the chip's behaviour, the shipped default of the P4b build; **0 = D5's record-only
shape**). Both settings are corpus-inert (all 10 §10.1 rows MATCH; `ce_high = 0` on all five titles,
§6.7). It was RED on the four D8 assertions plus the three SPI subscriber-count assertions
(373/431/433) for the day it took to measure both sides; it is green now (the record of the change is
the §13 entry of the same date, and the four assertions are the axis, not one side of it).
**Ratified as (a): each device gates itself on its own chip select - the panel on CE/PC1
(`GBUC_LCD_CE_GATE = 1`, the PCD8544's datasheet behaviour), the card on CS/PB2 (`src/sd.c:cs_active`,
`GBUC_SD_CS_DDR = 1`).** D5's record-only shape is not deleted: it is `-DGBUC_LCD_CE_GATE=0`, and the
axis is now asserted **on both knobs** - `tests/lcd_test` (the four D8 sites + the fan-out width) and
`tests/sd_test` leg 14 (the coexistence leg on a real board) - so the gate is measurable inside the
gate, not only in a probe. The three subscriber-count assertions moved to 3 because `src/board.c`
registers the card next to the panel (`SdDevice.cs:34`'s `spi.OnReceivedByte +=`): the fan-out the
machine always had, one device wider. Measured on the app after the decoder fix, what the gate
changes is **what the panel decodes**, not whether the card works: `cmd=772 ignored=2156`,
`fbhash A3CDC0C97AB0235F` (gate 1) vs `cmd=2928 ignored=32`, `fbhash 7A60BBC3FED2DD8B` (gate 0),
with `cmd0=1 cmd8=1 cmd55=1 acmd41=1 cmd17=4` on both. Gate `rc=0`: ihex 129/0, cpu 418/0, board
519/0, lcd_test all pass, sd_test 72/0, all 10 §10.1 rows match. **Unmodelled and named:** MISO
contention when both chip selects are active (two drivers on one wire) - `tests/sd_test` leg 14(d)
pins the deterministic part (both devices consume the same byte) and names the rest.


**OD-26 — RATIFIED 2026-12-05 (owner, on the question "Write code in bios/? Or intercept the call and
manipulate memory?": “I want to avoid distributing and using bootloader image”, then “full path”): the boot
section is answered by our own code, and the SPM is modelled underneath it.**
§F20 is the measurement that asked for it: `COMMUNIT.HEX` reaches the erased jump slot at word `0x3FFD`
(the bootloader's `write_flash_page`) and freezes there; answering it with `ret` (OD-10) un-freezes the
game and leaves the downloaded song out of flash, i.e. silent audio. Three shapes were on the table —
extend the shim with a `ret`, ship a bootloader image, intercept the call by PC in C. The image is out
(owner's constraint, and it keeps the licence baseline OD-1 Option A clean); the PC tripwire is out
("invent" in the fidelity order, and a magic PC is not a machine). What ships: our own MIT routine
`bios/gbuc_boot_shim.S` → `bios/gen-boot-shim.sh` → `src/boot_shim_bytes.h`, installed by
`gbuc_board_loader_shim()` **into erased cells only** (an image with its own boot section keeps its own
code), entry = `rjmp` at word `0x3FFD`, behind `GBUC_BOOT_SHIM = 1`; `GBUC_BOOT_SHIM = 0` is the OD-10
measuring stick (the `ret`), gated by `tests/spm_test`. Under it, `src/cpu.c` with `GBUC_SPM_MODEL = 1`
implements the data sheet: SPMCSR `0x01` load / `0x03` erase / `0x05` write / `0x11` CT; page erase,
64-word page-buffer load and commit into a **mutable `flash[]`**; the 4-cycle self-timeout window armed by
the SPMCSR write and spent by the cycles the instruction charged; the "Internal Write Time 4.6 ms"
(`GBUC_SPM_PAGE_CYCLES = 73600`) as CPU **standby** in `GBUC_SPM_SLICE = 4` slices — timers live, no
instruction executed, no vector taken; privilege = **boot-section PC**, with `SPMCSR.SELFPRMEN` recorded
**unenforced** (measured: the corpus routine erases with `0x03` and commits with `0x05`, so requiring the
bit would refuse the shape the applications call); the SPMEE/EEPROM-busy refusal; the lock byte recorded,
fuse writes counted and not applied (chip configuration is not machine state).
**Measured** (`tests/probe_restart ~/Arduino/hex/COMMUNIT.HEX 120 60=256 62=0 --sdimg=Saves/GBUC/SDCARD.IMG`):
`exec=536 load=512 erase=8 page=8 fuse=8 stall=1 766 400 cy`, `priv=0 ee=0 noen=0 win=512`, `halted=0`,
`lit=523`, panel `frames=48`, `audio w=1017` (7 with nothing written), `s=0`. The 8 pages are the
legitimate rate (the 8 `loadSong` calls, all in frame 4), so the honest cost is 8 × 3 × 4.6 ms = **8.3 %**
of the 120-frame budget — §F20's "106 % of budget" counted page-buffer loads as calls. Gate
`./tests/run-tests.sh rc=0`, 63 `ok` (new stage 3f), all §10.1 hashes match; cross build + `tools/audit-so.sh`
AUDIT PASS. **Open in this OD:** samples stay 0 with the page written (the song-page semantics at
`0x7380`); `GBUC_STATE_FLASH` stays 0, so a save state does not carry `flash[]` and a restore loses the
written song page — the owner's ruling is needed before P5 can call flash part of the state.


- 2026-12-05 (host, plan.md §12 **OD-26 RATIFIED**, owner: "full path" + "I want to avoid distributing
  and using bootloader image"): **the boot section is ours, the SPM is modelled, and COMMUNIT writes its
  song pages on the host.** *Code*: `bios/gbuc_boot_shim.S` (+ `bios/gen-boot-shim.sh`, generated
  `src/boot_shim_bytes.h`, 48 words at word `0x3E80`, entry `rjmp` at word `0x3FFD`), installed by
  `gbuc_board_loader_shim()` behind `GBUC_BOOT_SHIM = 1` into erased cells only, so `GBUC_BOOT_SHIM = 0`
  is the OD-10 measuring stick; `src/cpu.c`'s SPM handler (`GBUC_SPM_MODEL = 1`, modes 0x01/0x03/0x05/0x11,
  `flash[]` mutable, the 4-cycle window, the 4.6 ms standby in 4-cycle slices with the timers live, the
  boot-section PC privilege with `SELFPRMEN` recorded unenforced, the SPMEE/EEPROM-busy refusal, the lock
  byte); `src/ctx.{h,c}` carry the state and the counters; `src/diag.c` adds the census row
  `spm e= l= w= f= priv= ee= noen= win= stall=` to the perf line (device-visible, **no new menu option**:
  nothing on this axis is left open by the measurements, so it is a code default, per OD-14).
  *Test*: `tests/spm_test.c` = stage 3f of `tests/run-tests.sh` (pair/pointer shapes → the installed
  section word for word → the whole call → the standby → the lock leg → the refusals).
  *Measured*: `COMMUNIT.HEX` with the card in the slot, 120 frames, `60=256`: `erase=8 page=8 fuse=8
  load=512 exec=536 stall=1 766 400 cy`, `halted=0`, `lit=523`, panel `frames=48`, `audio w=1017`, `s=0`;
  with **no** card the routine is never reached (`exec=0` on both shim sides, byte-identical lines) — the
  card wait comes first, the flash call second. *Cost fact, which retires §F20's timing objection*: 8 pages
  × 3 ops × 4.6 ms = 1 766 400 cycles = **8.3 %** of the 120-frame budget; the addendum's 106 % counted
  the 64 page-buffer loads as if each were a call. *Two toolchain traps, both silent, both now comments in
  the source*: binutils 2.45.50 emits `push`/`pop`/`bst`/`bld` as the AVRdx 1-word short forms (avr5 needs
  two words — the missing address word made the engine run `cli` as PUSH's payload, so PUSH/POP are
  hand-encoded as `.word 0x920F/.word 0x0000` pairs); and the CT (fuse/lock) op is not a page op — routing
  it through the page-index math put the write outside `flash[]` where a silent range guard ate it.
  *Gate*: `rc=0`, 63 `ok` (was 62), all §10.1 hashes match; cross build `AUDIT PASS`.
  *Open*: samples stay 0 with the page written (the song-page semantics at `0x7380`); `GBUC_STATE_FLASH`
  stays 0, so a restore loses the written song page — the owner's ruling is needed before P5.

- 2026-12-05 (host, plan.md §12 **OD-25 RATIFIED**, owner: "One SPI bus, now two subscribers —
  make changes to support both lcd and sd card"): **the coexistence ruling is the machine** — each
  device gates itself on its own chip select, and the axis is asserted on **both** knobs.
  *Code*: `src/lcd.c`'s gate is unchanged from the P4b leg (it was written there, unratified);
  `src/lcd.h`'s knob comment is rewritten with the honest numbers; `GBUC_LCD_CE_GATE = 1` is the
  shipped default and `src/sd.c`'s CS gate (`cs_active`, `GBUC_SD_CS_DDR = 1`) is its mirror;
  `src/board.c` keeps panel + card on one SPDR subscriber list (the fan-out, `spi.c` = `SPI.cs`).
  *`tests/lcd_test`*: the five sites that pinned D5's record-only shape (118/121/328/1061 = the CE
  axis, 373/431/433 = the fan-out width) now assert the axis, not one side of it:
  `extended == GBUC_LCD_CE_GATE ? 0 : 1`; `bytes_ce_high` counted on both knobs;
  `bytes_ignored == gate ? 1 : 0`; the subscriber list is panel + card + sink = 3, and a new
  assertion pins that the **same 0x21 is a command the moment CE goes low** — the gate is the
  line, not the byte. **Both knobs pass**: `-DGBUC_LCD_CE_GATE=0` runs the suite green (wiped
  `build/obj`, the AGENTS.md knob rule); on the shipped knob the upstream `LcdDevice.cs` comparison
  leg reads as upstream parity, on the knob as the D8 divergence.
  *`tests/sd_test` leg 14* is the new proof, on a **real `gbuc_board`** — board.c's subscriber
  list, `gbuc_io_write(SPDR)` in, `gbuc_io_read(SPDR)` out, the control lines driven through
  PORTC/PORTB/DDRB like the library drives them, 22 assertions: (a) a panel session (CE low, PB2
  high) moves panel `bytes_cmd` +3, `bytes_data` +2 and page RAM, moves **no** card counter,
  `cs_gate` +5, and `SPDR` reads keep answering 0xFF — the card never drives MISO when deselected;
  (b) a card session (CE high, PB2 low) decodes CMD0 + CMD17, streams the 0x00 + 0xFE token pair and
  image block 1 byte for byte, drains its 516-byte queue, and moves **no** panel command/data byte
  — all 19 clocks recorded `ce_high` and dropped `bytes_ignored` on the shipped knob; on `=0` the
  leg asserts the drowning instead (`bytes_cmd` moves; the drops there are the D/C rule OD-13 —
  11 of 19 decoded, 8 dropped — recorded so nobody reads `bytes_ignored` as "CE dropped it" on
  that knob); (c) after the card session the panel answers again and the byte it draws lands at the
  cursor in page RAM; (d) the collision case (PB2 low **and** CE low) is pinned as what it is —
  both devices decode the same 6 bytes, and **MISO contention is UNMODELLED** (two drivers, one wire).
  Measured on the way, and worth keeping: the first run of this leg "deselected" the card by
  **asserting** it (a CS polarity trap), which reads exactly like a dead card — the key-mask
  rule's shape (AGENTS.md); the helper is now `b_cs_sel(selected)` for that reason.
  *The honest number for the CE axis on the app*: the P4b record's "panel drowned by card traffic,
  `lit=0`, `data=504`" sentence was the **CMD55/CMD58 decoder bug**, not the CE axis, and is
  corrected in `src/lcd.h` and `doc/sdcard.md` §4. With the fixed decoder, `sd_read_test.hex` 120
  frames, card in slot: gate 1 → `cmd=772 ignored=2156 fbhash A3CDC0C97AB0235F`; gate 0 →
  `cmd=2928 ignored=32 fbhash 7A60BBC3FED2DD8B`; the card answers `cmd0=1 cmd8=1 cmd55=1 acmd41=1
  cmd17=4` on **both**, so the gate decides what the panel decodes, not whether the card works.
  *Gate*: `./tests/run-tests.sh` **rc=0** — ihex 129/0, cpu 418/0, board 519/0, lcd_test all pass,
  sd_test 72/0, all golden hashes match (both machines), step-batch invariance on all five titles.

- 2026-12-05 (device, tg5040, plan2-port §4 **P4b device leg 1 LANDED**, owner ran it and reported
  "steps 1-3 all work"): **the read-only card works on the device, driven by a real SdFat v1 driver.**
  Payload named for the record: `out/nextui.gbuc.tg5040.pakz` (inner `.so` md5
  `66d0ef230644f431de28f3c94687a7ca`, §8 audit PASS), `Roms/Gamebuino Classic (GBUC)/SDTEST.HEX`
  (= `~/prj/nextui/sd_read_test/bin/sd_read_test.hex`, renamed to the 8+3 the device needs, §12 OD-19)
  and `Saves/GBUC/SDCARD.IMG` (`tools/mksdimg.sh`, 8 MiB FAT16).
  (1) `Emulator → Options` shows **3** rows with `SD Card (Read-Only)` preselected **On** → the v2
  wire format and `GBUC_NOPTS = 3` exist on hardware, the same count `tests/run-tests.sh` stage 2b
  registers. (2) On + logging on: the app prints its SD **OK** line and the text read from
  `HELLO.TXT` → for the first time on hardware the whole path is confirmed: the core's derived path
  `/mnt/SDCARD/Saves/GBUC/SDCARD.IMG` (from `GET_SAVEGAME_DIRECTORY`, the §6.6 directory the `.SAV`
  files already proved), PB2 CS seen active, CMD0/CMD8/CMD55/ACMD41/CMD58 answered, CMD17 blocks
  served, and **a real SdFat v1 driver on a real ATmega328 image accepting our answer bytes** — the
  claim the host could only reach through the panel hash `A3CDC0C97AB0235F`. (3) Row flipped to
  **Off** in the same session, no rebuild, game restarted → the app's **FAIL** line: the menu row is
  a live switch (the §12 OD-14 rule's device-visible A/B) and `enabled = 0` is §6.7's shipped answer
  (no command answered, `off=` climbing, MISO idle 0xFF so the driver's poll loop terminates).
  **Recorded as a report, not as a log**: no raw `.txt` came back, so no device `perf:` /
  `cs_sessions=` / `cmd=` number exists for these legs and none is claimed here (`doc/sdcard.md` §5a,
  `doc/device_runs.md`). **Device leg 2 is NOT run**: moumou + braverats 30-60 s with the card in the
  slot, logging off — expect `sd cs=… active=no`, `stalls=0 halted=0`, ≥ 16 M cycles/s at
  `GBUC_STEP_BATCH = 16`; that is the leg that puts the card's presence into the shipped-title numbers.
  Release side, measured the same day: `./publish.sh --dry-run` **REFUSES** —
  `out/nextui.gbuc.all.pakz is older than build/cross/tg5040/gbuc_libretro.so` — so publishing needs
  `make cross_all && ./make-pakz.sh cross_all` first (§7/§8). P4c (writes) and P5 (the LOADER's
  `.SAV` path) stay closed.

- 2026-12-05 (host, tooling, owner: "extend tools/mksdimg.sh to accept --import <folder>",
  "add --output param with resulting image filename", "don't use free param IMAGE or IMG"):
  **`tools/mksdimg.sh` is flag-only now** — the image is `--output PATH`, never a positional, and a
  stray positional is refused. Modes: `--files`, `--add` (existing image only, refuses if missing),
  `--import FOLDER` (+ `--overwrite`), `--ls`, `--cat NAME`, `--fill NAME=TEXT`, `--new`.
  *The protective rule, learned by breaking it*: an image is created only when it does not exist and
  only `--new` rebuilds one — the first `--import` inherited the create mode and reformatted the card
  on every import, which is why its `skip (exists)` leg had nothing to skip (measured: the card had
  just been wiped; the same family as the AGENTS.md object-tree rules, "the measurement ran on the
  wrong machine").
  *`--import` measures its three failure modes BEFORE writing* (plan.md §9's report-never-crash
  shape): 8+3 collisions (two host files mapping to one card name, e.g. `LONGNAME-AAA.TXT` and
  `LONGNAME-BBB.TXT` → both `LONGNAME.TXT`) refuse with the pair named; root slots (512, from
  `minfo`); space (mdir's own `bytes free`, each file rounded **up to a cluster** = 1024 B —
  measured refusal: `1 files need 9437184 bytes (cluster-rounded), the card has 8337408 free`).
  A card file that exists is skipped, never clobbered, because the core never writes the card and
  neither does the tool by default.
  *Proof chain, host to guest*: `--import` 3 files → `mdir` shows the 8+3 names; `--cat NOTES.TXT`
  is md5-equal to the host file (`3654eeb6…`); `./tests/sd_test /tmp/imp.img` → **72/0** with the
  imported image in the slot (leg 13 compares the model's block 0 against the host file at the same
  offset); and the content reaches the guest's screen with nothing else moving — `--import` of a
  `HELLO.TXT` containing `IMPORTED123` and `--fill HELLO.TXT=IMPORTED123` on two independent images
  give the **same** panel hash `16DE55952D8A2219` at frame 120 (`sd_read_test` prints the file),
  `CHANGED456` gives `2877337125E10F60`, the date-stamped seed `154AFDA7D776D760`.
  Gate re-run after the tool rewrite: `./tests/run-tests.sh` rc=0 (129/418/519, lcd all, sd 72,
  golden match both machines).

**OD-27 — RATIFIED 2026-12-06 (owner: “let's ditch COMMUNIT support, it's unfinished and laggy, sound is
monotonic with the latest changes. Revert changes in volume”): COMMUNIT.HEX is out of scope, and the
settings page's volume pair stays 1/1.**

*The axis.* The page's volume pair (offsets 29/30) is the one field whose “maximum” depends on which
library a title was built against: the 2015 corpus library scales amplitude **linearly** by
`globalVolume` (`libraries/Gamebuino/Sound.cpp:437`, `VOLUME_GLOBAL_MAX 1`), the 2016 board-manager
library uses it as a **bit shift** (`Gamebuino-Classic/utility/Sound.cpp:437`:
`(out*chanVol*stepVol) << globalVolume) / 128`, `VOLUME_GLOBAL_MAX 7`). Page 1/1 is therefore the corpus
ceiling (duty 252) and 1/64 scale for a 2016-era title — COMMUNIT's measured −48 dBFS on tg5040. §F21
is the measurement, §F21a the 79-ROM census of the cure: **7/7 costs 52 titles 1.3 dB (duty ceiling
252 → 228) and 7 more up to 2.5 dB, and gains 16 titles +6…+23 dB; median ×0.862.**

*The ruling.* GBUC ships the corpus machine, so the shipped value stays **1/1** (`src/settings.c`
`GBUC_SET_OFF_VOL_MAX`/`VOL_DEF`), the page equals the compiled fallbacks again, and `tests/board_test`
`:3786`/`:3972` (which assert exactly that) are green: gate `./tests/run-tests.sh` rc=0, 63 `ok`,
board 519/0, lcd all, sd 72/0, spm PASS, golden hashes match on both machines. No menu row was added:
the axis has no consumer in the shipped title set (plan.md §12 OD-14: an axis with no consumer gets no
knob), so the menu stays at the two rows OD-17/OD-18 counted.

*The scope line.* COMMUNIT.HEX is **not a target**: not a gate title, not in the pak payload
(`make-pakz.sh:41` ships `BRAVERAT.HEX`/`MOUMOU.HEX` only), and its `write_flash_page` line (§F20) stays
recorded as measured fact. “Monotonic” is the title's own design, not a core defect: it has one sound
feature (`loadSong(0)` once in `setup()` → `playTrack(0)`/`playTrack(1)` looping one self-programmed
1024-byte page; §F21), and its lag is its own 672 k cycles per drawn frame against a 20 fps target.
What is kept from the investigation because it measures and costs nothing: the `key:` line's
`song@0x7380` digest and SPM census, and the probe legs `--sdimg=`/`--setpage=`/`--setvol=`
(`tests/probe_audio.c`) that produced §F21a. Reopen triggers, named so this is not re-litigated: a
2016-era title enters the gate/pak set, a per-ROM discriminator is built (the page layout is identical
in both generations — `OFFSET_VOLUME_MAX 29` in both `settings.c` — so it must come from the code, i.e.
the shift-vs-multiply in the ISR's amplitude stage), or the owner asks for a volume knob.

**OD-28 — RATIFIED 2026-12-06 (owner: “T1”): the TWI master is modelled with NO subscribers; an
ADXL345 device model is NOT built.**

*The axis.* `B-RALLY.HEX` is the first corpus title with a `Wire` leg, and it pinned: after the A press
the machine ran at full speed with the PC stuck on word `0x0A53` (byte `0x14A6`,
`lds r24,0x0544` — the Wire library's status byte) and the panel frozen. The core had **no TWI model at
all**: `src/ctx.h` named `TWBR`/`TWSR`/`TWAR`/`TWDR`/`TWAMR` and no `TWCR`, and the dispatcher had no
TWI row, so `TWINT` was never raised and `TWSTA`/`TWSTO` never cleared. §F22 is the ledger row.

*What the compiled game owes the master* (read out of `B-RALLY.HEX`, not recalled): the ISR is at vector
word `0x30` (word `0x60` holds `jmp 0x540E`) and switches on `lds r24,0x00B9; andi 0xF8` = `TW_STATUS`
over `0x00/0x08/0x10/0x18/0x20/0x28/0x30/0x38/0x40/0x48/0x50/0x58/0x60/0x68/0x70/0x78/0x88/0x98`;
byte `0x1490` polls **TWCR bit 3 (TWSTO) clearing**, byte `0x34C8` polls **TWCR bit 4 (TWSTA)
clearing**, and only then does byte `0x34D0` write the Wire status byte Idle — the loop's own escape.
The timeout dword at `0x0546..0x0549` has **no writer** (8 reads, 0 stores), so it is 0 = “no timeout”:
the loop waits for a state only a TWI interrupt advances.

*The ruling.* Model the master, **no subscribers on the bus** — which is what a real ATmega328P does
with nothing on SDA/SCL, and the reading the game is designed for (`adxl345.ino:4-7`: “use the
accelerometer *if available*”):

- Table 20-7 answers: START `0x08`, repeated start `0x10`, SLA+W **NACK `0x20`**, data **NACK `0x30`**,
  SLA+R **NACK `0x48`**, data-received-not-ack `0x58`, STOP `0xA0`.
- `TWSTA`/`TWSTO` are **self-clearing**, `TWINT` is **raised** by the model and cleared by the
  dispatcher's service (§12.6.2), `TWSR` bits 7..3 are the hardware's status and bits 2..0 the guest's
  prescaler, `TWCR` bit 2 (`TWWC`) clears on every completed op.
- A `TWINT` strobe with no action bit while the bus is idle has **no row in Table 20-7**: the model
  acknowledges the strobe and leaves `TWSR` alone (counted `idle`, never answered with an invented
  status). That shape is reachable — the game's own ISR writes `TWCR = 0xA4` at byte `0x5604`.
- Slave mode (`TWAR.TWEN` + `TWEA`, the `0x68..0x98` statuses), arbitration lost (`0x38`/`0x40`), clock
  stretching, SCL/SDA line state and the bus-busy status `0x68` are **not modelled** and named in
  `src/twi.h`; a `TWAR` write with bit 0 is counted `slave`, not answered.
- Zero time, the house rule (`spi.c`/`usart.c`/`adc.c` all complete on the write). Real hardware at
  `TWBR = 12` (Arduino's `Wire.begin()` for 400 kHz) spends ~25 µs per byte (~400 cycles); a title with
  a real ADXL345 pays ~2 800 cycles for `getAccelerometerData()` per 20 Hz frame (~0.35 % of the
  800 000-cycle frame). Not modelled, named.

*Why not an ADXL345 device model (T2).* tg5040 has no accelerometer to read, so its 6 axis bytes would
be invention — plan2-port §6's last tier. Golden has **no TWI device at all** (Simbuino4Web ships
ADC/SPI/USART/Lcd/Buttons/EEPROM/SdDevice/Loader), and the corpus ships a WIREON-off B-Rally build
(`bin/B-Rally_SimbuinoVersion.hex` touches `0xB8..0xBC` **0** times, the published build **25**) — that
is how golden runs this title. THIRD-PARTY.md §6 carries the “we do more than golden” row.

*The knob.* `GBUC_TWI` (default 1) is a **build knob**, not a menu row (OD-14: an axis whose measurements
settled the answer ships as a code default): `0` is the 2026-12-06 machine exactly — no model **and no
dispatcher row**, because with the row unconditional the guest's own `sts TWCR, 0xD1` (TWINT|TWEN|TWSTA|
TWIE) arms the vector, the Wire ISR runs off the guest's byte and the pin disappears, so the knob would
stop reproducing the machine it measures. `gbuc_twi` is in `tests/run-tests.sh` stage 2b's forbidden-key
list; the menu stays at the 3 rows OD-18 counted.

*The A/B, measured 2026-12-06* (`./tests/probe_restart tests/games/B-RALLY.HEX 240 60=256 62=0
--sdimg=Saves/GBUC --watchpc=0x0A53,0x1A68,0x2A07`):

| side | pin word `0x0A53` | escape `0x1A68` | ISR `0x2A07` | card | EEPROM | panel |
|---|---|---|---|---|---|---|
| `GBUC_TWI=0` (the 2026-12-06 machine) | **hits from frame 61** | 0 | 0 | `cmd0=0`, CS never active | `w=0` | 10 584 B |
| `GBUC_TWI=1` (shipped) | **0 hits** | hits | hits | `cmd0/8/16/55/ACMD41` + 34×`CMD17`, 22 304 B published | `w=9210`, `ok=1024` | 10 584 B |

Both sides: `halted=0`, no illegal opcode, the same panel picture. The model is what moves the title from
“stuck in the Wire busy-wait” to “drives the card and writes the EEPROM”.

*What the model exposes, named.* With no ACK ever, the Wire library's error path **retries forever**:
158 260 repeated starts and 316 523 ops in 240 frames, 556 412 IRQs (~2 318/frame ≈ 35 % of the
266 666-cycle frame budget in the ISR chain), and the panel stops advancing after frame ~120. On real
hardware the same livelock costs bus time (~400 cycles/byte), so the CPU mostly waits; our zero-time rule
charges ~0, so the livelock is visible as ISR traffic instead. That is a divergence, not a defect: the
title has no subscriber to talk to, and the honest answer is NACK.

*The state-format deferral.* The TWI block is **not** in the save state (`GBUC_STATE_VERSION` stays 3):
a restore re-seeds `phase = IDLE` and the census. Named in `src/twi.h`; reopen trigger: a title that
saves mid-transaction, or the next format bump (the `sd`/`usart`/`eeprom` blocks are the precedent).

*Reopen triggers.* A subscriber model (an ADXL345, or a second master for arbitration), a title that
needs the bus to ACK, the owner asking for the state block, or a device log showing the card leg still
not reached on tg5040.

**OD-29 — RATIFIED 2026-12-18 (owner: “I want to add my another game from ~/prj/top_cap/src/gamebuino/bin
into into pakz”; sourcing “build output, env override”; attribution “minimal mention”): the pak ships a
THIRD sample — `TOP_CAP.HEX` — read from its build output, not from `tests/games/`.**

*What.* OD-19's ship list grows from two titles to three: `Roms/Gamebuino Classic (GBUC)/TOP_CAP.HEX`
joins `BRAVERAT.HEX` and `MOUMOU.HEX`. The source is `~/prj/top_cap/src/gamebuino/bin/TOP_CAP.HEX` —
the arduino-cli (`arduino:avr:uno` + the Gamebuino library) build output of the owner's own port of
*Top Cap* (Thunder Gryph Games, 2024) — with `GBUC_TOPCAP_HEX` as the override (the `GBUC_HEX_SRC`
shape). No binary is committed: the sample stays the current build, the way the corpus pair is sourced
from outside the repo. The §10.4 gate corpus is unchanged — TOP_CAP is a sample, not a gate subject.
`make-pakz.sh` takes a spec whose source contains `/` as a path (`~` expanded); `publish.sh` gate 4's
whitelist and the publishing README's sample list carry the third name.

*Measured first* (the measure-then-design rule): `tests/probe_restart` on the hex — 600 frames,
`halted=0 illegal=0`, panel alive (`lit=1117`, 49 896 panel bytes, 289 373 ISRs), rc=0. The game uses
EEPROM for settings/stats; the per-ROM `<rom>.SAV` path (§6.6) covers it.

*Attribution* (owner: minimal mention): `THIRD-PARTY.md` §4a and the publishing README name the game
as a port of Top Cap (Thunder Gryph Games, 2024); the port code is the core author's own, like the
OD-19 pair.

## 13. Appendix — evidence and references

Local material
- `/home/willow/prj/nextui/zxspectrum/` — proven NextUI pak shape:
  `make-pakz.sh`, `build-fuse-tg5040.sh`, `dist/Emus/tg5040/ZXS.pak/launch.sh`,
  `presets/minarch.*.cfg` (core-option file format), `out/nextui.zxs.tg5040.pakz`.
- `/home/willow/prj/nextui/NextUI-20261013-0-all/` — shipped tags
  (`GBUC` free), `Emus/<platform>/`, `Roms/<Name> (TAG)/`, `Overlays/`, `Shaders/`.
- `/home/willow/Arduino/Gamebuino-Classic/` (library **0.5.2**, git `Gamebuino/Gamebuino-Classic`,
  LGPL-3.0) — `utility/Display.h`
  (PCD8544 constants, 84x48), `utility/Display.cpp:176` (`update()` sends 6 pages),
  `utility/Sound.cpp:62` (Timer2, pin 3), `ENABLE_GRAYSCALE` dither code,
  `Gamebuino.cpp:160` (`update()` frame pacing), ADC/battery. Those line numbers are 0.5.2-layout
  specific; the same facts exist in the corpus build root's generation (the three trees' `Display.cpp`
  have an identical whitespace-stripped token stream — `doc/source_comparison.md` §2).
- `/home/willow/Arduino/libraries/Gamebuino/` — **the corpus build root**: the library that
  `arduino-cli --libraries "$HOME/Arduino/libraries"` compiles `braverats.ino.hex` and the rebuilt
  `a2k.hex` against (§10.4). Identified 2026-11-22 as `Rodot/Gamebuino` commit **`599123a`
  (2015-07-29)** = the **0.5.1 generation, pre-split** (not 0.5.2), LGPL-3.0: 13 of 16 library
  files byte-identical to that tree, `settings.c` carries two **local** flags
  (`ENABLE_BATTERY 0`, `ENABLE_BACKLIGHT 0` — battery code is compiled out of games built with it,
  so our battery model is unexercised by `braverats`/`a2k`), `Display.cpp` differs from upstream in
  layout only. Evidence + the A/B/C delta: `doc/source_comparison.md` §2-§3.
- `/home/willow/Arduino/Gamebuino-master/` — `Rodot/Gamebuino` @ `599123a` (the tree above) plus
  `hardware/` (the 2015 `gamebuino` Arduino board definition + `gamebuino_boot` bootloader source
  and `.hex`) and `hex/` (`LOADER.HEX`, `SETTINGS.HEX`, byte-identical to
  `libraries/LOADER.HEX`/`libraries/SETTINGS.HEX`). Facts only, read-only.
- `/home/willow/Arduino/hex/` — 49 Gamebuino game exports, **binaries with no source in their own
  directory tree**; `tests/games/blocks.hex` is byte-identical to `hex/BLOCKS.HEX` (md5
  `c6aa52ab479191dceff3d841831d65f8`).
- **blocks.hex provenance CLOSED 2026-11-22** (it is *not* source-less): the app source is
  `/home/willow/Arduino/gb/BlocksBuino` (git `436ae7e` "UPDATE (animation), clean code", 2014-09-11;
  `BlocksBuino.ino rotation.ino sounds.ino sprites.ino`), and the corpus binary rebuilds
  **byte-for-byte identical** from it with the corpus build root (§10.4):
  `cp ~/Arduino/gb/BlocksBuino/*.ino /tmp/gb/src/BlocksBuino/ && arduino-cli compile --fqbn arduino:avr:uno`
  `--libraries "$HOME/Arduino/libraries" --build-path /tmp/gb/build --output-dir /tmp/gb/out <sketch>`
  → 20 078 decoded bytes; the `.hex` files are md5-identical (`/tmp/gb/out/BlocksBuino.ino.hex` =
  `c6aa52ab479191dceff3d841831d65f8` = `tests/games/blocks.hex` = `hex/BLOCKS.HEX`; measured 2026-11-22).
  Consequences: `blocks.hex` has **named symbols** (`avr-nm` on the rebuild `.elf`: word `0x22EA` =
  byte `0x45D4` = `__epilogue_restores__+44`, word `0x22EE` = byte `0x45DC` = the `ret` in the same
  libgcc block, byte `0x4170` = `malloc+96` (not `__fpcmp_parts_flt_cmp`), byte `0x242C` =
  `__vector_16` = the Timer0-overflow/millis ISR), a source-level reading of the crash chain
  (`doc/simulation-flaws.md` F1/F3), and the ability to build instrumented variants in `/tmp`.
  The tree also ships a **newer, different** build: `gb/BlocksBuino/bin/BLOCKSBUINO.HEX` (md5
  `035f2a07887178eb4dab0a5b0e0c4537`, 28 192 decoded bytes) — **not** the corpus binary.
  `/tmp` build dirs only; nothing under `~/Arduino` is modified.
- Decision 2026-11-22: **no library/source tree under `~/Arduino` is deleted, moved, pruned or
  vendored** — 75 of the 95 app `.hex` there have no source, so deletion is provenance roulette;
  the single source of truth is the build recipe (the `libraries/Gamebuino` tree above) plus
  cite-by-path discipline. `doc/source_comparison.md` §8.
- Measured 2026-11-22 (blocks.hex "press A → console restarts", `doc/simulation-flaws.md` §F1/§F1a):
  the fatal instruction is `out SPH, r29` at word `0x22EA` (byte `0x45D4`, inside libgcc's
  `__epilogue_restores__`) with `r29 = 0x94` → `SP = 0x0494`; the next instruction, `ret` at word
  `0x22EE`, pops `0x0000` → `PC = 0` → `setup()`/`Display::begin()` runs again = the device log's
  RST + `Set VOP = 60` + title. Repro:
  `tests/probe_restart tests/games/blocks.hex 120 8=256 20=0 --watchpc=0x22B8,0x22D4,0x22E6,0x22EA --dumpwild`.
  Both handoff leads died to one measurement each: (A) there is no phantom USART RX — `grep -n
  "RXC\|GBUC_IRQ_UDR\|USART" src/*.c` shows no source raises RXC, blocks.hex has **no** USART RX
  handler (the landing word `0x24` is `jmp 0x536`, the default bad-ISR), and the 16/frame landing at
  word `0x20` is the **Timer0 overflow** row (`cpu.c` `GBUC_IRQ_OVF0`) whose app handler at byte
  `0x242C` is Arduino's `millis` ISR (32-bit counter at SRAM `0x0287..0x028B`, `cpi 0x7D` tick
  correction, ends in `reti` at `0x24B2`) — it never reaches the trampoline; (B) `r15`/`r31` at the
  exit stub is irrelevant — the epilogue frees the frame with `add r28, r30` + `adc r29, r1`, so
  only `r30` is used. What the chain really depends on: `__prologue_saves__` (blocks.hex word
  `0x22B8` = byte `0x4570`, pushes `r2..r17, r28, r29`, `Y = SP − X` with `X` = frame size, then
  allocates by writing `SPL/SPH`) is paired with `__epilogue_restores__` (word `0x22D4` = byte
  `0x45A8`, restores `r2..r17` from `Y+18..Y+3` and `r26/r27` from `Y+2/Y+1`, `movw r28, r26`), and
  the app calls it with `X = framesize` (`ldi r26,0x0B` at byte `0x48B4`, `X = 0x0E`-style exit
  stubs), so the restore area sits one byte above the pushed bytes: `r26/r27` = `(saved r17, saved
  r28)` and the caller's `Y` comes back as `(saved r17, saved r28)` — measured `Y = 0x9482` with a
  healthy `SP = 0x892`. A wild `Y` is routine app behaviour in this title (2432 `Y > RAMEND`
  transitions in 120 frames, starting in frame 0 — `--ywatch`); it becomes fatal only when an exit
  stub turns it into `SP = Y + 18`. Also measured: an 11-bit `SP` mask (`GBUC_SP_MASK 0x7FF`,
  `GBUC_SPH_MASK 0x07`) does not fix it and makes it worse (`SP` range `0x075..0x496`, into the
  register file), so the 12-bit default stays.
- **Measured 2026-11-23 (plan2-port P0.1, `src/spi.c` — closes the audit's only `partial` row)**:
  the panel is no longer the owner of `SPDR`, it is one subscriber of a subscriber list
  (`SPI.cs:12-13`/`:68-69` is an event list; `src/spi.c` is that list, max 4 entries), so `SPDR`
  fan-out is width 2 with the panel plus a test sink (`tests/lcd_test` stage 3b: both see the
  byte, `delivered=1` with `fanout=2`). The three missing upstream rules are in: a `SPDR`
  **read** answers the slave's MISO byte (`SPI.cs:43`; `gbuc_spi_receive_byte()` ==
  `SPI.ReceiveByte`, the entry point `SdDevice.cs:63` uses), it clears `SPSR.SPIF`
  (`SPI.cs:45-49`), and `SPCR.SPE = 0` makes `SPDR` a plain register on **both** paths (datasheet
  DS40011 §17.4; upstream gates the write only). Census with
  `tests/probe_restart tests/games/<title> 120 8=256 20=0` (new `spi` column in the diag line):
  blocks 21724 writes / 21724 reads, a2k 21202, braverats 21202, moumou 21202, sndfx 20685, and
  `rx = 0` everywhere (no slave answers until P4) — the `SPI_transfer()` read path is hot on
  every title, so plan2-port §4 Step 1's "no risk, the slaves are write-only" is measured false.
  Read-clears-SPIF costs the poll loop one iteration per transfer: `braverats.ino.hex` 600 frames
  = 159 999 866 AVR cycles, PC=0x0A5A with the rule (`GBUC_SPIF_CLEAR_ON_READ = 1`, the shipped
  default, == golden) and 159 999 867, PC=0x0B15 without it (`= 0`, the datasheet reading: read
  SPDR *then* write SPSR clears); the other four titles are cycle-identical and the gates stay at
  the three `PC=0x3FFE` halts (stalls 503/501/383). The software-SPI bit-bang (`SPI.cs:76-106`,
  SCLK = PB5, SDIN = PB3) is behind `GBUC_SPI_BITBANG`, default **0**, because its guard
  `if (SPCR.SPE == 1) return;` (upstream's own comment questions it) rejects every edge in the
  configuration the console uses (`SPCR = 0x5D`, measured). Both knob values measured on the corpus
  (`tests/board_test` stage 5, 600 frames): bit-bang ON changes nothing (`bitbang=0`, identical
  cycles and PC), so that path is proven by the unit stage (8 edges at SPE = 0 assemble 0x5A, MSB
  first), not by the corpus.
- **Measured 2026-11-24 (plan2-port P0.2, `src/bus.c`/`src/ctx.c` — closes the audit's bus row)**:
  the I/O bus is a bounded **chain** (`GBUC_BUS_HOOKS = 4` per address and direction, attach order
  == firing order, `detach` by user pointer), which is upstream's event-list shape
  (`MemoryMappedRegister.cs:71-72`) and lets each model subscribe to its own registers: the panel
  owns a PORTC subscription (`LcdDevice.cs:110`), the SPI model owns a PORTB one when the bit-bang
  knob is on (`SPI.cs:32`), diag's counters subscribe next to the ioport mirror and next to the ADC
  model on `ADCSRA`. `src/board.c`'s PORTC/PORTB fan-out dispatcher is gone. Chain census on a real
  board: PORTC 3 (mirror + panel + counter), PORTB 2, DDRB 2, PORTD 2, ADCSRA 2 (model + counter),
  SPDR 1 write + 1 read; corpus census (`tests/probe_restart tests/games/<title> 120 8=256 20=0`)
  `bus wmax=3 multi=5/0 refused=0` on all five titles. Read chain == upstream's `ref int val`
  pipeline (each listener gets the value the previous left, the last one's answer reaches the
  reader, the stored byte is untouched), so with one listener per address nothing moves: the
  600-frame corpus gate is byte-identical to the plan2 §0 baseline (blocks 159 999 934 / PC 0x152C,
  a2k 159 999 854 / 0x095A, braverats 159 999 866 / 0x0A5A, moumou 159 999 808 / 0x222E, sndfx
  159 999 833 / 0x09B7) with the three `PC=0x3FFE` halts unchanged (stalls 503/501/383), and host
  perf is unchanged (blocks 77.2 M, a2k 72.7 M AVR cycles/s).
  Two facts the chain made visible: a **veto re-raises the whole chain** (the ADC model's self-clear
  of ADSC also fires diag's counter, so `adcsra w` counts 2 per conversion while `adc w` counts
  the guest's 1), and a **reset re-attaches everything** (`gbuc_board_reset()` re-runs
  `gbuc_timer_init()` + `models_attach()`, 8 timer addresses first at CLKPR 0x61 + ~30 model
  subscriptions), so re-attaching a (hook, user) pair already in the chain is a **no-op** — the
  pre-P0.2 single slot made the same call an overwrite. Divergence from C# named: `+=` on the same
  handler fires it twice there; ours fires once. Only a *full* chain refuses an attach, and that is
  counted (`ctx->bus_attach_refused`) + logged + printed; measured 0 on the board, the corpus and
  after resets (`tests/cpu_test` stage `test_bus_chain`, `tests/board_test` stage 11).
  `ctx->active` == `AtmelContext.Active` (`AtmelContext.cs:52-59`), default `GBUC_ACTIVE = 1`:
  upstream gates exactly one site with it (`SPI.cs:45`, the SPDR-read SPIF clear) and that is
  ported verbatim; plan2-port §3 P3's widening (ours) gates the ADC conversion start too. With
  `-DGBUC_ACTIVE=0` the census is `active=0` and every SPDR read skips its clear
  (`spi held = 21724` blocks / 21202 a2k, braverats, moumou / 20685 sndfx == the read count), the
  panel bytes and lit pixels do not change, and the 600-frame gate gives
  `braverats.ino.hex 159 999 867 cycles PC=0x0B15` — the same number P0.1's
  `GBUC_SPIF_CLEAR_ON_READ = 0` run produced, reached by a second route (SPIF never read-cleared),
  with the other four titles unchanged. The ADC widening is not exercised by the corpus
  (`adc conv=0`, `adcsra w=4`/`w=8`: the titles write ADCSRA with ADSC/ADEN off), so it is pinned
  by unit stages only (`tests/board_test` stages 7, 10, 11, which measure both sides).
  Device build audited with this change (`./build-tg5040.sh tg5040` → AUDIT PASS, NEEDED
  libc/libm, max GLIBC_2.17, 21 `retro_` symbols; `./make-pakz.sh tg5040` → 116 538 B); the tg5040
  AVR cycles/s number for this build is not measured (device run pending).
- **Measured 2026-11-24 (plan2-port P0.3 items 1+2 — the SP width knob and the window above
  RAMEND; flaws F4 + F5, THIRD-PARTY §6 D9)**. The datasheet line that F4 cites was read out of
  `vendor/simbuino/reference/ATMega328p_data_sheet.pdf` and it is **self-contradictory**: §6.5
  "Initial Stack Pointer value equals the last address of the internal SRAM" + §7.3 fig. 7-3
  (328P SRAM top `0x08FF`) need bit 11, while the Register Summary "Memory Map" row
  `0x3E (0x5E) SPH – – – – – (SP10)5. SP9 SP8` with note 5 "Only valid for ATmega88PA/168PA"
  gives the 328P 11 bits, and §6.5.1's generic table prints SP15..SP8 all R/W with initial value
  RAMEND ("the number of bits actually used is implementation dependent"). 12-bit is therefore the
  only width that can hold the part's own reset value, and the 11-bit reading is now a build knob
  (`GBUC_SP_11BIT`, `0x7FF`/`0x07`) next to the golden-parity `GBUC_SP_16BIT`. Census, all four
  variants, `tests/probe_restart tests/games/blocks.hex 120 8=256 20=0 --ywatch=20 --dumpwild`
  (default binary + the knob builds; every run: `frames=120 landings=1 (first at frame 12,
  PC=0x0000) lit=986 panel_bytes=21168`, `Y-out-of-SRAM transitions: 2432`, `bus wmax=3
  multi=5/0 refused=0`, `spi w=21724 r=21724`):
  - 12-bit default: `SP range 0x494 .. 0x8FF`, cycles at the landing 3 449 405, `usart tx=0`.
  - 11-bit: `SP range 0x075 .. 0x496` (the reset SP truncates to 0x0FF = the top of the extended
    I/O window, so the stack starts outside SRAM), cycles 3 437 437, `JMP=116780 CALL=450709`
    (12-bit: 116 768/450 718) and `usart tx=2676`: the wild stack writes land on I/O registers and
    the app starts printing the console. Same single landing, so F4's verdict is re-measured, and
    the width has a device-visible signal (`$LOGS_PATH/GBUC.txt`).
  - 16-bit (golden parity): `SP range 0x896 .. 0x8FF` — the F1 `out SPH, r29` never truncates, the
    pop still reads 0x0000 from unwired space and lands at PC 0: **the landing is not produced by
    the mask**, which retires the "SP width causes F1" branch of the hunt.
  - `GBUC_SRAM_WRAP=1` (the 2 KB mirror, 12-bit): every number identical to the default, on the
    probe and on all five titles.
  Corpus A/B (`tests/board_test` stage 5, 600 frames, keys scripted): default blocks 159 999 934 /
  PC 0x152C, a2k 159 999 854 / 0x095A, braverats 159 999 866 / 0x0A5A, moumou 159 999 808 / 0x222E,
  sndfx 159 999 833 / 0x09B7; `-DGBUC_SRAM_WRAP=1` reproduces all five exactly (so the unwired
  window costs nothing on this corpus, which is F5's ratification); `-DGBUC_SP_11BIT` moves four of
  them (blocks 159 999 927 / 0x167A, a2k 159 999 885 / 0x053F, braverats 160 000 286 / 0x064E,
  moumou 159 999 874 / 0x0F61, sndfx unchanged) and drops moumou's 0x3FFE halt (board_test 184
  checks 2 failures); `-DGBUC_SP_16BIT` moves blocks only (159 999 919 / 0x0B8C), the other four
  exactly at baseline. Gates with the default (shipped) build are unchanged: `make -j8`
  warning-free, `tests/run-tests.sh` rc=1 with the three 0x3FFE halts (503/501/383), host perf
  blocks 75.3 M / a2k 70.6 M AVR cycles/s. `tests/cpu_test` stage 5 pins both axes for every knob
  value (183/184/183/184/185 checks, 0 failures on the default, 11-bit, 16-bit, wrap and
  11-bit+wrap builds); it also found and fixes a real bug in the SPL write path: the
  "keep the high byte" mask was a literal `0x0F00`, which dropped SP bits 12..15 — exactly the bits
  `GBUC_SP_16BIT` exists to keep; it is now derived from `GBUC_SPH_MASK`.
  P0.3 item 3 (EEPROM reset value 0 vs upstream 0xFF) deliberately lands with P2, item 4 (the
  register-file/I/O-window split) is a ratified fix already pinned by `tests/cpu_test`.
- **Measured 2026-11-24 (plan2-port P0.4 — the ioport parity: the idle-input PIN level knob,
  the keypad footprint, and the PINx read census; decision D4, flaws F3, THIRD-PARTY §6 D10)**.
  Upstream's PIN byte is written by exactly two things: a PORT write, which mirrors **only the
  output bits** onto a ClearRAM-zeroed register file (`AtmelRegisters.cs:36-44`), and Buttons, which
  writes 1 released / 0 pressed to **the seven key bits only** (`Buttons.cs:33-42`, the reset writes
  `PINB 0x03 PINC 0x08 PIND 0xD4` and nothing else). Ours recomputes PIN from DDR/PORT/keys at every
  read (plan.md §6.3), so the two differ on (a) the **idle** input bits — the ones no key occupies:
  PB2..PB5, PC0..PC2, PC4..PC7, PD0/PD1/PD3/PD5, which upstream leaves at 0 and §6.3 reads as pulled
  up; (b) a keypad bit wired as an **output**, where upstream forces the key level (0 pressed, 1
  released) and §6.3 mirrors PORT ("Never force a level into an output pin"); (c) the **order** —
  upstream updates PIN only when PORT is written, so a DDR 1→0 flip with no PORT write leaves it
  holding the mirrored level. (a) is the knob `GBUC_PIN_IDLE_LOW` (0 hardware = default, 1 =
  upstream's level); (b) and (c) stay on both knob values. Measured by a sweep that asserts the exact
  XOR per case (`tests/board_test` stage 12, 131 072 cases per port = every DDRx × every PORTx ×
  {all released, all pressed}): default → idle divergence 0xFC/0xF7/0x2B (ports B/C/D, keymask
  0x03/0x08/0xD4) and key-bit divergence 0x03/0x08/0xD4; `GBUC_PIN_IDLE_LOW=1` → idle divergence
  **0x00 on all three ports**, reset byte equal to upstream's, key-bit divergence unchanged. Order
  legs: `PORT=0xFF` then DDR 1→0 → ours 0xFF, upstream holds 0xFF (diff 0x00 at knob 0, 0xFC/0xF7/0x2B
  at knob 1); `PORT=0x00` then DDR 1→0 → ours 0xFF, upstream holds 0x03/0x08/0xD4 (diff 0xFC/0xF7/0x2B
  at knob 0, 0x00 at knob 1). New census column, `tests/probe_restart tests/games/<title> 120 8=256
  20=0`: every title reads PINx in frame 0 with DDR=0 — `pin r=86/43/172 obs=FF/FF/FF first=B@f0 FF
  ddr=00 pc=0x4C5` (blocks; a2k 82/41/164 pc=0x4D2, braverats pc=0x667, moumou pc=0x5A7, sndfx
  pc=0x2B9), and at knob 1 the same run reads `obs=07/0B/F4 first=B@f0 03`, so the difference is
  directly visible to the guest (the bus census gains the PINx read chain: `bus rmax 1→2,
  multi=5/3`). Corpus A/B (`tests/board_test` stage 5, 600 frames): **braverats** is the only title
  that moves — 159 999 866 / PC 0x0A5A (knob 0) → 159 999 871 / PC 0x0A38 (knob 1); blocks
  159 999 934/0x152C, a2k 159 999 854/0x095A, moumou 159 999 808/0x222E, sndfx 159 999 833/0x09B7 are
  byte-identical, as are the three `PC=0x3FFE` halts (stalls 503/501/383) and stage 8's key-sequence
  stalls. Gates with the shipped (default) build are unchanged: `make -j8` warning-free, `make -j8
  BUILDDIR=build/knob1 EXTRA_CFLAGS=-DGBUC_PIN_IDLE_LOW=1` warning-free, `tests/run-tests.sh` rc=1
  with the three by-design halts, `tests/cpu_test` 183 checks 0 failures, `tests/board_test` 205
  checks 3 failures (default) / 204 checks 3 failures (knob 1); host perf blocks 76.3 M / a2k 70.6 M
  AVR cycles/s. Cross build audited (`./build-tg5040.sh tg5040` → AUDIT PASS: NEEDED libc/libm, max
  GLIBC_2.17, 25 `retro_` symbols; `./make-pakz.sh tg5040` → 117 063 B); the tg5040 AVR cycles/s
  number for this build is not measured (device run pending). The hardware reading is kept: the
  keypad lines are pull-up driven on the console and F3's "a direction line reads as pressed" needs
  the golden level to exist at all, which the knob now reproduces.
- **Measured 2026-11-24 (plan2-port P0.5 — the opcode-legality axis, the `GBUC_LEGALITY_GOLDEN`
  knob, the per-family census; decision D2, handoff §4, THIRD-PARTY §6 D11)**. The upstream side is
  now measured, not quoted from a raw grep: comment-stripping `AtmelProcessor.cs` gives **14 live
  `throw new NotImplementedException()`** handlers (405 break, 594 des, 600 eicall, 606 eijmp, 612
  elpm1, 618 elpm2, 624 elpm3, 644 fmul, 650 fmuls, 715 lac, 721 las, 727 lat, 1271 sleep, 1277 spm —
  its pattern `1001 0101 111x 1000` covers `spm Z+`), and the two extra hits a raw grep reports
  (841, 1382) are **commented-out** `OpCode_LDS16`/`OpCode_STS16` stubs, so upstream implements
  `lds` (828-834) and `sts` (1367-1376): the claim that we are ahead of golden on LDS/STS is false
  (it holds for the ATmega103 16-bit displacement forms, which neither the 328P nor we have).
  Words with no handler at all (fmulsu, the `.word` tail, the q≥64 halves) crash at `Step()`'s
  `OpCodeMap[opCode]` (138), which is the same crash path, so our ILLEGAL set is a superset of
  upstream's and only the **delta** needs a map: `GBUC_LEGALITY_GOLDEN=1` turns SLEEP (0x9588) and
  SPM (0xffef/0x95e8) into the golden crash path and gives XCH (0xfe0f/0x9204) upstream's own body
  (`AtmelProcessor.cs:1460-1468`: exchange Rd with `RAM[Z]`, 1 cycle, no flag touched); every
  illegal-path halt is tagged (`ctx->illegal_tag`: 0 = `328p`, 1 = `golden-throw`, printed by the
  stage-8 halt line and by the probes). Census (`GBUC_EXEC_CENSUS=1`, counters compiled out of the
  shipped build): **the corpus executes none of the delta rows** — `sleep=0 spm=0 xch=0` on all five
  titles in the 600-frame key sequence — and the only illegal-path hits are the erased-flash
  `0xFFFF` tail, one per title on blocks/a2k/moumou (`word exec=1 illegal=1`, stalls 503/501/383),
  zero on braverats/sndfx, which is stage 5's `illegal_count=0` restated as a census. The blast
  radius of the golden side is measured on the same census: `lds` executes 2 430 884 (blocks) to
  19 328 806 (sndfx) times and `sts` 51 972..494 302, so upstream's executable set keeps LDS/STS
  (a golden build that crashed on LDS would be a third engine, not the reference). Corpus A/B on the
  axis: **both knob values give the same five 600-frame numbers** (159 999 934/0x152C,
  159 999 854/0x095A, 159 999 866/0x0A5A, 159 999 808/0x222E, 159 999 833/0x09B7) — the axis is
  inert on this corpus, so the 328P-true default is kept and the golden side stays a flag.
  Gates: `make -j8` warning-free (default, `-DGBUC_LEGALITY_GOLDEN=1`, `-DGBUC_EXEC_CENSUS=1`,
  both together); `tests/run-tests.sh` rc=1 with the same three by-design halts; `tests/cpu_test`
  214 checks 0 failures at knob 0 (stage 8 new: 18-row map, the LDS/STS correction, both tags,
  XCH's body, census rows only in a census build), 217 checks 3 failures at knob 1 — and those 3
  are stage 1 (the shipped decode table, deliberately NOT knob-aware) naming exactly `spm`, `sleep`,
  `xch`; `tests/board_test` 205 checks 3 failures on both sides; host perf blocks 72.7-78.4 M /
  a2k 66.3-73.5 M AVR cycles/s (census off, as shipped). Cross build audited (`./build-tg5040.sh
  tg5040` → AUDIT PASS: NEEDED libc/libm, max GLIBC_2.17, 25 `retro_` symbols; `./make-pakz.sh
  tg5040` → 117 619 B); the tg5040 AVR cycles/s number for this build is not measured (device run
  pending). `tests/cpu_test` stage 1 stays the shipped table on purpose, so the knob's delta is
  visible as 3 named failures instead of silently absorbed.
- **Measured 2026-11-24 (plan2-port P0.6 — panel parity: decode order, the horizontal wrap, the
  RST edge; decision D5 → **OD-6** §12, THIRD-PARTY §6 D8/D12/D13)**. `tests/lcd_test` stage 6 runs a
  transcription of the golden panel (`LcdDevice.cs:132-143` + `:235-283`, the same rules as
  Simbuino4Web `Lcd.js:51-62` + `:97-160`) byte-for-byte beside ours; the transcription lives in the
  test, never in `src/`. **Decode order: parity** — 512 cases (2 addressing modes × 256 command
  bytes) compared on the axis the golden panel has (`CurrentX`, `CurrentY`, `ExtendedMode`): 510 of
  512 agree; the 2 exceptions are the Set-Y clamp row below. Upstream decodes four groups out of 256
  (NOP `0x00`, Function Set `0x2x`, and in H==0 only Set Y `0x4x` and Set X `0x8x`) and its H==1
  branch is empty, so the 161 cases where we set a plan.md §6.4 field (display control, TD/PD, Set
  VOP, bias, temp) have no upstream counterpart — counted, not called a divergence, in the new
  `gbuc_lcd::cmd_grp` census. **Horizontal wrap: parity, pixel-exact** — one 504-byte frame paints
  the identical 4032 pixels and ends at the same (x, y) in both engines; 1008 bytes wrap the page to
  0 in both; upstream's page wrap also forces `Refresh(true)` (`:256`), i.e. its frame clock is the
  byte count while ours is the trailing `SETYADDR` (blocks.hex 120 frames: `frames=50` against 21168
  data bytes = 42 page wraps). **The RST edge is a divergence, shipped as the knob
  `GBUC_LCD_RST_GATE`** (1 = plan.md §6.4 + the chip: low level resets, rising edge ends it, MOSI
  ignored while low; 0 = upstream: rising edge only, gate on CE alone) — the begin() pulse with a
  byte injected mid-pulse ends in parity on both knob values (the rising edge is a reset in both
  models), and a falling edge alone is where they part: ours 8 lit → 0 and the next byte dropped,
  upstream keeps 8 lit and decodes it. **Divergences are inert on the corpus**: the new `panel census:`
  census line (`tests/probe_restart tests/games/<title>.hex 120 8=256 20=0`) reads `ignored = 0`,
  `ce_high = 0`, `rst_low = 0`, `nop00 = 0`, `sety_oob = 0` on all five titles, and the two knob
  values give byte-identical panel censuses (blocks data=21168 cmd=556 frames=50 lit=986, a2k
  20664/538/49/597, braverats …/422, moumou …/319, sndfx 20160/525/48/465). The command groups the
  corpus does use: sety 280-294, setx 240-252, funcset 2-4, display 1-2, vop 1-2, bias 1-2,
  temp 0, unmodelled 0 — which is what makes D8 (CE), D12 (RST edge) and the 0x00 NOP all inert.
  **New divergence D13**: upstream clamps the page to `Height-1` = 47 **rows**
  (`Math.Min(data & 7, Height - 1)`, `:273`), so `0x46`/`0x47` give it CurrentY 6/7 and its SetPixel
  then writes past the panel (`Target[]` is fixed at 4032 → C# `IndexOutOfRangeException`; the JS
  `Pixels` array grows). We clamp to page 5 and count it (`sety_oob`); those two bytes are the whole
  divergence set of the 512-case sweep, and no title sends them. **D8 re-dated + ratified as OD-6**:
  `ce_high = 0` on every title today, and the corpus `a2k.hex` (the §10.4 rebuild) drives the §2
  lines — `tests/probe_lcdpins tests/games/a2k.hex 60` shows PC0 RST high from frame 0
  (`PORTC 08->09`, DDRC=07 DDRB=2C) and the CE pulse around every transfer, so the 2026-11-21 "a2k is
  census only, 522 bytes/frame dropped" paragraph in `tests/lcd_test` stage 5 is superseded: a2k
  renders (lit 686 at 20 frames, 597 at 120 with keys). Gates: `make -j8` warning-free (default,
  `-DGBUC_LCD_RST_GATE=0`); `tests/run-tests.sh` rc=1 with the same three by-design halts (stalls
  503/501/383); `tests/lcd_test` all checks passed **on both knob values**; `tests/board_test` 206
  checks 3 failures on both knob values (its stage 9 + stage 11 panel expectations are knob-aware);
  the 600-frame corpus numbers unchanged (159 999 934/0x152C, 159 999 854/0x095A, 159 999 866/0x0A5A,
  159 999 808/0x222E, 159 999 833/0x09B7); host perf blocks 73.3 M / a2k 69.1 M AVR cycles/s; cross
  build AUDIT PASS (NEEDED libc/libm, max GLIBC_2.17, 25 `retro_` symbols), `out/nextui.gbuc.tg5040.pakz`
  117 766 B; the tg5040 AVR cycles/s number for this build is not measured (device run pending).
- **Measured 2026-11-24 (plan2-port P0.7 — the interrupt re-arm + the queue gate;
  decision D6 → **OD-7** §12, THIRD-PARTY §6 D14/D15)**. `gbuc_irq_rearm()`
  (src/cpu.c) is the line-for-line port of `AtmelContext.UpdateInterruptFlags()`
  (`AtmelContext.cs:118-141`): it **recomputes** `ctx->interrupt_pending` and the two
  upstream queue bits (`ctx->irq_pending_udre` / `ctx->irq_pending_spi`,
  `AtmelContext.cs:27-28`) from the register state — `TXC0 && UDRIE0 && SREG.I == 0`
  (:125-126), `SPIF && SPIE && SREG.I == 0` (:129-130), plus the three timer flags
  (:136-141); its first three lines clear, so it is a recompute and not a set. Call
  sites are upstream's, not invented: `SPI.cs:58` (ReceiveByte) and `SPI.cs:73`
  (the SPDR write) → src/spi.c's `gbuc_spi_receive_byte()` + `spi_spdr_write()`;
  `AtmelProcessor.cs:132` (Step() after a serviced vector) → `gbuc_cpu_step()`.
  `USART.cs:87`/`:100` join at plan2-port P1 (no USART module today). The queue gate —
  upstream's `if (AtmelContext.InterruptPending && CheckInterrupts())`
  (`AtmelProcessor.cs:130`) — is the knob **GBUC_IRQ_QUEUE**, default **0**.
  **It is a divergence, not a fix**: our dispatcher is level-triggered from the
  flag + enable pairs of its 20 rows (TIFR/EIFR + TIMSK0/1/2, EIMSK, SPCR.SPIE,
  UCSR0B, EECR) with `SREG.I` as the global gate — the chip's rule; upstream gates on
  `SREG.I` plus five internal sources and never reads TIMSK at all.
  **Census** (`GBUC_EXEC_CENSUS = 1`, `tests/board_test` stage 8, 600 frames + the
  hostview key sequence): the corpus takes exactly two vectors — `oca1` (Timer1 COMPA,
  word 0x16) and `ovf0` (Timer0 overflow, word 0x20) — blocks 3 479 642 / 60 169,
  a2k 93 826 / 1 614, braverats 570 779 / 9 765, moumou 205 355 / 3 531, sndfx
  571 303 / 9 765; re-arm calls 3 991 458 / 113 023 / 635 351 / 246 638 / 682 405.
  **The axis is exercised, once per affected title**: `gated = 1` on blocks and moumou
  (0 on the other three) — the EEPROM-ready vector, armed by moumou's own EECR writes
  (diag `eeprom w=15 … pc=0x2230`). At `GBUC_IRQ_QUEUE = 1` that vector is suppressed:
  moumou's 600-frame state moves (159 999 807 / PC 0x222E, baseline 159 999 808) and it
  no longer reaches the `PC=0x3FFE` tail in stage 8 (2 failures, not 3); the other four
  titles are byte-identical on both knob values (159 999 934/0x152C, 159 999 854/0x095A,
  159 999 866/0x0A5A, 159 999 833/0x09B7). At 120 frames the axis is inert
  (`tests/probe_restart tests/games/<title>.hex 120 8=256 20=0` → `irq: … gated = 0`,
  fires oca1 = 114 612 ovf0 = 1 981` on blocks).
  **Two findings the census produced**: (a) our EERDY row uses `EECR.EERE` as *both* flag
  and enable, where the chip's enable is `EERIE` (EECR bit 3) and EERDY has no readable
  flag bit — the row is a modelling shortcut, and it is the *only* thing the queue gate
  suppresses on this corpus, so it is fixed with the EEPROM model (plan2-port §4 P2), not
  drive-by; (b) upstream's SPI vector clears the flag with `SPI.SPCR[SPIF] = 0`
  (`AtmelProcessor.cs:1548`) — SPCR bit 7 is SPIE, SPIF lives in SPSR, so upstream clears
  the *enable*; ours clears `SPSR.SPIF` (DS40011 §17.4, pinned by stage 9).
  **Unit stage**: `tests/cpu_test` stage 9 — the P0.7 bar asserted on **both** knob values
  (SPIF + SPIE + `SREG.I` → word 0x22 with SPIF cleared; SPIE off → no vector, flag left
  standing), the cases where the sides differ asserted knob-aware (an unqueued SPIF fires at 0,
  never at 1; INT0 word 0x02 and the ADC word 0x2A fire at 0 and have no source at 1), the
  recompute-not-set property (a stale `interrupt_pending` dies at `:120`; the timer flags feed
  it), both SPI call sites (`ctx.irq_pending_spi == 1` after an SPDR write and after
  `gbuc_spi_receive_byte()`, which nothing else writes), and Step()'s post-vector re-arm (Timer1
  OVF word 0x1A first, the second source stays queued; one source → queue empty).
  Gates: `make -j8` warning-free (default; `-DGBUC_IRQ_QUEUE=1`; `-DGBUC_EXEC_CENSUS=1`;
  census + queue); `tests/run-tests.sh` rc=1 with the same three by-design halts
  (stalls 503/501/383); `tests/cpu_test` 249 checks 0 failures (247 at queue=1 — two checks are
  deliberately knob-aware; 252 in the census build); `tests/board_test` 206 checks 3 failures
  default, 2 at queue=1 (the moumou halt above); host perf blocks 71.7 M / a2k 67.6 M AVR
  cycles/s (P0.6: 73.3/69.1); cross build AUDIT PASS (NEEDED libc/libm, max GLIBC_2.17, 25
  `retro_` symbols), `out/nextui.gbuc.tg5040.pakz` 118 176 B; the tg5040 AVR cycles/s number
  for this build is not measured (device run pending).
- **Measured 2026-11-24 (plan2-port P1 — the USART0/Serial model, `src/usart.c`; decision D16
  §12/§2, THIRD-PARTY §6 D16)**. `gbuc_usart_attach()` (src/usart.c, from `USART.cs:57-101`) owns
  three hooks: the `UDR0` write logs the character, raises TXC0 and re-arms (`USART.cs:97`/`:100`);
  the `UCSR0A` read is the knob (`= 1` answers `UDRE0|TXC0` verbatim (`:66`), `= 0`, the default,
  answers the live byte); the `UCSR0A` write applies §19.10.2 bit by bit; the `UCSR0B` write
  re-arms when the byte it wrote sets UDRIE0 (`:84`). `ctx->active` gates the side effects only
  (the character is still counted), the D11 shape. **The transfer completes on the spot** (plan.md
  §6.8's no-sampling rule), which is why the poll of UDRE0 terminates and why the 10-bit-time cost
  is D16. The datasheet's own cadence is visible in the unit stage: `tools/enc/probes/usart-p1.s`
  (avr-as + avr-ld, linked — objdump prints bytes little-endian, so `rjmp .-2` is the word 0xCFFF)
  on the board takes **exactly two vectors** in the first frame — `__vector_18` at word 0x26 (UDRE)
  and `__vector_20` at word 0x28 (TX Complete), one execution of each handler — and **nothing more
  in 1.6 M cycles** (17 frames): the §19.6.3 storm needs a handler that neither writes UDRn nor
  clears UDRIE, and this one clears UDRIE.
  **Both knob values measured** (separate `BUILDDIR=build-golden`, CFLAGS on every make, test
  binaries deleted at each switch): `tests/board_test` 246 checks 3 failures at 0, 245 checks 3
  failures at 1 — the 3 are the by-design `PC=0x3FFE` stalls (503/501/383). The two sides differ
  in the register byte, not in the corpus: reset read `0x20` vs `0x60` (upstream's byte is the
  ClearRAM-zeroed 0x00, so its reader sees TXC0 = 1 at reset where the chip says 0), a guest write
  that clears TXC0 is visible to the next read at 0 and invisible at 1 (the read answers the
  constant), and `U2X0` written with the receive-error bits set lands as `0x22` at 0 (FE0/DOR0/UPE0
  forced 0, RXC0 never set) and as the untouched byte at 1.
  **Corpus A/B** (`tests/probe_restart tests/games/<title>.hex 600`, the diag `usart` line, both
  knob values): `tx = 0`, `rd = 0`, `ucsr0a_w/ucsr0b_w` = 0/2 (blocks) and 0/1 (a2k, braverats,
  moumou, sndfx), `ubrr_w = 0`, `held = 0` — **no title transmits a character in 10 s**, the axis is
  inert on this corpus, and the two sides agree on every number. Against the pre-P1 baseline the
  model moves **one** title: braverats 159 999 866 / PC 0x0A5A → 159 999 842 / PC 0x0A4A (the other
  four byte-identical, the three by-design halts unchanged) — it is the only title that reads
  `UCSR0A` (`usart rd = 1`), and its transmit-ready poll now sees UDRE0 = 1 where the stored byte
  said 0; the census proves no new vector (`fires oca1 = 115 312`, `ovf0 = 1 981`, `udre = 0`,
  `gated = 0`, 120 frames + keys), so the move is the register answer, not an interrupt storm. `tests/probe_restart`'s first-TX log
  line (`usart: first TX char 0x47 'G' at PC=0x45, UCSR0A=0x20`) is the device-visible signal the
  gaps audit's Step 2 asks for (plan.md §6.8: the characters go to `$LOGS_PATH/GBUC.txt`).
  **Two things the measurement recorded rather than fixed:** (a) the model's flag-keep must read
  the hook's `oldv`, not `ctx->io` — `gbuc_io_write` stores the guest's byte before firing the
  chain (the §7.1 shape), and reading the register inside the hook turned a 0x40 clear of TXC0 into
  0x00, destroying UDRE0 (stage 13 A3); (b) the DS40011 §19.10.2 "written while UDREn clear is
  ignored" census reads the byte **as the read hook answers it** — probing it with `gbuc_io_read()`
  counted the model's own read in the read census and made every golden-side write look ignored.
  Gates: `make -j8` warning-free (default, `-DGBUC_USART_GOLDEN=1`); `tests/run-tests.sh` rc=1 with
  the same three by-design halts (stalls 503/501/383); `tests/board_test` 246/3 and 245/3; the
  device number for this build is measured in the same day's entry below.
- **Measured 2026-11-24 (plan2-port P2 unit 1 — the EEPROM model, `src/eeprom.c`; decision D7
  §12/§2, closes the gaps audit's EEPROM row and P0.3 item 3, THIRD-PARTY §6 D17/D18)**.
  `gbuc_eeprom_attach()` (from `EEPROM.cs:14-56`) owns `EECR` read + write and, on the golden side
  only, the `EEDR` read. `GBUC_EE_GOLDEN = 1` is upstream verbatim: the `EECR` read answers the
  constant 0 (`:25`, "eeprom is alreadys ready to read and write" — it answers EERIE = 0 too, so a
  reader of the enable bit sees it always clear), the `EEDR` read answers `eeprom[EEAR]` whatever the
  register byte holds (`:28-35`), `EEPE` alone writes with the datasheet guard left as upstream's
  own commented-out block (`:39-43`), the data is `R[EEDR]` (`:50`), the write is instantaneous
  (`:9`, "need to add a delay"), and nothing self-clears, raises a flag or re-arms (upstream's
  EEPROM model calls no `UpdateInterruptFlags` at all). The default side is the chip (DS40011 §7,
  measured against the corpus sequence, not invented): `EERE` loads `eeprom[EEAR]` **into the EEDR
  register byte** and self-clears — the corpus read (`moumou.ino.hex` word 0x2232) issues
  `sbi EECR,EERE` then `in r24,EEDR` with **no poll between them**, which is only legal because
  "the requested data is available immediately"; `EEPE` needs `EEMPE` in the written byte **and**
  inside its four-cycle window, and the window state is read **before** this byte is applied,
  because "The EEMPE bit must be written to one BEFORE a logical one is written to EEPE" — so the
  one-write `EEMPE|EEPE` is refused (board_test stage 7's `out EECR,0xFF` is exactly that case and
  now census-counts `no = 1`); `EEMPE` self-clears four cycles after being written; `EEPE` self-clears
  at the completion; a poll while `EEPE` stands is counted as busy; every completed access raises
  EERDY. `EEAR` is **10 bits** (`EEARH & 0x03`, note 5 on its row) — the row moumou's save exercises:
  `out EEARH,0x01` is address 1024 in a 1 KB array. `ctx->active` gates the side effects only
  (D11, the ADC shape): the `EECR` READ answer stays ungated.
  **The vector row (the P0.7 finding, closed here).** Table 12-1 #23 gives EEPROM Ready an enable
  (`EERIE`, EECR bit 3) and **no flag bit**, so the flag is model state: `ctx->eeardy`, raised by
  the model at every completed access, cleared by the dispatcher when the vector is taken. The knob
  `GBUC_EE_EERIE` picks the pairing: `0` (default) keeps P0.7's measured row (`EEMPE` as flag
  **and** enable), `1` is the datasheet's (`ctx->eeardy` + `io[EECR].EERIE`). `gbuc_irq_rearm()`
  never raises EEPROM — `AtmelContext.cs:118-141` has no EEPROM source — so the model arms
  `ctx->interrupt_pending` itself, exactly `src/adc.c`'s ADIF precedent.
  **The clock, not the traffic, commits a delayed write.** The guest's write poll is
  `sbic EECR,EEPE` + `rjmp`, and `src/cpu.c`'s `GBUC_OP_SBIC` evaluates it on `ctx->io[]` directly
  (a skip-if-bit-clear is not a bus access), so the busy bit has to live in the register byte and
  `gbuc_eeprom_flush()` has to be reached without EEPROM traffic: it runs on every `EECR` access
  **and** once per slice in `gbuc_board_run_frame()` — `GBUC_SLICE_CYCLES` = 4096 cycles = 256 µs of
  the 3.3 ms window at 16 MHz (0.7 %), and it is a first-test return when no write is in flight.
  **The knob matrix, both values of each** (`make -j8 BUILDDIR=build/<knob>
  EXTRA_CFLAGS=-D<knob>=<value> tests/board_test tests/probe_restart`, each binary copied out of
  `tests/` because same-second timestamps made `make` consider `tests/board_test` up to date — the
  first matrix run silently measured the same binary five times, the lesson plan.md §8 wants
  written down):
  - `0/0/0/0` (shipped): `tests/board_test` 287 checks 2 failures; stage 14 `ok=1 no=0 busy=0
    held=0 eardy=3`, erased slot reads `0xFF`, the corpus write sequence reads back `0x5A`, 0 vectors.
  - `GBUC_EE_GOLDEN=1`: 276 checks 2 failures; `eardy = 0`, `r = 7` (the EEDR reads are the access
    there), 0 vectors, and **moumou moves**: 159 999 807 / PC 0x222E with panel bytes 34 776 and
    `spi w = 35 678` (the default: 159 999 869 / PC 0x0016, 98 784 bytes, `spi w = 101 337`), with
    `eeprom w` 15 vs 123 and `ok` 1 vs 13 — answered "always ready", its save loop does one write
    instead of thirteen.
  - `GBUC_EE_DELAY=52800` (Table 7-2's 26 368 calibrated RC cycles = 3.3 ms typ.): 290 checks
    **3** failures — moumou is back in the `PC=0x3FFE` tail, `stalls = 383`, the exact pre-P2
    number. D7's datasheet side reproduces the halt; the instant side is what removes it.
  - `GBUC_EE_RESET_ZERO=1` (the M1-b fill P0.3 item 3 kept as the alternate): the slot reads `0x00`,
    and moumou's census drops to `w = 57`, `ok = 2` — avr-libc skips a write whose value is already
    in the slot, so an erased (0xFF) array costs 13 writes and a zeroed one 2.
  - `GBUC_EE_EERIE=1`: stage 14's vectors go 0 → 1 — the probe arms EERIE, the handler at word 0x2C
    runs once, and clearing EERIE inside it is what stops the datasheet's "generates a constant
    interrupt when EEPE is cleared" storm. moumou is identical to the default, because **no title on
    this corpus ever writes EERIE** (`ee_eerie = 0` on all five, 600 frames + keys; the `0x1f`
    instruction scan of all five `.hex` finds no `sbi/ori EERIE`), so this axis is a unit-stage
    measurement, not a corpus one.
  **The gate-bar consequence is the user's call, not mine.** With the model in, moumou leaves the
  `PC=0x3FFE` tail: `tests/run-tests.sh` rc=1 with **two** by-design halts (blocks 503, a2k 501)
  where the plan2-port §0 baseline records three (503/501/383). Nothing was weakened: stage 5 and
  stage 8 assert the same bar; the third halt stopped happening.
  **Census plumbing.** `src/diag.c` keeps its own chain entries on `EEDR`/`EEARL`/`EEARH` (no model
  owns those writes) and feeds nothing for `EECR`; `EECR` is now a **two-claimant chain** — the
  model's hook first, diag's counter last, `w_n = 2`, `r_n = 2`, asserted in stage 14 (the ADCSRA
  shape P1 named) — and the outcomes only the model knows (accepted/rejected/held/busy/EERDY) arrive
  through `gbuc_diag_eeprom_commit/_reject/_held/_busy/_eardy`, and the two raw-touch feeds
  `gbuc_diag_eeprom_write/_poll` are **removed** (no caller — the rule, not commented). The summary
  line grew to **405 B** on moumou (402 B on the other four, 381 B on stage 7's synthetic program,
  whose counters reach 3.2 M) → `GBUC_DIAG_SUMMARY_LEN` 448, claim re-dated in `src/diag.h`.
  **Not built here (open):** plan.md §6.6 persistence (`$SAVES_PATH/GBUC/<rom>.eeprom`, flush on
  unload/serialize/every ~10 s, temp+rename) with the tg5040 "high score survives reboot" test
  (§9 M2), which needs P5's `state.c` body; the Table 7-1 mode bits `EEPM1/EEPM0` are counted by
  diag and not honoured (this model always does the atomic erase+write, the shape the 3.3 ms figure
  is quoted for); the 10-bit `EEAR` clamp is applied, not faulted.

- **Measured 2026-11-25 (plan2-port §4 P2 unit 2 — the EEPROM FILE, `src/eeprom.c` +
  `src/libretro.c`; plan.md §6.6, knob `GBUC_EE_FILE`, provenance/divergence row
  `THIRD-PARTY.md` §6 D19).** The file half of §6.6 is built, on both knob values.
  **Path** (`gbuc_eeprom_path()`): `<save dir>/<rom basename>.eeprom`, only the LAST extension
  dropped (`moumou.ino.hex` → `moumou.ino.eeprom`), every character outside `[A-Za-z0-9._-]`
  becomes `_`, leading dots dropped so `../evil.hex` cannot escape the directory, no save dir =
  no target (WARN + no persistence). tg5040 serves `/mnt/SDCARD/Saves/GBUC` (measured:
  `save dir:` line in `doc/device-logs/GBUC-blocks.txt.xz`).
  **Load** accepts exactly 1024 B: a 7 B and a 1025 B file are REFUSED (the +1 read detects the
  long one) and the array keeps the reset fill; a missing file is the erased level; the load runs
  after `retro_load_game`'s flash load and after every `retro_reset`, because the machine reset
  ERASES the array (`src/ctx.c`'s fill) — the file is the only source. `gbuc_eeprom_attach()`
  deliberately does NOT reset the persistence block: attach runs on every reset.
  **Save** is `<path>.tmp` + `rename(2)`, gated on the first write (`ever_dirty`) and on a change
  since the last save (`dirty`), with a `mkdir` + retry when `launch.sh`'s directory is missing.
  Flush points = §6.6's list: `retro_unload_game`, `retro_serialize`, `retro_reset`, a game
  switch, and the ~10 s tick of `retro_run` counted on the MACHINE clock
  (`GBUC_EE_FLUSH_CYCLES = 160 000 000` cycles = 600 frames = one tick per corpus run).
  **Unit bar** = `tests/board_test` **stage 15** (341 checks 2 failures at knob 1, 312 checks 2
  failures at knob 0 — the 2 are the by-design `PC=0x3FFE` stalls): the 12-case path table,
  create-on-first-write, the 1024 B round trip into a FRESH machine, both size refusals, the
  `.tmp` name gone after the save (the rename IS the commit), the tick (one cycle short = no
  flush; a tick with a dirty array = one save; the next tick clean = a counted skip), the `mkdir`
  recovery, and the §9 M2 sequence on the real board — flush, `gbuc_board_reset()`, load — which
  brings the guest's byte back.
  **Corpus A/B** (`tests/probe_restart tests/games/moumou.ino.hex 600 <the stage-8 key sequence>
  --savedir=/tmp/gbuc-ee-ab`; moumou is the only title with EEPROM code): run 1 with no file
  `eeprom w = 123, ok = 13`, file 1024 B, fnv1a `0xEEC126D2`, `lit = 571`; run 2 with the file
  `load ok = 1` and **`ok = 1`** — avr-libc skips 12 of the 13 writes because the saved array
  already holds the value — with `lit = 614` vs 571, i.e. the saved score is ON SCREEN. At
  `GBUC_EE_FILE = 0` both runs equal run 1 (`ok = 13`, `lit = 571`), no file is created, and stage
  15 proves that a 1024 B decoy sitting AT the derived path is not read (slot 9 stays erased).
  **Gates unchanged:** `make -j8` warning-free (default and `-DGBUC_EE_FILE=0`, separate
  `BUILDDIR`s); `tests/run-tests.sh` rc=1 with the same two by-design halts (blocks 503, a2k 501 —
  moumou left the tail at P2 unit 1); the five 600-frame numbers identical to the P2 unit-1 record
  (blocks 159 999 934/0x152C, a2k 159 999 854/0x095A, braverats 159 999 842/0x0A4A, moumou
  159 999 869/0x0016, sndfx 159 999 833/0x09B7) — persistence is host I/O, it moves no emulated
  frame; host perf 68.6 M / 64.6 M AVR cycles/s (the P0.7 band); `./build-tg5040.sh` AUDIT PASS
  (libc+libm, max `GLIBC_2.17`, 25 `retro_` symbols) → `out/nextui.gbuc.tg5040.pakz` 122 972 B.
  **Open:** the §9 M2 device leg ("high score survives reboot" run on tg5040) and the §6.11 state
  body (plan2-port P5), which must carry the array and re-open the file after `retro_unserialize`.

- **Device log, `moumou.ino.hex` on tg5040 with the P2 build — `doc/device-logs/GBUC-2026-11-23-moumou.txt.xz`
  (82 758 B raw → 7 040 B xz, 249 frames).** **`moumou.ino.hex` runs correctly on TrimUI/tg5040, with
  reduced performance.** This is the title whose host run ended in the `PC=0x3FFE` tail until
  plan2-port P2 unit 1 gave the EEPROM-ready vector its chip pairing (host now: 600 frames, no halt,
  159 999 869 cycles, PC 0x0016), so host and device agree on moumou and the tail is confirmed as a
  shape of our engine, not of the game.
  **Speed (§9 R1/R4):** the device number for this build is now measured —
  **6.00 / 5.81 / 5.68 M AVR cycles/s = 37 / 36 / 35 % of 16 MHz** at frames 120 / 180 / 240 (the
  frame-60 `perf:` line prints `0.00` by design: it only sets the baseline), matching the 2026-11-21
  braverats 33–37 %. At that rate 249 frames = ~10.6 s of wall time = ~4.2 s of gameplay.
  **No stall, no halt:** all 8 `perf:` lines say `stalls=0 halted=0`, and the panel moves
  (`lit` 319 → 272 → 483 → 611 → 603, data bytes 10 584 → 20 160 → 30 240 → 39 816 → 41 328,
  98 page frames sent, `0 ignored (in reset)`, `0 with CE high`) — the D8/D12 census is 0 **on
  device** too, not only on the host corpus.
  **Host cross-check, same length:** host `tests/probe_restart tests/games/moumou.ino.hex 248`
  (no keys) ends at `data=41832 frames=99 lit=319` against the device's `41328 / 98 / 603` — the
  byte delta is exactly **504 B = one page refresh**, and the `lit` difference is explained by the
  device's first key press at **frame 36 (C: PIND 0xF7 → 0xE7, bit 4, 9 census samples)** that the
  host run did not have. So the two engines are page-aligned on the same title path.
  **§6.6 file, live on device:** `save dir: /mnt/SDCARD/Saves/GBUC` → `loaded 1024 B …
  MOUMOU.eeprom (fnv1a 0xEEC126D2)` at load and `saved 1024 B … (fnv1a 0x3B2BA0A3, 1 write(s) since
  the last save)` at unload. **`0xEEC126D2` is the exact hash the host A/B produced for the array
  after its 13 writes** — two engines, same ROM, same EEPROM array state.
  **The §6.8 UART path works on device:** the guest's own text arrives in the log — 6 WARN lines
  `LEDS_applyRules called before PWR_init` / `… before InitSettings` (the Gamebuino library's
  `Serial` output through `src/usart.c`).
  **Perf denominator:** `no frontend perf interface: the speed line uses libc clock()` — the number
  is CPU time / cycles, valid because the device run is unthrottled (373 fps of frame budget).
  **Log volume measured for the record:** 332 B/frame with logging on (`gbuc:` stderr 63 014 B,
  `[INFO]` frontend 14 251 B; 498 `gbuc: frame` lines = 2 per frame, i.e. every core line is
  written twice). The run protocol for the next round, the log-size budget and the two knob ideas
  (single writer, `GBUC_LOG_CENSUS_EVERY`) are in **`doc/device_runs.md`**.
  **PARKED (owner, 2026-11-23): at 35–37 % of real time moumou cannot be finished in a 60 s wall
  run**, which is what the §9 M2 "play to a score → exit → reboot → score survives" leg needs, so
  the device runs are postponed; §9 M2, the blocks/a2k device evidence (§F1/§F2's missing half) and
  the per-title device numbers stay open, and they return with §6.10's speed menu + `gbuc_turbo`
  (risk **R1**, plan2-port §7). blocks/a2k keep their host tails (503/501) and hardware plays a2k,
  so §F2's acceptance question is unchanged.

- **Measured 2026-11-25 (plan2-port §4 P3 unit 1 — the AUDIO model, `src/audio.c` +
  `src/audio.h` + `src/board.c` + `src/libretro.c` + `src/diag.c`; knobs
  `GBUC_AUDIO_GOLDEN`, `GBUC_AUDIO_DCBLOCK`; provenance + divergence rows
  `THIRD-PARTY.md` §6 D20/D21/D22).** §6.5's first cut is built: the OCR2B write stream →
  **735 samples per frame at 44 100 Hz**, `y = (v-128)/512` in int16 units
  (`GBUC_AUDIO_STEP = 64`, so the mapping's full scale is ±8192 and NO volume value can
  clip), `gbuc_audio_enabled`/`gbuc_audio_volume` honoured (mute is censused: `muted = n`),
  volume > 100 clamped. The model subscribes to the ONE register the golden engine
  subscribes to — `AudioPlayer.js:44` is `AtmelContext.RAM[AtmelIO.OCR2B]` — has **no read
  hook** and **no bus veto**, and `src/libretro.c` fills the frame window (the frame BUDGET,
  266 666 cycles, not the cycles the CPU ran: a halted core keeps producing frames, plan.md
  §9 M4) and emits the batch.
  **What the corpus said before it was written** (`tests/probe_audio`, 120 frames, five
  titles): only `TCCR2A/B` + `OCR2B` are written (`TCNT2`/`OCR2A`: 0 writes); the library's
  own `begin()` values are `TCCR2A = 0x21`, `TCCR2B = 0x01` (`Sound.cpp:61-62`) =
  **phase-correct PWM, TOP = 0xFF, prescaler 1 → carrier 31.25 kHz**, which is the library's
  own comment ("30 kHz"); plan.md §6.5's `16e6/256 = 62.5 kHz` is the FAST-PWM derivation and
  the corpus registers do not select it, so unit 1 is **duty-only** and the mode-aware carrier
  is unit 2. Values: 11 distinct in blocks `{0,1,28,…,252}`, 9 in sndfx, max **252**; 128 —
  golden's zero point — is written by **nobody** (`==128 = 0` ×5); duty 0, the library's
  silence, is ~50 % of blocks' writes (431/854) and maps to **−8192**, the largest magnitude
  in the mapping. Cadence: max **18** writes in one frame, mean 7.12, gaps 10 000..50 000
  cycles for 817 of 853 → a level is held for tens of samples.
  **Both values of both knobs measured** (four builds, `EXTRA_CFLAGS=-DGBUC_AUDIO_GOLDEN=…
  -DGBUC_AUDIO_DCBLOCK=…`, `tests/probe_audio tests/games/<title>.hex 120` = the stream line
  + the model census, `tests/board_test` stage 16 green in all four): peak blocks **12 305**
  (0,1) / **16 093** (1,1) / **8 192** (DCBLOCK = 0, every title); rms 4 938 / 5 045 / 7 006;
  mean at `DCBLOCK = 0` is a **−4 970 DC** (blocks) … −6 712 (a2k) at idle, i.e. golden's raw
  mapping plays the library's silence as a full-scale negative rail, which is why `= 1` is the
  hardware side (the piezo of plan.md §2's schematics — Q1 2N2222, R10 1 k, D1 LL4148 — passes
  no steady current). The block is a 1/N settling, measured on a constant 7 936 drive: last
  sample of frames 2..8 = 3 966, 2 643, 1 982, 1 586, 1 322, 991 → 1/16 of the level after
  267 ms. `clip = 0` and `events_lost = 0` everywhere (256-slot window vs 18 measured).
  **Three semantics the corpus forced, each measured:** the per-frame fill **compacts** its
  pending writes (without it the array only grows: 598 of blocks' 854 writes were counted
  "lost" on a 120-frame run, 0 after the fix); a machine clock that moves BACK (the guest
  resetting itself, the blocks.hex press-A restart `tests/probe_restart` exists to name) drops
  the pending stream — `clock_back` is measured **0** on the corpus, so that is a safety net,
  not a corpus behaviour; and a write in the tail of a sample's window moves **that** sample
  (a real OC2B duty changes 16 µs after the OUT, inside one 362-cycle sample), which is also
  the sample the JS fill lands on. Golden's side has the `AudioPlayer.js:52-62` fill BACKWARD
  (a write at the last cycle paints the whole frame: `tests/board_test` stage 16 A2 separates
  the two sides with no arithmetic), its tail padded with the last value, and its fixed 362
  cycles/sample = **44 199 Hz**, 0.22 % fast against the 44 100 Hz the frame budget gives.
  **Gates:** `make -j8` warning-free on all four knob builds; `tests/run-tests.sh` rc=1 with
  the same two by-design halts (blocks 503, a2k 501 stalls, `PC=0x3FFE`) and the frame-hash
  stage still SKIPping (`tests/smoke` + `tools/freeze-golden.sh` land with P3's later unit);
  `tests/board_test` 384 checks 2 failures (377 on the golden-timing builds); the five 600-frame
  corpus numbers identical to the P2 record (blocks 159 999 934/0x152C, a2k 159 999 854/0x095A,
  braverats 159 999 842/0x0A4A, moumou 159 999 869/0x0016, sndfx 159 999 833/0x09B7) and to the
  same run with the model filling nothing (`--audio=0`): **the audio model moves no emulated
  cycle**. The §6.5 RMS column is live in `src/diag.c` (`audio w= … s= … muted= … lost= …
  rms= peak=`), measured 473 B of the 576 B summary line.
  **Open:** P3 unit 2 = the mode-aware duty from `TCCR2A/B` + `COM2B1` and the first-order RC
  of the piezo, calibrated per §10.5; the per-frame audio comparison against the golden engine
  (`tests/golden/golden_trace.js`, engines compared per frame, never per instruction);
  `tests/smoke.c` + `tools/freeze-golden.sh` (§10.1); and P3's acceptance bar, **sndfx
  recognisable on tg5040 with perf ≥ baseline** — a device run, with the device runs postponed
  per the parked note above.

- **Measured 2026-11-25 (plan2-port §4 P3 unit 2 — the MODE-AWARE DUTY + the §6.5 RC,
  `src/audio.c` + `src/audio.h` + `src/board.c` + `src/diag.c`/`diag.h` + `src/libretro.c` +
  `tests/probe_audio.c`; knobs `GBUC_AUDIO_MODE` (1) and `GBUC_AUDIO_RC` (0); provenance +
  divergence rows `THIRD-PARTY.md` §6 D23/D24, decisions `plan2-port.md` D19/D20).**
  **The decode** (`gbuc_audio_wave()`, DS40011 Table 18-8/18-9, the prescaler table upstream's
  `AtmelProcessor.cs:1574` uses): `WGM22..0` = `TCCR2A` bits 0/1 + `TCCR2B` bit 3 → modes 0/1/2/3/5/7
  decode to TOP (`0xFF`, `OCR2A`, `OCR2A+1`), the carrier in 1/100 Hz and the duty; `COM2B1:0` picks
  non-inverting `OCR2B/TOP`, **inverted** `(TOP−OCR2B)/TOP`, toggle → duty **1/2** (baseband silence:
  the toggle rate is far above Nyquist), and **0 = OC2B disconnected → the PD3 port pin**, read
  through the §6.3 ioport rule (`DDRD3 = 0` input with its pull-up ⇒ the level at reset is HIGH,
  duty 1.0, −… the +8192 rail); `WGM2 = 4/6` are **RESERVED**: no duty is claimed, the level is
  frozen and the writes are counted; `CS22..0 = 0` **freezes** the level (no compare match can move
  OC2B) and mode 0 is exempt (port operation needs no timer clock). `TOP = OCR2A = 0` is **counted**
  (`top0`), never divided by. The duty axis is Q16 and `y = (d − 1/2)/2`, which **is**
  `gbuc_audio_level(OCR2B)` when `d = OCR2B/256` — asserted over all 256 bytes, i.e. the mode axis
  contains unit 1 on the mode the corpus selects (the parity proof that unit 2 does not move unit 1).
  **Subscriptions**: the whole Timer2 group through `gbuc_timer_attach_ocr2()` — an API with no
  caller until this unit (the rule "an engine API with no caller is removed" is why it was kept:
  upstream wires a device to exactly those five registers, `AtmelContext.cs:254-291`) — plus
  `DDRD`/`PORTD`, so `PORTD` now has three write listeners (mirror + diag + audio, asserted).
  On `GBUC_AUDIO_MODE = 0` the extra subscriptions only COUNT: the stage asserts the same write
  sequence from the golden side (18 OCR2B writes → **18 events**, 12 TCCR2A/TCCR2B/OCR2A/DDRD/PORTD
  writes → **0**), which is what the knob means.
  **Carrier census, derived**: the corpus writes `TCCR2A = 0x21`/`TCCR2B = 0x01` → mode 1, TOP 0xFF,
  P = 1, non-inverting → **31 250 Hz** (`f=31250.00` in the `diag` summary line and in
  `tests/probe_audio`'s census), i.e. plan.md §6.5's formula reproduces the library's own "30 kHz"
  comment and its `16e6/256 = 62.5 kHz` is the FAST-PWM (mode 3) row, which this corpus does not
  select. `mode=1 d=0..256 dw=846/429/439/435/709` (of `w = 854/435/445/441/712` writes),
  `frz = 0`, `top0 = 0` on blocks/a2k/braverats/moumou/sndfx (`tests/probe_audio
  tests/games/<t>.hex 120`, 120 frames, house keys, four builds).
  **Both knob values measured, four builds** (`BUILDDIR=build/<knob>`, `EXTRA_CFLAGS` — the trap is
  that `tests/board_test`/`tests/probe_audio` are shared target names, so each build must delete
  them first or the knob does not reach the binary): stream peak **16 384** (mode axis, blocks,
  frame 0: the level +8192 the reset leaves on PD3 minus the DC mean −8192) vs **12 305** (golden
  axis), rms 5 024 vs 4 938, `clip = 0` everywhere; `RC = 14 490` (`1 − exp(−1/4)`, Q16, a 4-sample
  = 90.7 µs time constant, a 1.75 kHz corner) moves peak to **15 682** and rms 5 024 → **4 805**,
  and on the DC axis the first sample of a constant 4 608 drive is the filter's **first step**
  (7 399 from the +8192 rail, then 2 173) with `rc` converged to the level inside the frame; with
  `RC = 0` the same asserts land on unit 1's exact cancellation (out[0] = the level, then silence).
  The RC is shipped **inert** (`= 0`) because §10.5 forbids hard-coded guessing: the schematics name
  Q1 2N2222 + R10 1 k + D1 LL4148 and a "BUZZER/SPK", no capacitance, so the corner is a device
  calibration that is parked (`doc/device_runs.md`).
  **`tests/board_test` stage 17** (new): the decode table, the machine-level write sequence and the
  RC recurrence. Four facts it forced into the model, all measured before being asserted: switching
  to PWM **while the clock runs** lands the level on the duty the registers already hold (an event,
  not a silent switch); `CS = 0` freezes the level and the writes that need the clock are **counted**
  (`frz = 8` in the probe sequence) and make no event; lifting the freeze lands on the register state
  (`OCR2B = 24` from the frozen writes), **not** on 0; and `a.wave_changed` counts LEVEL changes, not
  writes (4 level changes out of 18 writes). `tests/board_test` 428 checks 2 failures at the shipped
  pair, 427 at `RC = 14 490`, 417/416 on the golden axis (the by-design `PC=0x3FFE` stalls, blocks
  503 / a2k 501). `make -j8` warning-free on five builds; `./tests/run-tests.sh` rc=1 with those two
  halts and the frame-hash stage still SKIP; the five 600-frame corpus numbers identical to the P2
  record (blocks 159 999 934/0x152C, a2k 159 999 854/0x095A, braverats 159 999 842/0x0A4A, moumou
  159 999 869/0x0016, sndfx 159 999 833/0x09B7): the mode decode moves **no emulated cycle**.
  Host perf (300 frames): blocks 75 396 282 AVR cycles/s = 471 % of 16 MHz, a2k 437 %. Device leg:
  `./build-tg5040.sh tg5040` → `AUDIT PASS` (libc+libm only, max `GLIBC_2.17`), `./make-pakz.sh
  tg5040` → `out/nextui.gbuc.tg5040.pakz` 126 034 B; the AVR cycles/s bar and sndfx's sound on the
  unit are device runs, parked by the owner (`doc/device_runs.md`). **Open:** the per-frame audio
  comparison against golden (`tests/golden/golden_trace.js`), `tests/smoke.c` +
  `tools/freeze-golden.sh` (§10.1), `k` calibrated on the unit (§10.5), and the ratification queue
  (plan.md §12: plan2-port D19/D20).

- **2026-11-25 — plan2-port §4 P3 unit 3: the audio model compared with the golden engine, PER
  FRAME, and the golden harness found to have decoded no app.** Ships
  `tests/golden/golden_trace.js --audio` (it instantiates the engine's own `AudioPlayer`,
  `Simulation.js:41`, whose ctor subscribes to `AtmelContext.RAM[AtmelIO.OCR2B]`, `AudioPlayer.js:44`,
  and flushes its own 4096-sample window at every frame boundary, `:26-41`), its `--script=c:v,…`
  mode (write OCR2B at given cycles, no CPU — the only comparison where both sides share values,
  cycles, anchor and step), `tests/probe_audio --perframe` (the same columns from our model) and
  `tools/audio-compare.sh` (join per frame, exact on first/last/min/max/peak/chg/tr, mean/rms as a
  delta). **(a) Parity, sample for sample.** Scripted six writes `(t0+0:252, +3620:0, +7241:140,
  +33000:0, +100000:252, +266665:112)`, `t0 = 10 000 000`, 735 samples: golden
  `AF f=0 n=735 filled=735 pad=0 first=-8192 last=-1024 min=-8192 max=7936 mean=465.7 rms=4889.9
  peak=8192 chg=4 tr=10:768 20:-8192 91:7936 276:-1024`; our parity build
  (`-DGBUC_AUDIO_GOLDEN=1 -DGBUC_AUDIO_DCBLOCK=0 -DGBUC_AUDIO_MODE=0 -DGBUC_AUDIO_RC=0`) prints the
  same line, and `tests/board_test` **stage 18** asserts it in integers (`sum == 342272`,
  `sq == 17574330368`, the four transitions with their positions/values). So P3's mapping and the
  backward fill are the golden engine's, not an approximation. Same six writes, other axes, measured:
  plan.md §6.5's forward grid → `chg=5 tr=9:-8192 19:768 90:-8192 275:7936 734:-1024` (mean 2952.5,
  rms 7613.4 — one grid point ahead of golden's, 362.81 against 362 cycles/sample); the shipped axis
  (`GOLDEN=0 DCBLOCK=1 MODE=1 RC=0`) → `chg=727`, −16128..13287, mean 3601.0, rms 7044.8 (the DC
  mean moves every sample). **(b) Corpus, per frame** (`tools/audio-compare.sh
  tests/games/<t>.hex 120`, keys A@30/A@42; parity build; our writes vs golden's:
  854/441, 435/433, 445/442, 441/439, 712/710 for blocks/a2k/braverats/moumou/sndfx): frames
  **identical** on first/last/min/max/peak/chg/tr = 20/87/87/87/8 of 120, mean/rms within
  (40, 60) = 25/93/90/94/23, mean-delta averages 1874.7/128.1/171.7/143.3/1524.5. a2k, braverats and
  moumou agree on 87 of 120 frames; blocks is the F1 axis (our core restarts the title, golden does
  not: 854 writes against 441), sndfx is the instruction-cost axis (a continuous tone, so its every
  transition position moves: 112 of 120 frames differ in `tr`). Golden's own window census explains
  its `pad`: blocks `filled_sum=22519 pad_sum=65801` — a real 4096-sample callback is
  1 484 352 cycles = **5.56 frames**, so the engine's own per-frame buffer is ~70 % `LastSample`.
  The shipped build is 0/120 identical on all five titles, which is what its three knobs mean.
  **(c) The harness bug (flaws §F10).** `golden_trace.js` passed the file as ONE string where
  `HexDecoder.Decode` walks LINES (`HexDecoder.js:31`, `Simulation.js:138`), so `byteCount !=
  data.length` (`:59`) returned on the first iteration and **no app word ever entered flash**: the
  golden side ran the BOOTLOADER for its whole history. Proof: five titles printed an identical
  `landing PC histogram: 0xFB7=5 0x16=3 0xFB9=3 …` and identical `writes_seen=448`; after the fix the
  decode census is per title (10039/5633/8980/3436 words) and the write counts differ per title. With
  the app in flash, golden's blocks `lit` is **986 = ours** (so F8's 1021-vs-986 gap is the
  bootloader's logo, not a panel divergence) and its per-frame lines show `v16=1` landings at PC=0x16
  (Timer1 COMPA), so "golden takes no interrupts" is void. F1 item 8 and §F8 carry re-dating notes;
  the golden-side re-audit of F1/F2/F8 is open work. Gates unchanged: `make -j8` warning-free on five
  builds, `./tests/run-tests.sh` rc=1 with the same two by-design `PC=0x3FFE` stalls (blocks 503, a2k
  501), `tests/board_test` on five knob builds, each in a **fresh** `BUILDDIR` (two combos in one dir
  reuse stale `.o` and give a mixed-knob binary — the unit-2 trap, measured again): 432 checks 2 failures
  shipped, 418 parity, 426 forward, 431 at `RC = 14 490`, 421 at `MODE = 0 RC = 0`; the frame-hash stage is
  unchanged. **Open:** flaws §F10's re-audit list, `tests/smoke.c` +
  `tools/freeze-golden.sh` (§10.1), `k` on the unit (§10.5), the device leg (parked), and the
  ratification queue (plan2-port D17-D20 + D25).

- **2026-11-24 — plan2-port §4 P3 unit 4: the §10.1 frame-hash harness exists and the snapshot is
  frozen with the operator's eyeball approval.** `tests/smoke.c` (built by `make`, run by the committed
  gate stage 4) + `tools/freeze-golden.sh` (self-generated snapshot to stdout only; the ASCII panel
  pictures are written next to the run; `--approve="…"` is required for a committable file, without it
  the header says NOT APPROVED; `--check` walks every frame and prints the diff index).
  `tests/golden/hashes.txt` is frozen at **600 frames**, input script = joypad A at frame 30, released
  at 42 (the harness's own, which is what stage 4 runs), approval recorded in the file's `# APPROVAL:`
  line. Hashes are **ours**: per-frame FNV-1a/32 of the composed 84×48 `0RGB1555` buffer, the fold of
  them (`fbhash`), FNV-1a/32 of the 1 KB EEPROM array, the integer rms of the frame's 735 samples,
  `cycles`, `halts`. **No wall clock is frozen** — `cycles_per_s`/`speed%` stay on the harness's `P`
  line, because §10.2's bar is the tg5040 number and a clock inside a hash file is a flaky gate; the
  `tests/golden/README.md` format line was updated to the measured summary (`… audio_rms=<int>
  cycles=<int> halts=<int>`) and the per-frame `@<game>` block is now documented there.
  Frozen numbers (house script, 600 frames): `fbhash 6E9BD7DC / 97A3D24C / BA310F22 / E56275F1 /
  31FBC756`, `eeprom 422F51C5` on all five, `audio_rms 2079 / 1632 / 1674 / 1664 / 5713`, `cycles
  159999934 / 159999887 / 159999900 / 159999899 / 159999810`, `halts 0` — the same five numbers the
  stage-5 baseline carries, so the harness adds a yardstick and moves **no emulated cycle**.
  Determinism: `tests/smoke tests/games/blocks.hex 600 --perf-out=0` twice → byte-identical (604 lines,
  38 533 B). `--selftest` A/B/C green on all five titles, with **B changed by a finding**: the A press
  on `sndfx.ino.hex` shows on the audio (rms 6444 vs 5177) and **never** on the panel (fbhash
  identical) — real Gamebuino behaviour, so "input is live" is now proved by panel **or** audio
  (§10.1's harness rule, AGENTS' "silent input is not proof").
  Knob A/B, both values, corpus: §6.10 mute (`--audio=0`, `--vol=0`) → `fbhash` identical, rms → 0 ×5;
  the audio axis (`GBUC_AUDIO_GOLDEN=1 DCBLOCK=0 MODE=0 RC=0`) → panel/EEPROM/cycles identical,
  rms 2079→6379, 1632→6511, 1674→6510, 1664→6509, 5713→5991, per-frame leg `first diff frame index 0`
  + `WARN knobs differ`. Gate legs: `./tools/freeze-golden.sh --check` → 600 frames compared per
  title, no diff frame, rc=0; the committed stage-4 block (extracted verbatim, `tests/run-tests.sh`
  unmodified) against the frozen file → five `ok:` lines rc=0; the knob build against it → WARN +
  MISMATCH rc=1. The full suite is unchanged at rc=1, exiting at the board glue stage (432 checks, the
  two by-design `PC=0x3FFE` stalls 503/501), so stage 4 runs out-of-suite until the owner rules on
  those two stalls. Per frame against golden (AGENTS: never per instruction) — blocks, A@30/release@42,
  90 frames: lit equal frames 0..33 (0, then 986), first divergence **frame 34** (golden 278 = the game
  screen; ours 0 for one frame, then 986 = our title restarts to the splash, flaws §F1), golden 286
  from frame 50; landing PC equal on 16 of 40 frames, which is chance, not agreement. Harness
  provenance and the divergence are recorded in `THIRD-PARTY.md` §6 **D26**. **Open:** the §F10
  golden-side re-audit (F1 item 8, §F2, §F8), the frame-34 restart-vs-start axis, `k` calibrated on the
  unit (§10.5), the tg5040 `sndfx` acceptance leg (parked), and the ratification queue.

- **2026-11-26 — plan2-port §4 P3 unit 5: the tg5040 braverats buzz, measured per frame; census only, no
  sample moved (decision D27, flaws §F11).** The owner's report: braverats in Simbuino4Web on the title,
  no presses = no sound ("correct"); the same title on tg5040 = repeating short buzzes faster than 1/s.
  **The title is not silent on the machine.** braverats writes `OCR2B` 469 times in 120 frames with no
  key pressed, `0x00`/`0xFC` alternating every 30 800 cycles from PC word `0x17F2` = byte `0x2FE4`, inside
  `ISR(TIMER1_COMPA_vect)` → the library's `Sound::generateOutput()`/`updateOutput()` (`Sound.cpp:455/:523`,
  `avr-objdump -b binary -m avr5 -D --start-address=0x2FC0` shows `sts 0x00B4, r24` then `reti`): a ~260 Hz
  square wave at amplitude 252 (volume 9 × 28). The source is `Sound::begin()`'s startup pattern, which
  `gb.begin()` starts on every channel (`Gamebuino.cpp:64-73`) before `ui.showTitle()`. Golden agrees:
  its own AudioPlayer, headless on the same hex, prints AC rms 7 681..8 056 in frames 1..34 — the golden
  model has the sound too, so the web app's silence is its own audio gate (`AudioPlayer.js:16-18`,
  `context.resume()` wired to the `#unmute` click; a suspended context never calls `onaudioprocess`).
  **Our stream is louder and shaped by our own filter:** the DC-block's running mean has a time constant
  of `dc_n` samples, which grows all run (88 200 = 2 s at 120 frames), so a step peaks at **16 384**
  (2× the mapping's ±8 192) and every sample of every frame differs — `chg` max **734** on all five
  titles, where golden's own AudioPlayer never exceeds **17** (measured on all five); `GBUC_AUDIO_DCBLOCK=0`
  measures 17..18 with peak 8 192 and joins golden exact on `first/last/min/max/peak/chg/tr` in **49/120**
  frames per title (`ac` delta mean 95..126, `tone` delta mean 8.4..9.4 Hz). The third axis is the device
  speed: at 35-37 % of real time ~21 frames/s × 735 samples = 15.4 k samples/s against the 44.1 k/s the
  device consumes, so two thirds of the buffer is empty at ~39 gaps/s. Added: `mean_frame`, `chg_frame`,
  `chg_max`, `tone_hz100` (derived `44 100·chg/(2n)`) and `gap_min/sum/max` in `struct gbuc_audio`,
  `gbuc_audio_ac_frame()`, `ac=`/`tone=` on both `AF` lines, `ACTOL`/`TONETOL` + a per-side max-`chg`
  summary in `tools/audio-compare.sh`, the audio columns on the INFO `perf:` line and a `WARN` above
  `GBUC_AUDIO_CHG_ALARM = 17` (3 lines, then a count) in `src/libretro.c`. Gates: `make -j8`
  warning-free; `tests/run-tests.sh` rc=1 = the same two by-design `PC=0x3FFE` stalls, `tests/board_test`
  **432 checks / 2 failures** (baseline, unchanged); `./tools/freeze-golden.sh --check` → "600 frames
  compared, no diff frame" ×5, rc=0 — the census moved no emitted sample. **Open:** the D27 ruling, the
  device leg in `doc/device_runs.md`, and §10.5's `k` calibration (the same leg as D20).

- **2026-11-26 — plan2-port §4 P3 unit 5b: the owner's second device log splits F11 into two axes, and the
  DC-block becomes a core option (D27 evidence, flaws §F11 items 4-5).** Log `doc/device-logs/
  GBUC-2026-11-24-braverats-buzz.txt.xz` (406 frames, logging on, no press until the exit, 37-38 % of real time
  throughout): the guest **stops writing OCR2B at frame 38** (w = 468 at f=37, 469 at f~78, zero for the last 368
  frames, `gaps max 9 827 165` cycles) and golden's stream is bit-exact `-8192` flat from there on, while our
  shipped stream keeps decaying for seconds (rms 1841 → 443, `chg` 47 → 1, `ac` 0..17). A new probe flag
  `tests/probe_audio --wav=FILE` dumps the emitted samples so the **pitch** can be measured — `tone =
  44 100·chg/(2n)` counts transitions, so 130 Hz and 1050 Hz both read 60 Hz at `chg=1`. Zero-crossing period of
  each frame: **130 Hz (f 1..3), 259 Hz (f 7..10), 513..525 Hz (f 13..37)** — the library's octave-ascending
  startup jingle — and the numbers are the **same on `GBUC_AUDIO_DCBLOCK` 1 and 0**, matching golden's transition
  spacing (169/85/42 samples). So the tune is in our stream on both sides; what the DC-block demonstrably adds is
  energy in the frames golden emits FLAT (`ac` 321/229 in f=4/5, 126/107 in f=11/12, 1..17 in the tail, golden
  0.0) at twice the mapping's peak, and `= 0` reproduces golden's flatness exactly (`chg=0`, min = max = -8192
  from f=38 on). Owner's ears on the device agree: real tunes at the right moments, **and an always-present buzz
  independent of the content** = the item-3 underrun, not the filter. Added: `gbuc_audio_set_dcblock()`
  (`src/audio.c/.h`, resets the running mean on a switch) wired to the new §6.10 option **`gbuc_audio_dcblock`**
  (enabled/disabled, default enabled = the shipped side), printed as `dcblock=` in the audio DEBUG line and the
  transition WARN; `src/options.c` `GBUC_NOPTS` 6 → 7; `tests/board_test.c` stage 16 A12 (7 checks: the ramp on
  a held level, the bit-exact flat frame on the raw side, the mean reset, the reset returns to the build default).
  Gates: `make -j8` warning-free; `tests/board_test` **439 checks / 2 failures** (432 + 7 new, same 2 by-design
  stalls); `./tools/freeze-golden.sh --check` all five titles "600 frames compared, no diff frame" — the runtime
  switch moved no emitted sample at the default. **Gate-constant change to ratify:** `tests/run-tests.sh` stage 2b
  now expects **7** options, not 6. Cross build + audit + pakz cut from this state
  (`out/nextui.gbuc.tg5040.pakz`), so the D27 A/B is a menu flip on one build.

- **2026-11-26 — plan2-port §4 P3 unit 6: F11's cause found — the frame's audio was handed over as MONO
  samples to a contract that counts STEREO frames (D28, flaws §F11 items 6-10).** The exclusion ladder's device
  nulls (DC-block side, `gbuc_audio_enabled`, `gbuc_audio_volume`, logging: the buzz is present with every
  combination, and it affects the game's sounds) plus "other cores and the native PICO-8 sound perfectly fine
  on this device" left the delivery framing as the only axis we own. `retro_audio_sample_batch_t`'s unit is a
  **stereo frame = 2 × `int16_t`, left then right** (docs.libretro.com, "Batch audio"); `src/libretro.c` passed
  its mono `int16_t g_audio[735]` with `num_frames = 735`, so the frontend read 735 `int16_t` = **367 stereo
  frames**: the frame's 16.7 ms of machine time reached the wire as 8.3 ms of audio (every frontend ring
  underruns twice per frame at any frame rate — the buzz), and a tune's odd samples went to one channel, even
  to the other (an octave low). Fixed in the glue: 16-byte-aligned `int32_t` pair buffer, `L = R =` the sample.
  New host instrument: `tests/hostview` reads each batch as a frontend does and prints the delivery census,
  `run-tests.sh` stage 2b gates it (`min 735 max 735`, `L!=R in 0 of …`); `tests/hostview --dwell MS` reproduces
  the device's frame rate on the host. Measured on braverats, 120 frames, **22.1 fps wall**: pace off →
  **37 %** of the audio the frontend consumes; `gbuc_audio_pace=on` → **95 %** (mean 1892 stereo frames/batch,
  max 2000 = 44 100 × the measured frame time), and at full speed pacing is inert (`735 frames/batch
  min 735 max 735`, mean RMS 4296.0 = the `off` run). Pacing clock = `CLOCK_MONOTONIC`: with the perf interface
  absent, libc `clock()` stood still during the dwell and the pacing never engaged (measured, and the reason
  `mono_seconds()` is separate from `wall_seconds()`). New §6.10 option **`gbuc_audio_pace`** (off/on, default
  **off** = the §5 stream), `GBUC_NOPTS` 7 → 8. Gates: `make -j8` warning-free; `tests/board_test` **439 checks /
  2 failures** (the two by-design `PC=0x3FFE` stalls); stage 2b green on all three wire formats with the delivery
  census. **Gate-constant change to ratify:** stage 2b now expects **8** options, not 7. Device leg to run:
  `doc/device_runs.md` (the buzz should now be gone at 60 fps-target titles; the 22 fps residual is R1's speed
  axis, `gbuc_audio_pace` is the mitigation on one build).
  **Confirmed on device the same day (owner, this build): the buzz is gone, and `gbuc_audio_pace=off` — the exact
  735-stereo-frame stream — sounds MORE accurate than `on`,** which is the expected direction (pacing duplicates
  samples to keep the ring fed). The shipped default stays `off`; §F11 is closed on device evidence, and the
  remaining symptom is game speed = the R1 speed axis, not audio.

- **2026-11-25 — plan2-port §4 P5: `src/state.c` exists; the §6.11 save state is 12 blocks of model
  state, 7 890 B shipped, flash EXCLUDED (D29, risk R10).** The §6.11 sketch is not a layout: it names
  `clkpr`/`mcucr`/`ocr0a/b`/`ocr1a/b`/`ocr2b` (none exists in `struct gbuc_ctx`) and omits SP/SPS, the
  timer0/1 cycle accumulators, `next_timer_event`, the EEPROM **model** (in-flight write + `eecr/eear/eeddr`),
  the pins and DDR (the panel's CE/RST live there), the LCD census counters, the audio queue/DC/RC state,
  SPI's `SPSR`/`SPDR`/`read_buffer`/subscribers, USART, `randn/rndh/eardy/sleeping/active`; and it
  contradicts itself on flash (its block list has 32 768 B, its bullet says flash is not included). Shipped:
  header (magic/version/rom_crc32/rom_size) + cpu, io (every register the models own), sram, **flash on the
  `GBUC_STATE_FLASH` axis only**, eeprom (array + model), eemod (the §6.6 flush tick), lcd, audio, spi, usart,
  board — measured **7 890 B** at `= 0` (shipped) and **40 658 B** at `= 1`; version **2**, because version 1
  is the header-only state that was in the tree and is refused with a message naming it. Hooks are
  re-attached after a restore (`gbuc_board_hooks_attach()`, new in `src/board.c`): the payload carries no
  pointers, and the `--nohooksattach` leg proves re-attaching changes **no** frame. A restore also re-opens
  and re-syncs the EEPROM file, because the state is the newer fact (D19). Acceptance, met and exceeded:
  `tests/board_test` **stage 19** = 481 checks / 2 failures (the baseline stalls 503/501) on **both** knob
  builds, with the five refusal legs (magic, version, truncated, no-buffer, ROM-crc), the refusal census, and
  the field-by-field proof that a refused restore changes NOTHING; corpus A/B on all five titles
  (`tests/probe_restart tests/games/<t>.hex 120 8=256 20=0 --panelhash --stateframe=60 --state=…`, then the
  same with `--restore=…`) gives **0 differing frames of 59 on every title, at 7 890 B and at 40 658 B**.
  Two rules this phase pinned for every future state work: the save point is the state **after** frame N, so a
  replay must resume at N+1 — restoring at N re-runs frame N and shifts the streams by one frame, which is
  all a "frame-106 divergence" was; and `ctx->frames` is not a replay fact, because `src/board.c` publishes
  its cumulative `frames_ran` into it every frame and board counters are deliberately not in the payload.
  **Gate tally moved:** `tests/board_test` 439 → **481 checks**, 2 failures unchanged.

- **2026-11-26 — plan2-port §2 D8 → plan.md §12 OD-8: SD emulation DEFERRED; the design study is written in
  `doc/sdcard.md`, no `src/` file built.** Measured (`tests/probe_restart <hex> 120 8=256 20=0`, the diag
  `sd:` column): five corpus titles 170–183 PB2 writes in 120 frames, **all `active=no`**; the OS apps are
  `active=no` as well (`LOADER.HEX` 62, `SETTINGS.HEX` 316, `PHYSICS.HEX` 36). What the `.SAV` files the
  owner asked about actually are: the **LOADER's** dump of the game's 1 KB EEPROM to `<8.3 game name>.SAV`
  in the card root (`saveeeprom.ino:15,46-56`), read back into EEPROM by `loadeeprom.ino:13-15,20-40`, with
  `list.ino:61-63` marking a tile that has one — i.e. **the §6.6 file's 1024 bytes in a second
  representation**, written by an app we do not ship, about *another* game. Games write EEPROM
  (moumou `ui.cpp:925-949`, braverats `ui.cpp:731`), not the card. Golden side: `SdDevice.cs`/`SdDevice.js`
  are byte-identical in shape and both **read-only** (`ImgFile` + `File.Open`/`Seek` per CMD17 in C#, a
  whole-image `Uint8Array` in JS), with the two JS-vs-C# answer axes (CMD8, CMD58 length) recorded; the
  guest's own driver demands more than golden answers (`SdSpiCard.cpp`: CMD0/CMD8/ACMD41/CMD58 init,
  `readCSD()` = CMD9 in every erase/write path, CMD24, ACMD23, CMD12). Accepted shape for the day it
  reopens: **shared `Saves/GBUC/sdcard.img`, one card per machine, not a folder, not per-ROM** — a
  folder-as-card would mean implementing FAT16 in the core while the guest already ships three FAT drivers.
  Also measured, and the reason no SD acceptance run exists: `LOADER.HEX` is blind on this core
  (`tests/probe_lcdpins /tmp/LOADER.hex 20` → `DDRC=00 PORTC=08`, `in_reset=1`, `ignored=4141`, `lit=0`; the
  image itself fits: 26 398 B, reset `jmp 0x5EA`). Gates: untouched (docs-only) — `make -j8` warning-free,
  `tests/run-tests.sh` rc=1 = the same two by-design `PC=0x3FFE` stalls (blocks 503, a2k 501).

- **2026-11-27 — flag registers as the GUEST writes them: implemented (sim-flaws F13), and the
  101STARS.HEX empty screen measured into a new open row F14.** The rule: TIFR0/1/2, PCIFR, EIFR
  and ADCSRA.ADIF are write-1-to-clear, SPSR.SPIF/WCOL are hardware-only, every other bit takes
  the byte written — so a guest `out`/`sts`/`sbi`/`cbi` can never arm a vector on a flag no
  hardware raised (this core has the full 26-row vector table, so the rule is load-bearing here
  in a way golden's 4-source dispatcher never needed: it knows only TOV0/TOV1, AtmelProcessor.js:
  204-248). Shape: `src/ctx.c` keeps the table + `gbuc_io_write_guest()`, the guest funnels are
  `src/cpu.c` OUT/SBI/CBI and `gbuc_mem_write`'s I/O branch, and the models keep `gbuc_io_write()`
  as their verbatim store (`src/spi.c`, `src/usart.c` raise flags through it; `src/usart.c`'s own
  UCSR0A bit rules are untouched). UCSR0A stays out of the table for that reason.
  Gate: `tests/cpu_test` **stage 10** (278 checks, 0 failures), `make -j8` warning-free,
  `tests/run-tests.sh` rc=1 = the same two by-design `PC=0x3FFE` stalls. Measured with the change
  stashed and restored: stage-5 cycles 159999934/159999854/159999842/159999869/159999833, the two
  halt lines (blocks 503, a2k 501) and `board_test: 481 checks, 2 failures` are **identical** — the
  rule changes nothing observable on the §10.4 corpus, and nothing on 101STARS either: the
  `__bad_interrupt` reboot chain it was opened with is recorded as NOT reproducible (F13 carries the
  commands: `probe_irq … 300 --writes=100000` shows the only TIFR2 write as `pc=0x288F TIFR2 00 -> 00`;
  `probe_restart … 120 8=256 20=0` gives `reset-area landings=0` on both sides).
  F14 is the open row: golden draws that title (`node tests/golden/golden_trace.js tests/games/
  101STARS.HEX 30 42 60` → `lit=1032` from frame 1, app decoded `ok=true`), our core stops at one
  frame's picture (`sent=504`, `lit=0`, panel `mode=blank`, `ce_high=88924`), the title turns Timer1
  off itself (`TCCR1B 09 -> 00` at PC=0x233C, in a path that stores 4-byte values through pointers
  landing on data 0x70/0x80 = TIMSK2/TCCR1A-C), arms no INT0/PCINT (EIMSK/EICRA/PCICR/PCMSK = 00),
  has no `SLEEP` opcode, and waits on a Timer2 that this core does not count (`TCCR2A/B=21/01`,
  `TCNT2=00`, `TIFR2=00` — `src/timer.c` forwards the Timer2 group to the audio model only).
  `tests/probe_irq` grew the census that found this: it now watches EICRA, PCICR, PCMSK0..2 and
  PIND/PORTD/DDRD alongside EIMSK/EIFR/PCIFR. Ratification queue: the W1C rule as a §12 decision
  (datasheet-rule class, with F9's Timer2 gap as the neighbouring open item).

- **2026-11-28 — plan2-port §2 D30 → plan.md §12 OD-9 (owner's ruling): the step loop BATCHES; written as the
  axis statement + the performance decision, no `src/` change this turn.** The axis: the machine side (CPU/ctx/
  bus/timer/ioport/opcode legality) is frozen as translation-complete; the model layer is closed by literal
  translation of the MIT vendor C# (OD-7's `UpdateInterruptFlags` precedent generalized: one upstream class per
  C file, `VendorFile.cs:line` comments at each translation site), the golden JS used only where the C# is
  silent, and the reference engine's **timing** never ported. Measured on `tests/games/101STARS.HEX`, 200 frames
  = 53 333 400 emulated cycles, host: `tests/hostview build/gbuc_libretro.so tests/games/101STARS.HEX 200 /tmp/hv`
  → **1.580 s = 33.8 M AVR cycles/s**; `tests/probe_restart tests/games/101STARS.HEX 200` → 1.838 s = 29.0 M;
  `node tests/golden/golden_trace.js tests/games/101STARS.HEX -1 -1 200` → **0.611 s = 87.3 M cycles/s** — the JS
  engine runs **2.6× our C core**. Device for the same axis: 6.00/5.81/5.68 M cycles/s = 37/36/35 % of real time
  (`doc/device_runs.md` head), i.e. under §10.2's ≥ 16 M gate, so §11 R1/R4's turn #51 contingency is authorised
  and the batch is tried **before** `gbuc_cpu_speed`/`gbuc_turbo` (a batch costs no clock fidelity, those do).
  **Where the time goes** (gprof: `make clean && make EXTRA_CFLAGS="-pg -O1" && make tests/probe_restart
  EXTRA_CFLAGS="-pg -O1"`, run in a writable dir, `gprof tests/probe_restart gmon.out`; 200 frames, 1.30 s sampled,
  `gbuc_cpu_step` called 37 212 504× = once per instruction, 186 k instructions/frame, 1.43 cycles per
  instruction): `gbuc_cpu_check_interrupts` **0.41 s self = 31.9 %** at 37 212 504 calls (one per instruction),
  `gbuc_cpu_step` 0.42 s = 32.7 %, the probe harness's `main` 21.5 %, `gbuc_flags` 4.6 % (19 273 274 calls),
  `gbuc_sreg_set` 2.3 % (19 319 665 calls), `gbuc_irq_rearm` 153 689 calls. That is exactly the cost golden
  amortizes: `Index_files/AtmelProcessor.js:179-193` `RunTo` = `do { UpdateTimers if Clock >= NextTimerEvent;
  CheckInterrupts; for (i=0;i<64;i++) InstrTable[PC](); } while (Clock < lastCycle)` over a **per-PC** handler
  array built once by `InitInstrTable` (`:85-95`), `Skip` (`:264-266`) the 1-cycle nop for unmapped words. The
  licence source has no such loop: `vendor/simbuino/src/Simbuino.Emulator/AtmelProcessor.cs:125-153` `Step()` runs
  **one** instruction with the timer + interrupt work inside it and `AtmelContext.cs:87-92` advances timers +
  registers per call — so the 64-batch is a Simbuino4Web performance decision, not upstream's model, which is why
  it is booked as a divergence (`THIRD-PARTY.md` §6 **D30**) with `GBUC_STEP_BATCH = 1` keeping the licence-source
  side. The same run dates golden's frame overshoot (`node /tmp/gt_count.js tests/games/101STARS.HEX 20`, a copy
  of `golden_trace.js` wrapping `simulation.Step` + the LCD writes): frames of **266 688 / 266 745 / 266 767
  cycles** against the 266 667-cycle budget (21/78/100 past it) from 3 074 / 3 592 / 3 334 harness iterations per
  frame ≈ 64 instructions each. Gates: untouched (docs-only) — `make -j8` warning-free, `tests/run-tests.sh` rc=1
  = the same two by-design `PC=0x3FFE` stalls (blocks 503, a2k 501).

- **2026-11-28 — plan.md §12 **OD-10 implemented** (the LOADER vector at flash word 0x3FFE): **first `tests/run-tests.sh`
  rc=0 in this project** — `board_test 481 checks, 0 failures` (was 481/2), `cpu_test 278/0`, 123/0 in the ihex/lcd/audio/
  eeprom/state/unit rows, and **all golden frame hashes match** (blocks/a2k included: the two by-design `PC=0x3FFE` stalls
  are gone). Measured, in order: (1) the loader-call idiom `EFEE E3FF 9509` = `ldi r30,0xFE / ldi r31,0x3F / icall` is
  **per ROM** — blocks byte 0x1CD0, a2k 0x1774, 101STARS 0x471A; braverats/sndfx none → the decision belongs in the core
  (`gbuc_board_find_loader_call`), not in `launch.sh`; (2) with `bootlen=2048` word 0x3FFE **is the reset vector**, and
  golden's `Bootloader.js` and `~/Arduino/hardware/gamebuino/bootloaders/gamebuino_boot/gamebuino_boot.hex` are
  **byte-identical over 0x7800..0x7FFF (2048/2048)**, both full 0x0000..0x7FFF images, the word = `1A CD` =
  `avr-objdump`: `rjmp .-1484` → **byte 0x7A0A** (the loader code), so an app-only image's erased `0xFFFF` is what halts
  the app inside `Gamebuino::changeGame()`; (3) shapes: `shim` = **our own** `ret` (word `0x9508`) when the vector is
  erased, `bios` = the **user's** file (`<sysdir>/gamebuino_boot.hex`, then `<sysdir>/GBUC/gamebuino_boot.hex`) decoded
  first with the app decoded over **its own window 0x0000..max_addr, 0xFF bytes included** — the pre-fix rule "non-0xFF
  wins" corrupted the app's own 0xFF bytes and sent blocks/braverats to `lit=0` (measured, fixed same day); (4) 600-frame
  bar per mode in §12 OD-10's table: `shim` fixes blocks (lit 223→439) and a2k (223→439), `off` keeps both halting,
  `bios` matches `shim` on the panel because the loader then needs SD (OD-8 P4, deferred); 101STARS `lit=0` in all three.
  **Correction from the device log the owner recorded with this build**
  (`doc/device-logs/GBUC-2026-11-25-101stars-notitle-new-emu.txt`, 5.0 MB, 621 frames, 4.04 M cycles/s = 25 %,
  `halted=0 stalls=0`, `lcd blank lit=0 sent=504`, options line `loader=0`, 2 × `GBUC: loader: shim`, **0** ×
  `GBUC: loader: missing`, **0** HALT, **0** `RST low`): the idiom report line **never printed**, because the scan
  asked for `0x9500` while AVR `icall` is **`0x9509`** (corpus bytes `09 95`, `avr-objdump -b binary -m avr5` =
  `icall`). Fixed in `src/board.c` the same day; the log line now prints on host for blocks (0x1CD0) and 101STARS
  (0x471A) and stays silent for braverats. Gate: **`board_test` stage 20** (the three measured addresses, the two
  negatives braverats/sndfx, and the shim/policy trio at word 0x3FFE) → **489 checks, 0 failures**. The same log
  shows the run is NOT a loader failure: 621 frames with no halt, the panel census `lit=0 sent=504`, VOP writes only
  in frame 1 (62 of them, the library's contrast ramp), then a steady ~74 display-control writes per frame
  (0x03 24343, 0x02 17133, 0x07 1805, 0x0E 1804, 0x06 902 = §F14's mis-framed byte stream). Nothing in the core's
  stream has a ~75-frame (≈ 5 s wall at 25 %) periodicity, and the log's tail is a second `retro_load_game` plus the
  unload — so the two blinks the owner saw have no core-side periodic event to match them: this row stays open.

  **Same day, three more measurements.** (a) `ihex_load()` keeps a LOCAL census, so the caller's
  `keep_boot = 1` was ignored: `gamebuino_boot.hex` overlaid only **18496** of its **20472** non-0xFF bytes and word
  `0x3FFE` stayed `0xFFFF` with the file present. `keep_boot` is now an input flag seeded from `out->keep_boot`
  (`src/ihex.{h,c}`) → overlay **20472** bytes, vector **`0xCD1A`** (`rjmp` → byte 0x7A0A). Gate
  `tests/ihex_test` **+6 checks → 129, 0 failures** (`keep_boot` 0 vs 1 at `0x7FFC`). (b) With the file really
  overlaid, `blocks` does **not** halt and ends `lit=223` where `shim` gives `lit=439`; no mode ever ends a frame
  with PC in `0x7800..0x7FFF` in 600 frames, and moumou (no idiom) lands at `PC=0x3FFE` too — so the idiom is a
  compiled-in fact, not the proven path of these halts, and `shim` is the better default for this corpus
  (measured, `tests/hostview … --opts gbuc_loader=bios|shim`). (c) Owner's request "I expect the emulator to exit"
  → 4th menu value **`gbuc_loader=require`**: overlay like `bios`, and if the file is absent log
  `GBUC: loader: missing`, send `SET_MESSAGE`, then after one complete frame request
  `RETRO_ENVIRONMENT_SHUTDOWN` (`src/libretro.c`, `tests/hostview` prints the request). Measured host-side:
  `require`+no file → `core message: GBUC: needs Bios/GBUC/gamebuino_boot.hex` + `core requested
  RETRO_ENVIRONMENT_SHUTDOWN`; `bios`+no file → log line only, keeps running. Device-side, what minarch does with
  `SHUTDOWN` and whether `SET_MESSAGE` renders are **unmeasured** — `require` is the probe for both.
  Gates after all of it: `make -j8` + `tests/run-tests.sh` **rc=0**, ihex 129 / cpu 278 / board 489 checks, 0
  failures, golden hashes match; clean cross build 0 warnings.

  Code: `src/ihex.c` `keep_boot` + `bytes_kept_boot`/`boot_min_addr`/`boot_max_addr`, `src/board.{h,c}`
  `GBUC_LOADER_VECTOR`/`GBUC_LOADER_SHIM`/`gbuc_board_find_loader_call`/`gbuc_board_loader_shim`/
  `gbuc_board_set_loader_shim` (applied by `gbuc_board_load_flash`, so probes and device run the same machine),
  `src/options.{h,c}` **9th** option `gbuc_loader = shim/bios/off` (default shim; `tests/run-tests.sh`'s option-count
  constant 8→9 — a **count** constant, not an acceptance change), `src/libretro.c` `loader_overlay_bios()` + `g_app`
  (the app decodes alone, so the ROM identity crc32/size stays the game's), log contract line `GBUC: loader: missing …`
  which `launch.sh` (§7) keys its post-exit `show.elf` sentence on — **no pre-launch nag**. Licence: GPL-2.0+ Optiboot
  image is input only, **zero bytes shipped or embedded**; `THIRD-PARTY.md` §6 **D31**. Unmeasured on device: `show.elf`
  argument shape, `RETRO_ENVIRONMENT_SET_MESSAGE` rendering.

- **2026-11-26 — plan.md §12 OD-11 RATIFIED (no bootloader, `shim|off` only) + OD-12 opened (the settings page).**
  Owner's ruling: "the active game doesn't need loader routines `load_game()`; we won't support `change_game()` —
  everything is on libretro, including `*.eeprom` read/write". Measurements that decide it (host, `make -j8` clean,
  `tests/run-tests.sh` **rc=0, halts=0 on all five titles**, golden hashes match): (1) **C is the only door** — the
  library's only `changeGame()` caller is `Gamebuino.cpp:150-151` in the title-screen loop, and with no key the vector
  is never reached: `--watchpc` 0 hits in 600 frames for blocks (`0x0E68`), a2k (`0x0BBA`), moumou (`0x3FFE`),
  101STARS (`0x238D`); with `5=512` (joypad bit 9 = C) blocks hits and continues `lit=439`, a2k hits twice
  (`lit=439`), moumou hits once **by `icall` with `Z=3FFE`** (it carries **no** idiom) `lit=439`, and **101STARS
  stays 0 hits** with and without C — §F14 is untouched by this decision. (2) `write_flash_page` (word `0x3FFD`):
  **zero call sites in all six ROMs**, none in the library. (3) The 2015 library has **no SD code at all** (the two
  printed strings only) → **OD-8 P4 closed, not deferred**; `.SAV` dies with the LOADER; §6.6's per-ROM `.eeprom`
  (moumou `w=123 r=41 ok=13` in the gate) is the persistence axis and is unaffected. (4) Drop the **file**, keep the
  **word**: `off` leaves `0xFFFF` → blocks/a2k halt `lit=223`; `shim`'s own `0x9508 ret` → `lit=439`. (5) Number
  correction, measured two ways: the `1A CD` at word `0x3FFE` is `rjmp imm7=-742` → word `0x3D19` = **byte `0x7A32`**
  (`avr-objdump` prints `; 0x7a32`), where the code is `load_game()`'s body (`cli / clr r1 / X=0x08F7 / copy 9 /
  EEAR=0x08F6 = RAMEND-9 / rcall load_file 0x7C8E / rjmp reboot 0x7A04`, `gamebuino_boot.c:709-723`); the earlier
  `0x7A0A` in OD-10, plan2 §2 D31, THIRD-PARTY §6 D31 and flaws §F14 is superseded. (6) Stated machine: **GBUC = a
  console with no card and no LOADER.HEX**, the library's own documented fallback; unmodelled and now out of scope —
  SPM/RWW self-programming, the WDT-16 ms reset, the `SP=RAMEND-9` repoint, SD/FAT16. **OD-12 opened for the owner's
  ruling:** all six ROMs read `SETTINGS_PAGE` `0x7780..0x77A6` (`ldi r30,0x80 / ldi r31,0x77` at 101STARS `0x49EA`,
  a2k `0x1BAC`, blocks `0x2600`, braverats `0x30BC`, moumou `0x2C66`, sndfx `0x0DF2`) — a page `SETTINGS.HEX` writes
  (app flash, **not** the boot section), erased in our images → `settingsAvailable()` false → compiled defaults.
  Options (a) accept erased / (b) 128-byte data overlay / (c) core options materialised into the page. Date source:
  the host clock (`date` = 2026-11-26), per the owner's rule "use current date for doc changes today".
- **2026-11-26 — plan.md §12 **OD-11 implemented** (same date as the ruling; docs first, then code, per the owner's
  "proceed"). Removed: `loader_overlay_bios()` and its file-path strings (84 lines out of `src/libretro.c`), the
  `require` mode's `SET_MESSAGE` + `RETRO_ENVIRONMENT_SHUTDOWN` path in `retro_run()` (with its unmeasured device probe),
  `GBUC_LOPT_BIOS`/`GBUC_LOPT_REQUIRE`, and `launch.sh`'s `grep "GBUC: loader: missing"` + `show.elf` sentence (its
  trigger line is now unprintable). Kept: `gbuc_loader = shim|off` (menu `LOADER vector`, default `shim`; option count
  unchanged at 9), `gbuc_board_set_loader_shim()`/`gbuc_board_find_loader_call()` reporting, `src/ihex.c`'s `keep_boot`
  contract (no caller in the shipped path, gated by `tests/ihex_test`), the pak's empty `Bios/GBUC/` as convention.
  **Gates:** `make -j8` warning-free; `tests/run-tests.sh` **rc=0** — ihex **129/0**, cpu **278/0**, board **489/0**
  (stage 20 untouched), lcd pass, five titles **halts=0**, **all golden frame hashes match**; tg5040 cross build
  **0 warnings** + `tools/audit-so.sh` **AUDIT PASS**; `tests/run-tests.sh` gains a check that the `gbuc_loader` menu
  line carries `shim`+`off` and **no** `bios`/`require` on all three wire-format versions. **Licence proof on the shipped
  object:** `strings build/gbuc_libretro.so | grep -i gamebuino_boot` → **empty**. **Behaviour bar reproduced exactly**
  (`tests/hostview build/gbuc_libretro.so tests/games/blocks.hex 600 --opts gbuc_loader=<mode>`): `off` →
  `PC=0x3FFE halted=1 stalls=503 lit=223`; `shim` → `halted=0`, `lit=439/986`, 52 M AVR cycles/s.

- **2026-11-30 — the golden JS engine's `jmp` decode is off on every corpus ROM (sim-flaws F15); our decode is
  the one Binutils agrees with.** All six `.hex` reset words are `0C 94 lo hi` = `jmp k`, target = the second word
  as a **word** address (`avr-as`/`avr-objdump` print it as a byte address: `jmp 0xd98` = word `0x6CC`). Measured
  landing word, per ROM: true / ours / golden = `0x0314`/`0x0314`/**`0x0323`** (a2k), `0x0273`/`0x0273`/**`0x0282`**
  (blocks), `0x041D`/`0x041D`/**`0x042C`** (braverats), `0x0295`/`0x0295`/**`0x02A4`** (moumou), `0x014E`/`0x014E`/**`0x015D`**
  (sndfx), `0x06CC`/`0x06CC`/**`0x06DB`** (101STARS); on a hand-built program with target `0x0100` golden lands at
  `0x013F` (**+63**) where we land at `0x0100` — so golden's offset is not constant, it is a decode bug
  (`AtmelProcessor.js:1016`, the 22-bit-PC `k` form), and the +15 word is the `.data` copy loop's **branch test**
  (`cpc r27, r17`) with the loop's setup words skipped. Consequence for §10.1 and every behaviour comparison: on
  **all** titles golden's app never runs its own startup set-up (its `.data`/`.bss` init and ctors run with engine
  leftovers; golden's reset also leaves `SP = 0`, visible on the probe as `SP=0000`), which is what §F14's disjoint
  call-target census and frame-0 state split are. Fidelity order (real hardware > golden > invent) settles it: **no
  change to `src/cpu.c`** — our row `{ 0xfe0f, 0x940c, "jmp", GBUC_OP_JMP, 2, 3 }` (`src/cpu.c:230`) matches the
  toolchain and the chip. Probe: `tools/enc/probes/jmp-landing.s` (host-side, not shipped). Gate unchanged and green
  after the measurement: `make -j8` warning-free, `tests/run-tests.sh` **rc=0**, 10 frame-hash rows (5 erased +
  5 `page:`) match.

- **2026-11-30 (b) — §F6 input reading corrected; §F14 gains a first-divergence address.** (i) The owner's second
  101STARS device run `doc/device-logs/GBUC-2026-11-26-101stars-notitle-new-emu3.txt.xz` (the union-input build, frames
  0..187, 25 % speed, panel `0 lit, vop=96, data=504, 1 frames sent`) behaves like the previous one. Both logs print
  `keys: B=00 C=00 D=10 -> PINB=DF PINC=FB PIND=E7` (6× emu2, 9× emu3): **the presses did reach the keypad model and the
  app's `PIND` read in both builds**; `pad=0x0000` is a *sampling* artifact (a perf line is one line per 60 frames,
  `GBUC_PERF_LOG_FRAMES`, `src/libretro.c:64`). So the MASK ∪ per-bit union shipped this morning is **defensive
  hardening**, host-proven only (`tests/hostview --mask off`), not a measured device fix; §6.9 and sim-flaws §F6 say so,
  and keep/revert is the owner's call. (ii) Golden lights the **same** `.hex`: `node tests/golden/golden_trace.js
  tests/games/101STARS.HEX -1 -1 20 --peek=0x712` gives `lit=1032` with `peek0x712 = 0x0114→0x0125→0x0135→0x0145`, where
  our core has `lit=0` and `0x0712:0x0713` never written in 600 frames. Frame 0 ends with **identical** SRAM in both
  engines; at frame 1 **165 bytes** differ, first at **`0x194`** (right after the settings blob, §6.11): golden holds
  text-like bytes, ours holds small integers plus `FF` (erased flash). Tool: the `--sramdiff` twins
  `tests/probe_draw tests/games/101STARS.HEX 12 --sramdiff` and `golden_trace.js … --sramdiff` (sim-flaws §F14 item 8).
  Gate unchanged and green: `make -j8` warning-free, `tests/run-tests.sh` **rc=0**, 10/10 hash rows.

- **2026-11-30 (c) — C-B closed; golden's `lit=1032` is not the title screen.** The "golden has a live cursor at
  `0x0712`" reading was mine and is withdrawn: `--peek=` prints a 32-bit LE word, so `peek0x712=0x01140000` is
  `0x0712:0x0713 = 0` plus the `0x0714:0x0715` counter (`0x114→0x125→0x135→0x145`); golden's `--peek=0x710` confirms
  `0x0712 = 0x0713 = 0`, same as our core, and the `--watchaddr=0x710` twins show that high half change **0** times in 60
  frames in both engines. The seeding test (`tests/probe_restart --poke=ADDR=VAL`, probe-only): seeding `0x048A` is
  re-zeroed in frame 0 by the app's own `.bss` clear (`048A0000->04000000 @pc=0x06E1`), and no seed (`0x048A`, `0x0400`,
  `0x050A`) changes the panel (`lit=0`, 504 bytes, 120 frames). So the null base is faithful to the app and is **not** the
  mechanism of the blank panel; golden's constant `lit=1032` is its own panel model holding the frame-0 page (golden takes
  no interrupts, §F8). The frame-1 divergence at `0x194+` (165 bytes) stands as measured (sim-flaws §F14 items 8/8b).
  Gate unchanged: `make -j8` warning-free, `tests/run-tests.sh` **rc=0**, 10/10 hash rows.

- **2026-11-30 (d) — the owner's "empty screen, blinking every 5 s" on 101STARS is measured, and the LOADER option is
  inert for it.** The blink is in our panel stream: the 2026-11-26 device log prints the mode per frame — **blank 505 of
  507 frames**, one-frame flips at 228/263/355/390/436 = spacings 35/92/35/46 frames = **2.3–6.1 s wall** at this title's
  25 % (sim-flaws §F14 addendum 2026-11-30). The byte that decides the mode is `0x00`: 546–756 per frame (census
  `nop00=990121` in 1800 frames, `tests/probe_panelstream`, new dev probe, reads the P0.6 census only), and
  `gbuc_lcd_command()` decodes it as display-control 0 = blank — the branch `src/lcd.c` already names as our divergence
  from upstream (`LcdDevice.cs:262-264` = NOP) and from the chip (Display Instruction needs base bit `0x08`). Knob
  `GBUC_LCD_NOP00_NOP` measured both ways: knob 1 → 101STARS `0 blank` (mode all-on, TD bit of the 5 Function-Set bytes),
  five gate titles **unchanged** (`nop00=0`: they send no `0x00` command byte) and **all 10 golden hash rows match**.
  Shipped default stays **0**. It fixes the blank, not the content: `lit=0` with the mode forced, `data=504` = one page
  (zeros) in 1800 frames. LOADER: `--settings=defaults --watchpc=0x3FFE,0x238D` → the vector and this ROM's idiom are
  **never executed** (300 and 1800 frames), so `shim` vs `off` cannot change 101STARS; blocks' idiom word `0x0E68` gets
  0 hits too, so the watch is not the limit — only a C press reaches the vector (OD-11 above).

- **2026-11-30 (e) [host session 2026-11-26] — the owner's ask ("show the title, compare with the JS engine") measured per
  frame against the JS engine: our core DRAWS the title; the page that carries it is never sent.** New dev tools: the probe
  `tests/probe_fbwatch.c` (samples a RAM range per step and names the store PC) and four flags in the golden harness
  `tests/golden/golden_trace.js` — `--lcdstream=1` (byte census at `SPI.OnReceivedByte`, split by the *pins*: SCE = port C1
  drops the byte, DC = port C2), `--streambytes=N`, `--frange=LO,HI`, `--pcstats`. Measured (sim-flaws §F14 addendum 2026-11-27,
  repro commands there):
  1. Golden's frame 1 IS the title (`--fbdump=1`: "101 STARS" + ship + "Press Start", `lit=1032`).
  2. Its frame-1 stream = 1006 data bytes = a 504-byte zero page + a 504-byte **content page that equals guest SRAM
     0x50D..0x700 byte-for-byte** — the Classic library's 504-byte Display buffer, at the same address in our machine.
  3. Streams per frame: frame 1 — golden `data=502, 329 non-zero, pixels_changed=1032`, ours `data=504 all zero, lit=0`;
     golden then streams the drawn page again in frames 5 and 8 and **sends nothing** in 3/4/6/7/9, ours streams
     ~750 command bytes every frame. **The gap is the second `update()`, not the drawing.**
  4. Our core writes that same buffer with the same `drawPixel` bit ramp: frame 0 **277 stores, 0 zeros, valsum 12190**,
     frame 1 **680 stores, 0 zeros, valsum 42177** (`tests/probe_fbwatch tests/games/101STARS.HEX 3 --settings=defaults`;
     golden 242 / 775 stores, writer PCs `0x1EFC..0x1F2B`, `0x6F7..0x735`). The title is in our RAM; it is missing from the wire.
  5. Tick: golden lands at word `0x16` (Timer1 COMPA) **944 in frame 1, 952 in frame 2**, 0 in frame 0; ours 0 from frame 2.
  6. The state that parts is the app's object pointer at word `0x2BC9` (byte `0x5792`): golden **Y=0x4D8** (in `.bss`, 0x35
     below the buffer), ours **Y=0x18A/0x1D8** (inside the `.data` copy region). RAM at `0x1D8`/`0x4D8` is identical in both
     (`--peek`), and the millis pair `0x0710..0x0713` tracks (ours 15/31/49/65, golden 16/32/49/66) — a register/call-argument
     split, not a memory-image split. In frame 0 our tween routine scribbles 8 bytes over its own strings at `0x194..0x19B`
     (`pc=0x1B9C..0x1BA8`, `Z=0x194`, `Y=0x18A`); golden touches `0x194` only from the `.data` copy loop.
  7. `GBUC_LCD_NOP00_NOP` re-measured on 101STARS: knob 1 and knob 0 give **the same row-for-row census** (`lit=0` in both) —
     the mode axis cannot produce the title; default stays 0 (the owner's ruling stands).
  Gate: `make clean && make -j8` warning-free + `tests/run-tests.sh` **rc=0, halts=0, all 10 golden hashes match** (a dirty
  `build/` from the knob-ON experiment had produced a false-red panel stage — rebuild before believing a red gate).
  F15's caveat applies: this golden engine enters the app 15 words past the reset `jmp`, so it proves the app *can* paint
  this screen and names the buffer/ramp/tick regime; it is not a frame-0 state reference. Next (§F12 discipline): bisect the
  call argument — our `Y=0x18A/0x1D8` vs golden's `Y=0x4D8` at word `0x2BC9`, up the return chain through byte `0x4B20`.

- **2026-11-30 (f) [host session 2026-11-26] — byte-level SRAM diff at every frame boundary; §F14's "frame 0 is identical"
  is measured false, and the settings-page axis is out (sim-flaws §F14 addendum 2).** Twin flags `--sramdump=N` added to
  `tests/probe_draw.c` (full 2 KB SRAM as one hex line at a frame end; `--peek=` uncapped 8 → 640 words) and
  `tests/golden/golden_trace.js`, so an engine-vs-engine state comparison is one `diff`. Measured on 101STARS
  (`--settings=defaults`): frame ends differ by **163 / 439 / 311 / 235** bytes in frames 0/1/2/3, **first divergence 0x194 in
  every frame**; stable clusters `0x194-0x1A1`, `0x1BC-0x1D3`, `0x1E4-0x1F8` (the app's copied strings — ours destroyed,
  golden's intact) and `0x494-0x49A`, `0x4BC-0x4C9`, `0x4CE-0x4D7`, `0x4E2-0x4F6` (the `.bss` region bracketing golden's
  object at **0x4D8**, where the same routine's stores land on golden's side); the stack region `0x8AD-0x8DB` (42 bytes)
  differs from frame 0; the frame buffer's *content* diverges from frame 1 (7 → 253 → 126 → 52 bytes) — both engines draw,
  they draw different pictures.
  Axis ruled out by measurement: the **settings page** — `probe_panelstream … 12 --settings=erased` and `--settings=defaults`
  print the same rows (golden's flash at 0x7780.. is erased 0xFF, ours is the OD-12 page; nothing in this window moves).
  Code-shape fact: our core executes the virtual-`update()` prologue at byte `0x4ADC` (word `0x256E`) in frame 0 with
  `r24:r25=0x048A`, `Y=0x0D96` — **past SRAM's top 0x08FF** — reached only via `icall`/`ijmp` (nothing calls it: C++ virtual
  dispatch; `0x46E4` computes `X = arg − 0x1FB2`), while golden's engine never executes that word in frames 0-2 (its hot PCs
  are `0x2A6C..0x2A6E`, `0x22C2..0x22DD`, `0x1F07..0x1F2D`, `0x2EE4` plus ~950 landings at the `0x16` vector) — F15's
  late-starting app again. Next: bisect the object base (ours 0x018A/0x048A vs golden's 0x4D8) as a register chain from
  `__start`, in the order hardware > golden > invent.

- **2026-11-30 (g) [host session 2026-11-26] — §F16 named and made a knob: a program-memory read at Z ≥ 0x8000
  (past ATmega328P FLASHEND) used to wrap mod 32 KB, i.e. the app read its own code as data.** `src/ctx.h`
  `lpm_overflash` + `gbuc_pm_byte()` in `src/cpu.c`: `0` wrap (default, shipped, gate-green), `1` `0xFF`
  (golden's answer after F13's twin fix), `2` `0x00` (hardware: above FLASHEND reads zero). Probes:
  `GBUC_LPM_OVERFLASH=` in `tests/probe_restart.c` — **read after `gbuc_board_load_flash()`, which ends in
  `gbuc_ctx_reset()`** — and `--overflash=0|1|2` in `tests/probe_panelstream.c`. Unit witness `/tmp/over.hex`
  (`ldi r30,0x04 / ldi r31,0x80 / lpm r8,Z+` → Z = 0x8004): r8 = `F0` / `FF` / `00` for k = 0/1/2.
  Corpus: 101STARS is identical under all three (`lit 3880, data 28455, sent 0` over 40 frames) — its `lpm`
  Z stays inside the image, so §F16 is not the 101STARS axis (§F14's C-C bisect stands). Gate: rc=0, ten golden
  hashes matching.

- `/home/willow/Arduino/Simbuino4Web-patched/` — JS engine + 6 test `.hex` games.
- `/home/willow/Downloads/simavr/simavr-master` + gbsim clone
  `/tmp/pi-github-repos/.../240f0644...` (gbsim README, `main.c:40-46` keydefs,
  `main.c:226-245` LCD/SPI wiring, `pcd8544.c` command model) — **GPLv3**, and the
  vendored simavr copy inside gbsim is GPLv3 too (`COPYING` = GNU GPL v3, per-file
  headers, Debian copyright file). **Read-only behaviour reference; not linked, not
  copied, not translated** (OD-1 = Option A). The keydefs triple-check the §2 pin map
  and `pcd8544.c` the §6.4 command model; both re-derived, neither copied.
- `/tmp/pi-github-repos/.../221a79b2.../` — **Myndale/Simbuino (MIT)**: `LICENSE.TXT`,
  `README.TXT`, `SIMULATION.TXT` (engine design), `TODO.TXT` (limits),
  `src/Simbuino.Emulator/*.cs` (4134 lines), `reference/` PDFs (ATmega328P datasheet,
  instruction set, Nokia5110, **Gamebuino R2 schematics** = the pin map source,
  SD card spec).

  
Rules
 - only commit files related to the recent change, never use `git add -A`

Web
- NextUI pak guide <https://nextui.loveretro.games/paks/making-paks/>
- NextUI supported emulators <https://nextui.loveretro.games/getting-started/emulators/>
- Jose Diaz-Gonzalez pak guide <http://josediazgonzalez.com/2025-06-16/writing-a-pak-for-the-minui-and-nextui-launchers/>
- libretro core development guide <https://docs.libretro.com/development/cores/developing-cores/> —
  "Audio callback options / Batch audio": one audio frame = 2 × `int16_t` (left, right) and `num_frames`
  counts those pairs; the frame must carry `1/fps` s of audio. F11's cause was found against this
- simavr <https://github.com/buserror/simavr> (GPLv3 `COPYING`)
- gbsim <https://github.com/33d/gbsim> (GPLv3, last commit 2017)
- Simbuino <https://github.com/Myndale/Simbuino> (MIT, C#/WPF, Simbuino4Web port in-repo)
- Gamebuino Classic wiki archive: `/Hardware`, `/Emulators`, `/Performance optimization`
- Compiled Gamebuino Classic game catalog <https://joyrider3774.github.io/gamebuino_classic_games_compiled/>

Terms: *pak* = NextUI folder with `launch.sh`; *.pakz* = SD-root zip installed at boot;
*minarch* = NextUI's libretro frontend; *TAG* = ROM-folder tag mapping a folder to
`Emus/<platform>/<TAG>.pak`; *page RAM* = PCD8544's 84x6 byte shift RAM.
- 2026-12-05 (host, tooling, owner: "copied /home/willow/Arduino/hex/B-RALLY.DAT -> :/BRALLY.DAT,
  don't drop '-' from filenames", then "allow '_' and '!' as well"): **the 8+3 fold keeps `-`, `_`
  and `!`** in `tools/mksdimg.sh` — a character that is *dropped* renames the game, and the LOADER
  opens cards by name (plan.md §12 OD-19). `card_name` now folds only the characters outside
  `[A-Z0-9._!-]` to `_` and strips the rest; a name that still cannot be expressed (the stem must
  start with `[A-Z0-9]`, 1-8 of `[A-Z0-9-_!]`, extension 1-3 of the same) is a **refusal** naming the
  file, never a silent rename. Measured on the folder the owner copied from, `~/Arduino/hex`:
  `B-RALLY.DAT -> B-RALLY.DAT` (it gave `BRALLY.DAT` before), `B-Rally_SimbuinoVersion.hex ->
  B-RALLY_.HEX`, `AttoTracker-binary.zip -> ATTOTRAC.ZIP`, `my game (v2).hex -> MY_GAME_.HEX`;
  `--import` of that whole folder is **refused** because four `*-binary.zip` files all map to
  `GAMEBUIN.ZIP` (the collision preflight names them), and `!!!.hex -> !!!.HEX` is refused as
  unmappable. The card lists the dashes: `mdir` shows `B-RALLY  DAT`, `B-RALLY_ HEX`; `--cat
  B-RALLY.DAT` is byte-exact. Gate `./tests/run-tests.sh` rc=0, unchanged.

- 2026-11-27 (host, §F17 cont.): the PORTD D/C hypothesis is **inert** — `l->dc_source` (`GBUC_LCD_DC_PORTC` default,
  probe `--dc=portc|portd5|portd0`) takes D/C from PORTD bit5/bit0 and the census degrades (frame 0: `data 0 / cmd 504`,
  blank; frames 2+ unchanged). PC2 is the only reading that ever passes display data. Mechanism of the app's PORTD writes
  named: `st X,r24` at word 0x2BC3 with X from a PROGMEM table (`lpm r26,Z+ / lpm r27,Z` at 0x5770) — a pointer to a port
  register read out of flash. Gate rc=0, ten golden hashes matching, defaults unchanged.
- 2026-11-27 (host, §F14/§F17 bisect tooling): probe `--ytrace[=N]`, `--yset=<hex>`, `--ramwatch=LO,HI[,VAL]` (whole
  address space incl. the register file, per instruction); golden `--frange` extended to 0x000..0x8FF + new
  `--frmatch=CELL,VAL` (writer pc, `flash=`/`next=`, X/Y/Z/SP). Measured on 101STARS: the "pointer cell" 0x08CC/0x08CD is
  the **stack** (SP = 0x08CD there); cell 0x04D8 holds `0x0219` in **both** engines and the first five words from 0x048A
  are identical; **our core reaches Y = 0x04D8 at word 0x21DA (`movw r28,r24`, r24:r25 = D8:04, frame 1) — golden's value
  too**, so §F14's "Y = 0x018A vs 0x04D8" is a timing sample, not an incompatible chain. PORTD census in frames 2+:
  `PIND/PORTD/DDRD = F7/20/28` steady (PD5 backlight, PD0, PD6 toggle), **no PORTC write at all** and `sent+ = 0` from
  frame 1 — the app draws its RAM page and never streams a frame. Gate rc=0, ten golden hashes.
- 2026-11-27 (host, §F17 mechanism): **the app feeds `TCCR1B` from the top byte of a 32-bit counter** — word 0x233C =
  byte 0x4678 `std Z+2, r24` (Z = 0x0081) stores byte3 of the value at SRAM 0x08F0..0x08F3, which is `0x00000000` in
  **both** engines (`--sramdump=0`), so `TCCR1B = 0` = **Timer1 stopped**, same instruction and same operand on golden.
  Golden then takes 944-953 Timer1 COMPA landings/frame (hot loop words 0x22C2-0x22C6) and streams the title page in
  frames 1 and 5 (`--lcdstream`: data 504, nz 329, pixels_changed 1032, lit 1032); our core takes 0 Timer1 interrupts
  and spends ~4300 hits/frame in the startup busy-wait words 0x1F06-0x1F0C. New census: probe `--ramwatch` covers the
  SFR window (`ctx->io[]`), `--ctxat/--ctxring/--ctxhits` (last N steps before a PC), `--pcstats=FROM,TO`. Gate rc=0.
- 2026-11-27 (host, §F17 cont.): golden's timer state is now readable (`golden_trace.js --vtregs`, `--ttrace=LO,HI`):
  golden's `TCCR1B` goes 0 → 3 (word 0x6ED) → **9 (word 0x2AE1) and stays 9** through frames 1-2, with 944-953 word-0x16
  landings/frame; golden reaches the app's counter instruction (word 0x233C) and stores the counter MSB = **9** there,
  while our core stores **0** (counter at SRAM 0x08F0..0x08F3 = 0x00000000, `--sramdump=0`) → `CS1 = 0` → Timer1 stopped,
  which is the datasheet reading of `TCCR1B = 0`. Not an engine-model gap: the operand comes from the app's own stack
  value, tracing back to §F14's frame-0 divergence at SRAM 0x0194 (golden has the ASCII "…escr…" there, ours binary).
  Gate rc=0, ten golden hashes.
- 2026-11-27 (host, §F14/§F17, frame-0 ordering): the string copy at words 0x6D9/0x6DA (`std Y+k,r24` → `65 20 53 63 72 65`
  at SRAM 0x0194) runs **in both engines** (`--ramwatch` vs `--frange`); our core then executes word **0x1B9C `st Z,r24`
  (Z=0x0194, Y=0x018A, SP=0x08F1)** in frame 0 and overwrites it with binary, while golden's `--pcfirst=0x6d9,0x1b9c,0x1c00`
  shows **word 0x1B9C is not executed in golden's frame 0** — golden spends frame 0 in its bootloader/loader context
  (237 word-0x16 landings, hot words 0x2A66-0x2A6F). The frame-0/frame-1 SRAM differences are a timeline difference
  (OD-11: we ship no bootloader, our app starts at cycle 0), and §F17's `CS1` counter byte is downstream of it. Gate rc=0.
- 2026-11-27 (host, §F14 closure of the code axis): `golden_trace.js --flashdump=…` shows golden's flash equals our decoded
  image at every word the bisect touched; reset vector `jmp 0x06CC` on both; the avr-gcc startup (SP=0x08FF, `.init8` copy
  from `Z=0x6A30` to `0x0100..0x0124`, then `.init3` clear at `0x024C..0x02CB`) runs identically — the copied block is
  byte-identical (`--pmwin=0x6a30=0x6b53`: 292 reads, the "HIGHSCORE:" strings land in both). `--pcfirst` word "misses"
  were golden's attribution-by-design (change credited to the next instruction: 0x6E1→0x6E2, 0x2573→0x2553, 0x233C→0x236E).
  Remaining differences are operand values (counter byte → `CS1`; the byte pushed at 0x08F3: golden 0x25, ours 0x0D) and
  the frame in which a code runs (word 0x1B9C: our frame 0, golden's frame 1) — the OD-11 timeline. Gate rc=0.
- 2026-11-27 (host, §F17 device corroboration, emu4 log): the owner's 101STARS run (38 193 lines, crc 0x5536FA58,
  `loader=0`) shows the panel receiving **25 383 + 10 996** command-classified bytes, the top values being pixel-like
  (`0x11 0x3F 0x1F 0x7F 0x7C 0x78 0x70 0x5C`), and **the same 84-byte block repeating 498 times at stride ~73** from the
  first minute to the last (that block is not in the ROM in any of raw/complement/bit-reverse/shift readings → runtime
  composition). Audio goes flat at `samples≈53 655` (`chg=0 ac=0 tone=0`) for the rest of the run. No mode flip in the log.
  Census added for the next run: `gbuc_lcd.bytes_dc_high` + `mode_byte` in the `perf:` line (`dc_hi=N byte=0xNN`);
  `dc_hi=0` end-to-end = the panel never received a pixel. Gate rc=0, ten golden hashes.
- 2026-11-27 (device + host, §F17): the emu5 run's new census closes the D/C question — every `perf:` row reads
  `lcd blank lit=0 sent=504 dc_hi=504 byte=0x00` (frames 30…300): D/C goes high, one full page is delivered, then the
  panel's mode is set by **0x00** = our display-control 0 = blank. Added the reference-driver reading as a knob
  (`gbuc_lcd_set_strict`, probe `--strict=1`, default 0): filter bit 5 (`b & 0x20 == 0x20`) accepts Adafruit's
  0x20/0x24/0x25/0x21 and the library's 0x2C, and rejects 101STARS' census (0x00/0x02/0x03/0x06/0x07). Measured:
  101STARS 40 frames loose 38 blank / strict 37 normal (byte 0x0C); `--nop00=nop` gives all-on (dark screen);
  blocks/a2k strict = all frames blank (library 0x0C/0x08 ignored) → strict is per-title, not a default. Gate rc=0.
- 2026-11-27 (device + host, §F17): `-DGBUC_LCD_STRICT=1` on the device (`...new-emu6.txt`) → all census rows
  `lcd normal lit=0 sent=504 dc_hi=504 byte=0x0C` (owner: "empty screen again") = the predicted **lit panel showing the
  all-zero page** the app streams at frame 0 (`probe_irq` frame 0: `21 14 F4 20 0C 40 80` + 163 x `00`). Mode axis fixed by
  the strict reading; content axis (§F14, title in the buffer, never streamed after frame 1) is what remains. The TCCR1B
  write is a register-file read-back (`base+0x7F` = data 0x7F = TCCR1B, C-E), so golden's 0x09 is **inherited loader
  state** — the OD-11 boundary seen from the app side; no D/C reading changes it.
- 2026-11-27 (host, §F17): per-frame stream census on both engines — golden frame 0 = 504 zero bytes (same as ours),
  golden **frame 1 = 502 bytes with 329 non-zero (the title, sum 30295, 1032 pixels)**, frame 5 re-streams it; ours
  streams only frame 0 and nothing after. Added `GBUC_INHERIT_SEED`/`GBUC_SFR_SEED_PAIRS` (`src/board.c`, default 0):
  seeding TCCR1B=9 (golden's `--peek=0x81` at frame 0) and the 32-bit counter 0x08F0..0x08F3 = 09 00 00 00 is
  **measured inert** on the panel census; `--watchaddr=0x81` shows our own init rewrites TCCR1B in frame 0
  (`0x2AB0 st`->2, `0x2AB3 st`->3, then 0x13), so the seed is overwritten. Remaining axis: frame-1 buffer content (§F14).
- 2026-11-27 (host, §F17): Display-Control reading is now a 3-way choice `l->dc_rule` (0 shipped loose, 1 Adafruit
  bit-5 group, **2 = bit5 group OR library 0x08 base**). Measured (probe_panelstream): 101STARS 40 f — 0: blank=38;
  1: normal=37; **2: blank=1 normal=39**; blocks 12 f — 0/2: 12/12 normal, 1: 12/12 BLANK; a2k 20 f — 0/2 normal, 1 blank.
  Reading 2 accepts Adafruit's 0x20/0x24/0x25/0x21 and the library's 0x08/0x0C/0x2C and ignores 101STARS' census
  (0x00/0x02/0x03/0x06/0x07 have neither bit). Default stays 0 (owner's call); gate rc=0, ten golden hashes.
- 2026-11-30 (host, §12 **OD-14**): **the menu is 6 options** — `gbuc_audio_dcblock`, `gbuc_audio_pace`
  and `gbuc_loader` are off the menu, their defaults are in the code (`GBUC_AUDIO_DCBLOCK=1`,
  735 stereo frames per frame, `GBUC_LOADER_SHIM=1`). `GBUC_NOPTS` measured stale: **10 with 9 `set_opt()`
  calls**, i.e. a `key == NULL` element at index 9 in all three wire payloads (a frontend stops at the
  first NULL, so the 10th slot was invisible and stage 2b counted 9). Now 6 with 6 entries.
  Removed with them: `gbuc_audio_set_dcblock()`, `gbuc_board_set_loader_shim()` (no callers), the whole
  pacing path in `src/libretro.c` (`gbuc_audio_emit_frames`, `GBUC_AUDIO_EMIT_MAX`, `g_pace_*`,
  `mono_seconds`); the frame wall-time EMA stays as the perf line's `dt=`.
  Gate: **rc=0, 54 ok, `halts=0` × 5 titles, all ten golden hashes match** — no hash moves, which is
  the proof that the three defaults are the shipped behaviour. Stage 2b now fails if any of the three
  keys reappears in the payload.
  Knob A/Bs (objects wiped each time): `-DGBUC_LOADER_SHIM=0` → `board_test` 517 checks/**1 failure =
  a2k HALTED at frame 600, PC=0x3FFE, opcode 0xFFFF, stalls=501** (shim build: 523/0); hostview's
  scripted key cycle is identical on both sides today (`lit=380 stalls=0` at frame 600), so the
  2026-11-26 `lit=223/stalls=503` census is not reproducible with that command — `board_test` stage 20
  is the gate for the vector. `-DGBUC_AUDIO_DCBLOCK=0` → `board_test` 523/**2** (stage 16 `:2302`
  peak, stage 17 `:2904` filter state, both written for the DC side; `HEAD` gives **4** with the same
  command, so side-aware A12 improved it — cleaning 16/17 for the raw side is open).
  `tests/hostview blocks.hex 120 --dwell 41` → **37 %** consumed at 22 fps wall, `min 735 max 735`.
- 2026-11-30 (host) — **§12 OD-9 (b) implemented: the step batch `GBUC_STEP_BATCH` / core option
  `gbuc_step_batch`.** Shipped default **1** = the licence source's per-instruction loop
  (`AtmelProcessor.cs:125-153 Step()`); the batch body is Simbuino4Web's `RunTo` shape
  (`AtmelProcessor.js:179-193`) with our frame contract kept. `src/cpu.c`: `gbuc_cpu_exec()` = ONE instruction,
  no timer/interrupt work; `gbuc_cpu_run()` runs the n = 1 path as `gbuc_cpu_step()` (the gate path, byte-identical
  code) and the batched path as *n instructions + one `gbuc_timer_update()` + one `gbuc_cpu_check_interrupts()`*,
  ending a batch early on a taken vector, a halt, a SLEEP entry or a synchronous model write (`ctx->io_sync`,
  set by `gbuc_io_write()` on any hook-attached address plus SREG, and by `gbuc_irq_rearm()`); `ctx->step_batch`
  is per machine and is a configuration, not state (`src/state.c` does not serialize it).
  Speed, measured on the libretro path (`tests/hostview build/gbuc_libretro.so <rom> 120 <out> 4
  --opts gbuc_logging=disabled;gbuc_step_batch=N`, AVR cycles/s = 120·266 666/wall):
  blocks **44.0 → 115.9 → 141.0 → 150.9** (n = 1/8/32/64), a2k 46.0 → 173.0, 101STARS 49.5 → 161.6,
  braverats 47.9 → 128.0, moumou 50.2 → 163.3 — golden JS is 87.3 M on this host, so **n = 8 already passes it**.
  Census (`-DGBUC_EXEC_CENSUS=1`, counted per batch, `tests/hostview` reads it out of the core): blocks 120 f,
  interrupt services **18 399 155 (n=1, one per instruction) → 2 558 525 (n=8) → 573 089 (n=64)**, and
  `checks == batches` at every n>1. The batch length is set by the early ends, not by n: `budget` ends = **0** on
  every title; blocks at n = 64 averages **31.9** instructions (466 480 sync + 115 319 vector ends).
  Cost, measured (per-frame PPM vs the n = 1 run, 120 frames): panel identical at n = 8 on blocks/a2k/braverats/
  moumou, **101STARS diverges on 43 frames already at n = 8**; a2k at 32/64 on 24; blocks at 64 on 25; mean RMS
  101STARS 3743 → 3069, blocks 3246 → 3937 (n = 64). Frame budget exact at every n — `gbuc_cpu_run()` clamps a
  batch by `room / GBUC_BATCH_MAX_CYCLES(4)`, so the slice overshoots by ≤ 3 cycles as at n = 1; the first version
  (clamping by `min(n, room)` instructions) overshoots up to **192** cycles at n = 64, which the divisor pins out.
  Gates: default build `tests/run-tests.sh` **rc=0**, five titles 600 f `halts=0`, all golden hashes match,
  `cpu_test` **302/0** (313 on the census build) incl. new **stage 11** (knob shape, n = 1 parity, the exact
  budget, the sync/SREG/vector early ends observed through an armed Timer0 vector, and — census only — one pair
  per batch). `-DGBUC_STEP_BATCH=64` on a wiped object tree is **rc=1**: `board_test` **stage 21** (the
  page-vs-erased census) fails because the panel stream moves on all five titles where the pinned census says 4
  of 5 identical → **no default moves**. Menu: 7 options now (`GBUC_NOPTS`, `tests/run-tests.sh` stage 2b
  constant 6 → 7 by design); `tests/probe_restart --batch=N` + its `batch:` census line exist, and the probe
  measures state only — it drives `gbuc_cpu_step()` per instruction, so `batches=0` there at every value.
  Open: the device A/B run recording `cycles/s` (`doc/device_runs.md`); the second lever (golden's per-PC
  `InstrTable`, `AtmelProcessor.js:85-95`) deliberately not implemented.
- 2026-11-30 (host) — **`tests/probe_restart` instruments rebuilt after a cleanup accident, and one of them
  measured as NOT-a-twin.** A cleanup glob (`rm -f tests/probe_*`) deleted the tracked probe sources; all 13
  are restored from git (`git checkout -- tests/probe_*.c`, gate rc=0 after). Flags rebuilt in the probe,
  each wired to a real engine field and each verified by measurement, not by name:
  **`--batch=1|8|32|64`** (OD-9 (b); with `-DGBUC_EXEC_CENSUS=1` the probe prints the `batch:` census, and
  measured `batches=0 instr=0 checks=4731091` in 30 frames of blocks at `--batch=8` — the probe steps with
  `gbuc_cpu_step()` and the batch lives in `gbuc_cpu_run()`, so this probe is the batch's STATE A/B, never its
  speed/A/V A/B); **`--loader=shim|off`** (OD-10/OD-11, self-verifying on the vector word:
  `knob: loader=shim (board field=shim, flash word 0x3FFE = 0x9508)` vs
  `loader=off (… 0x3FFE = 0xFFFF)`, a2k — the vector is *not executed* in these runs, as §13 already measured,
  so the run is identical; the stick that moves it stays `tests/board_test` stage 20 / `-DGBUC_LOADER_SHIM=0`);
  **`--dcsource=c|d5|d0|d6`** (§F17, `l->dc_source`, set immediately before the measured loop) measured on
  blocks 60 f: `c` (PC2, shipped) `data=10584 cmd=278 ignored=0 mode=normal` vs `d5`/`d6`
  `data=0 cmd=10862 ignored=3605 mode=blank` — the reading decides data-vs-command, exactly §F17's shape;
  **`--spwatch=LO,HI`** and **`--spstats[=N]`** (SP sampled per instruction while a flag is on): 101STARS 60 f
  window `0x400,0x8FF` → `spwatch: f=0 hits=181069 SP 0x8AD..0x8FF`, f=1 `0x8A3..0x8DB`, …; blocks 60 f
  `--spstats=5` → `SP=0x08E2 = 3202941 steps`, `0x08EC = 1121198`, `0x08E0 = 995715`.
  **Deliberately not rebuilt:** `--mask`/`--bits-stub` — plan.md §6.9 measures that hedge with
  `tests/hostview` (which emulates the frontend's `input_state` contract). A probe-side version was written and
  measured as a *different instrument*: on blocks 120 f with `--bits-stub=64` the port bytes move in BOTH mask
  modes here (`B=03 C=08 D=C4` in 12 frames either way), while §6.9's hostview measurement has them move in one
  shape only — so it was removed, and the probe header says so. Also not rebuilt: `--streambytes=N`/`--frange`
  (their probe twins already exist: `--spdrstream=N`, `--ramwatch=LO,HI[,VAL]`) and a `pcstats: buckets=` summary
  print (the engine API it read is not in this tree). AGENTS.md gains the hygiene rule this accident earned.
- 2026-11-27 (owner, device) — **OD-9 (b)'s device leg lands: the batch triples the device rate and crosses
  §10.2's 16 M gate.** `doc/device-logs/GBUC-2026-11-27-moumou-batch64.txt.xz` (moumou, 1800 frames, 30 `perf:`
  samples, `batch=64` applied from the menu *while running*, logging on from that change): **17.00 … 18.30 M
  AVR cycles/s, median 17.47 = 106 … 114 % of 16 MHz** (median `dt` 15.31 ms/frame), against the pre-batch
  device baseline **6.00 / 5.81 / 5.68 M = 37 / 36 / 35 %** — **3.0×**, `halted=0` and `stalls=0` in every
  sample, `lit` 259…988 with `sent` 10 584 → 20 160 → …, `rms` 508…7565, presses `D=40` ×18 and `D=10` ×17
  frames, `eeprom: loaded 1024 B … fnv1a 0x4E1644B3`. Side evidence: `core options registered:
  SET_CORE_OPTIONS_V2 (version 2), **7 options**` — the 7-option menu (the 2026-11-30 OD-9 (b) addition) on
  hardware, and the option-change branch of `retro_run()` applying a menu change to a live machine.
  This closes the last leg of OD-9 (b)'s bar; it does **not** move the shipped default (host `n = 64` is not
  gate-clean — `board_test` stage 21 — and the host A/V cost is measured on 101STARS at `n = 8`); moving the
  default is the owner's call. The clean paired A/B (one session, `1` then `64`, logging off) and the A/V-cost
  title (101STARS) stay as the next device asks in `doc/device_runs.md`.
- 2026-11-30 (host) — **the datum the default decision needs: every `n > 1` breaks the frozen §10.1 hashes,
  and the gate's only clean value is `n = 1`.** Measured with the gate's own frame-hash stage run standalone
  (`/tmp/hashcheck.sh`, the stage-4 loop of `tests/run-tests.sh`: 5 titles × {erased, page} machines,
  600 frames, objects wiped per knob build — the AGENTS.md rule), because the knob builds abort at
  `board_test` stage 21 **before** the hash stage, so the gate log alone never shows the hashes:

  | `GBUC_STEP_BATCH` | gate | §10.1 hash rows | stage 21 census (panel / audio, 5 titles) |
  |---|---|---|---|
  | **1** (shipped) | **rc=0** | **10/10 match** | 4 identical / 4 moved (the pinned census) |
  | 8 | rc=1 | **0/10 match** | 5 identical / 5 moved |
  | 32 | rc=1 | **0/10 match** | 5 identical / 5 moved |
  | 64 | rc=1 | not run (stage 21 already fails) | 5 moved / 5 moved |

  The deltas at `n = 8` (600 frames, `halts=0` on every row): the **cycle total moves on all ten rows**, by
  −26 … +42 cycles (`blocks` erased 159 999 894 → 159 999 936 = +42; `moumou` erased +9; `braverats` page −26)
  — that is the frame-slice tail overshoot (≤ 3 cycles/frame, `cpu_test` stage 11) accumulating, exactly what
  §5's contract permits and what a frozen hash does not forgive; and the **panel `fbhash` moves on 3 rows**
  (`blocks` page A879BF66 → DC3D6A6A, `a2k` erased 97A3D24C → 3922BB6C, `sndfx` page 1543BF09 → 31FBC756) with
  `audio_rms` moving on 2 (1674 → 1675, 5787 → 5713). At `n = 8`/`32` the stage-21 census reports panel
  identical on 5/5 (one *more* than the pinned 4/5) and audio moved on 5/5 — so the census fails on its exact
  counts, not on a panel break; at `n = 64` the panel itself moves on 5/5.
  Consequence stated plainly: **raising the shipped default to any `n > 1` costs a re-freeze of §10.1's ten
  rows plus the stage-21 census**, which is the owner's call (the gate-ownership rule). The device gain that
  price buys is measured (moumou `n = 64` = 109 % of 16 MHz, 3.0×, entry above); the middle values are in
  between, and `n = 8` is already faster than the golden JS engine on this host.
- 2026-11-30 (host, §12 **OD-15**): **the menu is 5 options** — `gbuc_audio_enabled` and
  `gbuc_audio_volume` are off the menu, their defaults are in the code (`GBUC_AUDIO_ENABLED = 1`,
  `GBUC_AUDIO_VOLUME = 100` in `src/audio.h`, seeded into `gbuc_opt` and never read from the frontend).
  `GBUC_NOPTS` 7 → 5 with 5 `set_opt()` calls; the 21-entry volume menu (`VOL_STEPS`/`vol_label`/
  `vol_values`) and `clampi()` (no caller) left with them. `options:` now prints the menu first, then
  `code defaults: audio=1 vol=100 dcblock=1 loader=shim pacing=off (735 stereo frames/frame)`.
  Gate (objects wiped): stage 2b **5 options registered** on v2/v1/v0 and now fails on either audio key
  reappearing; `ihex_test` 129/0, `cpu_test` 302/0, `board_test` **519/0** (volume-independent by
  construction — stage A5 passes its own `enabled`/`volume`), `lcd_test` green; stage 4 is **rc=1 on the
  `audio_rms` column only**, on all 10 rows, by exactly the 100/80 gain (1674→2093, 1632→2041,
  1674→2093, 1664→2081, 5713→7142, 5787→7235) with `fnv1a`, `fbhash`, `eeprom`, `cycles` and `halts=0`
  identical to the frozen values.
- 2026-11-30 (host, §12 **OD-15**, owner's go-ahead): **§10.1 re-frozen on the unity gain** —
  `GBUC_FRAMES=600 ./tools/freeze-golden.sh --approve="…" > tests/golden/hashes.txt` with the approval
  in the file's `# APPROVAL:` line. Column-by-column over all **6020** rows (10 summary + 6000 per-frame,
  both machines): **6010 moved in the audio column, 0 in any other** (the 10 unchanged rows are the
  `@<game>` block headers). New summary `audio_rms`: 2093 / 2041 / 2093 / 2081 / 7142 (erased) and
  2093 / 2041 / 2093 / 2081 / 7235 (page). Gate back to **rc=0, 56 ok lines, halts=0 on all five titles,
  all ten rows matching**; `./tools/freeze-golden.sh --check` green on 600 frames × 5 titles × 2 machines,
  no diff frame. The knob twin still proves the direction: `-DGBUC_AUDIO_VOLUME=80` reproduces the
  **previous** snapshot's 10 rows. Nothing was weakened: the gate's bar is unchanged, the snapshot moved.
  **Corpus drift measured the same evening (the owner's ruling: ignore it):** the owner is rebuilding
  `braverats.ino.hex` in `~/Arduino/Simbuino4Web-patched/hex/`, and `tests/run-tests.sh` copies the corpus
  from that tree on every run, so an unpinned run follows their work: within four minutes the file read
  `bytes=17270 crc32=A3FB9B70` (the frozen census), then `17268/2C79FEF1`, then `17296/8ABCEED8`, and the
  unpinned gate answered `board_test 519 checks, 1 failure` = stage 21 B's pinned first page-site word for
  braverats (`want=0x185E`, `got=0x1859`) — a different ROM build, not a core change. Pinning the corpus to
  the frozen census (`GBUC_HEX_SRC` is the script's own knob; `dist/Roms/Gamebuino Classic (GBUC)/*.hex`
  reproduces all five `# L` lines byte-for-byte) gives **rc=0, 56 ok, board_test 519/0, all ten rows
  matching** on the same build. So: the OD-15 numbers above are measured on the frozen census, and a
  corpus re-freeze (braverats rows + the stage-21 pinned word) is a separate owner decision that OD-15
  neither causes nor settles.

- **2026-11-28 (host, §12 **OD-16** [file order: this row is host-dated earlier than the §13 rows above,
  which carry the project's 2026-11-30 dates; the host clock was read with `date` = Sat 2026-11-28 EET]):**
  **the early enable of global interrupt ships (`GBUC_IRQ_EARLY_ENABLE = 1`)**, closing F18's window. The
  repro that made it a CPU question is the owner's instrumented `~/prj/braverats/gamebuino/build/braverats.ino.hex`
  (5 NOPs on the `hasInvalidCard` branch = words 0x1F06..0x1F0A; `lcg_seed(RANDOM_SEED)` moved into
  `new_game()`), driven with **one A press**: `tests/probe_restart <hex> 1800 60=256 62=0
  --watchpc=0x1f06 --watchcap=9000 --settings=defaults` (mask rule: A = 256; `60=8` presses nothing).
  Numbers, all on the pinned corpus unless stated:
  - rule OFF (measuring stick): **119** NOP visits, first **f=1441** (game 4, `_id`=3); games 1-3 draw the
    identical round table. rule ON: **0** visits in 1800 frames.
  - ISR entries inside main's live 147-byte temp (`--watchpc=0x167c --watchcap=40000 --watchfrom=1375`):
    OFF **1** (f=1381, **SP=0x08CA**, the instruction that ran last = word 0x04A4 = `out 0x3d,r28`, the SPL
    write of `resolve_round`'s `__pro_restores`); ON **0**.
  - sound-off A/B (new probe switch `--ioforce=ADDR=VAL`, TIMSK1 0x6F cleared at every frame boundary, so
    the app's own re-arm cannot defeat it): OFF 119 → **0** visits. The Timer1 COMPA (sound) vector is the
    payload; the gap is ours.
  - press-frame sensitivity, 1800 frames, `--watchpc=0x1f06`: 55/58/62/65 → 0 hits; **60 → 119, first
    f=1441**; 70 → 116, first f=1450. A 1-2 frame shift of one press flips the outcome — the owner's
    "sometimes it is not the 1st game, despite a deterministic LCG" is an *alignment* effect, not a seed one.
  - owner's outside evidence: the **real DIY Gamebuino is deterministic and never shows '?'**; the **JS
    golden never shows '?'** (and takes no interrupts at all, §F8) — so "the JS engine agrees" is not
    evidence about our CPU, and hardware's silence is the fact the rule explains.
  - `tests/cpu_test` **316/0** at both knob values, incl. new **stage 12**; gate **rc=1** with the two
    stage-21 rows named in §12 OD-16 (one pre-existing corpus pin, one census constant this ruling moves).
  **2026-11-28 (host, §12 OD-16a, the batch leg of the same axis).** The owner reported `step_batch > 1`
  does not work correctly with the shipped rule, and stage 16 measured it: the count-based defer is spent
  by a batch boundary that finds `I` clear, so at n ≥ 5 **all 240 vectors** of the sweep entered the ISR in
  the `__pro_restores` gap at SP = 0x08A9. Re-anchored to `ctx->instr_seq` (one bump per
  `gbuc_cpu_exec()`), the same sweep gives **0 gap entries at every n = 1..64**; `tests/cpu_test` 418/0
  (rule ON, stages 12-16) and 330/0 (rule OFF), warning-free. Shipped-machine A/B: `tests/probe_restart
  <hex> 600 60=256 62=0 --panelhash --settings=defaults` is **byte-identical** on blocks / a2k / moumou /
  sndfx between the two forms (the n = 1 machine never moved), so §10.1 needs no re-freeze from this.
  **Marker-word correction (mine, measured 2026-11-28).** On the current hex `UI::drawGameOver`'s
  instrumented block is: word **0x1F04** = `and r5,r5` + word 0x1F05 = `breq .+76` (the `hasInvalidCard`
  test), and the five `nop`s the owner inserted are words **0x1F06..0x1F0A**. Watching 0x1F04 therefore
  proves only that the game-over screen ran (it is reached every frame of that screen) — it is NOT the
  '?' path. With the correct word 0x1F06 the F18 numbers reproduce on the current hex unchanged:
  `./tests/probe_restart ~/prj/braverats/gamebuino/build/braverats.ino.hex 1800 60=256 62=0
  --watchpc=0x1f06 --settings=defaults` → **0 visits with the rule ON**, **119 visits, first f=1441, with
  `-DGBUC_IRQ_EARLY_ENABLE=0`**. Symbol map of the current hex (from `braverats.ino.elf`, unchanged from
  the earlier build): `gameState` 0x041B (147 B: `_players` 0 [Player = 39 B], `_rounds` 78 → 0x0469,
  Round = 7 B with `_cards[0]` +0 / `_cards[1]` +2 / `_result` +4 / `_points` +6, `_round_count` 134 →
  0x04A2, `_last_result` 141 → 0x04A9, `_pending_cmd` 144 → 0x04AC), `lcg_state` 0x0101,
  `resolve_round` 0x0884, `check_winner` 0x1C80, `remove_from_hand` 0x1CBE, `move_cards` 0x1D72,
  `input_move` 0x1F0C. Ruled out on this hex with `--peek=0x469,0x4a0,1` and `--watchaddr=0x4a2`: no card
  word ≥ 8 in 400 frames, and `_round_count` never exceeds 1 by f=350 (its first write is `sts` at
  PC 0x1B1B, f=306), so the loop cannot be running past the table.
  **Golden-side ground truth, read from the C# source (2026-11-28, `vendor/simbuino/src/Simbuino.Emulator/`,
  no run needed).** The golden engine has **no early-enable rule**, and its dispatcher has the same shape as
  ours: `AtmelProcessor.Step()` (AtmelProcessor.cs:124-135) services timers, then
  `if (AtmelContext.InterruptPending && CheckInterrupts()) { UpdateInterruptFlags(); return; }` **before**
  fetching the instruction; `CheckInterrupts()` (AtmelProcessor.cs:1473-1476) gates on nothing but
  `if (AtmelContext.SREG.I == 0) return false;`; `OpCode_RETI` (AtmelProcessor.cs:1067-1074) pops the PC,
  sets `SREG.I = 1` and returns 4 — no defer anywhere. The SPI/UDRE latch is raised by
  `AtmelContext.UpdateInterruptFlags()` (AtmelContext.cs:118-140) only when `SREG.I == 0` (lines 125 and
  129), and that latch is refreshed from `SPI.cs:58/73`, `USART.cs:87/100` and after a serviced vector
  (`AtmelProcessor.cs:132`). Consequence: with `I` restored by `out 0x3f,r0` inside avr-libc's
  `cli; out SPH; out SREG; out SPL`, golden's next `Step()` sees latch-true + I-true and vectors **in the
  gap**, pushing the PC frame at `(new SPH)<<8 | (old SPL)` — F18's shape. So OD-16 is a fidelity golden
  does not have, in the same class as the 11-bit SP mask (plan2-port D3, `GBUC_SP_MASK`): the datasheet and
  the owner's hardware bind, golden is silent. **Prediction for F18's open item 3 (the C# A/B, toolchain
  present: `/usr/bin/dotnet`, `/usr/bin/mono`):** golden shows the '?' on this hex (the seed print), at its
  own frame numbers, near our knob-0 onset (119 marker visits, first f=1441); if it does, golden is not a
  usable reference for ISR-entry timing at the `__pro` window.
  **Not done here:** `tests/golden/hashes.txt` untouched (§10.1: re-freezing is the owner's call), the
  device A/B of this fix (the device showed '?' at game 1; this is measured to move the onset later on the
  host, and the device A/B is the next device run), and F18's remaining open items.

**2026-11-28 (host, §12 OD-16 measured against the frozen §10.1 rows; the `braverats` revert landed bit-exact).**
The owner reverted the instrumented `braverats` source and rebuilt; all four copies
(`~/prj/braverats/gamebuino/build/`, `~/Arduino/Simbuino4Web-patched/hex/`, `tests/games/`,
`dist/Roms/Gamebuino Classic (GBUC)/`) are md5 `e984eacd501bb037863d5f0381146aa4` — exactly the image
§7 of `doc/source_comparison.md` fingerprints (17 270 image bytes, top `0x4375`), NOP marker gone.
`tests/board_test` 519 checks 2 failures → **519 / 1** (its page-site pin `want=0x185E` passes again: the
instrumented image reported `sites=13 word=0x171D`), and `tests/run-tests.sh` stage 5 (step-batch invariance)
is green on the restored corpus (`braverats cycles=159999911 panel_bytes=99288 isr=580544`, identical at
`step_batch` 1 and 64). **No gate constant was re-frozen for the revert.**
The §10.1 frame-hash stage is red on **6 of 10 rows, in the `cycles` column only** (a2k `159999876`/`159999890`
vs golden `159999887`/`159999904`; braverats erased `159999896` vs `159999900`; moumou `159999888`/`159999873`
vs `159999899`/`159999880`; sndfx erased `159999814` vs `159999810`) plus `a2k` erased `audio_rms=2040` vs
`2041`: 4–14 out of 160 000 000. Every panel hash (`fnv1a`, `fbhash`) matches, all five titles, both machines.
**Cause named by A/B on the knob** (`rm -rf build/obj tests/smoke`, then `make -j8
EXTRA_CFLAGS=-DGBUC_IRQ_EARLY_ENABLE=0`, then wiped again): with the rule **off** — the pre-OD-16 dispatcher —
**all 10 rows match the golden exactly**; with the shipped rule **on**, 6 move. So the frozen rows describe the
pre-OD-16 machine (frozen at `619da1d`, the OD-15 unity-gain re-freeze), and the red rows are OD-16's phase
effect on where the 4-cycle vector latency is charged, not a corpus change (a2k, moumou and sndfx are untouched
binaries). **Re-freezing §10.1 for the rule-ON machine is the owner's call (OD-12 procedure: regenerate with
`tests/smoke` after eyeball approval).** `F18`'s marker repros need `out/artifacts/braverats-instrumented-c973ca9d.hex.xz`;
F18 stays gated content-independently by `tests/cpu_test` stages 13/14/15.

- 2026-11-28 (host, §12 **OD-17**, host clock `date` = Sat 2026-11-28 EET): **the menu is 3 options** —
  `gbuc_lcd_gray_blend` and `gbuc_rng_seed` are off it, their defaults are in the code
  (`gbuc_opt.gray_blend = 3`, inert; `gbuc_opt.rng_mode = 1` = `random`), and `gbuc_options_read()`
  asks for neither key. `GBUC_NOPTS` 5 → 3 with 3 `set_opt()` calls; the `blend[]`/`seed[]` value
  tables and the two `GET_VARIABLE` legs left with them. `options:` is now
  `options: contrast=1 logging=1 batch=1 | code defaults: gray=3 rng=random audio=1 vol=100 dcblock=1
  loader=shim pacing=off (735 stereo frames/frame)`.
  Why the LCD row was a no-op, measured out of the code before removing it: `grep -rn gray_blend src/`
  = the default, the log line, nothing else, and the compose call passes only
  `gbuc_options_white_level()` — so every value of the old option composed the same 1-bit picture
  (the owner's "no difference", explained); `grep -rn rng_seed src/` = the `ctx` field + its §6.11
  serialization, no reader — so no value of the seed option could change a run.
  Gate (objects wiped, pinned corpus `GBUC_HEX_SRC="dist/Roms/Gamebuino Classic (GBUC)"`):
  stage 2b **3 options registered** on v2/v1/v0 + the removed-key loop now fails on
  `gbuc_lcd_gray_blend`/`gbuc_rng_seed`; `ihex_test` 129/0, `cpu_test` 418/0, `lcd_test` green,
  stage 5 `halts=0` on all five titles, frame-hash stage SKIPs (plan2-port P3).
  **Parity with `HEAD` measured side by side in the same tree and corpus** (`HEAD` = `f3883d9` built in a
  git worktree, same pinned corpus, same `tests/games/101STARS.HEX`): `board_test` **519 checks / 1 failure**
  on both, with the identical stage-21 census sentence OD-16 (b) names — **no frame hash, panel byte count
  or census constant moves**, because the two switches were read by nobody. `rc=1` is that pre-existing
  owner's-call row, not this ruling.
  Cross build `./build-tg5040.sh tg5040`: warning-free, §8 audit PASS (libc/libm only, GLIBC ≤ 2.17,
  25 `retro_*`), inner `.so` md5 `a6384a6443027d2894ea49ec5c6baea9`.
  Inertness leg (the reason no `minarch.cfg` cleanup is needed): `tests/hostview … --opts
  "gbuc_logging=enabled;gbuc_lcd_gray_blend=off;gbuc_rng_seed=fixed"` prints
  `code defaults: gray=3 rng=random` — the frontend's stale values for the dead keys move nothing.

- **2026-11-28 (host) — the step batch measured end-to-end: the knee is `16`, the ceiling is `64`, and the choice
  is not a CPU choice (plan.md §12 OD-9 (b)).** New dev probe `tests/probe_batchspeed.c` (board path:
  `run_frame` + `compose` + `audio_frame`, the 4096-cycle slices; `--sweep=1,8,16,32,64,128,256 --repeats=N
  --panelhash`; outside `all`, never a gate) because the §6.10 row could not carry a value outside its list:
  `src/options.c`'s `batch_n[]`/`batch[]` map the menu strings, and `--opts gbuc_step_batch=2|4|16|128` were
  **silently rejected → the machine ran n = 1** (measured: `batches=0` in the census; every batch measurement
  must first prove `checks == batches`).
  Speed, 120 frames × 5 titles × 3 runs, median (AVR cycles/s): blocks 47.8/135.0/158.1/172.7/180.5/182.2/182.2
  at n = 1/8/16/32/64/128/256; moumou 53.4/144.3/165.4/174.1/183.9/186.3/181.5; 101STARS 48.8/123.2/147.3/157.5/
  169.0/176.3/178.1. Marginals ×2.72 / ×1.18 / ×1.07 / ×1.05 / ×1.02 / ×1.00 — 65 % of the n = 1 CPU cost is gone
  **at n = 8**, ≤ 5 % per doubling from 32. Census why (census build, blocks): mean instructions/batch 6.3/11.0/
  17.7/**23.7**/24.1/24.4 at 8/16/32/64/128/256 (the early ends, not `n`: 115 386 vector + 477 318 sync + 285 375
  budget ends at n = 64) and interrupt services per 1000 instructions 1005→158→91→57→42→42→41. 101STARS is the
  only title whose mean batch keeps growing (27.4/34.7/36.0) and the only one where 128/256 buy speed.
  Cost, same runs (no key presses, so the panel axis is the title screen): panel FNV identical n = 1…128 on all
  five titles, moves at 256 on all five; mean per-frame RMS within 0.1 % of n = 1 up to n = 8 everywhere, first
  moves at **16** (a2k 3132.5→3253.3, braverats 3132.9→3251.0, moumou 3135.3→3254.7) and at **32** on
  blocks/101STARS, and 256 moves it on all five.
  Device mapping, anchored on the two measured moumou points (45.5 ms/frame at n = 1 = 37 %; 15.31 ms = 17.47 M =
  109 % at n = 64, host 4.99 → 1.45 ms → factor 9.12 → 10.56): log-linear interpolation reproduces n = 64 exactly
  and predicts **8 ≈ 18.1 ms = 92 % (under §10.2's gate), 16 ≈ 16.2 ms = 103 %, 32 ≈ 15.8 ms = 106 %**.
  Rule written at OD-9 (b): take the **smallest** `n` whose worst-case device sample clears 16 M cycles/s — above
  real time tg5040 does not throttle (65.3 fps measured at n = 64), so a surplus is gameplay tempo (~9 % fast),
  not a lower CPU bill; 109 % is a cost, not a win.
  Menu: `16` added to the row (5 values now; `GBUC_NOPTS` stays 3, so stage 2b's constant is untouched — proven:
  v2/v1/v0 all "3 options registered"). Gate: `make -j8` warning-free; `tests/run-tests.sh` = `board_test`
  **519/1** = parity with `HEAD` (the pre-existing stage-21 owner's-call row), `ihex_test`/`cpu_test`/`lcd_test`
  green. Verified the value applies: hostview on the census core at `16` → `batches=816 725 mean=11.10 instr/batch
  checks=816 725`. Open: the device 8/16/32 A/B (min cycles/s per 30 `perf:` samples, moumou + 101STARS) and the
  shipped-default ruling.
- 2026-11-28 (host, §12 **OD-18**, host clock `date` = Sat 2026-11-28 EET): **the step batch ships as a code
  default of 16 and leaves the menu** (owner: "ok, make 16 as define in code, remove Step batch emulator option").
  `GBUC_STEP_BATCH = 16` (`src/ctx.h`), `GBUC_NOPTS = 2` (contrast, logging): the menu row, the `batch[]`/`batch_n[]`
  tables and the `GET_VARIABLE` leg are gone, `gbuc_opt.step_batch` is seeded from the constant and is no frontend
  key, so a stale `minarch.cfg` "Step batch" line cannot move the machine. Measured (gate): stage 2b **2 options
  registered** on v2/v1/v0 with `gbuc_step_batch` in the removed-key list; `ihex_test` green; `cpu_test` **418/0**;
  stage 5 corpus-with-keys **`halts=0` on all five titles** (101STARS 120 f `cycles=32000114`, halts 0, illegal 0);
  step-batch invariance (cycles/panel bytes/`isr=`) identical at **1, 16 and 64** on all five titles;
  `board_test` **519/1** = check-count parity with `HEAD` (the same pre-existing stage-21 owner's-call row), and
  **its census sentence moves as this ruling must**: page-vs-erased panel IDENTICAL **5/5** (was 4/5), audio MOVED
  **5/5** (was 4/5), cycles −34/−25/+6/−17/+13 (was −21/+9/+1/+62/−5) — the pinned 4/5 census was the n = 1
  machine's, re-freezing it and §10.1 stays the owner's call, untouched. Cross build warning-free, §8 audit PASS
  (`libc.so.6 libm.so.6`, max GLIBC_2.17, 25 `retro_*`). Files: `src/ctx.h`, `src/cpu.c`, `src/cpu.h`,
  `src/ctx.c`, `src/options.c`, `src/options.h`, `src/libretro.c` (perf line keeps `batch=<n>`, the `options:`
  line moves batch to the code-defaults half), `tests/run-tests.sh` stage 2b, README, AGENTS.md.
- 2026-11-28 (host, §6.9 + §12 **OD-19**): **the Control page's shoulder/stick-click rows carry no function, and the
  shipped samples are two titles in 8+3 names** (owner: "remove L1/3, R1/3 Button functions" → "NONE is sufficient";
  then "leave braverats.ino.hex and moumou.ino.hex in Roms output, rename to BRAVERAT.HEX and MOUMOU.HEX",
  "yes, max 8+3 filename (DOS)").
  Input: `dist/Emus/tg5040/GBUC.pak/default.cfg` **is** the frontend's Control page (our `A Button (GB A)` is the row
  the owner sees as "A (Gamebuino A)"). Mechanism read out of `minarch.elf` (`.system/tg5040/bin/minarch.elf`, from
  `MinUI.zip`), not assumed: `Config_readControlsString` @`0x45a6a0` splits the value at the last `:` (the `:<hint>`
  names the physical button, display only) and strcmps the function against the table at vaddr `0x498140` —
  `NONE UP DOWN LEFT RIGHT A B X Y START SELECT L1 R1 L2 R2 L3 R3 L4 R4 MENU+UP..MENU+R4`, NULL-terminated — and
  index 0 (`NONE`) stores binding `-1` = unbound. So `= NONE` removes a function; **deleting a row does not** (an
  unmentioned label falls back to minarch's own device mapping — the owner's report that `L3`/`R3` had rows although
  this cfg never named them is the evidence). `L1`/`R1`/`L3`/`R3` are now `NONE`; `L2`/`R2` stay bound-but-unused
  (risk **R1**'s `gbuc_turbo` seat).
  Packaging: `make-pakz.sh` ships `tests/games/braverats.ino.hex` → `BRAVERAT.HEX` and
  `tests/games/moumou.ino.hex` → `MOUMOU.HEX` (md5 `e984eacd501bb037863d5f0381146aa4` / `5754c87c2ab9aa0ef75c94f76ee1f890`,
  byte-for-byte) and drops `blocks.hex`/`a2k.hex`/`sndfx.ino.hex` from the pak; a new **Roms whitelist** (the §7
  pak-file rule, applied to the rom staging dir) deletes anything off the ship list — proven by staging `a2k.hex` and
  `blocks.hex` by hand: exactly those two are reported `removing non-contract rom`, archive = 9 entries.
  `.gitignore` gains `dist/Roms/**/*.HEX` (the 8+3 names are uppercase; the old pattern was case-sensitive).
  Gate: no C source touched → `make -j8` re-run, **0 warnings**; the full gate was not re-run (nothing in `src/`),
  and the last full run had only the pre-existing stage-21 owner's-call census FAIL.
  Open (device): the Control page with the four `NONE` rows, and the 8+3 names in the rom list with a fresh
  `Saves/GBUC/BRAVERAT.eeprom`; the old long-named files must be deleted by hand, because the boot script merges.

- 2026-11-28 (host, **publishing**: `./publish.sh` + the `nextui-gbuc-pak` repo; contract measured in
  `doc/publishing.md` Part 2): the publishing surface is now a **separate repo**,
  `/home/willow/prj/nextui/nextui-gbuc-pak` (`origin git@github.com:wil-low/nextui-gbuc-pak.git`, `main`),
  and `./publish.sh` is the only thing that writes into it. **The `.so` stays a hand build**
  (`./build-tg5040.sh`, then `./make-pakz.sh`): `publish.sh` compiles nothing, it refuses to copy what it
  cannot prove — gates, in order: (1) published version == `GBUC_CORE_VERSION` in `src/libretro.c`
  (`0.1.0-m1`) **and that string is present in the cross `.so`** (`strings | grep -F`), (2) `tools/audit-so.sh
  … 2.17` (§8) on the cross `.so`, (3) `out/nextui.gbuc.tg5040.pakz` newer than that `.so`, (4) the `.so`
  **inside** the archive md5-equal to the audited `.so` and the pak = exactly the §7 contract
  (`launch.sh default.cfg gbuc_libretro.so README.txt`) with the §12 OD-19 rom whitelist, (5) the
  publishing repo's `pak/launch.sh` + `pak/default.cfg` byte-equal to the payload **inside** the `.pakz`
  (the drift failure mode of a publishing repo). Uncommitted **tracked** changes under
  `src tests tools Makefile` block it (`GBUC_PUBLISH_FORCE=1` overrides).
  **Measured, and the first real catch:** the archive on disk (`out/nextui.gbuc.tg5040.pakz`, packed
  22:27) carried the **pre-§6.9** `default.cfg` (mtime 22:22, no `NONE` rows) while the tracked
  `dist/Emus/tg5040/GBUC.pak/default.cfg` was edited at 22:30 (commit `f33dece`): gate 5 printed
  `default.cfg inside …pakz differs from the tracked source … — payload drift`. Repro:
  `./publish.sh --dry-run` → REFUSE; `./publish.sh --make-pakz --dry-run` → all gates pass
  (core md5 `a839b425968801b4bbe511637954a3db`, core `@d14804f`, archive 9 entries,
  `GBUC.pakz` sha256 `d7bba47e4066c43d44228ecc7d5e7603c2a6093f1c69a8696f5e860e0d3f9d01`).
  Root cause named: `make-pakz.sh` copies the core and regenerates `README.txt` but **never touches
  `launch.sh`/`default.cfg`** — they ride from `dist/` as tracked files, so the archive is only as fresh
  as the last manual copy; the freshness rule (§7) is now enforced at publish time, not assumed.
  What lands in the publishing repo: `pak.json` (`name GBUC` == the tag, `type EMU`, `version`,
  `repo_url` from its own `origin` normalised ssh→https, `release_filename GBUC.pakz`, `platforms
  ["tg5040"]`, changelog keyed by version, screenshots list), generated `README.md` (the core README's
  `BEGIN/END INSTALL` section verbatim + a source-repo pointer, so `plan.md §N` citations are not dead
  links in a slim tree), `LICENSE LICENSE.TXT NOTICE THIRD-PARTY.md`, `pak/{launch.sh,default.cfg}`,
  `.gitignore`. `GBUC.pakz` + `GBUC.pakz.sha256` are **release assets, never committed** — the `.pakz`
  extension is what tells the Pak Store to unzip at the SD root (`utils/functions.go:122`), and
  tag == `version` == asset name is one chain, checked daily by the store's own `verify_releases.yml`.
  `--commit` / `--tag` / `--release` act in the publishing repo; nothing is pushed by default.
  Out of scope per §1 (Pak Store submission), so deliberately **not** copied: `doc/`, `progress.txt`,
  `doc/device-logs/`, corpus `.hex`, the probes. Open (owner): the first published version string
  (`0.1.0-m1` passes the store pattern; `v0.1.0` is the cleaner shape), `--changes` text, screenshots in
  `screenshots/` (the store fetches them from `raw.githubusercontent main/<path>`), `update_ignore`
  (empty today = a store update re-merges the two samples), CI (publishing is manual by decision).

- 2026-11-29 (host, §6.10): **the two menu rows are capitalized and the contrast row preselects `Low`.**
  `src/options.c` now writes `Low`/`Normal`/`High` with `default_value = "Low"`, and `On`/`Off` with `"Off"`
  (`set_opt`'s last argument is the value the v0 string puts first: `"LCD Contrast ; Low|Normal|High"`).
  What does **not** change, said because it is the part a reader gets wrong: the option *index* semantics are
  the same (`Low`=0, `Normal`=1, `High`=2 — `gbuc_options_read` maps string→index) and the core's own code
  default `gbuc_opt.contrast_ramp = 1` (Normal, `src/options.c:183`) is untouched, so the gate machine —
  `tests/smoke --settings=defaults`, no `GET_VARIABLE` answered — is bit-identical to the pre-rename machine.
  Measured on both builds, `build/obj` wiped between them (AGENTS rule): `moumou.ino.hex frames=60
  fnv1a=3F7DF22B fbhash=D86D3F69 audio_rms=5815 cycles=16000006 halts=0` and `blocks.hex frames=60
  fnv1a=36D04B81 fbhash=3CF54A3D audio_rms=5841 cycles=15999992 halts=0`, equal on the old and the new tree.
  What moves is the **device** (minarch seeds the row from `default_value`) and the v1/v0 *legacy* string shape
  derived from it (`build_legacy_tables` puts the default first). Consequence written down before it surprises
  anyone: a persisted `.userdata/tg5040/GBUC-gbuc/minarch.cfg` that stores `normal`/`enabled` no longer matches
  a label, so `read_str` falls back to the index default (Normal / Off) — the value is preserved by accident of
  the fallback, not by the label. `README.md`'s option table + the `tools/host-view.sh --opts` examples and
  `tests/hostview.c`'s default option strings are moved to the new spelling in the same commit; the §6.10 table
  above carries the rename, and `doc/journal/2026-11.md` keeps the old spelling as frozen history.
  Gate: `make -j8` 0 warnings; `./tests/run-tests.sh` = the one pre-existing **stage 21** owner's-call census FAIL
  (`board_test: 519 checks, 1 failures`), corpus rows all `halts=0` (159 999 824..160 000 06 cycles).

- 2026-11-29 (host, §4 + §12 **OD-20**): **the core's own MIT copyright line names its author —
  `Copyright (c) 2026 Andrii Ivushkin`.** `LICENSE`: `(c) 2026 Gamebuino Classic libretro contributors
  (gbuc_libretro.so)` → `(c) 2026 Andrii Ivushkin (gbuc_libretro.so)`; the 62 per-file headers
  (`src/` 26, `tests/` 18, `tools/` 2, `Makefile`, the three scripts) → `MIT — Gamebuino Classic (GBUC) libretro core,
  Copyright (c) 2026 Andrii Ivushkin.`; `NOTICE` gains a **Core copyright** block, `THIRD-PARTY.md` §1 a
  **Core copyright** row, README's Licence row names the holder. `git diff -U0` proves the change touches **only**
  comment lines — no code line, so the machine is untouched by construction. Untouched by design: `LICENSE.TXT`
  (verbatim upstream text), the per-file upstream citations, `THIRD-PARTY.md`'s provenance table, `§4`'s
  "Simbuino contributors" (upstream's name), `doc/journal/2026-11.md` (frozen).
  Gate: `make -j8` 0 warnings, `./tests/run-tests.sh` rc=1 = the same pre-existing **stage 21** owner's-call census
  FAIL (`board_test: 519 checks, 1 failures`), corpus all `halts=0`.
  Measured on the way, and the reason this row is in §13: **the gate exits at stage 3, so the frame-hash stage (stage
  4) never runs today.** Run standalone on this tree and on a clean HEAD worktree (`git worktree add /tmp/gbuc-head
  HEAD`), 5 titles × {erased, page}: **all 10 rows red, byte-for-byte the same on both trees** — panel hash moves on
  blocks (both machines) and on sndfx's page row, everything else is the known `cycles`/`audio_rms` delta family
  (≤ 52 of 160 000 000). The frozen §10.1 rows therefore describe a machine **older** than the 2026-11-28 "every panel
  hash matches" note; re-freezing §10.1 remains the owner's call (no gate was weakened to get green).

- 2026-11-29 (host, §12 **OD-21**): **the published version is `1.0.0`, single-sourced from
  `src/libretro.c:54 GBUC_CORE_VERSION`** (`0.1.0-m1` → `1.0.0`, owner: "I changed version to 1.0.0"). Measured on
  the artifact chain, not argued: `strings build/cross/tg5040/gbuc_libretro.so | grep -F 1.0.0` → **1 hit**,
  `grep -c 0.1.0-m1` → **0**; `./build-tg5040.sh` → **AUDIT PASS**; `./make-pakz.sh tg5040` → 9 entries,
  222 039 B; `rm -rf build/obj && make -j8` → **0 warnings**; `./tests/run-tests.sh` rc=1 = the same pre-existing
  **stage 21** owner's-call census FAIL (`board_test: 519 checks, 1 failures`), `cpu_test 418/0`, corpus all
  `halts=0` with cycles identical to the pre-bump run (blocks 159 999 923, a2k 159 999 872, braverats 159 999 870,
  moumou 159 999 846, sndfx 159 999 824) — a version string moves no emulated cycle. `publish.sh` needs **no**
  change for the bump: its epilogue (`git push origin main && git push origin $VERSION`; `gh release create $VERSION
  $NAME $NAME.sha256`, lines 369-372) prints the version read from `src/libretro.c`, so the `0.1.0-m1` text the owner
  quoted was that string, not a constant; `pak.json`'s `version` and `author` are generated the same way
  (`publish.sh:125-140`, `:343`, `:212`). Same stage carries **OD-20**'s licence naming: `publish.sh:292`'s README
  template line is now `MIT, Copyright (c) 2026 Andrii Ivushkin, derived from Simbuino (MIT)`, and the licence set is
  copied verbatim, so the publishing repo's `LICENSE`/`NOTICE`/`THIRD-PARTY.md` gain the author at the next stage.
  `doc/publishing.md` §3's version row and its "version to publish first" open item are updated to `1.0.0`.
  Frozen history keeps `0.1.0-m1` (`doc/journal/2026-11.md`, every `doc/device-logs/*.txt.xz` banner line), and a
  hand-edited `pak.json` in the publishing repo is **not** a source of truth — `publish.sh` regenerates it.

- 2026-11-29 (host, §7 publishing + §12 **OD-22**): **the publishing repo's `README.md` is owned by that repo;
  `publish.sh` validates it (gate 6) and never regenerates it.** `--seed-readme` is the explicit one-shot bootstrap
  (core README's INSTALL text + an `OWNED BY THIS REPOSITORY` marker). Measured: five refusals (footer version,
  caveats, licence holder, source-repo pointer, untracked file) + one WARN (stale `core commit`) + the real repo
  validating clean, `--dry-run` green. Side fix booked here because it is a real bug in a documented path: the
  space-form flags `--pakrepo PATH` / `--changes "text"` / `--version V` / `--name N` were rejected by the argument
  loop (`publish: unknown argument '/tmp/pak-test'`), and `prev` was unset under `set -u`; both fixed and exercised.
  `doc/publishing.md` rule 8 is rewritten from "done by generation" to "owned by the publishing repo", and its
  §2 copy list no longer names a generated `README.md`.

- 2026-11-29 (host, §1 **EEPROM** row + §6.6, owner: "change eeprom file extension to .SAV by
  convention in legacy.gamebuino.com/Memory.html"): **the per-ROM EEPROM save file is
  `<save dir>/<rom basename>.SAV`, not `.eeprom`.** The authority is the legacy wiki's own words on
  the loader's save convention — "it saves the contents of EEPROM into a <GAME NAME>.SAV file on the
  SD card", "it checks for a <GAME NAME>.SAV file, and writes the contents to EEPROM if it is found.
  If not, it clears the EEPROM" (legacy.gamebuino.com/Memory, §"How Game Switching Works"; the same
  page states the 1024-byte size and that EEPROM persists over power-down). GBUC never writes the card
  (§12 OD-8/OD-11 closed it), so what changes is only **the name we give the same 1024 bytes in the
  frontend's save directory**: the name is now the one the real loader used for the same bytes, and for
  the two shipped samples (§12 OD-19) it is 8+3 like the ROM — `MOUMOU.HEX` → `MOUMOU.SAV`,
  `BRAVERAT.HEX` → `BRAVERAT.SAV`.
  Change: `GBUC_EE_EXT "SAV"` (`src/eeprom.h`) + the one `snprintf` in `gbuc_eeprom_path()`
  (`src/eeprom.c`), comments in `src/eeprom.{c,h}`, `src/libretro.c`, `src/ctx.c`, `src/ihex.c`
  (its "an .eeprom export?" message is now "an EEPROM .hex export?", so it cannot be read as the save
  name), `tests/board_test.c` stage 15 (the 12-case path table + every path string), `tests/ihex_test.c`
  and `tests/probe_restart.c` comments. **No knob, no menu entry** (§6.10, §12 OD-14: the extension is a
  naming convention, its A/B is the file name in the log, not an axis to measure).
  Measured (host, `rm -rf build/obj && make -j8` = **0 warnings**, `./tests/run-tests.sh` rc=1 = the same
  pre-existing **stage 21** owner's-call census FAIL, `board_test: 519 checks, 1 failures` = check-count
  parity with `HEAD` (proved by re-running `board_test` on a stashed tree: same single failure at the same
  line), `ihex_test 129/0`, `cpu_test 418/0`, corpus all `halts=0`):
  (1) stage 15 green **on the new name** — the 12-case path table (`moumou.ino.hex` →
  `moumou.ino.SAV`, `../evil.hex` → `evil.SAV`, `noext` → `noext.SAV` …), create-on-first-write, the
  1024 B round trip into a fresh machine (`saved 1024 B to …/unit.SAV` then `loaded 1024 B from
  …/unit.SAV (fnv1a 0x03FD6001)`), both size refusals (`trunc.SAV` 7 B, `long.SAV` 1025 B), the `.tmp`
  name gone after the save, the tick, the `mkdir` recovery (`nodir/tick.SAV`), and §9 M2 on the real
  board; census line `load ok=0 missing=1 reject=0 save ok=1 fail=0 tick=0 skip=0 bytes=1024`.
  (2) **the old name is not read, and no migration was added** (said plainly because it is the user-visible
  cost of a rename): `tests/probe_restart tests/games/moumou.ino.hex 600 0=256 12=0 24=16 36=32 48=64
  60=128 72=256 84=1 96=512 108=0 --savedir=/tmp/gbuc-ee-old` with a 1024 B `moumou.ino.eeprom`
  already in that directory → `no file at /tmp/gbuc-ee-old/moumou.ino.SAV — the array keeps the reset
  fill (erased 0xFF)`; copy the same bytes to `moumou.ino.SAV` and the same command →
  `loaded 1024 B from /tmp/gbuc-ee-old/moumou.ino.SAV (fnv1a 0x315C6DC5)`. So an upgrade leaves the old
  `*.eeprom` files orphaned in `Saves/GBUC/` (NextUI merges and never deletes, §12 OD-19); README says so.
  (3) The §6.6 A/B of 2026-11-25 (`lit 571 → 614`, fnv1a `0xEEC126D2`) was **not reproduced**: on this
  machine the moumou key sequence in `tests/probe_restart` reaches `eeprom w=3 ok=0`, not the stage-8
  `w=123 ok=13` that board_test still reports, so the probe's key path no longer reproduces that
  measurement (the score-on-screen A/B needs `tests/board_test` stage 8's frame-by-frame key driver).
  Booked, not fixed here — the file name moves no emulated cycle, and stage 15 owns the persistence axis.
  Open (device): the M2 run of §6.6 / `doc/device_runs.md` now lands on `MOUMOU.SAV`; the old
  `Saves/GBUC/MOUMOU.eeprom` on a card is orphaned by design.

- 2026-11-29 (host, §4 + §12 **OD-19** + `THIRD-PARTY.md` §4/§7, owner: "two sample games are written by me",
  "no, the games weren't shared anywhere except github", then "Add appropriate trademark/branding into readme"):
  **the two shipped samples are the core author's own games, and the pak now says whose names are whose.**
  1. **Authorship.** `braverats.ino.hex` → `BRAVERAT.HEX` and `moumou.ino.hex` → `MOUMOU.HEX` are written by
     **Andrii Ivushkin** (the `LICENSE` holder, §12 OD-20). They ship **by their author**; they were published
     **on GitHub only**, never on gamebuino.com, so the site's shared-creation licence
     ([legal notice](https://shop.gamebuino.com/en/content/2-legal-notice), Art. 9: credit the work, link the
     licence, mark modifications, share-alike, no suggested endorsement) attaches to nothing in this pak.
     This closes the licence question that the 2026-11-28 publishing audit left open on the ROM side: the
     shipped pair needs no grant, and the gate corpus (`blocks.hex`, `a2k.hex`, `sndfx.ino.hex` — A2K's
     `.ino` is signed "Carlos Mari, Nov 2014") stays third-party and **unshipped**.
  2. **Branding.** New README section **"Names and brands (whose name is whose)"**, inside the
     `BEGIN/END INSTALL` block so it travels into the pak's on-device `README.txt` and into the storefront
     seed: Gamebuino is the trade name of Papillon Ingénierie SAS (citation above, French text governs);
     GBUC is an independent emulator, **not affiliated / endorsed / sponsored / approved**, no endorsement
     suggested; the name is used nominatively (`GBUC`, `Roms/Gamebuino Classic (GBUC)/`); "Classic" here names
     the **2014** board (ATmega328P, 84x48 PCD8544, §2) and not the 128x64 ST7565 machine of the same name;
     NextUI / tg5040 / Trimui Smart Pro / Trimui Brick, libretro (RetroArch team), Simbuino (Mark Feldman)
     and the LGPL-3.0 Gamebuino library (Aurélien Rodot) are named with their owners. The full census is the
     new **`THIRD-PARTY.md` §7**; §4 gains the binding bullet.
  Facts checked, not assumed: the corpus build root ships `lgpl-3.0.txt` with
  `(C) Copyright 2014 Aurélien Rodot` (`~/Arduino/libraries/Gamebuino/`, the §2 tree) — the library stays a
  read-only fact source and a build input of the *games*, never of the core (§5, and the §8 audit: the `.so`
  needs libc/libm only); `moumou.ino` is in the local tree, `braverats` is not (the `.hex` came from the
  Simbuino4Web corpus) — recorded as authorship, not as a source path; no content was taken from
  gamebuino.com (the legacy wiki appears as a cited **fact source** only, e.g. §6.6's `.SAV` convention).
  Docs: README (+ regenerated `dist/…/README.txt`), `THIRD-PARTY.md` §4a/§4b/§7, §4 bullet, §12 OD-19
  amendment, this row, `progress.txt`; the publishing repo's hand-owned `README.md` gains the same brand
  section (validated by gate 6, `./publish.sh --dry-run`). No source file, no gate, no artefact changed.

- 2026-11-29 (host, §7 publishing + §12 **OD-22**, owner: "Published version: `1.0.0` · core commit `9000584` ·
  archive `GBUC.pakz.sha256`. — do we need this line? Looks excessive" → "Drop the whole footer line"):
  **the publishing README has no footer, and gate 6 has no footer leg.** `publish.sh`'s seed generator no longer
  writes the `--- / Published version … · core commit … · archive ….sha256` block, and gate 6 drops the footer
  version REFUSE plus both core-commit WARN legs (its final line now prints holder/caveats/licence set, no
  `footer 1.0.0`); the header comment says so. `nextui-gbuc-pak/README.md` loses the block (staged, not
  committed — that repo has no commits yet).
  Why dropping it costs nothing: the published version is the `pak.json == tag == release_filename == asset`
  chain, proven by gates 1-4 and by the store's own daily `verify_releases`
  (`<repo>/releases/download/<version>/<release_filename>`); the archive name and its `.sha256` are already
  required by leg 1, in the download paragraph a user reads; and `core commit <sha>` cites a repository a reader
  may not be able to open (the source repo may stay private, §13 2026-11-29).
  Measured: `./publish.sh --dry-run` → every gate passed, gate 6 `validated as the publishing repo's own file:
  holder 'Andrii Ivushkin', caveats, licence set`, **no WARN**; on a copy (`--pakrepo /tmp/pakrepo-test`) removing
  the `[latest release](…/releases/latest)` link still REFUSEs (`no [latest release] … download link`); and the
  **loss is recorded**: the same copy with an added `Published version: 0.0.1 · core commit deadbee` now PASSES —
  gate 6 no longer catches a hand-owned README naming a stale version.

- 2026-11-29 (host, §6 docs + §12 **OD-23**, owner: "let's add a disclaimer into README about AI usage", with
  `/tmp/ChatGPT-Announcing AI Usage-20261129-0843.md` as the reference): **GBUC discloses its development model
  in the README.** `## AI-assisted development` is added **inside the `BEGIN/END INSTALL` block** of `README.md`
  — the published surface — so `make-pakz.sh` extracts it into the pak's on-device `README.txt` and
  `publish.sh --seed-readme` feeds it into the storefront README. The claim is **"developed primarily with AI
  coding agents, under human direction and review"** (AI-developed, human-directed): the author's part is named
  (behaviour and hardware facts, architecture, the numbered decisions of §12, toolchain, gates, device testing,
  reproduction and diagnosis, acceptance), the agents' part is named (implementation, refactoring, debugging and
  documentation drafts), the verification rule is named (no agent output is authoritative: the 23-stage gate +
  a real-hardware run), the responsibility is named (the author is the maintainer and the liable party;
  contributors stay responsible for what they submit), and the models/tools/prompt-count list is explicitly
  refused. Not written: "vibe-coded", percentage-of-AI claims, tool marketing.
  Measured: `./make-pakz.sh` regenerates `dist/Emus/tg5040/GBUC.pak/README.txt` **byte-identical** to the manual
  insert (`diff` clean, 100 lines); `./publish.sh --seed-readme` regenerated the storefront README with a diff of
  exactly this section and nothing else (`--seed-readme` writes `$PAKREPO/README.md`; there is no `--out` flag —
  measured, `publish: unknown argument '--out'`); `./publish.sh --dry-run` → every gate passed, gate 6 validates
  the regenerated storefront README (asset sha256 changed to `ed621b3e…` with the text, core md5 unchanged
  `56c0a09a…`). No C file changed, so no gate re-run beyond these.

- 2026-11-29 (host, docs, owner: "update both readmes with links http://legacy.gamebuino.com/Main_Page.html for
  Gamebuino Classic, http://legacy.gamebuino.com/classic_games/index.html for downloadable games" + "put 1st link
  where Gamebuino Classic is introduced"): **the legacy Gamebuino site is linked from the published READMEs.**
  `Main_Page.html` goes where the console is introduced — the core README's facts-table `Console` row (the
  storefront's `System / tag` row, and the seed generator's copy of it, so a fresh bootstrap carries it too) and
  the §4-adjacent brands bullet that defines "Gamebuino Classic = the 2014 board"; `classic_games/index.html`
  goes into Install step 3, where the user is told to put `.hex` files in `Roms/Gamebuino Classic (GBUC)/`
  (inside `BEGIN/END INSTALL`, so it is in the pak's on-device `README.txt` and the storefront README).
  Cited pages now named in the docs: `Main_Page` (the console), `classic_games/index` (the games),
  `Memory` (the `.SAV` convention, §6.6), `Hardware` (§2 board facts). The links are **reference, not licence**:
  the games there belong to their authors (§4 rule, corpus read-only, GBUC downloads nothing at build time).
  Measured: `./publish.sh --seed-readme` diff on the storefront README = exactly the two INSTALL-block additions
  (its hand-edited `System / tag` row survived the regeneration → generator and hand-owned file agree);
  `./make-pakz.sh` regenerated `dist/…/README.txt` with both URLs (grep lines 11 and 65);
  `./publish.sh --dry-run` → every gate passed, asset sha256 `a19303dc…`, core md5 `56c0a09a…` unchanged.

- 2026-11-29 (host, docs, owner: "I don't like 'Core options (plan.md §6.10)' — too many technical info and
  progress track for frontline README, Tiny up"): **the core README's `## Core options` section is 20 lines, not
  111** (`README.md` 307 → 217 lines). It keeps the user-facing shape — the two-row option table
  (`gbuc_lcd_contrast_ramp` Low/Normal/High preselect **Low**, `gbuc_logging` On/Off), the one sentence about the
  code default staying Normal when the frontend answers nothing, and a pointer: the settled axes live in code with
  build-knob A/B (§12 **OD-14/OD-15/OD-17/OD-18**), `tests/run-tests.sh` stage 2b fails if a removed key reappears,
  the rulings themselves are plan.md §12, the live speed number is the `perf:` log line. The measurement prose
  moved out, **not out of the record**: plan.md §6.10 + §12 OD-9(b)/OD-15/OD-17/OD-18 carry the batch sweep
  (per-title `n=1…256` table, §12 OD-9(b)), the audio re-freeze numbers, the tg5040 NULL results.
  The user-facing fact that was buried at the bottom of that section — the device speed — is promoted to the
  shipped **v1 caveats** list. **Its first wording was wrong and the owner corrected it the same day (next row):**
  it said "~1/3 of real time", which is the pre-batch `n = 1` machine (5.26-5.97 M cycles/s, §10.2), not the
  shipped step-batch-16 machine. §1's Core-options summary row is corrected to **2 options** (it had kept
  `step batch` from before **OD-18**).

- 2026-11-29 (host, docs, owner: "this is wrong, we have step batch = 16 in code, now it keeps up with real
  hardware"): **the shipped machine is not at 1/3 speed; the caveats say so.** The v1 caveat drafted today read
  "Runs at about 1/3 of real time on tg5040" — that is the **pre-batch `n = 1`** machine (5.26-5.97 M AVR
  cycles/s = 33-37 %, `doc/device-logs/GBUC-2026-11-21-braverats-freeze.txt.xz`,
  `GBUC-2026-11-23-moumou.txt.xz`), not what ships since §12 **OD-18**. The caveat is now **"Keeps up with real
  hardware — and can run slightly fast"**, with the numbers that support it: measured **17.00-18.30 M AVR
  cycles/s = 106-114 % of 16 MHz** at `n = 64` (moumou, 30 `perf:` samples,
  `doc/device-logs/GBUC-2026-11-27-moumou-batch64.txt.xz`, `halted=0 stalls=0`), the shipped `16` at **~103 % of
  real time** interpolated between the `n = 1` and `n = 64` device anchors (§12 OD-9 (b) fact 3), tg5040 not
  throttling above 60 fps (65.3 fps measured at `n = 64`) so a surplus is gameplay tempo. It names the **open**
  leg honestly (the device `8`/`16`/`32` A/B of §12 OD-18) and keeps the `perf:` log line as the live number.
  Followed through where the stale number was load-bearing: §11 **R1** is marked CLOSED on device
  (the batch, not the speed menu — `gbuc_cpu_speed`/`gbuc_turbo` stay unimplemented and measurement no longer
  asks for them), **R4** is labelled "at `n = 1`", the README's host-view sentence now says the dwell flag
  reproduces the **pre-batch** slow condition, and `doc/device_runs.md` carries a dated "superseded reason" note:
  the 2026-11-23 parking was justified by "60 s wall = 22 s gameplay", which the shipped machine no longer
  exhibits — **lifting the parking stays the owner's call**, and the next run owes OD-18's A/B.

- 2026-11-29 (host, docs, owner: "Install (NextUI tg5040 — Trimui Smart Pro / Trimui Brick) — remove sentences
  about other corpus HEXes and older pak"): **the Install steps stop talking about the gate corpus and about
  migrating from an older pak.** Install step 3 is now: the two shipped samples (`BRAVERAT.HEX`, `MOUMOU.HEX`,
  8+3 names, OD-19), "add your own `.hex` to `Roms/Gamebuino Classic (GBUC)/`, keep 8+3", the legacy games
  catalogue link, and one line on the save path (`Saves/GBUC/<rom>.SAV`, §6.6). Gone from the published text:
  the `blocks.hex`/`a2k.hex`/`sndfx.ino.hex` "gate titles, not shipped" sentence and the whole
  **Updating from an older pak** paragraph (NextUI merges and never deletes → delete the old long-named `.hex`
  by hand; the renamed titles start from a fresh `.SAV`; `*.eeprom` files are left behind unread).
  **The record keeps both facts** — §12 OD-19 states the merge-and-never-delete consequence, §6.6 states that a
  `.eeprom` from an older pak is deliberately not read (no migration read, measured 2026-11-29), §10.4 is the
  gate-corpus census, and the brands bullet inside the INSTALL block still says the other corpus titles belong
  to their authors and are not shipped (licence-relevant, so it stays). A first-time installer does not need
  the migration story; the one line about the save path is what a first-time installer does need.
  Measured: `./make-pakz.sh` regenerated the pak `README.txt` and `./publish.sh --seed-readme` regenerated the
  storefront README — both now carry exactly one `blocks.hex` mention (the brands bullet);
  `./publish.sh --dry-run` → every gate passed (gate 6's legs: download link, archive + `.sha256`, licence row,
  v1 caveats, citations — none of them depended on the removed sentences).

- 2026-11-29 (host, docs, owner: "Keeps up with real hardware — and can run slightly fast. is not a caveat,
  I think we can remove this paragraph"): **the v1 caveats list carries no speed paragraph.** The corrected
  statement drafted today is removed from the caveats (it is a performance result, not a limitation — the list
  is for what v1 does not do). The published text now says nothing about speed, in the pak's `README.txt` or on
  the storefront; the number lives where it is authoritative — §12 **OD-18** + §10.2 (measured 17.00-18.30 M
  cycles/s = 106-114 % at `n = 64`, ~103 % at the shipped `16`), §11 **R1** (CLOSED on device, the batch was the
  remedy, `gbuc_cpu_speed`/`gbuc_turbo` unimplemented) and `doc/device_runs.md`. The one place in the core README
  that still uses the pre-batch number — the host-view `--dwell` sentence — is now explicit that it simulates the
  **`GBUC_STEP_BATCH = 1`** machine (33-37 %), so a reader cannot take it for the shipped machine.

- 2026-12-04 (host, build, owner: "I've added more targets for build; add cross_all to the Makefile
  and a cross_all param to make-pakz"): **the build+pack scripts cover four device targets —
  tg5040 tg5050 h700 my355.** `build-tg5040.sh` became `build.sh [tg5040|tg5050|h700|my355]` (image
  `ghcr.io/loveretro/<platform>-toolchain:latest`); the Makefile gained per-platform targets plus
  **`cross_all`** (serial docker builds of all four — `-j` buys nothing against GB-sized images), and
  `make-pakz.sh` gained a **`cross_all` param** that re-runs itself per platform, producing
  `out/nextui.gbuc.<platform>.pakz` for each; an unknown platform is rc=1 with the platform list.
  Non-tg5040 paks stage `launch.sh` + `default.cfg` as copies of the canonical tracked pair under
  `dist/Emus/tg5040/GBUC.pak/`, so the §7 contract keeps **one source** (publish.sh gate 6 still
  diffs against exactly that pair). **tg5040 remains the only published target** (§1; publish.sh is
  unchanged and reads the tg5040 payload) — the other three are build/pack targets only; no engine
  change was made, and the §2 non-goal line about tg5050/h700 *builds* now reads as history next to
  this entry. Measured: `./make-pakz.sh cross_all` on the four existing cross cores → 4 archives,
  9 entries each, every `.so` passing the §8 audit (NEEDED libc/libm only, max GLIBC_2.17,
  25 `retro_*` exports, no avr_*/simavr symbols); `./make-pakz.sh foo` → rc=1.

- 2026-12-04 (host, publish, owner: "publish.sh should include all targets" + device naming
  "tg5040 Trimui Smart Pro / Brick / Brick Pro · tg5050 Trimui Smart Pro S · my355 Miyoo Flip ·
  h700 Anbernic RG XX (H700)"): **publishing is multi-target — ONE release asset for all four
  platforms.** This **supersedes the same-day "tg5040 remains the only published target" line** in
  the cross_all entry above. Shape = the arduboy model of doc/publishing.md Part 2: one
  `release_filename` (`GBUC.pakz`), a pak.json `platforms` list, and `Emus/<platform>/GBUC.pak/`
  for every target inside one archive (a `.pakz` unzips at the SD root, so each device picks up
  its own Emus dir). `./make-pakz.sh cross_all` now writes, beside the four per-platform archives,
  the **combined `out/nextui.gbuc.all.pakz`** (4 pak dirs + shared `Roms/…` + `Bios/GBUC/`; nothing
  new is built — it zips what the per-platform staging produced). `publish.sh` gates **per target**:
  core exists, §8 audit, version string in each `.so`, archive newer than every `.so`, per-pak
  core md5 == audited core, §7 contract files, payload == the ONE tracked launch.sh/default.cfg
  pair (`dist/Emus/tg5040/GBUC.pak`, copied into every pak), no `Emus/<other>` directory in the
  archive; `GBUC_PUBLISH_PLATFORMS` narrows the list (development only); gate 6 loses the
  tg5040-only caveats leg (probes now `v1 caveats` + `sd card emulation`); the `--seed-readme`
  template names the four devices. Measured: `./make-pakz.sh cross_all` → 24-entry archive;
  `GBUC_PUBLISH_FORCE=1 ./publish.sh --dry-run` → every gate passed, cores
  tg5040 md5 56c0a09a…, tg5050 e667cfd5…, my355 865d4348…, h700 56c0a09a… (tg5040 and h700 are
  byte-identical: same toolchain image, same flags — a fact, not a collision bug).

- 2026-12-04 (host, pak payload, owner: "don't add README.txt into GBUC.pak folders"): **the pak
  payload is three files — `launch.sh`, `default.cfg`, `gbuc_libretro.so` — no on-device
  `README.txt`.** `make-pakz.sh` no longer extracts the `BEGIN/END INSTALL` block into
  `dist/…/GBUC.pak/README.txt` (the block keeps feeding the storefront README via
  `publish.sh --seed-readme`; §12 OD-22 owns that file), and it is out of both contract whitelists
  (`make-pakz.sh` cleanup loop, `publish.sh` gate 4), which is what deletes the stale staged copies.
  Measured: the next `./make-pakz.sh cross_all` printed four "removing non-contract pak file:
  …/README.txt" lines (tg5040/tg5050/my355/h700) and the combined archive went 24 → 20 entries;
  `GBUC_PUBLISH_FORCE=1 ./publish.sh --dry-run` → every gate passed on the 20-entry archive
  (asset sha256 39b54f40…). Cross cores: `build/` had been cleaned mid-session; rebuilt with
  `make cross_all` (all four §8 audits PASS, md5s unchanged: tg5040/h700 56c0a09a…,
  tg5050 e667cfd5…, my355 865d4348…). `README.txt` was never tracked in git, so no file removal
  was needed.

- 2026-12-04 (host, pak payload sources, owner: "Move the canonical pair out of dist/"): **the
  tracked payload pair is now `pak/{launch.sh,default.cfg}` in the core repo; `dist/` is 100 %
  artifacts and fully gitignored.** `git mv` moved the pair out of `dist/Emus/tg5040/GBUC.pak/`
  (the dir §7 and several §13 entries cite by that old path — history keeps its wording, this
  entry is the rename); `make-pakz.sh` stages every platform's pak, tg5040 included, from
  `pak/` (one `cp -f`, no same-dir guard); `publish.sh` gate 5 diffs every payload against
  `$CORE/pak/…`; `.gitignore` collapses six `dist/**` file rules into one `dist/` line, which
  ends the `?? dist/Emus/<platform>/` litter the cross_all staging produced. Measured:
  `./make-pakz.sh cross_all` → rc=0, 20-entry combined archive, `git status` shows no `dist/`;
  `./publish.sh --dry-run` (no FORCE — tracked tree clean) → every gate passed, asset sha256
  3e6ea3bf…, cores built from core@1abc9dd.

- 2026-12-04 (host, gate refreezes + version 1.0.1, owner: "B - refreeze"): **two refreezes, one
  owner ruling.** (1) `tests/board_test` stage 20 census: the assertion moved from the measured
  2026-11-26 shape *(panel identical on 4, audio moves on 4, sndfx's panel moving)* to today's
  **(5,5)** — all five titles panel IDENTICAL, audio MOVED; the sndfx panel hash no longer moves
  (first diff frame 1, cycles +13, 552/600 frames differ in PC/audio). (2) `tests/golden/hashes.txt`
  (§10.1) re-frozen through `tools/freeze-golden.sh --approve=...` (generated, never hand-written):
  **all 10 rows** (5 titles × 2 machines) moved off the 2026-11-30 freeze `619da1d` ("audio column
  only"), which predates the shipped engine changes `b418b77/bb7a8de/ae4ae6a` (OD-16/16a/16b early
  enable), `d1ac83d` (OD-18 batch 16), OD-17 code defaults and `9000584` (.SAV rule): cycles
  +2..+44, audio_rms −1..−169, `fbhash` moves on blocks (both machines), braverats (both) and
  sndfx (page only), `fnv1a` on blocks only, moumou unchanged. Pre-existence of both failures was
  proven by building HEAD `7e24af1` in a clean worktree (identical 519/1 and the same sndfx row).
  **`GBUC_CORE_VERSION` is now `1.0.1`** (owner: publish "Added binaries for tg5050, my355, h700
  (untested)"): four cores rebuilt (`make cross_all`, §8 audits PASS, md5 tg5040/h700 2cce4a2f…,
  tg5050 5e2f4b7c…, my355 678e5fd2…), packed, `./publish.sh --dry-run --changes '...'` → every
  gate passed, asset sha256 ad7579fa…. Measured gate after the refreezes: `./tests/run-tests.sh`
  rc=0 — ihex 129/0, cpu 418/0, board 519/0, all golden hashes match (both machines).
- 2026-12-05 (host, plan2-port §4 **P4b**, owner: "I want to add readonly SD card support into
  this project; Create Saves/GBUC/SDCARD.IMG with mtools or similar and put a file into it. No
  write support so far; use /home/willow/prj/nextui/eeprom_test/ as build reference; use
  ~/Arduino/CardInfo to write a simple test app that reads a file from SDCARD.IMG"):
  **the read-only card model runs a real SdFat v1 session end to end**, and the measurement of
  the byte protocol is what closed it.
  *Image.* `tools/mksdimg.sh` (mtools: `mformat -T 16384 -h 2 -s 32 -c 2 -r 32` + `mmdotdir` +
  `mcopy`) → `Saves/GBUC/SDCARD.IMG`, 8 MiB, FAT16, one shared card per machine
  (doc/sdcard.md; the shape §12 **OD-8** settled), `HELLO.TXT` seeded, `Saves/` now gitignored
  (the generator is committed, the 8 MiB image is not). Geometry lesson: `mformat -T 16384 -c 1`
  gives 3961 clusters = **FAT12**, which SdFat v1 refuses (`FAT12_SUPPORT=0`); `-c 2` gives 8143
  clusters = FAT16. `mformat` needs `mtools.conf` `floppy_image`-style `-i image` usage, not a
  device node.
  *Test app.* `~/prj/nextui/sd_read_test/{sd_read_test.ino,Makefile}` — the `eeprom_test`
  Makefile shape (arduino-cli, `arduino:avr:uno` + the Gamebuino library), `<SdFat.h>` from
  `~/Arduino/libraries/SdFat` (20141111, the driver the 2015 LOADER used; `<SD.h>` is not
  installed on this host), `sd.begin(10, SPI_HALF_SPEED)` with CS = **pin 10 = PB2 = SD ENABLE**
  (plan.md §2), then `file.open("HELLO.TXT", O_READ)` + `fgets`, printed to the panel.
  *The byte protocol, measured (this is the part the C# reading did not give).* SdFat v1
  `Sd2Card.cpp`/`SdSpi.h`: `send(b)` = `SPDR=b; wait SPIF`; **`receive() = SPDR=0xFF; wait SPIF;
  return SPDR`** — every poll is one MORE clock byte, so a 6-byte command costs 6 transfers and
  the response poll costs one per try. `cardCommand()` sends `cmd | 0x40`, 4 argument bytes, then
  the CRC byte (`0x95` for CMD0, `0x87` otherwise), then polls until bit7 clears.
  *Two port defects found by that measurement, both in `src/sd.c` (golden's rows are
  `case 0x40 + N`, `SdDevice.js:53-191`):* CMD55 was written `case 0x59` (= 0x40+25) and CMD58
  `case 0x5A` (= 0x40+26), so the master's real `0x77`/`0x7A` frames fell to the default row
  (`Status = 0x04` ILLEGAL_COMMAND). With the 0x59 row, `app_command` never latched, ACMD41 never
  ran, and `while (cardAcmd(ACMD41, arg) != R1_READY_STATE)` never exited: the driver burned the
  whole frame budget in the retry loop (measured `other=515498`, panel `data=504` of ONE frame,
  `lit=0`). Fixed to `0x77`/`0x7A`; `tests/sd_test.c` legs 6 and 8 are that measurement.
  *Third knob defect, measured by the knob A/B itself:* `gbuc_sd_init()` carried a literal
  `sd->enabled = 1`, so `-DGBUC_SD_ENABLED=0` ran the card anyway (the A/B compared a machine
  against itself). It now starts at `GBUC_SD_ENABLED`.
  *CMD17 stream (what SdFat's `readStart()/readData()` waits for):* the frame publishes
  `Status 0x01` on its own CRC byte, then the queue `0x00`, `0xFE` (the data token), the 512
  image bytes, `0x00 0x00` (the two CRC bytes) = **516 streamed bytes per block**.
  *End-to-end numbers* (`tests/probe_sdcensus`, the new session census probe; app 120 frames,
  `8=256 20=0`, `--settings=defaults`, card in the slot): `cs_sessions=5`,
  `cmd0=1 cmd8=1 cmd55=1 acmd41=1 cmd58=1 cmd17=4 other=9`, `bytes_sent=2141`,
  `spdr_writes=32664`, panel `data=29736 lit=500`. With the switch off (`--sd=off`):
  `cs_sessions=1`, every command counter 0, `off=1044015` (the driver's retry loop eats every
  SPDR write), `spdr_writes=1044015`, and the panel's final frame differs
  (`fbhash A3CDC0C97AB0235F` on / `ED4C0F5237630C47` off) — the app's own OK/FAIL text is the
  device-visible half of the A/B. `tools/mksdimg.sh` + `tests/sd_test` (48 checks, 0 failures:
  CS gate, off branch, CMD0/8/16/55/58, ACMD41, CMD17 byte parity vs the file, EOF zeros, the
  `Received[10]` guard measured unreachable — every row closes at Index 6 — and the image
  unchanged after every read) are gate members.
  *Knob A/B, all five, wiped `build/obj` on both sides, corpus = all 10 §10.1 rows MATCH in
  every leg* (the corpus never drives PB2 active, §6.7, so the whole feature is inert there):
  `-DGBUC_SD_CMD8_GOLDEN=1` (the C# answer `0x04`) → the driver retries CMD8 forever
  (`cmd8=54491`, `other=272456`, `lit=0`): **the C# row is not what a real card session needs**;
  `-DGBUC_SD_CMD58_LEN=1` (C# one byte) → init still succeeds, one block less read (`cmd17=3`,
  `lit=228`); `-DGBUC_SD_CS_DDR=0` (PORTB-only CS test) → app unchanged, `tests/sd_test` 2
  failures by design; `-DGBUC_SD_ENABLED=0` → the off branch above.
  *OPEN, owner's call (the gate is red on 7 `tests/lcd_test` assertions, 43 `ok`):* the card and
  the panel share ONE SPI bus, so a card session runs with the panel's CE high, and with plan2-port
  D5's ratified "CE is a record, not a gate" the panel decodes the card's bytes as its own
  commands (`ce_high=2156`, 0x21 = Power Down in that stream). `src/lcd.h` gained
  `GBUC_LCD_CE_GATE` (default 1 = the PCD8544's gate): the app panel is clean (`data=29736`,
  `cmd=772`), corpus unchanged. `tests/lcd_test` lines 118/121/328/1061 assert the record-only
  side, so they fail by design until the owner ratifies the new default (they are the axis's
  `=0` leg, and the 3 subscriber-count assertions (373/431/433) need "panel + card + sink = 3"
  because `src/board.c` now subscribes `gbuc_sd_mosi` to the SPI list). Changing what a gate
  accepts is the owner's call (AGENTS.md), so nothing was weakened and no assertion was edited.

- 2026-12-06 (host + device, doc/simulation-flaws.md **§F21**, owner: "I can hear no sound in
  COMMUNIT.HEX, it runs silently" → "still no sound on device, new log"): **the settings page's
  volume pair is a bit SHIFT in the 2016 library, and the shipped 1/1 played COMMUNIT's own BGM at
  1 % of full scale.** The device log `doc/device-logs/GBUC-2026-12-06-communit-2.txt` shows a
  healthy game (`lit=523`, 267 panel frames, player moving, `stalls=0`, 101-102 % of 16 MHz) whose
  audio axis is `vals=0..2`, `-48..-54 dBFS`, and whose own boot line names the source of the
  value: `settings: defaults page at 0x7780 … volume=1/1`. Host A/B
  (`tests/probe_audio ~/Arduino/hex/COMMUNIT.HEX 120 60=256 --sdimg=<card with SOUND.DAT+DATA.DAT>
  --sd=on --setvol=N`): page volume 1 → duty 0..2 / −48 dBFS; 2 → 0..6; 3 → 0..14;
  **7 → 0..252 / −12 dBFS**; erased page → 0..252. Mechanism: the 2016 board-manager library's output
  stage is `(outputVolume * chanVolumes * stepVolume) << globalVolume) / 128`
  (`Gamebuino-Classic/utility/Sound.cpp:437`) with `VOLUME_GLOBAL_MAX 7` (`utility/settings.c:78`,
  page offsets 29/30), where the 2015 corpus library scales linearly with `VOLUME_GLOBAL_MAX 1`
  (`libraries/Gamebuino/Sound.cpp:437`, `settings.c:78`). **7 is full scale in both** because
  (`libraries/Gamebuino/Sound.cpp:437`, `settings.c:78`). 7 is full scale in the *formula* of both
  generations, because `setVolume()` clamps `globalVolume = volume % (volumeMax + 1)`
  (`libraries/Gamebuino/Sound.cpp:595`): a 2015-era title maps `7 % 2 = 1`. **It is not free in
  loudness** — the 79-ROM census of `--setvol=1` vs `--setvol=7` at 600 frames
  (`doc/artifacts/volab-page-volume-census-2026-12-06.txt.xz`, doc/simulation-flaws.md **§F21a**) says:
  52 titles at **×0.86 (−1.3 dB**, duty ceiling 252 → 228**)**, 7 more at −1.4…−2.5 dB, 2 unchanged,
  and **16 titles at +6…+23 dB** (the 2016-era ones, from inaudible to full: ELVENTUR −66→−42 dB,
  CHUCKIEG, MAKERBU4, GEMGEM, SIENATOW, POKER, HIRAGANA, MAZE, MYRPG …); median **×0.862**. So the pair
  moves from 1/1 to **7/7** in `src/settings.c` as the shape that makes the 2016-era titles audible, and
  §F21a names the cost and the two alternatives (1/1 + a menu row for an axis the measurements have not
  settled — plan.md §12 OD-14's rule; or a per-ROM choice, which needs the shift-vs-multiply fingerprint
  because both generations put the volume pair at page offsets 29/30). That call is the owner's.
  *Also measured, and the reason the card question is closed for this title:* COMMUNIT has exactly
  one sound feature — `loadSong(0)` once in `setup()` (`gamebuino-community-rpg.ino:64`), which reads
  1024 bytes from `SOUND.DAT` and self-programs them at program byte `0x7380`, then `playTrack(0)`
  and `playTrack(1)` on a loop; **no title has per-event melodies**, so a silent card means a silent
  game. A card whose `SOUND.DAT` is erased (`0xFF`-filled) reproduces the device's census *exactly*
  (`spm 536/512/8/8`, `boot 5408`, −54 dBFS, 7 OCR2B writes) and is distinguishable from the volume
  axis by the write count (7 vs ~1000), which is why the `key:` line now also prints
  `song@0x7380:` (the first eight words the title self-programmed: `0000 FFFF …` with the real
  `SOUND.DAT`, `FFFF FFFF …` with an erased file). *Gate:* with 7/7 `tests/run-tests.sh` is red on
  the two `tests/board_test` rows that assert the old value (`:3786`, `:3972` — "the defaults page
  does not change the game's volume" / "the same OCR2B range as the erased page"); §F21 is the
  evidence that the second holds only for the 2015-era scaling, and changing what they accept is the
  owner's call, so no assertion was edited.

- 2026-12-06 (host + device, §12 **OD-27**, owner: "let's ditch COMMUNIT support, it's unfinished and
  laggy, sound is monotonic with the latest changes. Revert changes in volume"): **COMMUNIT.HEX is out of
  scope and the settings page's volume pair goes back to 1/1.** The same day measured the axis (§F21,
  §F21a): page volume 1 is the corpus ceiling (duty 252, COMMUNIT −48 dBFS) and 7 is the 2016-era ceiling
  (duty 252, COMMUNIT −12 dBFS), and the 79-ROM census at 600 frames priced the swap — 52 titles ×0.86
  (−1.3 dB), 7 titles −1.4…−2.5 dB, 2 unchanged, 16 titles +6…+23 dB, median ×0.862
  (`doc/artifacts/volab-page-volume-census-2026-12-06.txt.xz`). The corpus machine is the product, so the
  value that costs it 1.3 dB is not shipped: `src/settings.c` VOL_MAX/VOL_DEF 7 → **1**, `src/settings.h`
  and the OD-12 block in `src/libretro.c` carry the reason, and no menu row was added (OD-14: an axis with
  no consumer in the shipped title set gets no knob).
  *Gate, both sides of the revert measured*: with 7/7 `tests/board_test` was red on the two rows that
  assert the fallback equality (`:3786`, `:3972`); with 1/1 restored — `./tests/run-tests.sh` **rc=0,
  63 `ok`**, board_test 519/0, lcd_test all, sd_test 72/0, spm_test PASS, "all golden hashes match (both
  machines: erased, page)". Device-visible confirmation through the shipping glue (`tools/host-view.sh`,
  which applies the page exactly as the `.so` does): `blocks.hex key: f=60 … vals=0..252 db=-30` (ceiling
  restored) and `COMMUNIT.HEX settings: … volume=1/1 … vals=0..2 db=-48` (the accepted state of a dropped
  title). `./build.sh tg5040` → AUDIT PASS, `.so` md5 `fb500210f4f177d074cd8f04dd729502`;
  `./make-pakz.sh tg5040` → `out/nextui.gbuc.tg5040.pakz`
  sha256 `116bc0a705814169ee2108abc4aed4392c7bca03d23fba61ddf3562964e1a48b` (the payload ships
  `BRAVERAT.HEX`/`MOUMOU.HEX` only — `make-pakz.sh:41` — so nothing had to be removed for COMMUNIT).

- 2026-12-06 (host, §12 **OD-28**, owner: "T1"): **the TWI master is modelled** — `src/twi.h`/`src/twi.c`
  (the Table 20-7 answers with no subscriber, self-clearing `TWSTA`/`TWSTO`, model-raised `TWINT`, the
  `TWSR` ownership split), `GBUC_IO_TWCR 0xBCu` + `GBUC_IRQ_TWI = 22` in `src/ctx.h`, the TWI row in
  `src/cpu.c`'s dispatcher table (word `0x30`, flag `TWCR.7`, enable `TWCR.0`, **inside the knob**),
  `struct gbuc_twi` in `src/board.h` + `gbuc_twi_attach()` in `src/board.c`, the `twi` census column in
  `src/diag.c`, and `tests/twi_test.c` (gate stage 3g). `GBUC_TWI = 0` is the 2026-12-06 machine: no
  model, no row.
  *Measured, both sides* (`./tests/probe_restart tests/games/B-RALLY.HEX 240 60=256 62=0
  --sdimg=Saves/GBUC --watchpc=0x0A53,0x1A68,0x2A07`): knob 0 pins on word `0x0A53` from frame 61 with
  `cmd0=0`/`eeprom w=0`; knob 1 has **0 hits** on that word, runs the escape at `0x1A68` and the ISR at
  `0x2A07`, drives the card (`cmd0/8/16/55/ACMD41` + 34×`CMD17`, 22 304 bytes published) and writes the
  EEPROM (`w=9210`, `ok=1024`). Both `halted=0`, panel 10 584 B.
  *Gate*: `make -j8` warning-free on **both** knob sides, `./tests/run-tests.sh` **rc=0** — twi_test
  53/0 (knob 1) and 12/0 (knob 0), board/lcd/sd/spm/ihex/cpu all green, and **all ten golden frame-hash
  rows unchanged** (`C933B8D1`/`8FFC20CF`/`8F6B3B51`/`3F7DF22B`/`CC32F84F` erased, the same five on the
  page machine, `halts=0`): the corpus never writes `0xB8..0xBC`, so the model is inert on it.
  *Named, not modelled*: slave mode, arbitration, clock stretching, line state, `0x68`; the save-state
  block (version stays 3); the ~400 cycles/byte transfer time; and the Wire library's retry livelock
  (158 260 repeated starts in 240 frames, ~35 % of the frame budget in the ISR chain) — §F22.

- 2026-12-18 (host, §12 **OD-29**, owner: "I want to add my another game from
  ~/prj/top_cap/src/gamebuino/bin into pakz", version "I want version 1.1.0"): **the pak ships a
  third sample, `TOP_CAP.HEX`** — the owner's own Gamebuino port of Top Cap (Thunder Gryph Games,
  2024), read from its build output (`GBUC_TOPCAP_HEX` override, default
  `~/prj/top_cap/src/gamebuino/bin/TOP_CAP.HEX`), not from the gate corpus. `make-pakz.sh` takes a
  SHIPSPECS source containing `/` as a path (`~` expanded); `publish.sh` gate 4 whitelists the
  third name; `GBUC_CORE_VERSION` → **1.1.0**; THIRD-PARTY.md §4a + the publishing README name it
  (owner: minimal mention — "a port of Top Cap (Thunder Gryph Games, 2024)").
  *Measured*: `tests/probe_restart` on the hex — 600 frames, `halted=0 illegal=0`, panel alive
  (`lit=1117`, 49 896 panel bytes, 289 373 ISRs), rc=0; `make cross_all` → AUDIT PASS × 4 with
  `1.1.0` in every `.so`; `out/nextui.gbuc.all.pakz` carries three roms (TOP_CAP.HEX 58 199 B,
  byte-for-byte the build output); `tests/run-tests.sh` rc=0 — all golden hashes match,
  step-batch invariance holds, sd 72/0 + spm PASS + twi 53/0. The §10.4 corpus is unchanged:
  samples are not gate subjects. Release flow (tag/push/`gh release`) stays with the owner.
