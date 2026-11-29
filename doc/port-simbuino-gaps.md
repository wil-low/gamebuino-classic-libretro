# Simbuino → C: gap audit and sequenced porting strategy (2026-11-23)

Proposal only. Nothing here is decided: plan.md §N gains a decision only when the user accepts
it and it is written there. No gate was weakened and no `src/` file was touched to write this.

Baseline measured for this audit (2026-11-23):

```
make -j8                 # warning-free, "nothing to do"
tests/run-tests.sh       # rc=1, exactly the three PC=0x3FFE halts (blocks/a2k/moumou), stalls 503/501/383
                         # host perf: blocks 66 384 227 AVR cycles/s (414.9 % of 16 MHz), a2k 392.6 %
                         # stage 7 diag: eeprom w=1 r=3 199 999  adc w=1 r=3 199 999  sd cs=2 active=yes  usart tx=0
                         # re-dated 2026-11-24 by plan2-port P2 unit 1 (src/eeprom.c): rc=1 with TWO
                         # halts (blocks 503, a2k 501) — moumou left the PC=0x3FFE tail; stage 7's
                         # EEPROM half is now w=1 r=3 199 999 ok=0 no=1 eardy=1 (the model, not the spin)
```

The stage-7 line is the whole argument of this file: **`r=3 199 999`** means games are burning
their frames polling the EEPROM-ready and ADC-ready bits that no model answers. EEPROM, USART,
SD, audio and state have no model at all — they are counters in `src/diag.c`.

## 1. What "accurately" means, in order

1. **Real hardware** is the tiebreaker (AGENTS rule). It plays blocks/a2k/moumou
   (`doc/simulation-flaws.md` §0) — so where our engine and hardware disagree, our port is wrong.
2. **The golden engine** (`vendor/simbuino/src/Simbuino.Emulator/*.cs`, same engine as
   `/home/willow/Arduino/Simbuino4Web-patched/Index_files/*.js`) is the behaviour reference for
   Gamebuino-calibrated semantics (LCD, battery 0x308, ambient 0, `(OCR2B-128)/512` audio).
3. **Invent last**, and say so in code + docs (plan.md §4's fidelity order).

Two consequences that shape the plan:

* **Golden cannot arbitrate the interrupt path** (flaws F8: the JS build's interrupt wiring is
  commented out, and the C# `CheckInterrupts()` knows only 5 sources and never looks at TIMSK).
  For interrupts, EEPROM, SPI, USART and Timer2 the authority is the datasheet + `avr/iom328p.h`
  + the corpus binaries — which is what `src/cpu.c`'s vector table already does.
* Golden's own limits are our licence-obligated scope (`vendor/simbuino/TODO.TXT`): no Timer2 PWM
  modes (audio = `OCR2B` writes), no SD writes, no watchdog/sleep, no I2C, minimal `spm`.
  plan.md §6.8 + risk **R12** already record that; porting them is **improvement**, not fidelity.

## 2. Module audit — C# source → C module (measured against the current tree)

`vendor/simbuino/src/Simbuino.Emulator/` is 4 134 lines in 22 files. `THIRD-PARTY.md`'s table is
stale in four rows (ADC/Buttons/USART are marked `planned`, `SPI.cs` is marked `ported`); it
should be re-dated with the rows below.

| C# file | lines | C side (today) | status | what is missing for a faithful port |
|---|---:|---|---|---|
| `AtmelProcessor.cs` | 1692 | `cpu.c` 1613 + `timer.c` 248 (plan2-port P0.5, 2026-11-24: the legality axis as the knob `GBUC_LEGALITY_GOLDEN`, the halt tag `ctx->illegal_tag`, the per-family census behind `GBUC_EXEC_CENSUS`) | **closed (P0.5)** | decode is a generated binutils-parity table. Upstream's throw set **measured with comments stripped** = 14 live throws: BREAK 405, DES 594, EICALL 600, EIJMP 606, ELPM1/2/3 612/618/624, FMUL 644, FMULS 650, LAC 715, LAS 721, LAT 727, SLEEP 1271, SPM 1277 (pattern `1001 0101 111x 1000`, so it covers `spm Z+`); the raw grep's extra LDS16 841 / STS16 1382 are **commented-out** `OpCode_LDS16`/`OpCode_STS16` stubs, so upstream implements `lds` (828-834) and `sts` (1367-1376) — the row's earlier "we implement LDS16/STS16 where upstream throws" is corrected (plan.md §13 2026-11-24). `XCH` has a body (1460-1468, exchange Rd with `RAM[Z]`), `WDR`'s throw is commented out. We mark the non-328P forms `GBUC_OP_ILLEGAL` (halt, not crash), keep SLEEP/SPM/LDS/STS executing (faithful to the 328P), and ship upstream's side as the knob: `tests/cpu_test` stage 8 + the census numbers (corpus executes none of the delta rows; the illegal path is reached only by the erased-flash `0xFFFF` tail) are progress.txt 2026-11-24. **Interrupt layer closed at P0.7 (2026-11-24)**: `CheckInterrupts` (1473-1554) is our 20-row dispatcher, and `AtmelContext.UpdateInterruptFlags` (118-141) is ported as `gbuc_irq_rearm()`, called from upstream's sites (`SPI.cs:58`, `:73`, `AtmelProcessor.cs:132`); upstream's `InterruptPending &&` gate (`:130`) is the knob `GBUC_IRQ_QUEUE`, default 0, both sides measured — plan.md **OD-7**, `THIRD-PARTY.md` §6 D14/D15 |
| `AtmelContext.cs` | 154 | `ctx.c` 275 + `ctx.h` (SP width knob `GBUC_SP_11BIT`/`GBUC_SP_16BIT`, `GBUC_SRAM_WRAP`, plan2-port P0.3, 2026-11-24) | **ported** (3 of 4 divergences measured/closed, P0.3) | closed 2026-11-24: **SP width** — 12-bit default kept (the only width that can hold RAMEND 0x08FF; the datasheet's 11-bit row is self-contradictory), the datasheet width shipped and measured as `GBUC_SP_11BIT`, golden's unmasked pair as `GBUC_SP_16BIT` (`tests/cpu_test` stage 5, plan.md §13). **Above RAMEND** — unwired kept, `GBUC_SRAM_WRAP=1` measured on all five titles: byte-identical to the plan2 §0 baseline (flaws F4/F5). Remaining: **reset clears EEPROM to 0** where `ClearEEPROM()` is 0xFF (constructor-only upstream) — lands with P2, and the register-file/I/O-window split, which is a ratified *fix* of upstream's flat `R[]` (pinned by `tests/cpu_test`). **Closed 2026-11-24 (P0.7):** `UpdateInterruptFlags()` (`:118-141`) is ported as `gbuc_irq_rearm()` in `src/cpu.c` and called from upstream's sites (`SPI.cs:58`, `:73`; `AtmelProcessor.cs:132`), its two queue bits live in `struct gbuc_ctx` (`:27-28`); the queue gate is the knob `GBUC_IRQ_QUEUE`, both values measured |
| `FlagsRegister.cs`, `Register.cs`, `AtmelRegisters.cs`, `MemoryMappedRegister.cs`, `AtmelIO.cs`, `AtmelInterrupt.cs`, `OpCode.cs` | 484 | `cpu.c`, `ctx.c`, `ctx.h`, **`bus.c`** (plan2-port P0.2, 2026-11-24): a bounded CHAIN per address+direction (`io_hook_w[256][4]`/`io_hook_r[256][4]` in `struct gbuc_ctx`), fired in attach order; the read chain is the `ref int val` pipeline; `detach` by user pointer; `ctx->active` gates the SPIF clear (SPI.cs:45) and the ADC conversion start | **closed (P0.2)** | done: every model subscribes to its own registers (lcd PORTC, spi PORTB under the knob, diag counters next to the ioport mirror on PORTB/DDRB/PORTC/PORTD and ADCSRA); board.c's fan-out dispatcher is gone. Measured chain widths PORTC 3 / PORTB 2 / DDRB 2 / PORTD 2 / ADCSRA 2 / SPDR 1+1, census `bus wmax=3 multi=5/0 refused=0` on all five titles; both `GBUC_ACTIVE` values measured (progress.txt 2026-11-24). The bound (4) and the idempotent re-attach are `plan.md §13` 2026-11-24 |
| `HexDecoder.cs`, `RecordType.cs` | 124 | `ihex.c` 324 | **ported** | nothing (we accept records 02/04/05 upstream throws on) |
| `LcdDevice.cs` | 285 | `lcd.c` 447 + `lcd.h` 191 (plan2-port P0.6, 2026-11-24: `tests/lcd_test` stage 6 compares the panel against a transcription of `LcdDevice.cs:132-143` + `:235-283`; the RST edge + MOSI gating is the knob `GBUC_LCD_RST_GATE`; the command-group census `cmd_grp[10]` + `sety_oob` + `bytes_rst_low` are in `struct gbuc_lcd` and printed by `tests/probe_restart`'s `panel census:` line) | **closed (P0.6)** | done: **decode order** parity on 510 of 512 (mode × command) cases on the (`x`, `y`, `extended`) axis — the 2 exceptions are the Set-Y clamp divergence **D13** (`0x46`/`0x47`, upstream clamps to 47 rows and draws past the panel); **the horizontal wrap** parity, pixel-exact on a 504-byte frame (4032 pixels) incl. the page wrap at 6 (upstream's `Refresh(true)` there is its frame clock, ours is the trailing `SETYADDR`); **the RST edge** divergence **D12** shipped as the knob with both values measured (byte-identical corpus census: `ignored=0 ce_high=0 rst_low=0` ×5). `D8` (CE a record, not a gate) **ratified 2026-11-24 as plan.md OD-6**; the `src/lcd.h` header keeps the record. Corpus numbers unchanged; the 2026-11-21 a2k census is superseded (the §10.4 rebuild drives PC0/PC1/PC2 and renders: lit 686 @20 frames) |
| `SPI.cs` | 110 | **`src/spi.c`** (plan2-port P0.1, 2026-11-23): SPDR write/read hooks, the subscriber list (panel registered by `board.c`), `SPSR.SPIF`, `gbuc_spi_receive_byte()`, the PB5/PB3 bit-bang behind `GBUC_SPI_BITBANG` | **closed (P0.1)** | done: write → fan-out + `SPIF`; read → the MISO byte **and clear `SPIF`**; `SPE = 0` → plain register on both paths (datasheet, upstream gates the write only); the `SPI.ReceiveByte()` entry point exists for the SD (P4). Measured: `spi w/r/bytes` census in the diag line, `rx = 0` (no slave yet), `bitbang = 0` on the corpus with both knob values; the knobs and the corpus numbers are `plan.md §13` 2026-11-23 |
| `ADC.cs` | 77 | `adc.c` 147 | **ported** (+ADIE/ADEN gates) | nothing material; corpus never sets `ADSC` (flaws F7) |
| `USART.cs` | 114 | `src/usart.c` (+ the `usart` columns of `diag.c`, fed by the model) | **ported** (plan2-port P1, 2026-11-24) | All four contracts hold and are pinned by `tests/board_test` stage 13: the `UCSR0A` read (the knob: `GBUC_USART_GOLDEN = 1` answers `UDRE0|TXC0` verbatim, `= 0` answers the live register), a `UDR0` write sets `TXC0` + re-arms, `UCSR0B.UDRIE0` arms the UDRE vector and **its handler runs** (probe `tools/enc/probes/usart-p1.s`: words 0x26 + 0x28 once each in frame 0, 0 more in 16 frames), the TX character count is device-visible in the log. Open axis, recorded not modelled (plan.md §12 D16): the 10 bit times per character (10 420 cycles at UBRR0 = 103) and upstream's constant-register shape |
| `EEPROM.cs` | 58 | `src/eeprom.c` + `src/eeprom.h` (plan2-port **P2 unit 1, 2026-11-24**) | **ported** (model + 4 knobs + the §6.6 file, all measured) | the port side is `EEPROM.cs:14-56` verbatim behind `GBUC_EE_GOLDEN = 1` (`EECR` read answers the constant 0 `:25`, `EEDR` read answers `eeprom[EEAR]` `:28-35`, `EEPE` alone writes with the guard left as upstream's comment `:39-43`, instant `:9`, nothing self-clears, no interrupt); the default is the chip: `EERE` loads `eeprom[EEAR]` into the EEDR register byte and self-clears, `EEPE` needs `EEMPE` in the byte **and** inside its 4-cycle window (the one-write `EEMPE|EEPE` is refused), `EEMPE` self-clears after 4 cycles, `EEPE` at the completion, every completed access raises `ctx->eeardy`, `ctx->active` gates side effects only. `EECR` is a two-claimant chain with `diag.c` (`w_n = 2`, `r_n = 2`). Stage 14 + the re-dated stage 7 are the unit bar; the spin census it kills is measured per knob (moumou `r` 41, golden `r` 8 with 1 write instead of 13). **Open:** the tg5040 "high score survives reboot" run (plan.md §9 M2, a device hand-off), the `EEPM1/EEPM0` mode bits (counted, not honoured), and the two ratify rows (D7, the EERIE pairing). **Closed 2026-11-25 (plan2-port P2 unit 2):** the plan.md §6.6 file — path rule, 1024 B accept/refuse, create-on-first-write, `tmp + rename`, `mkdir` retry, flush on unload/serialize/reset/game-switch + the ~10 s machine-clock tick, reload after `retro_reset`; knob `GBUC_EE_FILE` with both values measured (`tests/board_test` stage 15: 341 checks 2 failures at 1, 312 checks 2 at 0; corpus A/B `tests/probe_restart tests/games/moumou.ino.hex 600 … --savedir=/tmp/gbuc-ee-ab`: `ok 13` → file → `ok 1` + `lit 614` vs `571`, knob 0 = no file, both runs like run 1); `THIRD-PARTY.md` §6 D19 |
| `SdDevice.cs` | 230 | **no module**: PB2 counter in `diag.c` | **deferred (plan.md §12 OD-8, 2026-11-26)** | plan.md §6.7 freeze (`sd_freeze`, notice, silent audio) is not implemented and the read-only CMD0/8/16/17/23/55/58 model is not ported — **by decision, not by oversight**: no shipped title drives CS active (`sd cs=170..183 active=no` ×5 at 120 frames, `tests/probe_restart`), the OS apps are `active=no` too (LOADER 62, SETTINGS 316, PHYSICS 36), a `.SAV` is the LOADER's 1024-byte EEPROM dump of *another* game (the §6.6 file in another representation) and the games write EEPROM. Golden side measured too: `SdDevice.cs`/`SdDevice.js` are read-only (`ImgFile`+`File.Open`/`Seek` per CMD17 vs a whole-image `Uint8Array`), with two answer axes (CMD8, CMD58 length) and no CMD9/24/25/ACMD23. Accepted shape + reopen triggers: **`doc/sdcard.md`** (shared `Saves/GBUC/sdcard.img`, not a folder). Supersedes the 2026-11-23 census line (`braverats cs=506`, `moumou cs=910`, "none reported active") |
| `Buttons.cs` | 87 | `input.c` 143 (map + `gbuc_key_mask()`) + `board.c` PIN rule (plan2-port P0.4, 2026-11-24: `pin_compute()` split into the keypad bits and the IDLE bits, the level of the latter is the knob `GBUC_PIN_IDLE_LOW`) | **closed (P0.4)** | swept against upstream's own rules, case by case (`tests/board_test` stage 12, 131 072 DDR×PORT×key cases per port): at the default knob the divergence is exactly the idle-input bits (0xFC/0xF7/0x2B) + the keypad bits wired as outputs (0x03/0x08/0xD4); at `GBUC_PIN_IDLE_LOW=1` the idle divergence is 0x00 and the reset byte is upstream's (`0x03/0x08/0xD4`). The order divergence (upstream mirrors PIN only on a PORT write) is measured in the same stage. Census `pin r/obs/first` in the diag line. START/SELECT have no Gamebuino key (flaws F6) — a mapping decision, not a port gap |
| `ParameterHandler.cs` | 474 | not ported (GUI disassembly text) | n/a | optional: it is a readable operand formatter for `diag`'s disassembler; `cpu.c` already carries mnemonics |
| `HiPerfTimer.cs`, `HelperExtensions.cs` | 60 | not ported (host/GUI helpers) | n/a | our opcode profile counters live in `diag.c`-style counters |
| *(JS)* `AudioPlayer.js` | 72 | `src/audio.c` + `src/audio.h` (the OCR2B write stream → 735 samples/frame at 44 100 Hz, `GBUC_AUDIO_GOLDEN`/`GBUC_AUDIO_DCBLOCK`; unit 2: `gbuc_audio_wave()` decodes `WGM22..0`+`COM2B1:0`+`CS22..0`+`OCR2A` into the duty and the **derived** carrier, and subscribes to the whole Timer2 group + `DDRD`/`PORTD`; `GBUC_AUDIO_MODE`/`GBUC_AUDIO_RC`) | **closed (P3 units 1-2, 2026-11-25)** | the golden mapping `(OCR2B-128)/512` is contained in the mode decode (asserted for all 256 bytes); the corpus decodes to mode 1 / TOP 0xFF / P = 1 = **31 250 Hz**; `k` of §6.5's RC ships inert (0) with 14 490 measured — calibrating it on the unit is §10.5, and P3's acceptance (sndfx recognisable on tg5040) is a device run; **unit 3 (same day)** compares our stream with the engine's own `AudioPlayer` **per frame** — sample-for-sample parity on a scripted stream (`tests/board_test` stage 18), and on the corpus 87 of 120 frames identical on a2k/braverats/moumou, the residue being F1 (blocks restarts on our core, not on golden's) and golden's 4-cycle instruction costs, not the audio model; the golden harness's own decode bug is flaws **§F10**; **unit 4 (2026-11-24)** lands the §10.1 harness `tests/smoke.c` + `tools/freeze-golden.sh` and the frozen 600-frame snapshot (operator-approved, `# APPROVAL:` in `tests/golden/hashes.txt`), which moves **no** emulated cycle — the five `cycles`/`halts` numbers are the stage-5 baseline — and whose per-frame golden compare puts the first panel divergence at **frame 34** of blocks (golden draws the game screen, our title restarts to the splash = flaws §F1) |
| *(UI)* `ContextSerializer.cs` | — | `state.c` 1023 + `state.h` 186 (plan2-port §4 P5, 2026-11-25) | **closed (P5)** | Upstream serializes a header (version/CRC/sizes) and hands the body to `AtmelContext`/`AtmelIO`; its `Main` exposes no save. Our payload is the models' own state, 12 blocks: header, cpu, io, sram, **flash on the `GBUC_STATE_FLASH` axis only**, eeprom (array + model), eemod (the §6.6 flush tick), lcd, audio, spi, usart, board — **7 890 B** at `GBUC_STATE_FLASH = 0` (shipped: the header's `rom_crc32`+`rom_size` is the identity gate, risk R10) and **40 658 B** at `= 1`, `GBUC_STATE_VERSION = 2` (v1 = the header-only state that was in the tree, refused with a message naming it); five refusal paths + census; hooks re-attached after a restore (`gbuc_board_hooks_attach()`); EEPROM file re-synced on restore (the state is the newer fact). Measured: `tests/board_test` **stage 19** 481 checks / 2 failures (the baseline stalls) at **both** knob values, five-title corpus A/B `tests/probe_restart tests/games/<t>.hex 120 8=256 20=0 --panelhash --stateframe=60 --state=/tmp/st.bin` then `--restore=/tmp/st.bin` = **0 differing frames of 59 on every title, at both sizes**; plan.md §13 2026-11-25, `THIRD-PARTY.md` §6 **D29** |

Summary: **the CPU, bus, timer, loader, panel, ADC, keypad, USART (`src/usart.c`, P1) and EEPROM
model + its file (`src/eeprom.c`, P2 units 1-2) and the audio model (`src/audio.c`, P3 units 1-2) are ported; SD and state are not. The SPI model was split across `lcd.c`/`board.c` with two upstream
rules missing — **closed by plan2-port P0.1 (2026-11-23, `src/spi.c`)**.**

## 3. Prerequisites — the C seams the remaining port needs

**P1. Bus fan-out (one address, several listeners). CLOSED by plan2-port P0.2 (2026-11-24).**
Upstream's `ObservableRegister` broadcasts to every subscribed device. Our bus was one slot per
address; it is now a chain of ≤`GBUC_BUS_HOOKS` (4) slots per address and direction, attached in
order, detached by user pointer, with the census `bus wmax/rmax/multi/refused` in the log line.
The chain shape was chosen over a per-register-group dispatcher, for the reason recorded below.
* a short hook chain per address (`io_hook_w[256][N]`, N≤4, attach with an order key, `detach`
  by user pointer) — keeps `board.c`'s single-dispatcher trick unnecessary for models, costs one
  indirection in the hottest path (only on hooked addresses), and stays per-machine state (the
  `bus.h` note, save-state contract unchanged);
* a `board.c`-style dispatcher per register group — precedent exists (PORTC fans out to lcd +
  diag) and costs no bus change, at the price of a central switch.

Recommendation: chain in `bus.c`. Reason: the EEPROM/USART/SPI/SD models each own 2–3 registers
and must co-exist with `diag`'s counters; a central dispatcher would grow into a registry of who
owns what. Whichever is chosen, the write-hook veto idempotence rule in `bus.h` stays.

**P2. A real `src/spi.c`.** Move the SPI rules out of `lcd.c` (which keeps the panel) into a
module that is the `SPI.cs` port: `SPDR` write (gated on `SPCR.SPE`) → fan-out to subscribers +
`SPSR.SPIF = 1` + wake the dispatcher; `SPDR` read → the addressed slave's MISO byte **and
`SPIF = 0`**; a `gbuc_spi_receive_byte()` entry point (upstream `SPI.ReceiveByte`) for the SD; and
the SCLK/SDIN bit-bang path — ported **with** upstream's inverted guard (`if (SPE == 1) return;`,
which its own comment questions) so the golden parity is reproducible, behind a knob.

**P3. `AtmelContext.Active` equivalent. CLOSED by plan2-port P0.2 (2026-11-24).** Upstream
disables register side effects for accesses made outside the running machine (`Active == false`),
which is how its GUI reads registers without disturbing state: the gate exists at exactly one site
upstream, `SPI.cs:45` (the SPDR-read SPIF clear). We have `ctx->active` (default `GBUC_ACTIVE = 1`)
with that site ported verbatim, widened to the ADC conversion start (plan2-port §3 P3), and a
census per model (`spi held=`, `adc held=`). Probe attach/detach stays the AGENTS rule and is what
`gbuc_bus_detach_write()/gbuc_bus_detach_read()` serve. The EEPROM model took the gate at P2
(2026-11-24, side effects only — the `EECR`/`EEDR` read answers stay ungated, the ADC shape).

**P4. EEPROM reset value. CLOSED by plan2-port P2 unit 1 (2026-11-24).** `ctx.c` zeroes the array
at reset; upstream erases to 0xFF and plan.md §6.6 says "0xFF-initialised if absent". The erased
level is the shipped default (`GBUC_EE_RESET_ZERO = 0`) and it was measured on the corpus, not
decided: moumou's census is `w = 123, ok = 13` on an erased array and `w = 57, ok = 2` on the
zeroed one (`GBUC_EE_RESET_ZERO = 1`, kept as the measured alternate) — avr-libc skips a write whose
value is already in the slot, so the reset fill changes how many writes a save costs.

## 4. Sequenced port plan

Each step ships: the module, a `tests/*_test.c` stage (unit checks), a corpus A/B with its probe
command, a device-visible switch, a `THIRD-PARTY.md` row update, and a `progress.txt` entry with
the commands. No step edits a gate.

**Step 0 — measure, no code (the F1/F2 state-corruption hunt).**
Do this before any polish: blocks resets itself at frame 33 (no key) / frame 12 (A at frame 8)
and a2k/moumou end at `PC=0x3FFE`; every acceptance bar in plan.md §9 M2/M3 is unmeasurable on a
machine that dies at 0.2–0.55 s. The chain is already named (`__epilogue_restores__` → `out SPH`
→ wild `SP` → `ret` pops 0), the binary rebuilds byte-for-byte from `~/Arduino/gb/BlocksBuino @
436ae7e`, so the instrumented rebuild + `--dumpwild --ywatch` + per-frame golden compare is the
cheap move. Repro set:

```
make -j8 && tests/run-tests.sh
tests/probe_restart tests/games/blocks.hex 120 8=256 20=0 --watchpc=0x22B8,0x22D4,0x22E6,0x22EA --dumpwild --ywatch=20
node tests/golden/golden_trace.js tests/games/blocks.hex 120 0x100     # golden: SP 0x8CC..0x8DC, no reset
```

Deliverable: the first instruction where our state leaves the golden/hardware state, named
(PC + opcode + registers), written into plan.md §13. Only then does "port the rest accurately"
have a trustworthy baseline.

**Step 1 — `src/spi.c` (P1 + P2).** Acceptance: `tests/lcd_test.c` keeps passing (SPIF, MOSI
delivery), a new stage proves "SPDR read clears SPIF" and "MISO = 0xFF with no slave", corpus
gate unchanged, log line gains `spi bytes=`. Risk: none (behaviour is identical for write-only
slaves).

**Step 2 — `src/usart.c` (`USART.cs`). DONE 2026-11-24 (plan2-port P1).** Acceptance met:
`tests/board_test` stage 13 (the `UCSR0A` byte on both sides of `GBUC_USART_GOLDEN`, the TXC0 raise,
the write-1 clear, `ctx->active` refusal, UDRIE0 arming the queue bit, and the vector's handler
running on the real board); corpus A/B per game on the `usart tx=` counter
(`tests/probe_restart tests/games/<title>.hex 600`): 0 characters on all five titles, identical on
both knob values; device-visible: the TX character count + the first-character log line. The
"phantom USART Rx" fact stands: `RXC0` reads 0 on both sides, and blocks.hex installs no Rx handler.

**Step 3 — `src/eeprom.c` (`EEPROM.cs`) + plan.md §6.6 persistence. EXECUTED 2026-11-24, unit 1
(the model); persistence is unit 2.** Shipped: `EECR` read/write, `EERE` loading EEDR, the
`EEMPE`+`EEPE` handshake with its guard and its four-cycle window, `ctx->active`, the erased 0xFF
default, the EEPROM Ready row (P0.7's pairing kept, the datasheet pairing as `GBUC_EE_EERIE`) and
`tests/board_test` stage 14 (bare machine + `tools/enc/probes/eeprom-p2.s` on the real board, whose
write sequence is copied from `moumou.ino.hex` words 0x222E-0x2243). Stage 7's EEPROM half is
re-dated: its `out EECR,0xFF` is the datasheet's refused one-write case, and it now census-counts
`no = 1` with the poll loop counted at 3 199 999 reads.
**The audit's corpus claim was wrong and the measurement corrected it:** Step 3 said the games that
write are `sndfx`/`blocks`. They are not. An instruction scan of all five `.hex` for the `0x1f`
(EECR) accesses finds EEPROM code in **`moumou.ino.hex` only** (`eeprom w = 123, ok = 13` at 600
frames + keys; the other four are `w = 0`), and no title writes `EERIE` (`ee_eerie = 0` ×5), so the
EERIE pairing is a unit-stage axis, not a corpus one.
Fidelity knob: `EEPROM.cs` writes instantly (its own TODO says "need to add a delay"); the datasheet
says 3.3 ms (Table 7-2). Default = instant, knob = `GBUC_EE_DELAY = 52800`, both measured — and the
measurement is moumou: at 0 it runs 600 frames clean, at 52 800 it is back in the `PC=0x3FFE` tail
(`stalls = 383`, the pre-P2 number).
**Open (unit 2) — CLOSED 2026-11-25:** the §6.6 file, flush on unload/serialize/every ~10 s,
`retro_serialize` flushing it, and the §9 M2 acceptance "high score survives reboot" on tg5040
(the host half is in: `tests/board_test` stage 15 + `tests/probe_restart --savedir=`; the device
run is the open leg).

**Step 4 — `src/audio.c` (JS `AudioPlayer` + plan.md §6.5). CLOSED 2026-11-25 (P3 units 1-3).**
Unit 1 shipped the golden mapping `y = (OCR2B-128)/512`, one sample per 362 cycles, held between
writes, volume from `gbuc_audio_volume`, mute when disabled (`GBUC_AUDIO_GOLDEN`,
`GBUC_AUDIO_DCBLOCK`) — the volume/mute pair left the menu on 2026-11-30 (plan.md §12 **OD-15**): the
model takes `GBUC_AUDIO_VOLUME = 100` / `GBUC_AUDIO_ENABLED = 1` from `src/audio.h`. Unit 2 shipped §6.5's own reconstruction: the duty decoded from
`WGM22..0` + `COM2B1:0` + `CS22..0` (+ `OCR2A` as TOP) with the carrier derived (31 250 Hz on this
corpus), `COM2B1:0 = 0` reading the PD3 port pin, `CS = 0` freezing the level, the reserved WGM rows
frozen and counted, and the §6.5 RC low-pass behind `GBUC_AUDIO_RC` (0 shipped, 14 490 measured;
§10.5's calibration on the unit is open). Unit 3 shipped the **comparison** the audit's row asks for:
`tests/golden/golden_trace.js --audio` runs the engine's own `AudioPlayer` and flushes its 4096-sample
window per frame, `tests/probe_audio --perframe` prints the same columns from our model, and
`tools/audio-compare.sh` joins them frame by frame; on the parity knobs (`GOLDEN=1 DCBLOCK=0 MODE=0
RC=0`) the two streams are identical sample for sample on a scripted write sequence
(`tests/board_test` stage 18: transitions, sum 342 272, Σsq 17 574 330 368). Acceptance: `sndfx.ino.hex`
recognisable on tg5040 (the device leg, parked); the host gate's audio RMS and `mode=/d=/f=/dw=/frz=`
columns are in `src/diag.c`; frames stay 735 samples.

**Step 5 — `src/sd_stub.c` (plan.md §6.7 freeze; optional read-only port of `SdDevice.cs`).**
**DEFERRED 2026-11-26 — plan.md §12 OD-8.** The freeze is the plan's v1 scope (CS active → stop stepping,
notice, silent audio, one log line) and stays unbuilt; the read-only card (CMD0/8/16/17/23/55/58 over the
`SPI` module) is the M6 follow-up plan.md R8 names. The audit that §10.4 asked for is now done and the
card has no customer in the product: no shipped title drives CS active, the `.SAV` files belong to
`LOADER.HEX` (not shipped; blind on this core), and the 1 KB they carry is the §6.6 `.SAV` file (the same
name since 2026-11-29; the core called it `.eeprom` before that). The
design is kept in **`doc/sdcard.md`** (shared `Saves/GBUC/sdcard.img`, guest keeps owning FAT16,
P4a freeze → P4b read-only → P4c writes + CSD) with its repro commands, so reopening is a build decision.

**Step 6 — `src/state.c` (plan.md §6.11).** **DONE 2026-11-25 (plan2-port §4 P5).** The payload is
ctx + io + sram + eeprom (array + model) + eemod + lcd + audio + spi + usart + board, flash only on
the `GBUC_STATE_FLASH` axis (7 890 B shipped / 40 658 B with flash). Acceptance met: save → 60 frames
→ restore reproduces the LCD hash **frame by frame for 60 frames** on blocks.hex in `tests/board_test`
stage 19, and 0 differing frames of 59 on all five titles in the `tests/probe_restart` A/B; the
`rom_crc32`/`size` mismatch is refused with a message (magic, version, truncation, missing buffer and
ROM-crc are all classified and counted); a refused restore is proven to change NOTHING. Numbers in
plan.md §13 2026-11-25.

**Step 7 — gray temporal blend (plan.md §6.4/§6.10).** Not Simbuino-derived (the golden fills a
canvas per byte, it has no 4-level model): calibrate on the real unit per §10.5.

Order rationale: 0 gates everything; 1–3 are the models the corpus is already spinning on; 4 is
the M2 acceptance bar; 5–7 are the M3/M4 bars.

## 5. Rules that apply to every step (from AGENTS.md, restated for porting work)

* Translation is licensed (plan.md §4, MIT→MIT): port file-by-file, keep the "Derived work of
  `X.cs`" header, update the `THIRD-PARTY.md` row. Never copy from simavr/gbsim.
* Port upstream's quirks verbatim, then gate them: a knob whose two values are both measured, and
  a comment naming the upstream line (the `OCR1A == 280` special case and the `timer.c` TCNT
  direct-store notes are the pattern).
* Measure before designing: name PC + opcode + registers first; probes attach and detach their
  hooks; new probe APIs stay `probe_*` in the probe binary.
* Compare engines **per frame**, never per instruction (golden charges 4 cycles per instruction).
* Real hardware arbitrates; golden arbitrates Gamebuino-calibrated semantics; invention is last
  and is labelled.
* Gates stay as they are. The `PC=0x3FFE` acceptance (flaws F2) is the user's to change.

## 6. Decisions the user must make before/inside this plan

1. **Order**: the Step 0 state-divergence hunt first (recommended — nothing else is measurable
   on a self-resetting machine), or peripherals first?
2. **SD**: plan §6.7 freeze only, or also the read-only card (needs an image path on argv)?
   **Answered 2026-11-26 (plan.md §12 OD-8): neither, for now — P4 is deferred.** The freeze remains the
   planned answer to a title that enables CS; the card's design (shared `Saves/GBUC/sdcard.img`, not a
   folder) and the reopen triggers are in `doc/sdcard.md`.
3. **EEPROM timing**: golden-instant as default with a datasheet-timing knob, or datasheet timing
   as default? **Both measured 2026-11-24 (P2 unit 1)** — the choice is open in plan.md §12: instant
   keeps moumou out of the `PC=0x3FFE` tail, 3.3 ms puts it back (`stalls = 383`).
4. **SP width**: keep the measured 12-bit default (`GBUC_SP_MASK 0xFFF`) with the datasheet
   11-bit variant as a knob (flaws F4), i.e. accept the recorded deviation?
5. **Above-RAMEND**: unwired (current, F5) stays, with golden-JS's "memory grows" behaviour out?
6. **Audio**: golden `(OCR2B-128)/512` as the shipping v1 mapping, plan §6.5's PWM+RC reconstruction
   as the calibrated follow-up?
7. **START/SELECT** (flaws F6): map START to a key a consumer reads (with a device-visible
   effect), or ship "unsupported" in the README?
