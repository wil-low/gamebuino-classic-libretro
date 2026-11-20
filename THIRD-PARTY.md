# Third-party material and provenance

Licence position (plan.md §4, OD-1 resolved = **Option A**): the core ships **MIT** and is
a translation of Myndale/Simbuino's MIT C# emulator. **No GPL code is in the tree** —
simavr and gbsim are not vendored, not linked, not `#include`d, not translated. They are
read-only behaviour references and re-derivation sources only.

## 1. Upstream engine (MIT) — the only code we derive from

| | |
|---|---|
| Project | Simbuino (Gamebuino Classic emulator, C#/.NET 4.5 WPF + HTML5 port) |
| Author | Mark Feldman (aka Myndale), 2014-2015 |
| URL | <https://github.com/Myndale/Simbuino> |
| Licence | MIT — text shipped verbatim as [`LICENSE.TXT`](LICENSE.TXT) |
| Pinned commit | `6800990c07fdd745248f1b171dfe692366083cc5` (2022-06-23, upstream HEAD) |
| Licence sha256 | `caab91abf9d10b5afdab0b07d6b2412193d5efc69e8906bad915cacb3900d2de` |
| Local copy | `vendor/simbuino/` — **reference only**: never compiled, never linked, never shipped in the `.pakz`, gitignored |
| Fetch | `./tools/fetch-simbuino.sh` (pins the commit above, verifies `LICENSE.TXT` sha256) |
| Attribution | [`NOTICE`](NOTICE) + MIT derived-work header in every ported `src/` module |

Upstream engine limits recorded in `TODO.TXT` (drive plan.md §6.8 stubs + risk **R12**):
no Timer2 PWM modes (audio comes from `OCR2B` register writes), no SD writes, no
watchdog/sleep/power management, no external interrupts, no I2C, minimal `spm`, no bootloader.

### Provenance table: C# source → C module

`status`: `planned` = not written yet · `ported` = C exists, derived from the named file(s)

| Simbuino C# source (`src/Simbuino.Emulator/`) | C module | plan.md | status |
|---|---|---|---|
| `AtmelProcessor.cs` (opcode map, decode, dispatch, pipelining, PC control) | `src/cpu.c` | §6.2 | **ported** (M1-b) |
| `AtmelContext.cs` (R[], RAM, word-addressed Flash, EEPROM array, Clock, NextTimerEvent) | `src/ctx.c` | §6.2 | **ported** (M1-b) |
| `FlagsRegister.cs` | `src/cpu.c` (SREG union) | §6.2 | **ported** (M1-b, S = N ^ V recompute) |
| `AtmelInterrupt.cs` | `src/cpu.c` (single pending flag, vector latency) | §6.2 | **ported** (M1-b) |
| `AtmelRegisters.cs`, `AtmelIO.cs`, `Register.cs`, `MemoryMappedRegister.cs`, `ObservableRegister.cs`, `ParameterHandler.cs` | `src/bus.c` (`io_hook_w[256]` / `io_hook_r[256]` in `struct gbuc_ctx`, handoff §7.1) | §6.2 | **ported** (M1-b) |
| `OpCode.cs` | `src/cpu.c` (opcode constants, pattern mask table) | §6.2 | **ported** (M1-b) |
| timer event scheduling inside `AtmelProcessor.cs` (`UpdateTimers`, `NextTimerEvent`) | `src/timer.c` | §6.2 | **ported** (M1-b) |
| `HexDecoder.cs` (record decode + `Packet()`), `RecordType.cs` | `src/ihex.c` (§6.1 loader; `mk_record()` in `tests/ihex_test.c` is the `Packet()` translation) | §6.1 | **ported** |
| `LcdDevice.cs` (+ `Simbuino.UI/Lcd/*` for display mapping) | `src/lcd.c` | §6.4 | planned |
| `SPI.cs` | `src/board.c` (SPI master wiring) + `src/lcd.c` | §6.4 | planned |
| `EEPROM.cs` | `src/eeprom.c` | §6.6 | planned |
| `SdDevice.cs` | `src/sd_stub.c` (CS detection → freeze; **no** command emulation) | §6.7 | planned |
| `ADC.cs` | `src/board.c` (battery 0x308 / light 0 stub) | §6.8 | planned |
| `USART.cs` | `src/board.c` (TX log only, no device) | §6.8 | planned |
| `Buttons.cs` | `src/input.c` + `src/board.c` (open-collector + pull-up PIN rule) | §6.3, §6.9 | planned |
| `Simbuino.UI/Audio/AudioPlayer.cs` (`(val-128)/512`) | `src/audio.c` (golden timbre reference) | §6.5 | planned |
| `Simbuino.UI/Serialization/ContextSerializer.cs` | `src/state.c` (layout re-specified in §6.11) | §6.11 | planned |
| `HelperExtensions.cs`, `HiPerfTimer.cs` | *not ported* (WPF/host-side helpers; timing comes from minarch) | §5, §6.12 | n/a |
| `Simbuino.UI/*`, `Simbuino.Hardware/*`, `AvalonDockMVVM/*`, `MvvmDialogs/*` | *not ported* (GUI shell only) | — | n/a |

`src/libretro.c`, `src/options.c`, `src/log.c`, `src/pattern.c` (M0 test card) are ours
(libretro API + NextUI conventions), not derived from Simbuino.

What `src/ihex.c` took from `HexDecoder.cs` (plan.md §4, MIT→MIT translation): the
record-type values, the `count/address/type/data/checksum` layout, the additive
checksum rule (`(0x100 - sum) & 0xFF`), the 0/1 data packing into the flash image and
the address min/max census. What we added because avrdude exports need it: record types
02/03/04/05 (Simbuino throws `NotSupportedException` on all four), 0xFF gap fill, the
`>= 0x7800` boot-region drop, the reset-vector gate, and a returned error string instead
of C# exceptions. `tests/ihex_test.c` is ours; its `mk_record()` is the translation of
`HexDecoder.Packet()` used to synthesise correctly checksummed records.

`src/` modules carry a MIT derived-work header naming Simbuino as upstream where the row
above is `ported`; when a module is added, this table gains its row in the same commit.

M1-b translation notes (the engine modules above, recorded in the same commit as the rows):
* `src/ctx.c` / `src/ctx.h`: `AtmelContext`'s flat register/IO/SRAM/Flash/EEPROM arrays
  become `struct gbuc_ctx`. The I/O array is indexed by **data-space** address (the
  `_SFR_IO8(x) + 0x20` alias rule of `avr/include/avr/iom328p.h`), so `SPL = 0x5D`,
  `SPH = 0x5E`, `SREG = 0x5F` (datasheet §6.5.1; probe `lds r24,0x005D` = `80 91 5d 00`).
  `ctx->sp` is the single 12-bit-meaningful SP with SPL/SPH mirrors; reset = PC 0,
  SP 0x8FF. Reset clears EEPROM by choice (upstream only clears it in the constructor);
  reset does **not** clear the bus hook tables (upstream `Register.Reset()` zeroes values
  only — device models survive resets).
* `src/bus.c`: handoff §7.1 API — hooks carry `user` + `ctx` and live inside
  `struct gbuc_ctx` (not file statics), so several machines can coexist. Write-through
  before the hook fires, matching upstream `WriteRegister` ordering.
* `src/timer.c` / `src/timer.h`: `UpdateTimers`/`NextTimerEvent` scheduling with the
  32-bit delta arithmetic kept as upstream (divergence note 1: truncates after ~134 s of
  emulated time). Register constants are data addresses (`TCCR0A = 0x44` = `_SFR_IO8(0x24)`).
* `src/cpu.c`: decode/dispatch/PC control from `AtmelProcessor.cs` + `OpCode.cs`, flag
  semantics from `FlagsRegister.cs` (`S = N ^ V` recomputed on every flag write), interrupt
  single-pending-flag + 4-cycle vector latency from `AtmelInterrupt.cs`. The LDS/STS 16-bit
  port has **no golden reference upstream**: upstream throws "2 word opcodes not supported",
  so those handlers are datasheet §29.3.2/§29.3.3-shaped and validated against the binutils
  ground truth in `tools/enc/` only.
* Engine divergences and bugfixes found by the T10/T12 differential gates (the
  independent-semantics model `tools/enc/model.py` and the corpus run), recorded so the
  golden trace is reproducible:
  - the ALU Rr field is bit 9 via `>>5` (upstream's own expression); the first cut tested
    bit 8, aliasing Rr to Rd whenever Rd >= 16 and Rr < 16;
  - STS/OUT/PUSH/pointer-ST keep the register in bits 8..4 (same field position as Rd),
    unlike the ALU two-register form;
  - IN/OUT address A = `((w >> 5) & 0x30) | (w & 0x0F)` over the full 0..63 range
    (handoff §8.3's printed `((w>>6)&0x30)` mismatches 48/64 binutils encodings);
  - pointer LD/ST/LDD/STD charge a **uniform 2 cycles** per the ATmega328P datasheet
    instruction summary; upstream's per-variant 1/2/3 mix is flagged
    "todo: timings need to be fixed" in upstream's own source;
  - skip (CPSE/SBRC/SBRS/SBIC/SBIS) taken costs **1 + size(next)** (datasheet 2/3
    cycles; upstream CPSE agrees, its SBRC-family returns a flat 2 — not copied for
    two-word targets);
  - the RET/RETI return PC reads the stack at SP+1/SP+2 (`ReadRamWord(SP + 1)`, also
    the real 328P layout with the decrement-first push); upstream's RETI and CALL use
    two push orders one byte apart, the port keeps one hardware layout for everything;
  - SPM is the plan.md §6.2 minimal shape (R1:R0 land in `spm_page[(Z & 0x7F) & ~1]`,
    `spm_writes++` per execution, flash never touched, SPM Z+ illegal at decode);
  - TST is `AND Rd,Rd` and CLR is `EOR Rd,Rd` (datasheet §29.1.1) — the decode table
    carries no TST/CLR rows and the census label classes stay binutils-clean;
  - timer: the CTC horizon is `OCR1A - tcnt1` (not `0x10000 - tcnt1`), `wgm1` is
    upstream's `(TCCR1B >> 1) & 0x0C`, and the prescaler/ClockTable pair is
    `{1,8,64,256,1024,1,1}` x `2^CLKPR` — the first cut's ATmega8 table, the shifted
    wgm decode, the delta-cycles-as-clock and the missing `Timer0/1 += cycles`
    accumulators all stopped or slowed the Gamebuino OCR1A == 280 millis tick.
* `tools/enc/` is host-side verification tooling (binutils oracle, plan.md §6.2/§9). It is
  never built, never shipped, never linked, never copied into `src/`, and not a licence
  exception; the fact set it produces (encodings) is Atmel documentation-derived. The
  T7/T13 additions (`table_scan.py` + `table-rules.txt` = the generated decode table,
  `table_apply.py` = the splicer, `table_scan.py build_wordoracle()` = the isolated-word
  binutils oracle, `model.py` = the independent-semantics differential model,
  `engine_probe.c`/`decode_probe.c` = host-only engine probes, `harness.py`/`asmwords.py`
  = the gate scripts, `tests/cpu/prog*.s` = the probe programs) are all our own C11/Python
  written for this milestone: no upstream source is copied into any of them, and the
  upstream *behaviour* they encode is cited in-place from `AtmelProcessor.cs`.

## 2. libretro API header (MIT)

| | |
|---|---|
| File | `src/libretro.h` — the libretro API header, copied **verbatim** |
| Project | The RetroArch team's `libretro.h` (v1 API), from `libretro/fuse-libretro` `src/libretro.h` |
| Copyright | Copyright (C) 2010-2024 The RetroArch team |
| Licence | MIT — the permission notice is inside the header itself (lines 1-26) |
| sha256 | `206fb1197b03adb179410ccc158793d6cec2209075a92a02e0c74b62565647b1` |
| Use | API contract only: types, enums, environment-call ids. It is the interface our core implements; it contains no emulator code |
| Obligations | Header shipped with its original copyright/permission text unmodified; not a GPL source, so it does not affect the core's MIT licence |

## 3. Executable golden reference (MIT)

| | |
|---|---|
| Project | Simbuino4Web (HTML5 port of the same engine) |
| Local copy | `/home/willow/Arduino/Simbuino4Web-patched/` (not part of this repo) |
| Use | Behaviour reference for LCD page-RAM state and audio timbre (plan.md §10.4) |
| Licence | MIT — it is shipped inside the Simbuino repo |

## 4. Test games (third-party binaries, not committed)

Copied by `tests/run-tests.sh` from `/home/willow/Arduino/Simbuino4Web-patched/hex` into
gitignored `tests/games/` (plan.md §10.4 corpus, interview turn #14):

`blocks.hex`, `a2k.hex`, `braverats.ino.hex`, `moumou.ino.hex`, `abcplay.ino.hex`, `sndfx.ino.hex`

These are Gamebuino Classic games by their respective authors, distributed for the Simbuino
web emulator. They are sample ROMs only — the `.pakz` ships them under
`Roms/Gamebuino Classic (GBUC)/` as playable samples, and they are never linked into the core.

## 5. Read-only reference material (never a build input)

| Material | Where | Licence | Used for |
|---|---|---|---|
| `reference/Gamebuino_r2_schematics.pdf` | `vendor/simbuino/reference/` | MIT (in Simbuino repo) | pin map, plan.md §2 |
| `reference/Nokia5110.pdf` (PCD8544) | `vendor/simbuino/reference/` | MIT (in Simbuino repo) | LCD command set, §6.4 |
| `reference/ATMega328p_data_sheet.pdf`, `Atmel_8-bit-AVR_*.pdf` | `vendor/simbuino/reference/` | MIT (in Simbuino repo) | CPU/peripheral semantics |
| `reference/SDCardStandardv1.9.pdf` | `vendor/simbuino/reference/` | MIT (in Simbuino repo) | SD audit background (§6.7) |
| `/home/willow/Arduino/Gamebuino-Classic/` (library 0.5.2) | local | MIT | frame pacing, PCD8544 constants, dithered gray, Timer2 audio facts (§6.4, §6.5) |
| simavr (buserror/simavr) | `/home/willow/Downloads/simavr/simavr-master` | **GPLv2+/GPLv3** | NOT USED as a source. Cross-check of pin map / ioport pull-up quirk only (§6.3, risk R5) |
| gbsim (33d/gbsim) | local clone | **GPLv3** | NOT USED as a source. Cross-check of PCD8544 command model + keydefs only (§6.4, §2) |

GPL sources are consulted at the level of *facts* (pin map, command semantics) and those
facts are re-derived from the datasheets + Gamebuino library, which is MIT. No GPL code,
header, table or translation enters `src/`.
