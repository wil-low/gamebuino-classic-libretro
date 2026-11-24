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
| `AtmelProcessor.cs` (opcode map, decode, dispatch, pipelining, PC control) | `src/cpu.c` | §6.2 | **ported** (M1-b); legality axis = §6 D11 (P0.5, 2026-11-24) |
| `AtmelContext.cs` (R[], RAM, word-addressed Flash, EEPROM array, Clock, NextTimerEvent, `UpdateInterruptFlags`) | `src/ctx.c` — the machine state; `src/cpu.c` `gbuc_irq_rearm()` is the verbatim port of `UpdateInterruptFlags()` (`AtmelContext.cs:118-141`), with the two queue bits it computes as `ctx->irq_pending_udre` / `ctx->irq_pending_spi` (`:27-28`) | §6.2 | **ported** (M1-b); SP width + above-RAMEND = §6 D9 (2026-11-24); the re-arm half = plan2-port P0.7 (2026-11-24 → §6 D14) |
| `FlagsRegister.cs` | `src/cpu.c` (SREG union) | §6.2 | **ported** (M1-b, S = N ^ V recompute) |
| `AtmelInterrupt.cs` (+ `AtmelProcessor.CheckInterrupts`, `AtmelContext.UpdateInterruptFlags`) | `src/cpu.c` (single pending flag, vector latency, the 20-row ATmega328P table; `gbuc_irq_rearm()` = the queue half, called from `spi_spdr_write()`/`gbuc_spi_receive_byte()` (SPI.cs:73/:58) and from `gbuc_cpu_step()` after a serviced vector (AtmelProcessor.cs:132); the queue gate is the knob `GBUC_IRQ_QUEUE`) | §6.2 | **ported** (M1-b; re-arm + queue gate plan2-port P0.7, 2026-11-24 → §6 D14) |
| `AtmelRegisters.cs`, `AtmelIO.cs`, `Register.cs`, `MemoryMappedRegister.cs`, `ObservableRegister.cs`, `ParameterHandler.cs` | `src/bus.c` — the fan-out CHAIN: `io_hook_w[256][4]` / `io_hook_r[256][4]` in `struct gbuc_ctx` (handoff §7.1), fired in attach order, the read chain a `ref int val` pipeline, `detach` by user pointer, census `bus wmax/multi/refused` in the log line | §6.2 | **ported** (P0.2, 2026-11-24) |
| `OpCode.cs` | `src/cpu.c` (opcode constants, pattern mask table) | §6.2 | **ported** (M1-b) |
| timer event scheduling inside `AtmelProcessor.cs` (`UpdateTimers`, `NextTimerEvent`) | `src/timer.c` | §6.2 | **ported** (M1-b) |
| `HexDecoder.cs` (record decode + `Packet()`), `RecordType.cs` | `src/ihex.c` (§6.1 loader; `mk_record()` in `tests/ihex_test.c` is the `Packet()` translation) | §6.1 | **ported** |
| `LcdDevice.cs` (+ `Simbuino.UI/Lcd/*` for display mapping) | `src/lcd.c` — panel model + page RAM + the four display-control modes + the extended set + RGB1555; the RST edge and the MOSI gate are the knob `GBUC_LCD_RST_GATE` (plan2-port P0.6) | §6.4 | **ported, parity-pinned** (M1-c; P0.6 2026-11-24 → §6 D8/D12/D13) |
| `SPI.cs` | `src/spi.c` (SPDR write/read, `SPSR.SPIF`, the subscriber fan-out, `gbuc_spi_receive_byte()`, the PB5/PB3 bit-bang behind `GBUC_SPI_BITBANG`, the `ctx->active` gate on the read's SPIF clear) + `src/board.c` (registers the panel as a subscriber) + the model's own PORTB subscription when the bit-bang knob is on (`SPI.cs:32`) | §6.4, plan2-port P0.1+P0.2 | **ported** (P0.1, 2026-11-23; Active gate P0.2, 2026-11-24) |
| `EEPROM.cs` (`:14-20` subscriptions, `:25` EECR read, `:28-35` EEDR read, `:37-55` EECR write) | `src/eeprom.c` + `src/eeprom.h` — upstream verbatim behind `GBUC_EE_GOLDEN = 1` (the constant-0 read, the `eeprom[EEAR]` EEDR read, `EEPE` alone writing with upstream's commented-out guard, instant, no self-clear, no interrupt), the datasheet register as the default (`EERE` loads EEDR + self-clears, the `EEMPE` four-cycle window, the write guard, `EEPE` self-clear at completion, EERDY raised per completed access, `ctx->active` on side effects only); `GBUC_EE_DELAY`, `GBUC_EE_RESET_ZERO`, `GBUC_EE_EERIE`; `src/board.c` attaches it and ticks its flush per slice; `src/diag.c` keeps the census on the same chain | §6.6 | **ported** (plan2-port P2 unit 1, 2026-11-24 → §6 D17/D18) **+ persisted** (plan2-port P2 unit 2, 2026-11-25: the plan.md §6.6 file, which upstream has **no** counterpart for → §6 D19) |
| `SdDevice.cs` | `src/sd_stub.c` (CS detection → freeze; **no** command emulation) | §6.7 | planned |
| `ADC.cs` | `src/adc.c` (battery 0x308 / ambient 0, `ADSC` completes immediately; `ctx->active` gates the conversion start, plan2-port P0.2) + `src/board.c` (attaches it) | §6.8 | **ported** (2026-11-22, `tests/board_test` stages 10-11) |
| `USART.cs` (`:57-101`) | `src/usart.c` — the `UDR0` write (TransmitLog collector + TXC0 raise + re-arm, `:94`/`:97`/`:100`), the `UCSR0A` read (knob `GBUC_USART_GOLDEN`: `= 1` is `:66`'s constant verbatim, `= 0` the live register), the `UCSR0A` write (§19.10.2 bit rules; `= 1` is `:70-79`'s empty handler) and the `UCSR0B` write (re-arm when the written byte sets UDRIE0, `:84`); `src/diag.c` keeps the census (`usart tx=`, `rd=`, `w=/`, `ubrr=`) fed by the model, the UBRR0L hook is diag's own | §6.8 | **ported** (plan2-port P1, 2026-11-24 → §6 D16: the register axis + the unmodelled 10 bit times) |
| `Buttons.cs` | `src/input.c` (the seven-key → (port, bit) map + `gbuc_key_mask()`, the keypad footprint 0x03/0x08/0xD4) + `src/board.c` (open-collector + pull-up PIN rule; plan2-port P0.4 makes the idle-input level the knob `GBUC_PIN_IDLE_LOW`) | §6.3, §6.9 | **ported** (M1-c, `tests/board_test` stages 1-3; parity swept at P0.4, 2026-11-24 → §6 D10) |
| `Simbuino.UI/Audio/AudioPlayer.cs` (`(val-128)/512`) + the executable `Simbuino4Web` `…audio.audioplayer.js` (72 lines, read-only reference) | `src/audio.c` + `src/audio.h` — the OCR2B write stream → 735 samples/frame at 44 100 Hz: `gbuc_audio_level()` is the mapping `(v-128)/512` in int16 units (`GBUC_AUDIO_STEP = 64`), the frame fill is the knob `GBUC_AUDIO_GOLDEN` (`= 1` `AudioPlayer.js:52-62` verbatim: fill BACKWARD from `CurrentSample` to `sampleNum`, tail padded with the last value `:35-38`, fixed 362 cycles/sample `:24`; `= 0` plan.md §6.5's cycle-delta grid `t0 + k*span/n`), the DC term is the knob `GBUC_AUDIO_DCBLOCK`, `gbuc_audio_volume`/`gbuc_audio_enabled` are the plan.md §6.10 options; `src/board.c` attaches it, `src/libretro.c` fills the frame window and emits the batch, `src/diag.c` keeps the census (`audio w= … s= … rms= peak=`) fed by the model | §6.5 | **ported** (plan2-port P3 unit 1, 2026-11-25 → §6 D20/D21/D22; **unit 2 same day** — the mode-aware duty from `WGM22..0`+`COM2B1:0`+`CS22..0`+`OCR2A`, the derived carrier, the `DDRD`/`PORTD` static level and the first-order RC → §6 D23/D24; **unit 3 same day** — the per-frame compare against the engine's own `AudioPlayer`, harness-side, sample-for-sample parity proven on a scripted stream → §6 **D25**) |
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
* M1-c, `src/lcd.c` (from `LcdDevice.cs` + `SPI.cs`): taken upstream — the 84x48 panel, the
  PC0/PC1/PC2 (RST/CE/DC) control lines, the command decode order (Function Set first,
  then the H==0 page/column commands), the horizontal auto-increment rule (`x` wraps at 84
  and advances the page, page wraps at 6) and the RST-edge reset rule. What is NOT taken is
  upstream's "CE high -> ignore the MOSI byte" gate (divergence D8): CE is a record here.
  plan.md §6.4's additions (ours, re-derived from the PCD8544
  command table + the library's constants, no code taken): the 84x6 page RAM, the four
  display-control modes, the extended instruction set, the `Display::update()` frame
  signature (a trailing `SETYADDR` after >= 5 pages) and the 0RGB1555 composition.
  Divergences from the PCD8544 datasheet, all recorded:
  - D7a **bias/temp are records, not analogue state**: `temp` and `bias` store what the
    extended-set commands (0x04/0x06, 0x10-0x1F) sent; plan.md §6.4 lists them as state,
    the panel content does not depend on them, and `vop` is only written by plan.md §6.4's
    "0x81-0xFF Set VOP" form (value in the command byte, so the library's `0xE0`+operand
    pair reads as `vop = 0x60` with the operand ignored).
  - D7b **the library's frame-counter commands (0x12, 0x13) are counted, not executed**:
    plan.md §6.4 does not list them; they land in the extended-set groups and are visible in
    the `bytes_cmd` census, and the panel content is unaffected.
  - D7c **vertical addressing is a state field only**: plan.md §6.4 lists it as state and
    lists no command that enters it, so no command sets `vertical`; the page/column counters
    stay usable in it (the Gamebuino library drives the panel in horizontal mode).
  - D7d **display-control decode is the plan's 4-value table on the low 3 bits**, with any
    other value logged and read as normal; the PCD8544's Power Control/Temperature/Voltage
    subgroup (which the library's 0x06, 0x0D, 0x12, 0x13 also belong to) is not modelled as
    an analogue bias/temperature effect.
  - D7e the panel is write-only: it takes MOSI bytes as a **subscriber** of `src/spi.c`
    (plan2-port P0.1), and MISO reads answer 0xFF (no device drives MISO on this board,
    plan.md §6.7's rule for the absent SD card). A SPDR write with `SPCR.SPE = 1` sets
    `SPSR.SPIF`, so avr-libc's `SPI_transfer()` poll terminates.
* P0.1, `src/spi.c` (from `SPI.cs`, plan2-port P0.1: the module `src/lcd.c` and `src/board.c`
  used to split). Taken upstream, line by line (map in `src/spi.h`): the `OnReceivedByte`
  broadcast on an SPE=1 `SPDR` write (`SPI.cs:61-74`), the MISO answer from
  `SPDR_ReadBuffer` (`SPI.cs:15`, `:40-43`), `SPI.ReceiveByte` as the slave's entry point
  (`SPI.cs:52-59`, the one `SdDevice.cs:63`/`:227` calls), the `SPIF`-clears-on-`SPDR`-read
  rule (`SPI.cs:45-49`), and the PORTB bit-bang with its guard verbatim (`SPI.cs:76-106`).
  Port decisions, all measured (progress.txt 2026-11-23 P0.1):
  - D8a **`SPCR.SPE = 0` gates the read path too**. Upstream gates only the write
    (`SPI.cs:64`); its read answers the MISO buffer whatever SPE says. We answer the stored
    byte with SPE = 0 (ATmega328P datasheet DS40011 §17.4: with SPI disabled, SPDR is an
    ordinary register). Pinned by `tests/lcd_test` stage 3b.
  - P0.1-b **the software-SPI bit-bang is off by default** (`GBUC_SPI_BITBANG = 0`). Upstream's
    guard is `if (SPCR.SPE == 1) return;` — its own comment asks "what's going on here? this
    should be 0?". The console drives the SPI in hardware (`SPCR = 0x5D`, MSTR+SPE, measured
    on blocks.hex), so the guard rejects every SCLK edge, which is also the hardware-faithful
    answer. Measured both knob values on the corpus (`tests/board_test` stage 5, 600 frames):
    identical cycles and PC for all five titles, `bitbang=0` in both — the path is exercised
    only by `tests/lcd_test` stage 3b (knob ON, SPE = 0: 8 edges → 0x5A, MSB first).
  - P0.1-c **`SPSR.SPIF` clears on the `SPDR` read** (upstream `SPI.cs:45-49`, plan2-port P0.1's
    acceptance bar). The datasheet's own rule (DS40011 §17.4) clears SPIF at the vector, or by
    a read of SPDR **followed by a write of SPSR**, so the read alone leaves it set; that side
    is `GBUC_SPIF_CLEAR_ON_READ = 0`. Measured on the corpus: with the read-clearing rule the
    games' `SPI_transfer()` polls count one iteration less — `braverats.ino.hex` 600 frames
    159 999 866 cycles PC=0x0A5A (default) vs 159 999 867 PC=0x0B15 (knob 0, == the
    pre-P0.1 baseline); blocks/a2k/moumou/sndfx are unchanged. `rx=0` everywhere: no slave
    publishes a byte until plan2-port P4.
* P0.2, `src/bus.c` + `src/ctx.c` + `src/lcd.c` + `src/spi.c` + `src/adc.c` (from
  `ObservableRegister`/`MemoryMappedRegister`/`AtmelContext.Active`, plan2-port P0.2):
  - **Fan-out is upstream's shape, and so is who subscribes.** `ObservableRegister` keeps
    two event lists (`MemoryMappedRegister.cs:71-72`); the listeners of one register are
    contributed by different devices: the PORT→PIN mirror subscribes to the port's own write
    register (`AtmelRegisters.cs:33`), SPI subscribes to port B for its clock (`SPI.cs:32`),
    LcdDevice to its reset port (`LcdDevice.cs:110`), ADC to ADCSRA (`ADC.cs:24`),
    AtmelContext to seven timer registers (`AtmelContext.cs:84-89`). `src/bus.c` is now a
    bounded chain per address and direction and each model subscribes to its own registers;
    `src/board.c`'s PORTC/PORTB fan-out dispatcher is gone (its ioport hook is a subscriber
    like the others), `src/lcd.c` owns a `gbuc_lcd_attach()` PORTC subscription, and
    `src/diag.c`'s counters subscribe next to the models. Measured chain widths on a board:
    `PORTC = 3` (mirror + panel + counter), `PORTB/DDRB/PORTD = 2`, `ADCSRA = 2`
    (model + counter), `SPDR = 1` write + 1 read; `bus wmax=3 multi=5/0 refused=0` on every
    corpus title (`tests/probe_restart tests/games/blocks.hex 120 8=256 20=0`).
  - **Chain bound 4, `GBUC_BUS_HOOKS`.** Upstream's lists are unbounded. A 5th subscriber is
    refused, counted (`ctx->bus_attach_refused`) and logged (`LOGW`); the census prints the
    count and the first address. A re-attach of a (hook, user) pair already in the chain is a
    **no-op**, not a refusal: measured 2026-11-24, `gbuc_board_reset()` re-runs
    `gbuc_timer_init()` + `models_attach()`, i.e. the timer's 8 addresses (CLKPR 0x61 first)
    and ~30 model subscriptions are re-issued on every reset, and the pre-P0.2 single slot
    made that an overwrite. Divergence from C# named: `+=` on the same handler fires it twice
    there, ours fires once. Refusals measured: 0 on the board's own attach, 0 on all five
    titles, and `refused=0` after a reset in `tests/board_test` stage 11.
  - **The read chain is the `ref int val` pipeline** (`MemoryMappedRegister.cs:85-87`): each
    listener gets the value the previous one left, the last one's answer reaches the reader,
    and the stored byte is never replaced. With one listener it is the pre-P0.2 behaviour,
    which is why the corpus is byte-identical (see the measurement below).
  - **`ctx->active` == `AtmelContext.Active`** (`AtmelContext.cs:52-59`). Upstream gates
    exactly one site with it (`grep -rn Active src/Simbuino.Emulator` → `SPI.cs:45`): the
    SPIF clear inside the `SPDR` read. Ported verbatim, including the census (`spi held=`).
    plan2-port §3 P3's widening (ours, upstream has no gate there): the **ADC conversion
    start** (`adc.c`: ADSC self-clear + ADIF + the dispatcher wake) is also suppressed when
    inactive; the ADCH/ADCL read hooks have no side effect upstream and stay ungated. The
    EEPROM model takes the same gate at plan2-port P2 (its EECR/EEDR hooks answer values,
    and today's EECR hook in `diag.c` is a counter, not machine state).
  - **Both sides of `GBUC_ACTIVE` measured** (default 1), 120 frames, keys B+UP
    (`8=256 20=0`): with `active=0` every `SPDR` read skips its SPIF clear
    (`spi held=21724` blocks, 21202 a2k/braverats/moumou, 20685 sndfx == the `r=` count)
    and the frames are unchanged (same panel bytes and lit pixels); the ADC widening is not
    exercised by the corpus (`adc conv=0`, `adcsra w=4` on four titles, `w=8` on blocks: the
    games write ADCSRA with ADSC/ADEN off), so it is pinned by `tests/board_test` stage 11
    and by stage 7's `#if GBUC_ACTIVE` pair only. 600-frame gate, `active=0`:
    `braverats.ino.hex 159 999 867 cycles PC=0x0B15` — the same number `GBUC_SPIF_CLEAR_ON_READ=0`
    produced in P0.1, reached by a different route (SPIF never cleared by a read), and
    blocks/a2k/moumou/sndfx unchanged. Default build: 159 999 866 / 0x0A5A on braverats,
    all five titles equal to the plan2 §0 baseline.
  - **A veto re-raises the whole chain** (`src/ctx.c`'s documented veto shape, unchanged by
    P0.2, now measured): the adc model's self-clear of ADSC fires the diag counter listener
    too, so `diag.adcsra_w` counts 2 per conversion (guest byte + model byte) while
    `adc_w` counts the guest's. Pinned in `tests/board_test` stage 11.
* P0.6, `src/lcd.c` (plan2-port P0.6, measured 2026-11-24): the panel's three parity axes,
  pinned against a transcription of `LcdDevice.cs` that lives in `tests/lcd_test` stage 6 (the
  golden rules are a gate there, never a second model in `src/`).
  - **Decode order: parity.** All 512 (mode x command byte) cases agree on the axis the golden
    panel has (`CurrentX`, `CurrentY`, `ExtendedMode`) except the two rows of D13 below.
    Upstream decodes four groups out of 256 — NOP `0x00` (`:262-264`), Function Set `0x2x`
    (`:265-267`), and in H==0 only Set Y `0x4x` (`:273`) and Set X `0x8x` (`:275`); its H==1
    branch is empty (`:277-280`). Every plan.md §6.4 addition (display control, TD/PD, Set VOP,
    bias, temp — 161 of the 512 cases) is a field upstream has no counterpart for, so it is
    counted in `gbuc_lcd::cmd_grp` instead of being called a divergence.
  - **Horizontal wrap: parity, pixel-exact.** One 504-byte frame paints the identical 4032
    pixels in both engines and ends at the same (x, y); two frames in a row wrap the page to 0
    in both. Upstream's page wrap also forces `Refresh(true)` (`:256`): its frame clock is the
    byte count, ours is the trailing `SETYADDR` (§6.4) — blocks.hex 120 frames: `frames=50`
    against 21168 data bytes (42 page wraps).
  - **D12, the RST edge + the MOSI gate: the knob `GBUC_LCD_RST_GATE`** — §6 D12.
  - **D13, the Set-Y clamp** — §6 D13. The two divergences the 512-case sweep reports are
    exactly `0x46` and `0x47`; the corpus census says no title sends them (`sety_oob=0` ×5).
  - **D8 census re-dated:** `bytes_ce_high = 0` on all five titles (120 frames + keys, and at 20
    frames in `tests/lcd_test` stage 5), so the gate upstream applies at `LcdDevice.cs:238`
    drops **nothing** on this corpus. The 2026-11-21 number (a2k, 522 bytes/frame with CE high)
    belongs to the 2015 binary, not to the §10.4 rebuild: `tests/probe_lcdpins
    tests/games/a2k.hex 60` shows PC0 RST high from frame 0 (`PORTC 08->09`, DDRC=07 DDRB=2C)
    and the CE pulse around every transfer (`09->0B` / `0B->09`, SPDR 21, 14, BC, 20, ...).
* P2 unit 2, `src/eeprom.c` + `src/libretro.c` (plan.md §6.6, plan2-port §4 P2 unit 2, measured
  2026-11-25): the EEPROM **file** is not a translation — `EEPROM.cs` has no file at all (its
  array is a `byte[]` living exactly as long as the process), so the whole module half is
  plan.md §6.6's own text, and nothing in it is MIT-derived. Path rule, the create-on-first-write
  rule, the erased level for an absent file, the flush points (unload / serialize / ~10 s of
  gameplay on the **machine** clock) and the temp file + rename are plan.md's words turned into
  libc calls (`fopen`/`fwrite`/`fclose`/`rename`/`remove`/`mkdir`/`strerror`) — the plan.md §8
  libc+libm-only audit re-ran over it (`AUDIT PASS`, max `GLIBC_2.17`). Divergence row: §6 D19.
* M1-c engine fix, found by the §6.4 corpus gate (`tests/lcd_test.c` stage 5): the
  interrupt **vector table** in `src/cpu.c`. The ATmega328P gives every vector a 4-byte
  slot, and avr-libc places `__vector_N` at word address `2*N`; the corpus games carry
  exactly 26 four-byte JMP entries at words 0, 2, 4, ... 0x32. The datasheet's Table 12-1
  numbers (used as word addresses) shift every source from PCINT0 up by one slot, which
  sent the Gamebuino's Timer0 millis tick to `__bad_interrupt` (`jmp 0`) - the games
  restarted themselves, `Display::begin()` never reached `SPI.transfer`, and no game drew
  anything. Ground truth: `blocks.hex` installs handlers at word 0x16 (`__vector_11`,
  Timer1 compare A - the library's `OCIE1A`/OCR1A = 280 tick) and word 0x20
  (`__vector_16`, Timer0 overflow - the Arduino core's `millis()` ISR), enabled by its
  `TIMSK1 = (1 << OCIE1A)` and `TIMSK0 = (1 << TOIE0)`. Related: the CTC path in
  `src/timer.c` now sets `OCF1A` only (CTC on OCR1A does not set `OCF1B`), and the frame
  tick is gated on the Timer1 compare A row.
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

`blocks.hex`, `a2k.hex`, `braverats.ino.hex`, `moumou.ino.hex`, `sndfx.ino.hex`

One title from the turn #14 corpus is **out** (2026-11-21, user decision): it is not a working
app, so it is no gate subject and no sample ROM. The D1 finding below was first traced on that
title; `braverats.ino.hex` and `sndfx.ino.hex` carry the same evidence in the gates.

`a2k.hex` was **rebuilt** on 2026-11-21 (plan.md §10.4 substitution), same route as
`braverats.ino.hex`: `arduino-cli 1.4.1 compile --fqbn arduino:avr:uno
--libraries "$HOME/Arduino/libraries"` on `/home/willow/Arduino/A2K/A2K.ino` (the 2015 source
tree, Atmel Studio project of the same code). The shipped file is the build output
(11266 bytes, crc32 0x347FDE1A); the 2015 binary that came from the Simbuino4Web corpus is kept
next to it as `hex/a2k.hex.legacy-2015-pre-r2`. Reason: the legacy binary drives no panel control
line the console has — `tests/probe_lcdpins` shows `PORTC = 0x18` held for the whole transfer
window (PC0 RST low => panel in reset, PC2 D/C low => every byte a command) with only PD0
toggling, so it paints nothing here and nothing in Simbuino4Web either (same two lines, §5 row
"LcdDevice pin wiring"), while the rebuild paints on the plan.md §2 pins (host: lit=686, 9
`Display::update()` frames; confirmed on tg5040 by the user).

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
| `/home/willow/Arduino/Gamebuino-Classic/` (library **0.5.2**, git `Gamebuino/Gamebuino-Classic`) | local | **LGPL-3.0** (the tree ships `lgpl-3.0.txt`; `library.properties` 0.5.2) | frame pacing, PCD8544 constants, dithered gray, Timer2 audio facts (§6.4, §6.5). Facts only, read-only; NOT compiled, NOT linked |
| `/home/willow/Arduino/libraries/Gamebuino/` — **the corpus build root**, identified 2026-11-22 as `Rodot/Gamebuino` commit `599123a` (2015-07-29) = **0.5.1 generation, pre-split**, with 2 local `settings.c` flags (`ENABLE_BATTERY 0`, `ENABLE_BACKLIGHT 0`) | local | **LGPL-3.0** | NOT USED as a source of code. Facts only: `settings.c` SCR_RST=A0/SCR_CS=A1/SCR_DC=A2 + SCR_CLK 13/SCR_DIN 11, `Display.cpp` begin()/command()/data() line order (the D8 evidence), and the build recipe of the rebuilt `a2k` corpus title (§4) — the `.hex` files are *compiled from* this library, so the compiled programs are the library's users, not a link of it |
| `/home/willow/Arduino/Gamebuino-master/` (`Rodot/Gamebuino` @ `599123a` + `hardware/` + `hex/`) | local | **LGPL-3.0** (library + bootloader), MIT (bundled SdFat/petit_fatfs) | NOT USED. Facts only: the 0.5.1 `settings.c`, the 2015 `gamebuino` board definition and the `gamebuino_boot` bootloader layout behind the §6.1 loader rules |
| `/home/willow/Arduino/hex/` (49 Gamebuino game exports, no sources) | local | authors' works, distribution copies | corpus ancestry evidence only: `tests/games/blocks.hex` is byte-identical to `hex/BLOCKS.HEX` (md5 `c6aa52ab…`) → `blocks.hex` has no source on this host; never a build input |
| Simbuino `LcdDevice.cs` / Simbuino4Web `Lcd.js` pin wiring | `vendor/simbuino/`, `/home/willow/Arduino/Simbuino4Web-patched/` | MIT | Fact: the panel lines are hardcoded `const` bits `RESET_BIT 0`, `SCE_BIT 1`, `DC_BIT 2` on `AtmelContext.C` in both, with **no fallback for any other mapping** (the only `PORTD` use is the backlight, `& 0x20`). That is why one control-line map exists in `src/lcd.c` and why no pin-map core option is shipped |
| simavr (buserror/simavr) | `/home/willow/Downloads/simavr/simavr-master` | **GPLv2+/GPLv3** | NOT USED as a source. Cross-check of pin map / ioport pull-up quirk only (§6.3, risk R5) |
| gbsim (33d/gbsim) | local clone | **GPLv3** | NOT USED as a source. Cross-check of PCD8544 command model + keydefs only (§6.4, §2) |

GPL sources are consulted at the level of *facts* (pin map, command semantics) and those
facts are re-derived from the datasheets + the Simbuino engine (MIT). No GPL code,
header, table or translation enters `src/`. The Gamebuino **library** trees above are LGPL and
are read-only reference: no library source, header, table or translation enters `src/` either —
the library appears in this project only compiled into the sample `.hex` files (§4). Library-tree
comparison and the keep-as-is decision: [`doc/source_comparison.md`](doc/source_comparison.md) §1-§3, §8.

## 6. Deliberate divergences from the reference engine

Every row here is a place where the port **knowingly does not copy** upstream. Each was
found by a corpus game dying in `tests/board_test` stage 5 or by the datasheet contradicting
upstream; each has a gate line that pins it. Frame hashes move with these fixes
(plan.md §10.1's rule that engine fixes re-freeze the hashes).

| # | Subject | Upstream (MIT, pinned commit) | This port | Why / evidence |
|---|---|---|---|---|
| D1 | CALL/RCALL/ICALL/interrupt/RET stack layout | `AtmelProcessor.cs` 443-445 (CALL), 661-663 (RCALL), 1048-1050 (ICALL) push high-then-low; `RET` 1061 reads `ReadRamWord(SP+1)`. `CheckInterrupts` 1486-1551 pushes the frame PC **low-first** while its `RETI` reads the CALL layout — the two halves are byte-swapped against each other | One layout everywhere: push high-then-low (decrement-first), `RET`/`RETI` read the little-endian word at `SP`, interrupt frames use the same order | The hardware convention (AVR Instruction Set Manual CALL pseudo-code, datasheet §29.9.4 `RET`). Upstream's own CALL/RET pair agrees with it; only its interrupt frame diverges. Found on a corpus title (traced with `tests/probe_halt.c`; that title is now out of the corpus): the startup `__init_array` thunk at word 0x16D returns to 0x6F into `.data` and hits `.word 0x003A` |
| D2 | RJMP/RCALL displacement width | `AtmelProcessor.cs` 284-287 `RJMP`: `opcode & 0x000f) + ((opcode & 0x0f00)>>4)` = the 7-bit **branch** field (±127 words); `RCALL` 661-663 uses the low byte (8 bits) | `K12(w)`: bits 11..0 sign-extended, ±2048 words (AVR Instruction Set Manual "RJMP - Relative Jump") | avr-objdump on `blocks.hex` word 0x1307 = 0xC2BD is `rjmp .+1402` (+695 words); the 7-bit read gave −67 words and landed in `.data` at word 0x12C5 (`tests/board_test` stage 5) |
| D3 | Interrupt vector addresses | `AtmelRegisters.cs` enum: ATmega2560/ATmega32U4 numbers (`TIM0_OVF 0x52`, `INT1`, `USB`), used halved as PC words. Simbuino4Web `AtmelProcessor.js:23-26` labels `TIM1_COMPA: 0x16`, `TIM0_OVF: 0x20` — a table shifted by one vector, which happens to land on the ISRs the shipped games install | ATmega328P datasheet §12.6.1 Table 12-1 numbers used **as word addresses** (INT0 0x02 … EEPROM 0x30), Table 12-2 priority order; no INT1, no USB (the 328P has neither: `GIMSK` = INT0 + PCIE0..2) | The games are the ground truth: `a2k.hex`/`blocks.hex` carry avr-libc's 26 four-byte JMP entries at words 0,2,…,50, with real ISRs at word 0x16 (Timer1 compare B) and word 0x20 (SPI). The halved 2560 table sent the tick to word 0x29 — the middle of a JMP — where `a2k.hex` executed 0x033C and halted |
| D4 | LD/ST cycle count | `AtmelProcessor.cs` returns 1/2/3 per pointer variant, with its own comment `todo: timings need to be fixed` | 2 cycles for every LD/ST form | ATmega328P datasheet instruction summary; timing is auditable by cycle counts, so the datasheet number is the one the gates can check |
| D5 | Pin-change interrupts | Not modelled upstream at all | `PCINT0..2` rows (flag `EIFR.PCIFn`, enable `EIMSK.PCIEn`, vectors 0x04/0x06/0x08) | plan.md §2 R5 (the button-crosstalk rule) is only testable with the pin-change path present; `tests/board_test` stage 2 exercises it |
| D6 | Timer0 overflow enable semantics | `CheckInterrupts` gates the timer sources on the model-internal flag (`Timer0OutputCompareFlag`) and `TIMSK0`, using the 2560 flag/enable pairing (`SPCR` for the SPI flag/enable, `UCSR0B` bit 0 for the USART enables) | Datasheet pairing: SPI flag `SPSR.SPIF`/enable `SPCR.SPIE`; USART RX `UCSR0A.RXCU`/`UCSR0B.RXCIE`, UDRE `UCSR0A.UDRE`/`UCSR0B.UDRIE`; ADC `ADCSRA.ADIF`/`ADCSRA.ADIE` | The upstream pairing arms USART/SPI interrupts on the wrong enable bits (`UCSR0B` bit 0 is RXEN, not an interrupt enable), which the games' own init writes expose |
| D8 | CE gates the MOSI byte | `LcdDevice.cs:238` / `Lcd.js:115`: `if (SCE_PORT.WriteRegister.Value & (1 << SCE_BIT)) return;` — every byte arriving while the line is high is dropped. Correct for a bare PCD8544 module on a breadboard | CE is a record, not a gate: the byte is taken whatever CE says, and counted in `bytes_ce_high` so the census still shows the shape | The console's Nokia 5110 module ties SCE low, and both Gamebuino libraries pulse the MCU's CS pin around every transfer (`Display::command()/data()`: `digitalWrite(cs, LOW); SPI.transfer(); digitalWrite(cs, HIGH)`), so a CS-ignoring transfer begins with the line high. Census with `tests/probe_lcdpins` (60 frames/title): the rendering titles assert CE low around every transfer (gate would drop nothing); the 2015 `a2k` binary asserts CE low exactly once and delivers 522 bytes/frame with CE high — the upstream gate blanks it in Simbuino4Web exactly as it did here. **Re-dated 2026-11-24 (plan2-port P0.6):** the corpus `a2k.hex` is the §10.4 rebuild, and it drives the §2 lines — PC0 high from frame 0, CE pulsed around every transfer — so today the gate's census counter `bytes_ce_high` is **0 on all five titles** and the divergence costs nothing on this corpus; `tests/lcd_test` stage 6 (iii) pins the two behaviours side by side, and stages 1 + 3 pin them through the panel state machine and the SPI path. Ratified as plan.md **OD-6** (2026-11-24) |
| D9 | SP width, and what lives above RAMEND (`AtmelContext.cs` / `MemoryMappedRegister.cs`) | `MemoryMappedRegister.cs`: `SP = R[SPL] | (R[SPH] << 8)` — an **unmasked** 16-bit pair, push/pop/ret updating it `& 0xffff`; `AtmelContext.RAM` is one flat array, so a read above RAMEND grows the JS sparse array (Simbuino4Web returns `undefined`) and the byte is never the game's own `.data` | SP is a **masked** pair, and the width is a knob: default 12-bit (`GBUC_SP_MASK 0xFFF`, `GBUC_SPH_MASK 0x0F`), `GBUC_SP_11BIT` = the datasheet Register Summary width (`0x7FF`/`0x07`), `GBUC_SP_16BIT` = golden parity. Above RAMEND the decode selects nothing: a read answers `0x00`, a write is lost; `-DGBUC_SRAM_WRAP=1` restores the pre-fix 2 KB mirror `0x100 + ((addr-0x100) & 0x7FF)` | **The datasheet contradicts itself** (`vendor/simbuino/reference/ATMega328p_data_sheet.pdf`): §6.5 "Initial Stack Pointer value equals the last address of the internal SRAM" + §7.3 fig. 7-3 SRAM top `0x08FF` need bit 11, while the Register Summary "Memory Map" row `0x3E (0x5E) SPH – – – – – (SP10)5. SP9 SP8` with note 5 "Only valid for ATmega88PA/168PA" leaves the 328P 11 bits. 12-bit is the only width that can hold its own reset value, and it measures best: blocks.hex 120 frames press-A → landings 1 (frame 12, PC 0x0000) with SP `0x494..0x8FF`; `-DGBUC_SP_11BIT` keeps the landing and is worse (SP `0x075..0x496`, stack in the register-file/I/O window, and the app starts writing the console — `usart tx=2676` vs 0). Above RAMEND: `-DGBUC_SRAM_WRAP=1` changes **nothing** on all five titles (blocks 159 999 934 / PC 0x152C, a2k 159 999 854 / 0x095A, braverats 159 999 866 / 0x0A5A, moumou 159 999 808 / 0x222E, sndfx 159 999 833 / 0x09B7 — identical to the plan2 §0 baseline), so the unwired window is kept and the mirror is only a measuring knob. `tests/cpu_test` stage 5 pins both axes for every knob value (plan2-port §3 P0.3, progress.txt 2026-11-24) |
| D10 | The PIN level of an idle input, a key bit wired as an output, and **when** PIN is updated (`AtmelRegisters.cs:36-44` + `Buttons.cs:33-84`) | A PORT write mirrors into PIN **only the output bits** (`readVal &= ~direction; readVal |= direction & newVal`) on a register file `ClearRAM()` zeroed; the only writer of an input bit is Buttons, which writes 1 released / 0 pressed to the **seven key bits only** (`Reset()`, Buttons.cs:33-42) whatever DDR says. So a released board reads `PINB 0x03 / PINC 0x08 / PIND 0xD4`, every other input bit is **0**, a pressed key forces 0 **into an output pin**, and a DDR 1→0 flip with no PORT write leaves PIN **holding** the old mirrored level | PINx is recomputed from DDR/PORT/keys at every read (plan.md §6.3): outputs mirror PORT and a key never forces a level into an output; keypad bits read 1 released / 0 pressed; the **idle** input bits read 1 (the §6.3 pull-up), which is `GBUC_PIN_IDLE_LOW = 0`, the default. `= 1` reproduces upstream's level (idle inputs 0, reset `0x03/0x08/0xD4`) | Swept, not argued — `tests/board_test` stage 12 runs 131 072 cases per port (every DDRx × every PORTx × {all released, all pressed}) and asserts the exact XOR per case. At the default knob the divergence is exactly the idle-input bits (0xFC / 0xF7 / 0x2B against the keymask 0x03 / 0x08 / 0xD4) **plus** the key bits wired as outputs (0x03 / 0x08 / 0xD4: upstream writes into them on a pressed key *and* on a released one, we mirror PORT); at `GBUC_PIN_IDLE_LOW=1` the idle divergence is **0x00 on all three ports** and the reset byte equals upstream's byte for byte. The key-bit divergence stays on both knobs: it is the §6.3 rule (risk R5, the rule the games' `gb.buttons` reads depend on), not a level choice. Order divergence, same stage: `PORT=0xFF` then DDR 1→0 → upstream holds 0xFF, we recompute (diff 0xFC/0xF7/0x2B at knob 1, 0x00 at knob 0); `PORT=0x00` then DDR 1→0 → upstream holds the key bits, diff 0xFC/0xF7/0x2B at knob 0 and 0x00 at knob 1. Corpus A/B (`tests/board_test` stage 5, 600 frames, keys): only **braverats** moves — 159 999 866 / PC 0x0A5A at knob 0 → 159 999 871 / PC 0x0A38 at knob 1; blocks/a2k/moumou/sndfx byte-identical, the three `PC=0x3FFE` halts unchanged (stalls 503/501/383). The titles do read the difference: diag's new `pin` census (`tests/probe_restart <hex> 120 8=256 20=0`) shows every title reading PINB in frame 0 with DDR=0 — `first=B@f0 FF ddr=00 pc=0x4C5` (blocks), `r=86/43/172`, obs `FF/FF/FF` at knob 0 vs `07/0B/F4` at knob 1. Flaws F3's "floating direction line reads as pressed" only exists on the golden side |
| D11 | Which opcodes are **illegal**: the ATmega328P set vs upstream's own executable set (`AtmelProcessor.cs` opcode map) | 14 handlers `throw new NotImplementedException()` — lines 405 `break`, 594 `des`, 600 `eicall`, 606 `eijmp`, 612 `elpm1`, 618 `elpm2`, 624 `elpm3`, 644 `fmul`, 650 `fmuls`, 715 `lac`, 721 `las`, 727 `lat`, 1271 `sleep`, 1277 `spm` (`"1001 0101 111x 1000"`, so it covers `spm Z+` too); everything the map has **no** handler for (fmulsu, the `.word` tail, the q>=64 halves) crashes at `Step()`'s `OpCodeMap[opCode]` (line 138); `XCH` has a real body (1460-1468: plain exchange of Rd with `RAM[Z]`, 1 cycle, no flags) and `WDR`'s throw is commented out (NOP) | The shipped model is 328P-true (handoff §4): SLEEP/SPM/LDS/STS execute, the non-328P forms are ILLEGAL. `GBUC_LEGALITY_GOLDEN=1` maps the delta to upstream: SLEEP + SPM become the golden crash path (our halt, tag `golden-throw`), XCH executes upstream's body verbatim, LDS/STS stay legal. Tag 0 = `328p`, tag 1 = `golden-throw`, both in the halt log |

  Measured 2026-11-24 (plan2-port §3 P0.5, progress.txt): the throw census is **comment-stripped**, which matters — the raw grep also reports 841 and 1382, and those are commented-out `OpCode_LDS16`/`OpCode_STS16` stubs, so upstream implements `lds` (828-834) and `sts` (1367-1376) and the corpus runs them (blocks.hex executes **2 430 884 LDS + 52 380 STS** in the 600-frame key sequence, `tests/board_test` in a `-DGBUC_EXEC_CENSUS=1` build). Corpus A/B on the axis (`tests/board_test`, 600 frames, keys): both sides give blocks 159 999 934 / PC 0x152C, a2k 159 999 854 / 0x095A, braverats 159 999 866 / 0x0A5A, moumou 159 999 808 / 0x222E, sndfx 159 999 833 / 0x09B7 and the same three `PC=0x3FFE` stalls (503/501/383) — the corpus executes **none** of the delta rows (`sleep=0 spm=0 xch=0` on all five titles), so the legality axis is inert here and the only illegal-path hits are the erased-flash `0xFFFF` tail, tagged `328p` at knob 0 and `golden-throw` at knob 1. `tests/cpu_test` stage 8 pins the 18-row map, the LDS/STS correction, the two tags and XCH's body on both sides (214 checks / 0 failures at knob 0; 217 checks / 3 failures at knob 1, and those 3 are stage 1 — the shipped table — naming the delta rows `spm`, `sleep`, `xch`) |

| D12 | The **RST edge** direction, and what gates a MOSI byte (`LcdDevice.cs:132-143` + `:235-241`, `Lcd.js:51-62`) | `LcdDevice_OnResetChanged` returns unless the RST bit **changed** *and* the new value has it **set**: only the rising edge resets (`CurrentX/CurrentY/ExtendedMode` + the panel is cleared). A falling edge does nothing, and `spi_OnReceivedByte` gates on **CE alone** (`:238`) — RST never drops a byte, so bytes written while the line is low land at the pre-reset pointer and stay on screen | Default `GBUC_LCD_RST_GATE = 1` = plan.md §6.4 ("RST(PC0) low = reset") + the chip: the low level resets, the rising edge ends the reset, MOSI bytes while RST is low are ignored (`bytes_ignored`). `= 0` is upstream verbatim: rising edge only, no RST gate, and the new `bytes_rst_low` census counts what the chip's gate would drop | Measured 2026-11-24 (plan2-port P0.6, `tests/lcd_test` stage 6d, both knob values): (i) the library's begin() pulse with a byte injected while RST is low ends in **parity** (x=0, y=0, extended=0, panel clear) because the rising edge is a reset in both models — the divergence is confined to the mid-pulse window, where upstream accepts and decodes the byte (`ext` becomes 1) and we drop it; (ii) a falling edge with no rising edge: ours clears the panel (8 lit → 0) and drops the next byte, upstream keeps 8 lit and decodes it. Corpus census (`tests/probe_restart tests/games/<title>.hex 120 8=256 20=0`, new `panel census:` line): `rst_low = 0` and `ignored = 0` on all five titles, and the 600-frame corpus numbers are identical on both knob values — the axis is inert on this corpus, the mechanism is pinned by the unit stage |
| D13 | The Set-Y (page) clamp (`LcdDevice.cs:273`, `Lcd.js:139`) | `CurrentY = Math.Min(data & 7, Height - 1)` clamps to **47 rows**, not to the 6 pages, so `0x46`/`0x47` set CurrentY to 6/7; the next data byte then draws at rows 48..63, i.e. past the 84x48 panel: `Target[]` is `new byte[Width*Height]` (C# → `IndexOutOfRangeException`), the JS `Pixels` array silently **grows** | The page is clamped to the last page (5), counted in `sety_oob` | The only two divergences the 512-case decode sweep finds on the addressing axis are exactly `0x46` and `0x47` (`tests/lcd_test` stage 6a: ours y=5, upstream y=6/7); the corpus census says no title sends them (`sety_oob = 0` on all five, 120 frames + keys), so the clamp is a legality fix with no corpus effect |
| D14 | **What arms an interrupt vector**: the chip's flag + enable pair vs upstream's queue (`AtmelProcessor.cs:130` + `AtmelContext.cs:118-141` + `CheckInterrupts` 1473-1554) | `Step()` runs `if (AtmelContext.InterruptPending && CheckInterrupts())`, and `InterruptPending` is set by only two things: `UpdateInterruptFlags()` (the three timer flags + its `UDRE_InterruptPending` + `SPI_InterruptPending`, the last two additionally requiring `SREG.I == 0`) and `UpdateTimers` (1584/1614/1670). `CheckInterrupts` reads `SREG.I`, the internal flags and the TIFR bit — **never TIMSK/EIMSK** — and services five sources, in the fixed order TIM1 COMPA → TIM1 OVF → TIM0 → UDRE → SPI. INT0, PCINT0..2, all of Timer2, the ADC, the EEPROM-ready vector and USART RXC/TXC have no source at all: a game that enables them gets no interrupt | The dispatcher is **level-triggered from the registers**: 20 rows, each firing on `SREG.I` + its hardware flag bit (`TIFR0/1/2`, `EIFR`, `SPSR.SPIF`, `UCSR0A/B`, `ADCSRA`, `EECR`) + that source's enable bit (`TIMSK0/1/2`, `EIMSK`, `SPCR.SPIE`, `UCSR0B`, `EECR`), priority order = datasheet Table 12-2. The queue is ported (so the P1/P2 models have the API upstream's models call) and the gate is the knob: `GBUC_IRQ_QUEUE = 1` adds upstream's `InterruptPending &&` test, `= 0` (shipped) leaves it out | Measured 2026-11-24 (plan2-port P0.7, progress.txt, plan.md **OD-7**). Census of the 600-frame key-sequence run (`tests/board_test` stage 8, `-DGBUC_EXEC_CENSUS=1`): the corpus takes two vectors only — `oca1` (Timer1 COMPA, word 0x16) 3 479 642 / 93 826 / 570 779 / 205 355 / 571 303 and `ovf0` (Timer0 overflow, word 0x20) 60 169 / 1 614 / 9 765 / 3 531 / 9 765 for blocks/a2k/braverats/moumou/sndfx; re-arm calls 3 991 458 / 113 023 / 635 351 / 246 638 / 682 405. **`gated = 1` on blocks and moumou, 0 on the other three** — exactly one ready source per affected title has no queue entry upstream: the EEPROM-ready vector. At `GBUC_IRQ_QUEUE = 1` it is suppressed, moumou's 600-frame state moves (159 999 807 / PC 0x222E vs the baseline 159 999 808) and moumou no longer reaches the `PC=0x3FFE` tail (`tests/board_test` 2 failures, not 3); blocks/a2k/braverats/sndfx are byte-identical on both knob values. At 120 frames the axis is inert (`tests/probe_restart tests/games/<title>.hex 120 8=256 20=0` → `irq: … gated = 0`). Pinned by `tests/cpu_test` stage 9 (both sides, knob-aware); P0.7's census also **exposed a shortcut in our own table**, recorded rather than fixed: the EERDY row uses `EECR.EERE` as both flag and enable, where the chip's enable is `EERIE` (EECR bit 3) and EERDY has no readable flag bit — that row is the only thing the queue gate suppresses on this corpus, so its fix belongs with the EEPROM model (`doc/plan2-port.md` §4 P2) |
| D15 | Clearing `SPSR.SPIF` **from the vector** (`AtmelProcessor.cs:1547-1552`) | Upstream's SPI branch ends with `SPI.SPCR[AtmelIO.SPIF] = 0;`. `SPCR` bit 7 is **SPIE**; `SPIF` lives in `SPSR` (avr/iom328p.h), so the vector clears the interrupt *enable* and leaves the flag standing | The vector clears `SPSR.SPIF` (plain store in the dispatcher, handoff §8.4) | Datasheet DS40011 §17.4: "SPIF is cleared by hardware when executing the corresponding interrupt handling vector". Pinned by `tests/cpu_test` stage 9 case A (`SPSR.SPIF` reads 0 after the vector at word 0x22, `SPCR` untouched). Upstream's own read path is what usually clears its flag (its `SPDR_OnRegisterRead`, `SPI.cs:45-49`), which is plan2-port P0.1's knob D-row `GBUC_SPIF_CLEAR_ON_READ` — so on a polling game the two engines agree by a different route |
| D16 | The **USART0 transmitter's register** and the cost of a character (`USART.cs:57-101`) | `UCSR0A`'s **read handler answers the constant `UDRE0|TXC0`** (`:64-67`, "the transmit buffer is always empty for now") and its **write handler is empty** (`:70-79`), so the guest's byte sits in the register file (ClearRAM-zeroed → `0x00` at reset) and no reader can ever see it: a guest write that clears TXC0 is invisible, `U2X0` is invisible, the reader's byte never changes. A `UDR0` write raises TXC0 (`:97`) and calls `UpdateInterruptFlags()` (`:100`) in the same cycle, so a character costs **no time at all**; `UCSR0B`'s handler re-arms only when the byte written sets UDRIE0 (`:84`) | `GBUC_USART_GOLDEN = 0` (the default, the model) keeps a **live register**: reset `UCSR0A = 0x20` (§19.10.2 "UDREn is set after a reset to indicate that the Transmitter is ready", TXC0 0), a `UDR0` write raises TXC0 + re-arms, write-1 clears TXC0 (§19.6.3), U2X0/MPCM0 pass through, RXC0 is never set (no receiver, plan.md §6.8), FE0/DOR0/UPE0 forced 0 ("Always set this bit to zero when writing to UCSRnA"). `= 1` is upstream verbatim: the constant read, the empty write handler. **Neither side models the 10 bit times** (§19.6.3): at UBRR0 = 103 (9600 baud) a bit is F_CPU/16 = 1 042 cycles, so a character costs 10 420 cycles (U2X0: 5 210); ours completes on the spot, so an interrupt-driven print is early by that much per character | Measured 2026-11-24 (plan2-port P1, `tests/board_test` stage 13, both knob values, separate `BUILDDIR`s): the register axis is asserted per case — reset `0x20` read vs `0x00` stored / `0x60` read; a 0x40 write leaves `0x20` stored and readable at 0 and leaves `0x40` stored with `0x60` answered at 1; `U2X0|0x18` lands as `0x22` at 0 (FE0/DOR0/UPE0 forced 0, RXC0 never set) and verbatim at 1; the UDRIE0 write arms the queue bit on both sides, a write clearing it arms nothing (`:84`), the next re-arm drops it (a recompute). **The corpus is inert on the axis** (`tests/probe_restart tests/games/<title>.hex 600`, the diag `usart` line): `tx = 0`, `ubrr_w = 0`, `rd = 0`, `w = 0/2` (blocks) and `0/1` (a2k, braverats, moumou, sndfx) — identical on both knob values, no title transmits in 10 s, so the 10-bit-time cost has no measured corpus consequence and stays an open decision (plan.md §12 **D16**), not modelled. What the model does change is that the `Serial` path can run at all: the poll of UDRE0 terminates, UDRIE0 arms the vector, the handler runs — pinned by `tools/enc/probes/usart-p1.s` on the board: **2 vectors in frame 0 (words 0x26 and 0x28, one execution of each handler) and 0 more in the following 16 frames**. The §19.6.3 storm the datasheet warns of needs a handler that neither writes UDRn nor clears UDRIE |

| D17 | The **EEPROM register file**: a live `EECR`/`EEDR` pair vs upstream's constant read and guard-less write (`EEPROM.cs:14-56`) | The `EECR` **read handler answers the constant 0** (`:25`, "eeprom is alreadys ready to read and write"), so the enable bit `EERIE` is unreadable and a busy-wait on the byte terminates on the model's word, not on the machine's. The `EEDR` **read handler returns `eeprom[EEAR]`** whatever the register byte holds (`:28-35`) — there is no read strobe in the loop, the array is aliased onto the register. The `EECR` write handler: the `EEMPE`/`EEPE` guard is **upstream's own commented-out block** (`:39-43`), so `EEPE` alone writes; the data is `R[EEDR]` (`:50`); the write is instantaneous (`:9`, "need to add a delay"); no strobe self-clears; no flag is raised, no `UpdateInterruptFlags()` call, so the EEPROM-ready vector never fires there | `GBUC_EE_GOLDEN = 0` (the default, the chip, DS40011 §7.4.2 + Table 7-2 + the Register Summary): `EECR` resets to `0x00`; a write with `EERE` loads `eeprom[EEAR]` **into the EEDR register byte** and self-clears `EERE` — the corpus read (`moumou.ino.hex` word 0x2232) issues `sbi EECR,EERE` then `in r24,EEDR` with **no poll between them**, legal only because "the requested data is available immediately"; `EEPE` writes only if `EEMPE` is in the written byte **and** inside its four-cycle window, with the window state read **before** this byte is applied (so `EEMPE|EEPE` in one write is refused — "must be written to one BEFORE"); `EEMPE` self-clears four cycles after being written; `EEPE` self-clears at the completion; the array is 1 KB and `EEAR` is 10 bits (`EEARH & 0x03`, note 5), so the 1024 an `out EEARH,0x01` asks for is clamped, not faulted. `= 1` is upstream verbatim, and `tests/board_test` stage 14 asserts the two sides case by case. Measured on the corpus (`tests/board_test` stage 5, 600 frames + keys, moumou — the **only** title with EEPROM code, `0x1f` scan of all five `.hex`): default `eeprom w = 123, r = 41, ok = 13, no = 0, eardy = 28`, PC 0x0016; golden `w = 15, r = 8, ok = 1, eardy = 0`, PC 0x222E, panel bytes 34 776 vs 98 784 and `spi w = 35 678` vs 101 337 — answered "always ready", its save loop does one write instead of thirteen, so the register axis is a **state axis**, not a display one |
| D18 | What the EEPROM model does **not** do: the 3.3 ms write, the erase modes, the persistence, and which pairing arms the vector | Upstream has no timing at all (`:9`), no `EEPM1/EEPM0` decode (the array is a `byte[]`), no persistence, no interrupt from EEPROM. The chip has all four: Table 7-2 says a write (erase+write, the atomic mode avr-libc uses) is 26 368 calibrated RC cycles typ. = 3.3 ms; Table 7-1's mode bits select erase-only / write-only / atomic; plan.md §6.6 specifies a file; Table 12-1 #23 gives the EEPROM-ready source an enable (`EERIE`) and **no flag bit** | `GBUC_EE_DELAY = 0` (shipped) completes the write on the spot; `= 52800` (measured) holds `EEPE` in the byte for the window and commits on the machine clock — `gbuc_eeprom_flush()` runs on every `EECR` access **and** once per slice in `gbuc_board_run_frame()` (4096 cycles = 0.7 % of the window), because the guest's poll is `sbic EECR,EEPE`, which `src/cpu.c` evaluates on `ctx->io[]` with no bus access, so the busy bit has to live in the register byte. `EEPM1/EEPM0` are counted by `diag.c` (`ee_mode_last`) and not honoured. The vector row is the knob `GBUC_EE_EERIE`: `0` (shipped) keeps P0.7's measured pairing (`EEMPE` as flag **and** enable), `1` pairs `ctx->eeardy` (the model's flag, cleared by the dispatcher on service) with `io[EECR].EERIE`, which is the chip's; `gbuc_irq_rearm()` never raises EEPROM, so the model arms `interrupt_pending` itself (the `src/adc.c` ADIF precedent, D14). **Measured**: at `DELAY = 0` moumou runs 600 frames clean (159 999 869 cycles, PC 0x0016, halts 0); at `52800` it is back in the `PC=0x3FFE` tail with `stalls = 383`, the pre-P2 number (`tests/board_test` 290 checks 3 failures vs 287/2) — the gate bar of three by-design halts is met by two, which is the user's call, not ours. The EERIE pairing is **unobservable on this corpus** (`ee_eerie = 0` ×5; no title writes EERIE), so at knob 1 the only vector seen is the unit probe's (`tools/enc/probes/eeprom-p2.s`: vectors 0 → 1, one handler execution, EERIE cleared inside the handler to end §7.4.2's constant-interrupt condition). Both axes are open decisions (plan.md §12), and §6.6 persistence + the §9 M2 "high score survives reboot" device test are open work — **the persistence half closed 2026-11-25, plan2-port P2 unit 2, see D19; the device leg is open** |

| D19 | The **EEPROM file**: persisting what upstream keeps in memory only (`EEPROM.cs`, 58 lines, has no file at all) | Upstream's EEPROM is a `byte[1024]` inside `AtmelContext`; it dies with the process, and `ClearEEPROM()` runs only in the constructor. Simbuino4Web is the same shape: no save, no load, a page reload starts every game with the erased array. So on this axis there is nothing to copy — the direction is the opposite of every other row here: **we do more than golden**, and the file is ours | plan.md §6.6, implemented at plan2-port §4 P2 unit 2: `<save dir>/<rom basename>.eeprom` (only the LAST extension dropped, every character outside `[A-Za-z0-9._-]` replaced, leading dots dropped so a ROM path cannot escape the directory), 1024 raw bytes, **created on the first write**, read back after every (re)load and after `retro_reset` (the machine reset erases the array — `src/ctx.c`'s reset fill — so the file is the only source), flushed on `retro_unload_game`, on `retro_serialize`, on `retro_reset`, on a game switch, and every ~10 s of gameplay counted on the machine clock (`GBUC_EE_FLUSH_CYCLES = 160 000 000` cycles = 600 frames), written as `<path>.tmp` then `rename(2)`. Knob `GBUC_EE_FILE` (1 shipped, 0 measured) | Measured 2026-11-25 (`tests/board_test` stage 15, both knob values, separate `BUILDDIR`s; `tests/probe_restart tests/games/moumou.ino.hex 600 <the stage-8 key sequence> --savedir=/tmp/gbuc-ee-ab`): run 1 with no file = 13 committed writes (avr-libc skips a write whose slot already matches, and an erased array matches nothing) → file 1024 B, fnv1a `0xEEC126D2`; run 2 with the file = **1** committed write, `load ok=1`, `lit = 614` vs `571` — the saved high score is ON SCREEN, which is the device-visible proof the round trip happened. At `GBUC_EE_FILE = 0` the same two runs are byte-identical to run 1 (`ok = 13`, `lit = 571`), no file is created, and the stage asserts the file's presence is *not* read (a 1024 B decoy at the exact path leaves slot 9 erased). The 600-frame corpus numbers are unchanged by the whole unit (blocks 159 999 934/0x152C, a2k 159 999 854/0x095A, braverats 159 999 842/0x0A4A, moumou 159 999 869/0x0016, sndfx 159 999 833/0x09B7), the tick costs one counter test per frame. **The file format is ours**, so our saves are not interchangeable with any other Gamebuino emulator, and the §9 M2 "high score survives reboot" leg on tg5040 is still open (a device run) |
| D20 | Which **cycle** a duty change is audible from (`GBUC_AUDIO_GOLDEN`) | `AudioPlayer.js:52-62`: on a write it computes `sampleNum = (cyclesSinceStart)/362` and writes the NEW value into the whole span `[CurrentSample, sampleNum]` — every level starts at the sample that CONTAINS its write and the samples between the previous write and this one get the new value too (fill backward); the frame tail is padded with the last value (`:35-38`); the sample clock is the fixed `362` cycles/sample (`:24`, `floor(16e6/44100)`) with `BufferSize-1` clamps | `GBUC_AUDIO_GOLDEN = 0` (shipped): plan.md §6.5's own words — the level a write installs applies **from that cycle forward** on the grid `t0 + k*span/n` (735 samples over 266 666 cycles = 362.81, no accumulated drift), a sample taking the last write that lands **inside its own window** (a write in the tail of a window moves that sample, matching the 16 µs compare latency of a real OC2B and the sample golden lands on too); the frame tail is not padded, it keeps the held level. `= 1` is the JS verbatim, including its 362-cycle clock and its pad | Both sides measured 2026-11-25 on the same run of the corpus (120 frames, `tests/probe_audio`, house key script): peak **12 305** (blocks, knob 0) vs **16 093** (knob 1), rms 4 938 vs 5 045; one write at the LAST cycle of a frame separates them with no arithmetic — knob 0 emits it on the last sample only, knob 1 paints it from sample 0 (`tests/board_test` stage 16 A2). Recorded facts about the golden side, both measured: its sample clock 362 cycles/sample is **44 199 Hz**, 0.22 % fast against the 44 100 Hz the frame budget gives, and its pad makes a frame with no writes a copy of the last level, i.e. golden has no silent tail. The corpus cadence is what makes the axis audible at all: max **18** writes in one frame, mean 7.12, gaps 10 000..50 000 cycles for 817 of 853 gaps → a level is held for tens of samples, so "where does it start" moves tens of samples |
| D21 | The **DC block** (`GBUC_AUDIO_DCBLOCK`) — a place where this port does MORE than golden | `AudioPlayer.js:50` maps `newVal = (newVal - 128)/512` and emits it; nothing is removed, no DC term, no high-pass. The C# `AudioPlayer.cs` is the same mapping | `GBUC_AUDIO_DCBLOCK = 1` (shipped): subtract the running mean of the LEVELS the model has played (the mean of the source signal, never of its own output — a block fed by its own output converges to half the level, which is not silence); `= 0` is the raw mapping, verbatim. Measured, both values, 120-frame corpus runs: at knob 0 the stream carries a **DC of −4 970** (blocks) … −6 712 (a2k) with rms 7 006..7 923 while the title is idle, because the mapping's magnitude grows AWAY from 128 and the library's silence is duty **0** → −8 192 = the loudest value in the mapping (431 of blocks' 854 writes are 0, and 128 — golden's zero point — is written by **nobody**: `==128 = 0` on all five titles). At knob 1 the same runs are mean −1 203, rms 4 938, peak 12 305. The block is a 1/N settling, measured on a constant 7 936 drive: the last sample of frames 2..8 is 3 966, 2 643, 1 982, 1 586, 1 322, 991 → 1/16 of the level after 267 ms, 1.6 % after a second, which is the piezo of plan.md §2's schematics (Q1 2N2222, R10 1 k, D1 LL4148) passing no steady current. Nothing is tuned: the mean IS the DC term |
| D22 | What the audio model does **not** model in unit 1, and the two stream rules the corpus forced | The JS subscribes to exactly one register (`AtmelContext.RAM[AtmelIO.OCR2B]`) and reads no mode register; the chip has more to say: `TCCR2A = 0x21`, `TCCR2B = 0x01` (what the library's `begin()` writes, `Sound.cpp:61-62`) is **phase-correct PWM, TOP = 0xFF, prescaler 1** → carrier **31.25 kHz**, which is the library's own comment ("30 kHz PWM on pin 3"); plan.md §6.5's `16e6/256 = 62.5 kHz` is the FAST-PWM derivation. `TCNT2`/`OCR2A` are written by no title in the corpus (probe census: only `TCCR2A/B` + `OCR2B` are) | Unit 1 is **duty-only**: the level is the byte, the carrier is not synthesised, `TCCR2A/B` are counted (`probe_audio` census, all five registers) and not honoured — that is P3 unit 2 (mode-aware duty from `TCCR2A/B` + `COM2B1` + the first-order RC of the piezo, calibrated per §10.5), recorded as open. Two stream rules the corpus forced: (a) the per-frame fill **compacts** the pending writes, because without it the array only grows and every write after the 256th of the whole run is counted "lost" (measured: 598 of blocks' 854 writes lost before the fix, 0 after, on the same run); (b) a machine clock that moves BACK (the guest resetting itself — the blocks.hex press-A restart `tests/probe_restart` exists to name) drops the pending stream, because writes stamped in the new era's future can never be played: `clock_back` counts the detections, measured **0** on the 120-frame corpus runs, so this is a safety net, not a corpus behaviour. Frame window overflow is COUNTED (`events_lost`), never silently dropped, and is measured **0** (max 18 writes/frame vs the 256-slot window). Machine numbers are untouched by the whole model — blocks 159 999 934 cycles / PC 0x152C, a2k 159 999 854 / 0x095A, braverats 159 999 842 / 0x0A4A, moumou 159 999 869 / 0x0016, sndfx 159 999 833 / 0x09B7 at 600 frames, identical with the model attached and with the probe filling no stream (`tests/probe_audio … --audio=0`): the model owns no bus veto and has no read hook |

| D23 | The **mode-aware duty**: what the Timer2 registers say the output is, which the golden engine never asks (`AudioPlayer.js:44` reads one byte) | The JS is `AtmelContext.RAM[AtmelIO.OCR2B]` → `(v-128)/512`: **no mode register is read**, so duty is the byte whatever `TCCR2A/B` say, and every write is an event. The C# is the same mapping. The chip's `WGM22..0`/`COM2B1:0`/`CS22..0` (+`OCR2A` as TOP) decide the output: phase-correct vs fast PWM, TOP `0xFF` vs `OCR2A` vs `OCR2A+1`, non-inverting vs **inverted** vs **toggle** vs **OC2B disconnected** (= the PD3 port pin), and `CS22..0 = 0` **stops the counter**, so the level cannot move. `WGM2 = 4/6` are RESERVED ("their definitions will follow", Table 18-8) | `GBUC_AUDIO_MODE = 1` (shipped, plan.md §6.5's own words: "mode-dependent, incl. inverted COM2B1 polarity and non-PWM → static level"): `gbuc_audio_wave()` decodes mode/TOP/carrier/Q16 duty, `y = (d − 1/2)/2`; `COM2B1:0 = 0` reads PD3 through the §6.3 ioport rule (`DDRD3 = 0` input with pull-up ⇒ the reset level is HIGH, duty 1.0); toggle ⇒ duty 1/2 (baseband silence, the toggle rate is far above Nyquist); `CS = 0` ⇒ the level is **frozen and the writes counted** (`frz`), mode 0 exempt (port operation needs no clock); reserved rows ⇒ frozen, not invented; `TOP = OCR2A = 0` counted (`top0`), never divided by. `= 0` is the JS mapping, and on that axis the extra subscriptions (the Timer2 group + `DDRD`/`PORTD`) **only count** — the stage asserts the same write sequence from both sides: 18 OCR2B writes → 18 events (golden) vs 5 level changes (mode), 12 register writes → 0 events on both. Carrier is **derived, never typed**: the corpus's `TCCR2A = 0x21`/`TCCR2B = 0x01` decodes to mode 1, TOP 0xFF, P = 1 → **31 250 Hz**, printed as `f=31250.00` in `diag` and in `tests/probe_audio`'s census; §6.5's `16e6/256 = 62.5 kHz` is the mode-3 row, which this corpus does not select (the library's own comment says 30 kHz) | Measured 2026-11-25 (four builds, five titles, 120 frames, `tests/probe_audio tests/games/<t>.hex 120`): `mode=1 d=0..256 f=31250.00 kHz dw=846/429/439/435/709` of `w = 854/435/445/441/712` writes, `frz = 0`, `top0 = 0`; peak **16 384** (blocks, mode axis, frame 0: the +8192 rail the reset leaves on PD3 minus the DC mean −8192) vs **12 305** (golden axis), rms 5 024 vs 4 938, `clip = 0` on both; the parity proof that unit 2 contains unit 1 is asserted for **all 256 bytes** (`d = OCR2B/256` ⇒ `gbuc_audio_duty_level(d·256) == gbuc_audio_level(OCR2B)`). The write→level facts the machine gave: switching to PWM **with the clock running** lands on the duty the registers already hold (not 0); the freeze is lifted onto that state (`OCR2B = 24` from the frozen writes); a level change is an event, a write is not (`dw` counts changes). Four facts found here that the datasheet binds even though golden ignores them: `WGM2 = 4/6` reserved, `CS = 0` freezing, `TOP = OCR2A` half-range (with TOP = OCR2A, `OCR2B = TOP` is HALF scale in modes 5 and 7's inverted row), and the disconnected pin's level at reset. `tests/board_test` **stage 17**; 428 checks 2 failures (the by-design `PC=0x3FFE` stalls 503/501) at the shipped pair, 417/416 on the golden axis. The five 600-frame corpus numbers are identical to the P2 record: **the mode decode moves no emulated cycle** |
| D24 | The **first-order RC** of plan.md §6.5 (`y += (target − y) · k`) and the value of `k` | The JS has no filter at all: the mapped value is emitted directly (`:50`); the C# likewise. plan.md §6.5 asks for "y += (target - y) * k first-order low-pass emulating the RC filter + speaker bandwidth"; the R2 schematics in `vendor/simbuino/reference/` name Q1 2N2222, R10 1 k, D1 LL4148 and a "BUZZER/SPK" — **no capacitance**, so the corner cannot be derived from what we have, and plan.md §10.5 forbids hard-coded guessing | The knob ships **inert**: `GBUC_AUDIO_RC = 0` = the step response (the stream IS the target level, asserted bit for bit), so the shipped default is unit 1's behaviour with the filter present in the code and counted; the measured non-zero value is **14 490** = `round(65536·(1 − exp(−1/4)))` = a 4-sample = 90.7 µs time constant = a **1.75 kHz** corner. The filter runs on the target level (before the DC block), its state is reset to the level the reset leaves on the pin (`rc = duty_level(d16)`), so a reset never ramps from an imaginary silence, and the DC mean is kept over the SOURCE levels, never over the filter's own output (a block fed by its own output is a feedback loop that converges to half the level, which is not silence — D21) | Measured 2026-11-25, both knob values: at `k = 14 490` the 120-frame corpus stream moves peak 16 384 → **15 682** and rms 5 024 → **4 805** (blocks) with `clip = 0`, the DC census unchanged (−4 924) and the 600-frame machine numbers identical; the stage asserts the stream against the recurrence `y += (target − y)·k >> 16` sample by sample (so the test recomputes the model's own arithmetic, no literal constants), and on the DC axis the first sample of a constant 4 608 drive is the filter's **first step** from the +8192 rail (7 399, then 2 173) with `rc` converged to the level inside the frame — i.e. a constant drive is not silent while the filter moves, which is the audible difference from D21's exact cancellation. `k` **calibrated on the real unit** (plan.md §10.5, a device leg, parked: `doc/device_runs.md`) is the open half of this row |
| D25 | The **per-frame audio compare** against the golden engine (`AudioPlayer.js` sampled headless) and the harness rule it exposed | Protocol (harness, not core): instantiate the engine's own player the way `Simulation.js:41` does, let its ctor subscribe to `AtmelContext.RAM[AtmelIO.OCR2B]` (`AudioPlayer.js:44`), and call its **own** `onaudioprocess` at every frame boundary — the real cadence is a 4096-sample buffer = 1 484 352 cycles = **5.56 frames**, so the engine's frame is a SLICE (736 samples at 362 cycles/sample) against our 735 (362.81), measured on blocks as `filled_sum=22519 pad_sum=65801`, i.e. ~70 % of a real callback is `LastSample` padding. `--script=c:v,…` writes OCR2B at our cycles with no CPU, so both sides share values, cycles, anchor and step: on that arm our parity build (`GOLDEN=1 DCBLOCK=0 MODE=0 RC=0`) reproduces the engine's stream **sample for sample** — transitions `10:768 20:-8192 91:7936 276:-1024`, `sum 342272`, `Σsq 17574330368`, asserted in `tests/board_test` stage 18. Corpus residue (`tools/audio-compare.sh tests/games/<t>.hex 120`): a2k/braverats/moumou **87 of 120 frames identical**, blocks 20/120 (our core restarts the title, golden does not: 854 writes vs 441 — flaws F1), sndfx 8/120 with 112/120 frames differing in transition positions (golden charges 4 cycles for many instructions, we are cycle-exact). **The harness rule this row pins:** `HexDecoder.Decode` takes an ARRAY OF LINES (`HexDecoder.js:31`, `Simulation.js:138`); passing the file as one string decodes NOTHING (`byteCount != data.length` at `:59` returns on the first line) and the machine runs the BOOTLOADER — which is what every golden number in this repo was before 2026-11-25 (flaws **§F10**). The harness now splits, prints `decode: bootloader … app … ok=true 0x0000..0x4E6D (10039 flash words)` on every run, and shouts `THE APP IS NOT IN FLASH` when it is not | §10.4, §13 | **harness** (2026-11-25, plan2-port P3 unit 3; decision **D25** of plan2-port §2) |

| D26 | The **golden frame snapshot** itself: what is hashed, and what the golden engine can be compared **against** (`Lcd.js` / `Display.js` / `Simulation.js` — they render, they do not hash) | The golden engine has no frame hash, no checksum, no per-frame number at all: `Lcd.js` composes the panel into a canvas, `Simulation.js` advances the CPU by `ClockSpeed/FPS` per frame, and nothing is recorded. Its EEPROM is a `byte[1024]` with no file (D19). So on this axis there is nothing to match bit-exactly, and any hash file in this repo is **ours by construction** | The snapshot is self-generated by `tests/smoke` (plan.md §10.1 + turn #40's eyeball approval) and its columns are: per-frame FNV-1a/32 of the composed 84×48 `0RGB1555` buffer, the fold of those per-frame hashes (`fbhash`), FNV-1a/32 of the 1 KB EEPROM array, the integer rms of the frame's 735 audio samples, `cycles` and `halts`. **The wall clock is deliberately not frozen** (`cycles_per_s`, `speed%`): plan.md §10.2's bar is the tg5040 number, and a clock inside a hash file is a flaky gate, not a measurement — so `tests/golden/README.md`'s format line was updated to the measured summary (`… audio_rms=<int> cycles=<int> halts=<int>`) when the harness landed. The `tools/freeze-golden.sh --approve="…"` flag is what makes a snapshot committable; without it the header says NOT APPROVED | Measured 2026-11-24 (harness legs in progress.txt): byte-deterministic 600-frame runs (`tests/smoke tests/games/blocks.hex 600 --perf-out=0` twice → identical, 604 lines / 38 533 bytes), `--selftest` A/B/C green on all five titles (sndfx.ino.hex is the proof that the audio column is half of the input proof: the A press shows on the audio and NOT on the panel, which is real Gamebuino behaviour), corpus A/B on the §6.10 mute switch (`--audio=0`/`--vol=0`): `fbhash` identical, `audio_rms` 2079→0 on blocks, 1632→0 a2k, 1674→0 braverats, 1664→0 moumou, 5713→0 sndfx; corpus A/B on the audio model knobs (`-DGBUC_AUDIO_GOLDEN=1 -DGBUC_AUDIO_DCBLOCK=0 -DGBUC_AUDIO_MODE=0 -DGBUC_AUDIO_RC=0`): panel/EEPROM/cycles **identical**, `audio_rms` 2079→6379 (blocks), 1632→6511, 1674→6510, 1664→6509, 5713→5991, and the per-frame leg reports `MISMATCH … 600 frame(s) differ, first diff frame index 0` + the `WARN knobs differ` census — the snapshot is sensitive to the knobs it is frozen with. **The golden engine compared per frame, per AGENTS (never per instruction)** — `node tests/golden/golden_trace.js tests/games/blocks.hex 30 42 90` against `tests/smoke tests/games/blocks.hex 90`: lit agrees on frames 0..33 (0, then 986), first divergence **frame 34** (golden 278 = the game screen, ours 0 for one frame then 986 again, i.e. our title restarts to the splash = flaws §F1), golden 286 from frame 50; the landing PC agrees on 16 of 40 frames, which is chance, not agreement | §10.1, §13 | **harness** (2026-11-24, plan2-port P3 unit 4) |

Reference facts (pin map, PCD8544 commands, key definitions) that upstream shares with the
GPL cross-checks are re-derived from the datasheets and the MIT Gamebuino library, as §5
records; the divergences above are engine-semantics choices, not licence bookkeeping.
