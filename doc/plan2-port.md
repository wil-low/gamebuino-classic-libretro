# plan2 — completing the Simbuino→C port (M2-M4). Implementation plan

Cites: `plan.md §N` (scope, hardware facts, module specs, gates — unchanged, the source of truth),
`doc/port-simbuino-gaps.md` (the module audit this plan implements), `doc/simulation-flaws.md`
(live defects F1-F9), AGENTS.md (working rules). Decisions here count only once written into
`plan.md §12` as OD-n — §2 is a **proposal ledger**.

**Ordering rule for this plan (user, 2026-11-23): close the gaps inside the ALREADY-PORTED
modules first (Phase P0), then write the missing models (P1-P6).** A ported module is not done
because a gate is green; it is done when every upstream semantic it skipped is either implemented
behind a measured knob or ratified as a divergence in `plan.md §13`.

Baseline measured 2026-11-23 (the reference point for every phase):

```
make -j8                     # warning-free
tests/run-tests.sh           # rc=1: the three PC=0x3FFE halts (blocks/a2k/moumou), stalls 503/501/383
                             # stage 5 corpus: halts=0, illegal_count=0, frames 600 each
                             # stage 7 diag: eeprom r=3 199 999  adc r=3 199 999  usart tx=0  sd cs=2 active=yes
                             # host perf: blocks 66.4 M AVR cycles/s (414.9 % of 16 MHz), a2k 392.6 %
```

## 0. Scope

*In:* P0 = the parity gaps the audit lists under "ported" rows; P1-P6 = the unported models
(`USART.cs`, `EEPROM.cs`, audio, `SdDevice.cs`, serialization) + the gray calibration.
*Out:* simavr/gbsim code (plan.md §4), SD writes, watchdog/sleep/I2C (upstream `TODO.TXT`),
frameskip (plan.md §6.10).

## 1. Gate contract (binds every phase)

`make -j8` warning-free → `tests/run-tests.sh`; **no gate is edited, no `ran=true` fudge** — the
`PC=0x3FFE` acceptance (flaws F2) stays exactly as the user set it. Engines compared **per frame**
(`node tests/golden/golden_trace.js …` vs `tests/smoke`), never per instruction. Device bar:
≥ 100 % of 16 MHz AVR cycles/s for the five titles (plan.md §10.2), re-audited per phase
(`./build-tg5040.sh && tools/audit-so.sh`). Every model gets a device-visible signal.

## 2. Decision ledger (ratify as OD-2…OD-10)

| # | Decision | Recommendation | Phase |
|---|---|---|---|
| D1 | Parity first, then models (this plan's ordering) | accepted as written | — |
| D2 | **Opcode legality set** (P0.5): 328P-true (current), golden-parity, or a per-family knob | 328P-true default + `GBUC_LEGALITY_GOLDEN` build knob for golden-parity A/B. P0.5 (**shipped 2026-11-24, awaiting ratification**): the golden side is the **comment-stripped** census of `AtmelProcessor.cs` = 14 live throws (405/594/600/606/612/618/624/644/650/715/721/727/1271/1277); the raw grep's extra 841/1382 are commented-out `OpCode_LDS16`/`OpCode_STS16` stubs, so upstream implements `lds`/`sts` and **this plan's premise "we implement LDS16/STS16 where upstream throws" is false** for the 328P forms. The knob maps only the delta (SLEEP + SPM → the golden crash path, XCH → upstream's body at 1460-1468), every illegal-path halt is tagged (`ctx->illegal_tag` 0/1 = `328p`/`golden-throw`), and the census (`GBUC_EXEC_CENSUS=1`) measured that the corpus executes **none** of the delta rows and reaches the illegal path only on the erased-flash `0xFFFF` tail; both knob values give the same five 600-frame corpus numbers. Numbers + commands: plan.md §13 |
| D3 | **SP width** (P0.3): datasheet 11-bit vs measured 12-bit (flaws F4) | keep 12-bit default, 11-bit as the measured alternate, SPL/SPH per-byte (non-atomic) semantics kept | P0.3 (**measured 2026-11-24, awaiting ratification**: the 12-bit default kept — it is the only width that can hold RAMEND 0x08FF, and the datasheet's 11-bit row is self-contradictory; `GBUC_SP_11BIT` shipped, all four variant/census numbers in plan.md §13) |
| D4 | **PINx idle-input level** (P0.4): pull-up-high (ours, hardware) vs golden's zeroed register file | hardware default; golden-level knob for A/B (it is the F3 "floating line" axis) | P0.4 (**shipped 2026-11-24, awaiting ratification**: `GBUC_PIN_IDLE_LOW` 0 = hardware default, 1 = upstream's level, whose reset reads `0x03/0x08/0xD4`; both values measured — 131 072 DDR×PORT×key cases per port swept against upstream's own rules with the XOR asserted case by case (`tests/board_test` stage 12), the corpus census is diag's `pin` column, numbers in plan.md §13. Two divergences survive the knob, named and measured: a keypad bit wired as an OUTPUT (upstream writes the key level into it, §6.3 mirrors PORT) and the PIN **update order** (upstream mirrors only on a PORT write, we recompute from DDR) |
| D5 | **LCD CE gate** (D8, `src/lcd.h` header): keep "CE is a record, not a gate" | ratify as a divergence (the panel's SCE is tied low), no code | P0.6 **RATIFIED 2026-11-24 as plan.md OD-6**: measured census `bytes_ce_high = 0` on all five titles (120 frames + keys), so upstream's gate (`LcdDevice.cs:238`) drops nothing on this corpus; pinned by `tests/lcd_test` 1/3/6(iii). **Changed 2026-12-05 by plan.md §12 OD-25** (owner: "One SPI bus, now two subscribers - make changes to support both lcd and sd card"): the machine now has the panel AND the read-only card on one SPDR subscriber list, so CE is a gate (`GBUC_LCD_CE_GATE = 1`, the PCD8544's own behaviour) and D5's record-only shape lives on as the `-DGBUC_LCD_CE_GATE=0` measuring stick. `tests/lcd_test` 1/3/6(iii) assert the axis on both knobs (all pass), `tests/sd_test` leg 14 proves the isolation on a real board |
| D6 | **Interrupt enable gating**: we gate on TIMSK/EIMSK/SPCR/UCSR0B, upstream gates only on `SREG.I` + its 5 sources | ratify as a divergence (hardware-first), no code | P0.7 **RATIFIED 2026-11-24 as plan.md OD-7** (the re-arm shipped + measured, the gate shipped as a knob): `gbuc_irq_rearm()` = `AtmelContext.cs:118-141` verbatim, called from upstream's sites (`SPI.cs:58`, `:73`, `AtmelProcessor.cs:132`); upstream's `InterruptPending &&` test is the knob `GBUC_IRQ_QUEUE`, default 0. Census 600 frames + keys: the corpus takes only `oca1` + `ovf0`; `gated = 1` on blocks and moumou (the EEPROM-ready vector, the one source upstream has no entry for), 0 on a2k/braverats/sndfx; at queue=1 moumou moves (159 999 807 vs 159 999 808) and escapes the `PC=0x3FFE` tail, the other four are byte-identical; at 120 frames the axis is inert (`gated = 0` ×5). Numbers + commands: plan.md §13, `THIRD-PARTY.md` §6 D14/D15 |
| D7 | EEPROM write timing: golden-instant (upstream's own TODO "need a delay", `EEPROM.cs:9`) vs datasheet 3.3 ms (DS40011 Table 7-2: 26 368 calibrated RC cycles) | instant default + `GBUC_EE_DELAY` knob, both measured | P2 unit 1 **shipped 2026-11-24, awaiting ratification (plan.md §12)**: `GBUC_EE_DELAY = 0` (default) and `52800` measured on the same binary tree (`BUILDDIR=build/<knob>`). Default: `tests/board_test` 287 checks 2 failures, moumou 159 999 869 cycles / PC 0x0016 / halts 0. At 52 800: 290 checks **3** failures — moumou is back in the `PC=0x3FFE` tail with `stalls = 383`, the pre-P2 number. The gate bar (three by-design halts, §0) is now met by two: moumou left the tail with the model. Numbers + commands: plan.md §13 |
| D8 | SD: plan.md §6.7 freeze only, or also the read-only card port? | freeze first; card only if a title needs it (`braverats cs=506`, `moumou cs=910`, none active today) | P4 **DEFERRED 2026-11-26 → plan.md §12 OD-8**: the audit is done and the condition is not met — five titles `sd cs=170..183 active=no` at 120 frames, and the OS apps are `active=no` too (LOADER 62, SETTINGS 316, PHYSICS 36); a `.SAV` is the LOADER's 1 KB EEPROM dump of *another* game = the §6.6 file in another representation, the games write EEPROM, LOADER is not shipped and does not run on this core (`DDRC=00`, `in_reset=1`, `lit=0`). Accepted shape kept for reopening: shared `Saves/GBUC/sdcard.img`, not a folder — **`doc/sdcard.md`**  **→ CLOSED 2026-11-26 (plan.md §12 OD-11):** with `change_game()` out of scope the card has no in-game consumer — the 2015 library tree contains **no SD code at all** (`grep -n "sd\." Gamebuino.cpp` = the two printed strings at `:136` and `:516`), and `.SAV` was the LOADER's product. Persistence stays §6.6's per-ROM `.eeprom` (renamed `.SAV` 2026-11-29, plan.md §6.6). The `sdcard.img` shape stays as the reopen record only |
| D9 | START/SELECT (flaws F6) | document "unsupported" + `default.cfg` binds A/B/C/X (plan.md §6.9) | P6 |
| D11 | **Bus chain bound + `Active` scope** (found by P0.2's measurement): upstream's event lists are unbounded and `+=` on the same handler fires twice; upstream gates one site with `Active` (`SPI.cs:45`) | chain bound 4 (`GBUC_BUS_HOOKS`), re-attaching a (hook, user) pair already in the chain is a **no-op** (measured: every reset re-issues the timer's 8 addresses + ~30 model subscriptions), only a full chain refuses and that is counted+logged; `Active` ported verbatim at `SPI.cs:45` and widened to the ADC conversion start (EEPROM at P2) | P0.2 (shipped 2026-11-24, awaiting ratification) |
| D10 | **What clears `SPSR.SPIF`** (found by P0.1's measurement): upstream's read-clears-SPIF (`SPI.cs:45-49`) vs the datasheet's vector / read-SPDR-then-write-SPSR (DS40011 §17.4) | ship upstream as default (`GBUC_SPIF_CLEAR_ON_READ = 1`, P0.1's bar) with the datasheet side as the measured knob; `braverats` differs by one poll iteration (159 999 866/PC 0A5A vs 159 999 867/PC 0B15) | P0.1 (shipped, awaiting ratification); **P0.2 (shipped 2026-11-24, awaiting ratification)** |
| D12 | **The RST edge + what gates a MOSI byte** (found by P0.6's measurement): upstream acts on the RST **rising** edge only and gates on CE alone (`LcdDevice.cs:132-143` + `:235-241`) vs plan.md §6.4 + the chip (low level = reset, bytes while low ignored) | keep §6.4 as default (`GBUC_LCD_RST_GATE = 1`), ship upstream verbatim as the knob; both values measured, byte-identical on the corpus (`rst_low = 0`, `ignored = 0` ×5) | P0.6 (shipped 2026-11-24, awaiting ratification) |
| D13 | **The Set-Y page clamp** (found by P0.6's 512-case sweep): upstream clamps the page to `Height-1` = 47 rows (`:273`), so `0x46`/`0x47` put CurrentY at 6/7 and its SetPixel writes past the 84x48 panel (C# `IndexOutOfRange`, JS grows the array) | clamp to the last page (5) and count it (`sety_oob`); the corpus sends neither byte (`sety_oob = 0` ×5), so it is a legality fix with no corpus effect | P0.6 (shipped 2026-11-24, awaiting ratification) |
| D16 | **The USART0 transmitter's register + the cost of a character** (found by P1's measurement): upstream's `UCSR0A` read answers the constant `UDRE0|TXC0` (`USART.cs:66`) and its write handler is empty (`:70-79`), so the register file byte (ClearRAM-zeroed → `0x00` at reset) is never visible to a reader; a `UDR0` write costs no time at all | ship the live register (reset `0x20` = UDRE0 1/TXC0 0, write-1 clears TXC0, U2X0/MPCM0 pass through, RXC0 never set, FE0/DOR0/UPE0 forced 0 — DS40011 §19.10.2/§19.6.3) with upstream's constant behind `GBUC_USART_GOLDEN = 1`, both sides measured; **the 10 bit times stay unmodelled on both sides** (10 420 cycles at UBRR0 = 103, U2X0 halves it) | P1 (shipped 2026-11-24, awaiting ratification; plan.md §12) |
| D17 | **Which cycle an OCR2B duty change is audible from** (found by P3's census): `AudioPlayer.js:52-62` fills **backward** — the write's own value is written into every sample from `CurrentSample` to `sampleNum = (cycle − StartCycle)/362`, so a level starts at the sample that CONTAINS its write (and a write in the last window paints the whole frame), its tail is padded with the last value (`:35-38`), and its sample clock is the fixed 362 cycles/sample (`:24`) = **44 199 Hz**, 0.22 % fast against the 44 100 Hz the frame budget gives | ship plan.md §6.5's own words (the cycle-delta grid `t0 + k*span/n`, a level applying **from its write's cycle forward** — 362.81 cycles/sample, 735 samples in 266 666 cycles with no drift, the write moving the sample whose window contains it, matching the 16 µs compare latency of a real OC2B), with the JS fill verbatim behind `GBUC_AUDIO_GOLDEN = 1`; **both sides measured** (peak blocks 12 305 vs 16 093, rms 4 938 vs 5 045, 120 frames, five titles) | P3 unit 1 (shipped 2026-11-25, awaiting ratification; plan.md §12) |
| D18 | **DC block on the sound stream** — upstream has none: `AudioPlayer.js:50` maps `(val−128)/512` and emits it | ship the DC removal as the default: subtract the running mean of the played LEVELS (nothing tuned — the mean IS the DC term); the hardware side is the piezo buzzer of plan.md §2's schematics (Q1 2N2222, R10 1 k, D1 LL4148), which passes no steady current. Measured why it must be the default: at `GBUC_AUDIO_DCBLOCK = 0` the corpus runs carry a **−4 970..−6 712 DC** at idle and rms 7 006..7 923, because the mapping's magnitude grows away from 128 and the library's silence is duty **0** → −8 192 (431 of blocks' 854 writes) — golden plays silence as a full-scale negative rail. At `= 1`: mean −1 203, rms 4 938, peak 12 305 (blocks), a 1/N settling (last sample of frames 2..8 of a constant 7 936 drive: 3 966, 2 643, 1 982, 1 586, 1 322, 991) | P3 unit 1 (shipped 2026-11-25, awaiting ratification; plan.md §12) |
| D19 | **Is the duty mode-dependent at all** (plan.md §6.5's own words, found by P3 unit 2): the golden engine reads one byte and never a mode register (`AudioPlayer.js:44`), the chip decodes `WGM22..0` + `COM2B1:0` + `CS22..0` (+ `OCR2A` as TOP in modes 2/5/7) | ship §6.5's decoding as the default (`GBUC_AUDIO_MODE = 1`): the duty is decoded (incl. the inverted `COM2B1` polarity, the TOP = OCR2A half-range, the toggle = 1/2, `CS22..0 = 0` freezing the level, `WGM2 = 4/6` RESERVED = frozen + counted, `COM2B1:0 = 0` → the PD3 **port pin** through DDRD/PORTD), the carrier derived (the corpus decodes to **31 250 Hz**, never hard-coded), `= 0` is unit 1's raw `OCR2B/256`. **Both sides measured** (four builds, five titles, 120 frames): duty events `dw` 846/429/439/435/709, `frz = 0`, `top0 = 0`, `d = 0..256`, `f = 31 250.00 kHz`; peak **16 384** (mode axis, frame 0) vs **12 305** (golden axis) on blocks, `clip = 0` on both, the corpus's 600-frame machine numbers unchanged | P3 unit 2 (shipped 2026-11-25, awaiting ratification; plan.md §12) |
| D20 | **The first-order RC of plan.md §6.5** (`y += (target − y) * k`): its time constant is not in any source we have (the schematics name Q1 2N2222 + R10 1 k + D1 LL4148 and a "BUZZER/SPK", no capacitance), and §10.5 forbids hard-coded guessing | ship it **inert** (`GBUC_AUDIO_RC = 0`, the default = unit 1's step response) with the knob measured at **14 490** = `round(65536·(1 − exp(−1/4)))` = a 4-sample time constant = 90.7 µs = a **1.75 kHz** corner: peak 16 384 → 15 682, rms 5 024 → 4 805 (blocks), the corpus's DC census unchanged, `clip = 0`. Calibrating k on the real unit is the open §10.5 leg | P3 unit 2 (shipped 2026-11-25, awaiting ratification; plan.md §12) |
| D25 | **The golden audio comparison protocol** (found by P3 unit 3): how the golden engine's own `AudioPlayer.js` is sampled per frame, and what the two sides' axes are | Harness protocol (not a core knob, so written here): instantiate the engine's player (`Simulation.js:41`) and call its OWN `onaudioprocess` at every frame boundary — its real cadence is a 4096-sample buffer = 1 484 352 cycles = 5.56 frames, so a frame's stream is a **slice** of the window and the harness re-anchors `StartCycle` per frame (`:37-38`); the engine's slice is 736 samples (362 cycles/sample) against our 735 (362.81), so `mean`/`rms` are compared as deltas and `first/last/min/max/peak/chg/tr` for exact equality. `--script=c:v,…` (no CPU, our cycles) is the input-identical arm. **Measured:** parity build = the engine's stream SAMPLE FOR SAMPLE (stage 18: `sum 342272`, `sq 17574330368`, transitions `10:768 20:-8192 91:7936 276:-1024`); corpus 120 frames `tools/audio-compare.sh tests/games/<t>.hex 120` → 87/120 frames identical on a2k/braverats/moumou, blocks 20/120 (the F1 restart: 854 writes ours vs 441 golden), sndfx 8/120 (`tr` 112/120 differ — the instruction-cost axis); shipped build 0/120 on all five. Also measured here: `golden_trace.js` had been decoding **no app** (flaws §F10), so all pre-2026-11-25 golden numbers are bootloader runs | P3 unit 3 (measured 2026-11-25, awaiting ratification; plan.md §12 + §13) |

| D27 | **The DC-block's time constant** (found by P3 unit 5's per-frame SHAPE compare, flaws **§F11**): the shipped DC-block subtracts the running mean of every level played since the model started, so its decay constant **is** `dc_n` samples and grows all run (88 200 samples = 2 s after 120 frames) | Measured (five titles, 120 frames, no presses): shipped `= 1` peak **16 384** = 2× the mapping's ±8 192, `chg` (sample transitions per frame) max **734** — every sample of every frame; the golden engine's own AudioPlayer on the same five runs never exceeds **17**, and our `= 0` side measures **17..18** with peak 8 192, joining golden exact on `first/last/min/max/peak/chg/tr` in 49/120 frames per title (`ac` delta mean 95..126, `tone` delta mean 8.4..9.4 Hz). So `= 1` is right on the DC axis (D18 measured that) and wrong on the shape axis: it doubles every transition and stretches it over seconds, which is what the tg5040 hears as repeating buzzes. Three options, owner's call: **(a)** keep the running mean as shipped; **(b)** ship `GBUC_AUDIO_DCBLOCK = 0` (golden's output — and the DC term it keeps is inaudible on the piezo, which is §2's own fact); **(c)** a one-pole high-pass with a FIXED coefficient as a new knob value, whose constant then needs the same §10.5 real-unit calibration as D20's `k` (no number may be invented here). **Re-measured 2026-11-26 on the owner's device log + a pitch dump (flaws §F11 items 4-5):** the 3-note startup jingle (130/259/525 Hz) is present at the SAME pitch on both sides, so `= 1` does not destroy the tune; what it adds is AC energy in the frames golden emits bit-exact flat (our `ac` 321/229/126/107 and 1..17 in the tail vs golden's 0.0) and the 2x peak, and `= 0` reproduces golden's flatness exactly (`chg=0`, min=max=-8192 in every frame from 38 on). The option `gbuc_audio_dcblock` (menu, default = the shipped side) is the device-visible A/B; `gbuc_audio_set_dcblock()` resets the mean on a switch. **Device A/B run 2026-11-26: NULL — the buzz is present with the option enabled AND disabled**, so `= 1` is not the buzz's cause and the ruling is now purely fidelity (the §6.5 DC-block step + the piezo fact vs golden's unblocked output); the buzz ladder is in `doc/device_runs.md` | P3 unit 5 (measured 2026-11-26, awaiting ratification; plan.md §12 + §13, flaws §F11) — **menu entry removed 2026-11-30 (§12 OD-14)**: `enabled` ships as `GBUC_AUDIO_DCBLOCK = 1` (`src/audio.h`), the A/B is `-DGBUC_AUDIO_DCBLOCK=0`, `gbuc_audio_set_dcblock()` is gone |
| D28 | **How a frame's audio is handed to the frontend** (found by the buzz exclusion ladder, flaws **§F11** items 6-10): `retro_audio_sample_batch_t` counts **stereo** frames (2 × `int16_t`, left then right — docs.libretro.com "Batch audio"), while the Gamebuino machine is mono (one OC2B line) | Ship the pairing in the glue (`src/libretro.c`): `L = R =` the model's sample, `num_frames` = the frame's 735 stereo frames. Measured before the fix: 735 `int16_t` per call = 367 stereo frames = **half the frame's audio on the wire** (the frontend underruns its ring twice per frame at any frame rate: the buzz that survived every audio knob) and each tune split odd/even over two channels (an octave low); after: `735 frames/batch (min 735 max 735), L!=R in 0 of 88 200` — now a `run-tests.sh` stage 2b gate. For the residual deficit at 22 fps, ship `gbuc_audio_pace` **default `off`** = the plan.md §5 stream (735/frame, measured inert: census 735 and mean RMS identical to `off` at full speed); `on` = the frame's samples spread over the frame's measured wall time (nearest neighbour, clamp [735, 4410]): measured at the reproduced tg5040 rate 22.1 fps wall, **37 % → 95 %** of the audio the frontend consumes. Pitch preserved (the sample order and the frontend's 44 100 Hz are untouched), tempo stretched; the clock is `CLOCK_MONOTONIC`, not libc `clock()` | P3 unit 6 (**confirmed on device 2026-11-26**: no buzz with the pairing in place, and `pace=off` sounds more accurate than `on` — the shipped default stays off; flaws §F11 item 11), awaiting ratification; plan.md §12 + §13 — **RESOLVED 2026-11-30 (§12 OD-14)**: the option and the pacing code are removed, so `off`'s 735-stereo-frames stream is the only delivery shape |
| D29 | **The save-state payload**: which machine bytes a restore must put back. plan.md §6.11 is a sketch, not a layout: it names `clkpr`/`mcucr`/`ocr0a/b`/`ocr1a/b`/`ocr2b` (none exists in `struct gbuc_ctx`) and omits SP/SPS, the timer0/1 cycle accumulators, `next_timer_event`, the EEPROM **model** (in-flight write + `eecr/eear/eeddr`), the pins and DDR (the panel's CE/RST live there), the LCD census counters, the audio queue/DC/RC, SPI's `SPSR`/`SPDR`/`read_buffer`/subscribers, USART, `randn/rndh/eardy/sleeping/active` — and contradicts itself on flash (its block list has 32 768 B, its bullet says flash is not included) | Ship the models' own state as 12 blocks: `GBUC_STATE_VERSION = 2` (version 1 is the header-only state that was in the tree — refused, with a message naming it), `GBUC_STATE_FLASH = 0` shipped (flash is the ROM the frontend loads; the header's `rom_crc32` + `rom_size` is the identity gate, risk R10) and `= 1` measured for a self-contained blob; a restore re-attaches the hooks (the payload carries no pointers) and re-syncs the EEPROM file, because the state is the newer fact | Measured 2026-11-25 at **both** knob values: **7 890 B** / **40 658 B**, 12 blocks; `tests/board_test` **stage 19** 481 checks / 2 failures (the by-design `PC=0x3FFE` stalls) on both builds, incl. the five refusal legs (magic, version, truncated, no-buffer, ROM-crc), the field-by-field "a refused restore changes NOTHING" fact, the refusal census, and the blocks.hex corpus leg; corpus A/B on all five titles, `tests/probe_restart tests/games/<t>.hex 120 8=256 20=0 --panelhash --stateframe=60 --state=/tmp/st.bin` then the same command with `--restore=/tmp/st.bin`: **0 differing frames of 59 on every title, at 7 890 B and at 40 658 B**; the in-flight-write leg measured on the `GBUC_EE_DELAY = 52800` side (at the shipped 0 nothing is in flight). Two rules this leg pinned: the save point is the state **after** frame N, so the replay resumes at N+1 — restoring at N re-runs frame N and shifts the stream by one frame, which is all a "frame-106 divergence" was; and `gbuc_board_hooks_attach()` after a restore changes **no** frame (`--nohooksattach` measures an identical stream) | §6.11, risk **R10** | **shipped default ratified, awaiting OD** (2026-11-25, plan2-port §4 P5) |
| D30 | **The step loop's batch: how often the timer + interrupt work runs** (found by the 101STARS performance measurement): the licence source does it **per instruction** (`AtmelProcessor.cs:125-153` `Step()`), the golden JS amortizes it over **64 instructions** (`AtmelProcessor.js:179-193` `RunTo` + the per-PC `InstrTable` of `:85-95`), and on this core the per-instruction interrupt check is **31.9 % of the engine's sampled self time** (gprof, 37 212 504 calls = 1/instruction, 200 frames) | Ship knob `GBUC_STEP_BATCH = n`: default **1** = today's exact gate (every gate stays as measured), `n = 64` = golden's batch; a batch ends early on a taken vector, a halt, a `SLEEP` entry and any synchronous side-effecting I/O write (SPI→panel, EEPROM strobe, SREG); **the frame slice stays exact** — the batch is capped by the frame's cycle budget, so we batch inside the frame where golden overshoots it by 21-100 cycles (measured); device-visible core option `gbuc_step_batch`; the per-PC handler cache is the same class of lever, measured separately | **OPEN, owner's ruling 2026-11-28** ("we'll need that batching, our performance is low compared to JS"): 33.8 M cycles/s ours vs **87.3 M cycles/s** golden JS on the same 200 frames of `101STARS.HEX` (2.6×), device 35-37 % of real time (§10.2 gate 16 M → turn #51 contingency authorised, batch tried first); measurements + bar: plan.md §12 OD-9 + §13 2026-11-28, `THIRD-PARTY.md` §6 D30 | §5, §6.2, §10.2, risk **R1/R4** (turn #51) | **implemented 2026-11-30, shipped default 1** (`GBUC_STEP_BATCH` in `src/ctx.h`, the batch in `gbuc_cpu_run()`, option `gbuc_step_batch` 1/8/32/64, `tests/cpu_test` **stage 11**): gate rc=0 with `halts=0` on the five titles and every golden hash matching; 44.0 → 150.9 M cycles/s on blocks (n = 1 → 64, host), interrupt services 18 399 155 → 573 089 in 120 frames, frame overshoot ≤ 3 at every n; `-DGBUC_STEP_BATCH=64` is **not** gate-clean (`board_test` stage 21 census), so no default moves. **OD-18 (owner's ruling, 2026-11-28: "make 16 as define in code, remove Step batch emulator option"): the shipped default moves to **16** and the `gbuc_step_batch` menu row is removed** — the menu is 2 options (contrast, logging), `GBUC_STEP_BATCH = 16` in `src/ctx.h` is the machine, the A/B is `-DGBUC_STEP_BATCH=<n>` + `tests/probe_batchspeed`, and `tests/run-tests.sh` stage 2b now fails if the key reappears. Gate at 16: `cpu_test` 418/0, stage 5 `halts=0` on the five titles, invariance (cycles/panel bytes/`isr=`) identical at 1/16/64, `board_test` 519/1 = parity with HEAD (its page-vs-erased census sentence moves: panel identical 5/5, audio moved 5/5 — the pinned 4/5 census was n = 1's), cross audit PASS. Device legs now: 16 (witness), 8 and 32 as sides (`doc/device_runs.md`). Measurements: plan.md §12 OD-9 + §13 2026-11-30. Device leg **landed 2026-11-27**: moumou `batch=64` = 17.00-18.30 M cycles/s (median 17.47 = 109 % of 16 MHz) vs the pre-batch 6.00/5.81/5.68 M = 37/36/35 % - 3.0x, first device run over §10.2's 16 M gate, `halts=0 stalls=0` (`doc/device-logs/GBUC-2026-11-27-moumou-batch64.txt.xz`) |
| D31 | **The LOADER call at flash word 0x3FFE** (found by F12's freeze and F14's blank panel): the library's `load_game()` icalls flash word 0x3FFE = the ATmega328P **reset vector** with `bootlen=2048`; a real console answers `1A CD` = `rjmp .-1484` → byte 0x7A0A (measured in golden's `Bootloader.js`, byte-identical to the board package's `gamebuino_boot.hex` over 0x7800..0x7FFF, 2048/2048), a plain app `.hex` leaves it `0xFFFF` and our CPU halts there (blocks, a2k, moumou) | Three shapes behind **one** option `gbuc_loader` (9th option): `shim` (default) = **our own** `ret` (word `0x9508`) written when the vector is erased, applied by `gbuc_board_load_flash()` so probes and device run the same machine; `bios` = the **user's** `gamebuino_boot.hex` decoded first, app decoded over **its own window, 0xFF bytes included**; `off` = leave the vector erased (the pre-OD-10 behaviour, kept measurable). Per-ROM idiom scan `gbuc_board_find_loader_call` for reporting only — never a pak-level rule | **implemented 2026-11-28, gates rc=0** (`board_test 481/0`, all golden hashes match): shim fixes blocks (lit 223→439) and a2k (223→439) at 600 frames; `bios` == `shim` on the panel because the loader then needs SD (OD-8 P4, deferred); 101STARS `lit=0` in all three modes. Licence: the GPL-2.0+ Optiboot image is **input only**, GBUC ships/embeds zero bytes; `THIRD-PARTY.md` §6 D31, plan.md §12 OD-10 + §13 2026-11-28, flaws §F12/§F14 | §6.1, §6.10, §7, §12 OD-8/OD-10, **F12**, **F14**  **Updated the same day:** the menu is 4 values (shim/bios/**require**/off) — `require` = overlay, and if the file is absent log + `SET_MESSAGE` + ask the frontend to exit (`RETRO_ENVIRONMENT_SHUTDOWN`, one request after one complete frame; the device behaviour it triggers is **unmeasured**, that is its probe purpose). Measured bug fixed: `ihex_load()` keeps a local census, so the caller's `keep_boot=1` was ignored — the boot section was dropped (18496/20472 bytes, vector `0xFFFF`); `keep_boot` is now an input flag → 20472 bytes, vector `0xCD1A` (gate `tests/ihex_test` 129 checks). With the file really overlaid, blocks ends `lit=223` with no halt where `shim` gives `lit=439`, and no mode ends a frame with PC in `0x7800..0x7FFF`: **`shim` is the better default for this corpus** (measured). | **implemented** (2026-11-28; loader's SD/self-programming dependency stays open as OD-8 P4; `require` = the device probe for SHUTDOWN/SET_MESSAGE)  **RATIFIED 2026-11-26 → plan.md §12 OD-11: `gbuc_loader = shim|off` only.** `bios`, `require` and the `gamebuino_boot.hex` input are removed; `shim`'s own `0x9508 ret` stays the default and `off` stays the measuring stick. **Menu entry removed 2026-11-30 (§12 OD-14):** `shim` ships as `GBUC_LOADER_SHIM = 1` (`src/board.h`), the measuring stick is `-DGBUC_LOADER_SHIM=0` (gate: `tests/board_test` stage 20, a2k halts at `PC=0x3FFE`, `stalls=501`). Measured: **no key never reaches the vector** (`--watchpc` 0 hits in 600 f: blocks `0x0E68`, a2k `0x0BBA`, moumou `0x3FFE`, 101STARS `0x238D`), only C gets there (library `Gamebuino.cpp:150-151`), and with C: blocks/a2k `lit=439`, moumou reaches `0x3FFE` by `icall` (`Z=3FFE`, **no idiom**) `lit=439`, 101STARS 0 hits. `write_flash_page` (`0x3FFD`): zero call sites in all six ROMs → never needed. Gates today rc=0, halts=0, golden hashes match → the "three `PC=0x3FFE` halts" expected-failure text is dead. Number correction: the `1A CD` at `0x3FFE` is `rjmp imm7=-742` → word `0x3D19` = **byte `0x7A32`** (not `0x7A0A`), where `load_game()`'s body is (`gamebuino_boot.c:709-723`). |

## 3. Phase P0 — close the gaps in the ported modules (first step)

Seven items. Each ships: code behind a knob where behaviour changes, a `tests/*_test.c` stage, a
corpus A/B with its probe command, a `THIRD-PARTY.md` divergence row (new or updated), a
`progress.txt` entry with commands + numbers, and a `plan.md §13` bullet. Exit for the whole
phase = every audit row of `doc/port-simbuino-gaps.md` §2 reads **closed** = *implemented*, or
*ratified divergence with its measurement*, in `plan.md §13`.

### P0.1 SPI semantics (`SPI.cs`, 110 lines) — the audit's only "partial" row
Measured parity gaps (our side, `src/lcd.c` today owns the SPDR hooks):
1. upstream `SPDR_OnRegisterRead` **returns `SPDR_ReadBuffer` (the MISO byte) and clears
   `SPSR.SPIF`**; we return a constant `0xFF` and never clear SPIF (`src/lcd.c:lcd_spdr_read`).
2. upstream exposes `SPI.ReceiveByte()` (set SPIF + `UpdateInterruptFlags`), the entry point the
   SD device uses; we have no such API.
3. upstream bit-bangs **SCLK = PB5, SDIN = PB3** into bytes (with its own inverted
   `if (SPCR.SPE == 1) return;` guard, whose comment says "what's going on here? this should be 0?");
   we have no SCLK path at all, so a software-SPI slave is invisible.
*Files:* `src/spi.c/h` (new), `src/lcd.c` (hooks become subscribers), `src/board.c`, `src/diag.c`,
`tests/lcd_test.c` (new stage).
*Acceptance:* write while `SPE=1` → fan-out + SPIF (existing lcd stage keeps passing); **read
returns the slave byte and clears SPIF**; `SPE=0` → SPDR is a plain register; two subscribers both
see a byte; SCLK bit-bang assembles a byte from PB3/PB5 with the upstream guard as-is (knob
`GBUC_SPI_BITBANG`). Log gains `spi bytes=`.

### P0.2 bus fan-out + the `Active` flag (`AtmelRegisters.cs`/`MemoryMappedRegister.cs`)
**EXECUTED 2026-11-24** — acceptance bar met and recorded (`progress.txt` 2026-11-24, plan.md §13,
`THIRD-PARTY.md` P0.2 block): chain of `GBUC_BUS_HOOKS = 4` per address+direction; each model
subscribes to its own registers (lcd PORTC, spi PORTB under the bit-bang knob, diag counters next
to the ioport mirror and on ADCSRA), `board.c`'s fan-out dispatcher removed; `ctx->active`
(default `GBUC_ACTIVE = 1`) gates `SPI.cs:45` verbatim + the ADC conversion start (EEPROM joins at
P2). Census `bus wmax=3 multi=5/0 refused=0` on all five titles; chain widths PORTC 3 / PORTB 2 /
DDRB 2 / PORTD 2 / ADCSRA 2 / SPDR 1+1; corpus gate byte-identical to the §0 baseline; both
`GBUC_ACTIVE` values measured (`braverats` 159 999 867 / PC 0x0B15 at active=0 — the same number
P0.1's `GBUC_SPIF_CLEAR_ON_READ=0` run gave); stages `tests/cpu_test::test_bus_chain` +
`tests/board_test` 11 (168 / 184 checks). The binding choices are in §2 as **D11**.
Upstream's `ObservableRegister` **broadcasts** to every subscriber (events are lists); our
`src/bus.c` is one slot per data address, which is why EEPROM cannot take `EECR` (diag counts it),
SD cannot take `SPDR` (lcd owns it), and `ADCSRA` has two claimants. Upstream also has
`AtmelContext.Active`, which suppresses register side effects for out-of-band reads (its GUI reads
registers without disturbing state); we have no equivalent and use probe attach/detach.
*Work:* short hook chain per address (≤4, attach order, detach by user pointer) keeping the
`bus.h` write-veto idempotence rule and the per-machine tables in `struct gbuc_ctx`; add
`ctx->active` (default 1) honoured by the SPI/EEPROM/ADC models.
*Acceptance:* `tests/cpu_test` + `tests/board_test` stages for multi-listener order and for
`active=0` suppressing side effects; corpus gate unchanged (fan-out must not change a byte of any
corpus frame).

### P0.3 context/memory parity (`AtmelContext.cs`) — the four recorded divergences

**EXECUTED 2026-11-24 (items 1 + 2 measured, item 3 lands with P2, item 4 is a ratified fix)** —
acceptance bar met and recorded (`progress.txt` 2026-11-24, plan.md §13, `THIRD-PARTY.md` §6 D9,
flaws F4/F5 re-dated): the datasheet reading behind F4 was read out of
`vendor/simbuino/reference/ATMega328p_data_sheet.pdf` and is **self-contradictory** (§6.5 reset SP =
last SRAM address + §7.3 SRAM top 0x08FF need bit 11; the Register Summary's SPH row gives the 328P
11 bits with note 5 "Only valid for ATmega88PA/168PA"), so 12-bit is the model and the 11-bit width
is the build knob `GBUC_SP_11BIT` next to `GBUC_SP_16BIT`. Census on blocks.hex with
`tests/probe_restart tests/games/blocks.hex 120 8=256 20=0 --ywatch=20 --dumpwild` for the four
variants (default `SP 0x494..0x8FF`, 11-bit `0x075..0x496` + `usart tx=2676`, 16-bit `0x896..0x8FF`,
`GBUC_SRAM_WRAP=1` == default): every run `landings=1` at frame 12 and 2432 wild-Y transitions, so
the SP mask is not what produces F1. Corpus A/B (`tests/board_test` stage 5, 600 frames): wrap =
baseline on all five titles; 11-bit moves four of them; 16-bit moves blocks only
(159 999 919 / PC 0x0B8C). `tests/cpu_test` stage 5 pins both axes for every knob value (183-185
checks, 0 failures) and fixed a real bug: the SPL write's "keep the high byte" mask was a literal
`0x0F00`, dropping SP bits 12..15 under `GBUC_SP_16BIT`; it is derived from `GBUC_SPH_MASK` now.

1. **SP width** (D3): `GBUC_SP_MASK 0xFFF` vs the datasheet's 11-bit `SP` (`SPH` 3 bits);
   `ctx.c` applies the pair per byte (the datasheet's non-atomic `out SPL`/`out SPH`, which F1's
   chain depends on). Make the 11-bit pair a build variant with its measurement recorded (F4
   measured 2026-11-22: same landing, `SP 0x075..0x496`, worse).
2. **`AtmelContext.RAM` above RAMEND**: upstream C# throws, golden JS grows a sparse array, we
   read 0 / drop writes (flaws F5, `-DGBUC_SRAM_WRAP=1` keeps the old mirror). Ratify + keep knob.
3. **EEPROM reset value**: `ctx.c:252` zeroes 1 KB at reset; upstream `ClearEEPROM()` is 0xFF and
   constructor-only. **CLOSED by P2 unit 1 (2026-11-24)**: the erased level is the default
   (`GBUC_EE_RESET_ZERO = 0`, board_test stage 14 asserts slot 9 reads `0xFF`), the M1-b zeros are
   kept as the measured alternate — where moumou's census is `w = 57, ok = 2` against the default's
   `w = 123, ok = 13`, because avr-libc skips a write whose value is already in the slot. Recorded here so it
   is not lost.
4. **Register file vs I/O window split** (the a2k `Y`-aliases-PORTC finding): ratify as a
   divergence from upstream's flat `R[]` (it is a fix, and `tests/cpu_test` owns the gate).
*Acceptance:* probe census per variant on the corpus:
`tests/probe_restart tests/games/blocks.hex 120 8=256 20=0 --dumpwild` for both SP widths and both
above-RAMEND variants, all four numbers in `plan.md §13`.

### P0.4 ioport parity (`AtmelRegisters.cs` `PortRegister` vs `src/board.c`)
**EXECUTED 2026-11-24** — acceptance bar met and recorded (`progress.txt` 2026-11-24, plan.md §13,
`THIRD-PARTY.md` §6 D10, gaps §2 Buttons row re-dated). The sweep is `tests/board_test` stage 12
(every DDRx × every PORTx × {all released, all pressed} per port = 131 072 cases, the XOR against
upstream asserted case by case: default knob → idle-input divergence 0xFC/0xF7/0x2B + key-bit
divergence 0x03/0x08/0xD4, `GBUC_PIN_IDLE_LOW=1` → idle-input divergence 0x00 on all three ports and
upstream's reset byte exactly); the knob is `GBUC_PIN_IDLE_LOW` with **both** values measured; the
census is the new `pin` column of the diag line (`tests/probe_restart tests/games/<title> 120 8=256
20=0` → `pin r=86/43/172 obs=FF/FF/FF first=B@f0 FF ddr=00 pc=0x4C5` on blocks, `obs=07/0B/F4
first=B@f0 03` at knob 1 — every title reads PINx in frame 0 with DDR=0); the corpus gate is
unchanged (blocks/a2k/moumou/sndfx byte-identical, braverats 159 999 866/PC 0x0A5A → 159 999 871/
PC 0x0A38 at knob 1, the three `PC=0x3FFE` stalls 503/501/383). Binding choices are §2 **D4**.

Upstream rule: writing `PORT` mirrors into `PIN` only the bits that are outputs
(`readVal = (readVal & ~dir) | (dir & new)`); keys write the `PIN` register bits directly, and
`Buttons.Reset()` writes **released = 1 to the seven key bits only** — every other input bit
stays 0 in the zeroed register file. Our `pin_compute()` reads every input bit high (pull-up)
unless a key is closed. That is the hardware-faithful side; the golden-level side is what the F3
"floating direction line reads as pressed" hypothesis lives on.
*Work:* a `tests/board_test` stage that evaluates both formulas side by side over a scripted
DDR/PORT/key sweep and reports the differing bits; a `GBUC_PIN_IDLE_LOW` knob reproducing the
golden level; census of which `PINx` bits the corpus reads at reset (so we know whether any game
sees the difference).
*Acceptance:* the sweep table in `plan.md §13`, the census line in the log, corpus gate unchanged.

### P0.5 opcode legality (`AtmelProcessor.cs` — measured, not assumed)
**EXECUTED 2026-11-24** — acceptance bar met and recorded (`progress.txt` 2026-11-24, plan.md §13,
`THIRD-PARTY.md` §6 D11, gaps §2 AtmelProcessor row re-dated). `GBUC_LEGALITY_GOLDEN` ships with
**both** values measured; the map is the delta only (SLEEP 0x9588 + SPM 0xffef/0x95e8 become the
golden crash path, XCH 0xfe0f/0x9204 executes upstream's body), the halt tag is `ctx->illegal_tag`
(0 `328p` / 1 `golden-throw`) and shows in the stage-8 halt line, the census is
`GBUC_EXEC_CENSUS=1` (counters compiled out of the shipped build) printed by `tests/board_test`
stage 8, `tests/cpu_test` stage 8, `tests/probe_halt` and `tests/probe_restart`. Measured: the
corpus executes none of the delta rows (`sleep=0 spm=0 xch=0`, all five titles, 600 frames +
keys), the only illegal-path hits are the erased-flash `0xFFFF` tail (1 per title on
blocks/a2k/moumou, 0 on braverats/sndfx), and the corpus numbers are identical on both knob
values. `tests/cpu_test` 214 checks 0 failures at knob 0 / 217 checks 3 failures at knob 1 (the 3
are stage 1, the shipped decode table, naming `spm`/`sleep`/`xch` — deliberately not knob-aware).
The measured correction to the text below: **upstream implements `lds` (828-834) and `sts`
(1367-1376)**; the 841/1382 throws are commented-out 16-bit-displacement stubs.

Measured upstream state (`grep`, AtmelProcessor.cs line numbers): `throw new
NotImplementedException()` for **BREAK 405, DES 594, EICALL 600, EIJMP 606, ELPM1 612, ELPM2 618,
ELPM3 624, FMUL 644, FMULS 650, LAC 715, LAS 721, LAT 727, LDS16 841, STS16 1382, SLEEP 1271,
SPM 1277**; **`XCH` is implemented** (real body); `WDR`'s throw is commented out (it is a NOP).
Our table marks FMUL/FMULS/FMULSU, LAC/LAS/LAT/XCH, DES, EIJMP/EICALL, ELPM*, BREAK, SPM Z+ and
the q≥64 32-bit LD/ST forms as `GBUC_OP_ILLEGAL` (halt + `illegal_count++` + log once), and we
**implement** LDS16/STS16/SPM/SLEEP where upstream throws. So on this axis we are ahead of golden
and faithful to the 328P (`MUL/MULS/MULSU` are the real 328P forms; FMUL/LAC/LAS/LAT/XCH/DES/ELPM
belong to other AVRs).
*Work:* no opcode work by default. Add `GBUC_LEGALITY_GOLDEN` (build knob) mapping exactly the
rows above back to golden behaviour (XCH executes, FMUL*/LAC/LAS/LAT/DES/ELPM/EIJMP/BREAK = the
golden crash path = our halt with its own log tag) so a golden-parity A/B run is one build flag,
plus a census command proving which of these words the corpus executes.
*Acceptance:* `tests/cpu_test` decode-table stage unchanged; census:
`tests/probe_halt`/`--watchpc` over the five titles showing the only words that reach the illegal
path today are the erased-flash `0xFFFF` tail (flaws F2) — matches stage 5's `illegal_count=0`.

### P0.6 panel parity (`LcdDevice.cs` vs `src/lcd.c`)
**EXECUTED 2026-11-24** — acceptance bar met and recorded (`progress.txt` 2026-11-24, plan.md §12
OD-6 + §13, `THIRD-PARTY.md` §6 D8/D12/D13, gaps §2 row closed). `tests/lcd_test` **stage 6** drives a
transcription of the golden panel (`LcdDevice.cs:132-143` + `:235-283`, kept in the test, never in
`src/`) byte-for-byte beside our model: **decode order** 512 cases (2 modes × 256 bytes) on the
(`x`, `y`, `extended`) axis → 510 parity, the 2 exceptions are D13 (`0x46`/`0x47`); **the wrap** →
one 504-byte frame paints the identical 4032 pixels, 1008 bytes wrap the page to 0 in both, and
upstream's page-wrap `Refresh(true)` is recorded as its frame clock vs our `SETYADDR` signature;
**both RST edges** asserted, with the divergence (upstream acts on the rising edge only and gates
on CE alone) shipped as the knob `GBUC_LCD_RST_GATE` with **both values measured** (byte-identical
corpus census and 600-frame numbers). New census in `struct gbuc_lcd`: `cmd_grp[10]` + `sety_oob` +
`bytes_rst_low`, printed by `tests/lcd_test` stage 5 and by `tests/probe_restart`'s new `panel census:`
line; it shows every P0.6 divergence axis is inert on the corpus (`ignored/ce_high/rst_low/nop00/
sety_oob` all 0 on all five titles). The `src/lcd.h` header note keeps the D8 record, now ratified
as plan.md **OD-6**. No behaviour change: the corpus is byte-identical to the plan2 §0 baseline.

Audit says ported; the open item is **D8** (CE recorded, not gating) = D5 above, plus two
parity checks worth pinning in tests: the upstream command decode order (data, function set, then
the `H==0` page/column commands) and the horizontal auto-increment wrap at 84; and the upstream
`LcdDevice_OnResetChanged` **rising**-edge reset (our `gbuc_lcd_reset` fires on both RST edges).
*Acceptance:* a `tests/lcd_test` stage asserting the decode order + wrap + both RST edges, and the
`src/lcd.h` header note stays the D8 record (ratify = D5). No behaviour change expected.

### P0.7 interrupt-model parity (`AtmelProcessor.CheckInterrupts` + `AtmelContext.UpdateInterruptFlags`)
**EXECUTED 2026-11-24** — acceptance bar met and recorded (`progress.txt` 2026-11-24, plan.md §12
**OD-7** + §13, `THIRD-PARTY.md` §6 D14/D15, gaps §2 rows re-dated). `gbuc_irq_rearm()`
(`src/cpu.c`) is the line-for-line port of `UpdateInterruptFlags()` (`AtmelContext.cs:118-141`): it
**recomputes** `ctx->interrupt_pending` + the two queue bits `ctx->irq_pending_udre` /
`ctx->irq_pending_spi` (`:27-28`). Call sites are upstream's: `SPI.cs:58` + `:73` in `src/spi.c`,
`AtmelProcessor.cs:132` in `gbuc_cpu_step()`; `USART.cs:87`/`:100` join at P1. The queue gate
(`AtmelProcessor.cs:130`) is the knob `GBUC_IRQ_QUEUE`, default 0, **both** values measured.
`tests/cpu_test` stage 9 is the unit stage (249 checks 0 failures at queue 0, 247 at queue 1);
the census is `GBUC_EXEC_CENSUS=1` (`tests/board_test` stage 8 + `tests/probe_restart`'s `irq:` line).
The default gate is unchanged (rc=1, stalls 503/501/383) and the shipped shape is untouched: the
20-row table, its priorities, its flag/enable pairing and the 4-cycle latency are **not** changed,
because D6 is ratified, not fixed. ADC.cs calls no re-arm upstream, so `src/adc.c` keeps raising its
own flag and does not call the helper.

Measured upstream state: upstream knows **five** sources (Timer1 COMPA gated on `OCR1A == 280`, Timer1 OVF,
Timer0 OVF, USART UDRE, SPI STC), gates only on `SREG.I` + its internal flags + the TIFR bit, and
never reads TIMSK. Ours has 20 rows, gates on TIMSK0/1/2 + EIMSK + SPCR.SPIE + UCSR0B + EECR.EERE,
services one source per step, charges 4 cycles. The `UpdateInterruptFlags()` re-arm (which
`SPI.cs`/`USART.cs` call after every event — ADC.cs does not call it) is the piece P0.1/P1/P2 must
reproduce, so add one engine call point (`gbuc_irq_rearm(ctx)`) now, used by the SPI model in P0.1.
*Acceptance:* ratify D6 in `plan.md §13`; add the re-arm helper with a unit check (SPIF + SPIE +
`SREG.I` → vector at the next step; SPIE off → no vector). → **met 2026-11-24**: D6 is plan.md OD-7,
and `tests/cpu_test` stage 9 asserts exactly that bar on both knob values. One finding goes to P2:
the EERDY row's flag/enable shortcut (`EECR.EERE` for both), measured as the only source the queue
gate suppresses on this corpus.

### P0.8 TWI master — **EXECUTED 2026-12-06** (plan.md §12 **OD-28**, flaws §F22)
No upstream counterpart exists: Simbuino4Web and the C# emulator ship ADC/SPI/USART/Lcd/Buttons/
EEPROM/SdDevice/Loader and **no TWI device**, so this unit has nothing to port and its authority is the
datasheet (DS40011 §20.7 "Master Mode", Table 20-7) plus the compiled consumer. `B-RALLY.HEX` is that
consumer: it pinned in the Wire library's bus-wait loop (word `0x0A53`, byte `0x14A6`) because the core
had no `TWCR`, no TWI vector row, no self-clearing `TWSTA`/`TWSTO` and no `TWINT`.
*Acceptance:* the master answers Table 20-7 with **no subscriber** (`0x08`/`0x10`/`0x20`/`0x30`/`0x48`/
`0x58`/`0xA0`), `TWSTA`/`TWSTO` self-clear (the two polls the game runs, bytes `0x34C8` and `0x1490`),
`TWINT` is raised by the model and cleared by the dispatcher's service, `TWSR` bits 7..3 are the
hardware's and bits 2..0 the guest's prescaler, a `TWINT` strobe with no action bit on an idle bus is
acknowledged without an invented status, and the vector at word `0x30` is taken on the `TWINT`+`TWIE`
pair. → **met**: `src/twi.h`/`src/twi.c`, `GBUC_IO_TWCR 0xBCu` + `GBUC_IRQ_TWI = 22` in `src/ctx.h`, the
row in `src/cpu.c` (**inside the knob** — with the row unconditional the guest's own `sts TWCR, 0xD1`
arms the vector and `GBUC_TWI=0` stops reproducing the machine it measures), `struct gbuc_twi` in
`src/board.h` + `gbuc_twi_attach()` in `src/board.c`, the `twi` census column in `src/diag.c`, and
`tests/twi_test.c` (gate stage 3g: 53 checks 0 fails at knob 1, 12/0 at knob 0).
*Measured A/B* (`./tests/probe_restart tests/games/B-RALLY.HEX 240 60=256 62=0 --sdimg=Saves/GBUC
--watchpc=0x0A53,0x1A68,0x2A07`): knob 0 pins on `0x0A53` from frame 61 with `cmd0=0`/`eeprom w=0`;
knob 1 has **0 hits** there, runs the escape at `0x1A68` and the ISR at `0x2A07`, drives the card
(`cmd0/8/16/55/ACMD41` + 34×`CMD17`, 22 304 bytes published) and writes the EEPROM (`w=9210`,
`ok=1024`); both `halted=0`, panel 10 584 B. Gate rc=0, all ten golden frame-hash rows unchanged (the
corpus never writes `0xB8..0xBC`).
*Not in this unit, named:* slave mode, arbitration, clock stretching, SCL/SDA line state, `0x68`; the
save-state block (`GBUC_STATE_VERSION` stays 3); the ~400 cycles/byte transfer time (zero time is the
house rule); the Wire library's retry livelock (158 260 repeated starts in 240 frames, ~35 % of the
frame budget in the ISR chain); and the `CMD17` data phase answering zeros (`sd_reads=0`,
`sd_zeros=17408` — a P4b/P5 matter).

**Phase P0 exit:** all seven items closed (implemented+measured, or ratified), the
`doc/port-simbuino-gaps.md` §2 table re-dated with the closure column, `THIRD-PARTY.md`'s four
stale rows fixed (ADC/Buttons/USART marked `planned`, `SPI.cs` marked `ported`), gates reporting
the same three by-design halts, corpus frames byte-identical to this baseline where no behaviour
change was intended (that is the fan-out/pin/legality proof), and the F1 hunt (P0.3's `--dumpwild`
family) advanced to a named first divergence.

## 4. Phases P1-P6 — the models that have no C module at all

Same per-phase ship list as P0. Upstream source named per phase; MIT headers + provenance rows
(plan.md §4).

* **P1 `src/usart.c`** (`USART.cs`, 114 lines) — **EXECUTED 2026-11-24** (`progress.txt`, plan.md
  §12 D16 + §13, `THIRD-PARTY.md` §6 D16, gaps §2 row closed). `UCSR0A` read answers `UDRE0|TXC0`
  behind `GBUC_USART_GOLDEN = 1` (`USART.cs:66`), and the shipped default `= 0` answers the live
  register; a `UDR0` write sets `TXC0` + re-arms (`gbuc_irq_rearm`); `UCSR0B.UDRIE0` arms the UDRE
  vector; TX chars go to the TransmitLog collector (`USART.cs:35-49`) and the count to diag
  (`usart tx=`). Measured: `tests/board_test` stage 13 (part A the four hook contracts on a bare
  machine, part B the two vectors on the board via `tools/enc/probes/usart-p1.s`: 2 vectors in frame
  0 — words 0x26 and 0x28, one handler execution each — and 0 more in the following 16 frames),
  both knob values 246 checks/3 failures and 245 checks/3 failures (the 3 are the by-design
  `PC=0x3FFE` stalls); corpus A/B `tests/probe_restart tests/games/<title>.hex 600`: `usart tx = 0`
  on all five titles, identical on both knob values — the axis is inert on this corpus, so the
  10-bit-time cost (D16) is recorded, not modelled. **Versus the pre-P1 baseline the model moves one
  title** (stage 5, 600 frames + keys): braverats 159 999 866/0x0A5A → 159 999 842/0x0A4A, the other
  four byte-identical, halt tally unchanged; it is the only title reading `UCSR0A` and its
  transmit-ready poll now sees UDRE0 = 1, with no new vector taken (census `udre = 0`,
  `fires oca1 = 115 312` / `ovf0 = 1 981` at 120 frames).
* **P2 `src/eeprom.c`** (`EEPROM.cs`, 58 lines) + plan.md §6.6 persistence: `EECR` read answers
  "ready" (kills the 3.2 M-poll spin), `EEDR` read returns `eeprom[EEAR]`, `EEMPE`+`EEPE` writes
  with self-clear, `EERIE` vector, erased 0xFF default (P0.3 item 3). File
  `$SAVES_PATH/GBUC/<rom>.SAV` (the extension is the legacy loader's convention, legacy.gamebuino.com/Memory,
  adopted 2026-11-29, plan.md §6.6; it was `.eeprom` when this unit shipped), flush on unload/serialize/every ~10 s, temp+rename. Acceptance:
  unit stage + tg5040 "high score survives reboot" (plan.md §9 M2) + D7 knob numbers.
  P0.2 deferred one thing to here: the model's `EECR`/`EEDR` hooks take `ctx->active` (side
  effects only — the read answers stay ungated, as the ADCH/ADCL hooks do).
  P0.7 deferred one thing to here too, measured not suspected: our EERDY row (`src/cpu.c`) uses
  `EECR.EERE` as **both** flag and enable, where the chip's enable is `EERIE` (EECR bit 3) and
  EERDY has no readable flag bit. It is the only source the `GBUC_IRQ_QUEUE=1` gate suppresses on
  this corpus (`gated = 1` on blocks and moumou, 600 frames + keys), and that single vector is what
  moves moumou (159 999 808 → 159 999 807) and lands it in the `PC=0x3FFE` tail. P2's acceptance
  bar must re-run the stage-8 census after the row is paired with `EERIE`.
  **EXECUTED 2026-11-24 (unit 1: the model, its four knobs, the vector row, the census, stage 14;
  persistence + the device test are the second unit).** `src/eeprom.c` + `src/eeprom.h` port
  `EEPROM.cs:14-56` behind `GBUC_EE_GOLDEN` and ship the datasheet register as the default: `EERE`
  loads `eeprom[EEAR]` into the EEDR register byte (the corpus read has no poll: moumou word 0x2232),
  `EEPE` needs `EEMPE` in the byte and inside its four-cycle window (state read **before** the byte,
  so the one-write `EEMPE|EEPE` is refused — "must be written to one before"), `EEMPE` self-clears
  after four cycles, `EEPE` self-clears at the completion, the busy bit is `EEPE` standing, and every
  completed access raises `ctx->eeardy`. Four knobs, every value measured: `GBUC_EE_GOLDEN`,
  `GBUC_EE_DELAY` (0 / 52 800), `GBUC_EE_RESET_ZERO` (0 = erased 0xFF, P0.3 item 3 closed / 1 = the
  M1-b fill), `GBUC_EE_EERIE` (0 = P0.7's row kept, 1 = `ctx->eeardy` + `io[EECR].EERIE`). The write
  deadline is serviced by the machine clock — `gbuc_eeprom_flush()` on every `EECR` access **and**
  once per slice in `gbuc_board_run_frame()`, 4096 cycles = 0.7 % of the window — because the guest's
  poll is `sbic EECR,EEPE`, which `src/cpu.c` evaluates on `ctx->io[]` with no bus access.
  `ctx->active` gates the side effects only (the D11 promise kept). The row P0.7 deferred is
  measured, not suspected, and the corpus cannot decide it: **no title on this corpus writes EERIE**
  (`ee_eerie = 0` ×5, 600 frames + keys; the `0x1f` scan of all five `.hex`), so at knob 1 the only
  vector is the unit probe's (`tools/enc/probes/eeprom-p2.s`, vectors 0 → 1, one handler run, EERIE
  cleared in the handler). Census: `EECR` is a two-claimant chain (model then diag, `w_n = 2`,
  `r_n = 2`, asserted), the outcomes (ok/no/held/busy/eardy) come from the model, and the summary
  line is 410 B (→ `GBUC_DIAG_SUMMARY_LEN` 448). Stage 14 + the re-dated stage 7 are the unit bar;
  plan.md §13 has the matrix. **Open for unit 2:** §6.6 persistence + tg5040 "high score survives
  reboot" (§9 M2), the Table 7-1 `EEPM1/EEPM0` mode bits (counted, not honoured), and the ratify
  rows D7 + the EERIE pairing (plan.md §12).
  **EXECUTED 2026-11-25 (unit 2: the plan.md §6.6 file).** `gbuc_eeprom_file_open/_file_save/
  _maybe_flush` (`src/eeprom.c`) + the `src/libretro.c` wiring: path `<save dir>/<rom basename>
  .eeprom` (renamed `.SAV` 2026-11-29, plan.md §6.6; last extension dropped, sanitised, no escape), load accepts exactly 1024 B (7 B and
  1025 B refused), create on first write, `tmp + rename`, `mkdir` retry, flush on unload /
  serialize / reset / game switch and the ~10 s tick of `retro_run` on the machine clock
  (`GBUC_EE_FLUSH_CYCLES = 160 000 000`), reload after `retro_reset` (the machine reset erases the
  array, so the file is the only source — plan.md §9 M2's rule on the core's own path). Knob
  `GBUC_EE_FILE`, **both values measured**: unit stage `tests/board_test` stage 15 (341 checks 2
  failures at 1, 312 checks 2 at 0) and the corpus A/B
  `tests/probe_restart tests/games/moumou.ino.hex 600 <key sequence> --savedir=/tmp/gbuc-ee-ab` →
  run 1 `ok = 13` + 1024 B file (fnv1a `0xEEC126D2`) + `lit 571`, run 2 `load ok = 1, ok = 1` +
  `lit 614` (the saved score on screen); at knob 0 both runs equal run 1 and no file exists. Gate
  unchanged (rc=1, the same two by-design halts), the five 600-frame corpus numbers unchanged,
  `THIRD-PARTY.md` §6 **D19** (the file is not a port — upstream has none). **Open:** the tg5040
  "high score survives reboot" run (§9 M2, device hand-off) and the §6.11 array block in P5.
* **P3 `src/audio.c`** (JS `AudioPlayer.js`, 72 lines) plan.md §6.5: `y = (OCR2B-128)/512` held
  from each write, one sample per `16 000 000/44 100 ≈ 362` cycles, 735 samples/frame,
  `gbuc_audio_volume`/`gbuc_audio_enabled` (menu items until plan.md §12 **OD-15**, 2026-11-30 —
  they ship as `GBUC_AUDIO_ENABLED = 1` / `GBUC_AUDIO_VOLUME = 100` in `src/audio.h`); second cut = mode-aware duty from `TCCR2A/B` +
  `COM2B1` + first-order RC + DC block, calibrated per §10.5. Ships with the missing
  `tests/smoke.c` + `tools/freeze-golden.sh` (§10.1) and an RMS column; acceptance = `sndfx`
  recognisable on tg5040 and perf ≥ baseline.
  **Unit 1 shipped 2026-11-25** (`src/audio.c` + `src/audio.h` + `src/board.c` + `src/libretro.c`
  + `src/diag.c`; knobs `GBUC_AUDIO_GOLDEN`, `GBUC_AUDIO_DCBLOCK` → plan.md §13 record,
  `THIRD-PARTY.md` §6 **D20/D21/D22**, decisions **D17/D18** above): the OCR2B write stream → 735
  samples/frame at 44 100 Hz, duty-only; the census probe first (`tests/probe_audio`), then the model
  on its numbers — only `TCCR2A/B` + `OCR2B` are written by the corpus, `TCCR2A = 0x21`/`TCCR2B = 0x01`
  = phase-correct PWM TOP 0xFF prescaler 1 = **31.25 kHz** carrier (plan.md §6.5's 62.5 kHz is the
  FAST-PWM derivation, the corpus does not select it), values 0..252 with **128 written by nobody**,
  max **18** writes in one frame. All four knob builds warning-free and green (`tests/board_test`
  **stage 16**, 384 checks 2 failures = the by-design halts); corpus A/B `tests/probe_audio
  tests/games/blocks.hex 120 --audio=0|--audio=1` → 31 999 984 cycles both, the five 600-frame numbers
  unchanged (audio moves no emulated cycle); the RMS column is in `src/diag.c` (473 B of the 576 B
  summary line).
  **Unit 2 shipped 2026-11-25** (`src/audio.c` + `src/audio.h` + `src/board.c` + `src/diag.c` +
  `src/diag.h` + `src/libretro.c` + `tests/probe_audio.c`; knobs `GBUC_AUDIO_MODE` (1 shipped) and
  `GBUC_AUDIO_RC` (0 shipped) → plan.md §6.5 status + §13, `THIRD-PARTY.md` §6 **D23/D24**,
  decisions **D19/D20** above): `gbuc_audio_wave()` decodes `WGM22..0` (`TCCR2A` 0/1 + `TCCR2B` 3),
  `COM2B1:0`, `CS22..0` (DS40011 Table 18-8/18-9, the same prescaler table `AtmelProcessor.cs:1574`
  uses) and `TOP = OCR2A` in modes 2/5/7 into a Q16 duty + the carrier in 1/100 Hz; the model takes
  the whole Timer2 group via `gbuc_timer_attach_ocr2()` (the API that had **no caller** until now) +
  `DDRD`/`PORTD` for §6.5's non-PWM static level; the level is `y = (d − 1/2)/2`, which **is**
  `gbuc_audio_level(OCR2B)` when `d = OCR2B/256` — asserted for all 256 bytes, so the mode axis
  contains unit 1 on the mode the corpus selects. Measured: `TCCR2A = 0x21`/`TCCR2B = 0x01` decodes
  to mode 1, TOP 0xFF, P = 1, non-inverting → **31 250 Hz** (`f=` in `diag`, derived not typed);
  `dw = 846/429/439/435/709` of `w = 854/435/445/441/712` writes, `frz = 0`, `top0 = 0`; peak
  **16 384** (blocks, frame 0) vs 12 305 on the golden axis, `clip = 0`; the RC at 14 490 moves peak
  to 15 682 and rms 5 024 → 4 805 while the DC census (−4 924) and the 600-frame machine numbers do
  not move. `tests/board_test` **stage 17**: the decode table (mode, TOP, carrier, duty for modes
  0/1/2/3/5/7, the two RESERVED rows, the stopped-clock freeze, `OCR2A = 0` counted not divided by),
  the write→level sequence on the machine (Normal mode moves nothing; DDRD/PORTD move the level; a
  mode change is an event onto the duty the registers already hold; `CS = 0` freezes and is counted;
  the freeze lifts onto `OCR2B = 24`, not onto 0), the RC against its own recurrence on both knob
  values, and the shipped board's `mode=/d=/f=/dw=/frz=` columns. Green in all four knob builds
  (**428** checks / 2 by-design halts at `MODE=1 RC=0`, 427 at `RC=14490`, 417/416 on the golden
  axis, which asserts the *other* side of the same write sequence: 18 OCR2B writes → 18 events, 12
  register writes → 0). Gate: `make -j8` warning-free on five builds, `tests/run-tests.sh` rc=1 = the
  same two halts, frame-hash stage still SKIP; `./build-tg5040.sh tg5040` AUDIT PASS +
  `./make-pakz.sh tg5040` → 126 034 B.
  **Unit 3 shipped 2026-11-25** (the per-frame compare against golden — `tests/golden/golden_trace.js`
  + `tests/probe_audio.c` + `tools/audio-compare.sh` + `tests/board_test.c` **stage 18**; decisions
  **D25** above → plan.md §12 + §13, `THIRD-PARTY.md` §6 **D25**, flaws **§F10**): the harness now
  instantiates the engine's own `AudioPlayer` (`Simulation.js:41`), flushes its own 4096-sample window
  at each frame boundary and prints `AF f= n= filled= pad= first= last= min= max= mean= rms= peak=
  chg= tr=`; `tests/probe_audio --perframe` prints the same columns for our model and
  `tools/audio-compare.sh` joins them frame by frame (exact on first/last/min/max/peak/chg/tr, mean/rms
  as deltas, because golden emits 736 samples per frame and we 735). `--script=c:v,…` runs NO CPU, so
  the two sides share values/cycles/anchor/step — and on that arm the parity build reproduces the
  engine's stream **sample for sample** (stage 18 asserts the transitions and the sums: sum 342 272,
  Σsq 17 574 330 368). Corpus, 120 frames, parity build: 87/120 frames identical on a2k, braverats and
  moumou; blocks 20/120 (our core restarts the title, golden does not — 854 writes vs 441, the F1
  axis); sndfx 8/120 (112/120 frames differ in transition positions — the instruction-cost axis, since
  golden charges 4 cycles for many instructions and we are cycle-exact). Shipped build: 0/120 on all
  five, which is what `MODE`/`DCBLOCK`/forward-timing mean. Golden's own window census is recorded
  (blocks `filled=22 519 pad=65 801`, i.e. a real callback = 5.56 frames). **The unit also found the
  harness bug (flaws §F10)**: `golden_trace.js` passed the file as one string where
  `HexDecoder.Decode` walks LINES, so no app word entered flash and every golden number this repo
  quotes was a BOOTLOADER run (five titles, one identical `landing PC histogram 0xFB7=5 0x16=3 …`,
  identical `writes_seen=448`). Fixed (array of lines, mirroring `Simulation.js:138`) plus a `decode:`
  census line on every run and a loud `THE APP IS NOT IN FLASH` guard. With the app in flash, golden's
  blocks `lit = 986 = ours` and its Timer1 vector fires → §F8 and F1 item 8 carry re-dating notes and
  their golden-side re-audit is open. Gate: `make -j8` warning-free on five builds, `tests/run-tests.sh`
  rc=1 = the same two by-design stalls (blocks 503, a2k 501), `tests/board_test` 432 checks 2 failures
  shipped / 418 parity / 426 forward.
  **Unit 4 executed 2026-11-24 (the §10.1 harness + the frozen snapshot).** `tests/smoke.c`
  (built by `make`, run by the committed gate stage 4 — `tests/run-tests.sh` is **not** edited by
  this unit) drives the machine the way `retro_run()` does: `gbuc_board_init` → load the `.hex` →
  per frame publish the script's keys (`gbuc_keys_update`/`gbuc_board_set_keys`) →
  `gbuc_board_run_frame` → `gbuc_board_compose` → `gbuc_audio_frame`, hashing every frame: per-frame
  FNV-1a/32 of the composed 84×48 `0RGB1555` buffer, lit pixels, FNV-1a/32 of the 1 KB EEPROM array,
  integer rms of the frame's 735 samples, landing PC, `halted`; the summary folds the per-frame hashes
  (`fbhash`) + `cycles` + `halts`. Its flags are never positional (`--selftest --golden= --frames-out=
  --perf-out= --artfile= --artframe= --vol= --audio= --tag=`), the default script is the house one
  (joypad A at frame 30, released at 42), and `--perf-out=0` is what makes a byte-for-byte diff
  possible (the `P` line carries a wall clock). `tools/freeze-golden.sh` prints the snapshot to
  stdout only (the operator redirects, `tests/golden/README.md`), writes the ASCII panel pictures the
  approval is made on next to the run, **refuses to be committed without `--approve="…"`** (the header
  line then says NOT APPROVED), and `--check` is the per-frame diff-index leg. The snapshot is frozen
  at 600 frames with the operator's approval ("pictures look correct", `# APPROVAL:` in the file).
  Measured: five titles `fbhash 6E9BD7DC / 97A3D24C / BA310F22 / E56275F1 / 31FBC756`,
  `eeprom 422F51C5` ×5, `audio_rms 2079 / 1632 / 1674 / 1664 / 5713`, `cycles 159999934 / 159999887 /
  159999900 / 159999899 / 159999810`, `halts 0` — **identical to the P2/P3 stage-5 baseline, so the
  harness moves no emulated cycle**; `blocks.hex 600 --perf-out=0` twice → byte-identical (604 lines,
  38 533 B); `--selftest` A/B/C green ×5, where **B needed a fix that is a finding**: sndfx.ino.hex
  answers the A press with audio and never with pixels (fbhash identical, rms 6444 vs 5177), so
  "input is live" is now proved by panel **or** audio. Corpus A/B on both values of every knob that
  can move a hash: `--audio=0`/`--vol=0` → `fbhash` identical, rms → 0 ×5; the audio axis
  (`-DGBUC_AUDIO_GOLDEN=1 -DGBUC_AUDIO_DCBLOCK=0 -DGBUC_AUDIO_MODE=0 -DGBUC_AUDIO_RC=0`) →
  panel/EEPROM/cycles identical, rms 2079→6379 (blocks), 1632→6511, 1674→6510, 1664→6509, 5713→5991,
  and the per-frame leg reports `MISMATCH … 600 frame(s) differ, first diff frame index 0` + the
  `WARN knobs differ` census. Golden engine compared **per frame**: `node tests/golden/golden_trace.js
  tests/games/blocks.hex 30 42 90` vs `tests/smoke tests/games/blocks.hex 90` — lit equal frames
  0..33, first divergence **frame 34** (golden 278 = the game screen, ours 0 for one frame then 986 =
  our title restarts to the splash, flaws §F1), golden 286 from frame 50, landing PC equal 16/40.
  Gates: `make -j8` warning-free; `./tools/freeze-golden.sh --check` → 600 frames compared per title,
  no diff frame, rc=0; stage 4 (the committed block, extracted verbatim to run it out-of-suite) →
  five `ok:` lines rc=0, and the knob build against the same file → WARN + MISMATCH rc=1; the full
  `tests/run-tests.sh` is unchanged at rc=1 (it exits at the board glue stage: 432 checks, the two
  by-design `PC=0x3FFE` stalls 503/501), so stage 4 is reached only out-of-suite until the gate's bar
  for those two stalls is the owner's call. **The trap this unit adds to the record:** the knob census
  line is compiled into the harness, so relinking `tests/smoke.c` against knob `.o` **without** the
  `-D` flags gives a binary that hashes with the knob semantics and prints the default census (MISMATCH
  with no WARN) — compile the harness with the same flags as the objects.
  **Open:** the §F10 golden-side re-audit (F1/F2/F8), the golden-frame-divergence axis this unit
  exposes (our title restart vs golden's start, frame 34 on blocks), `k` calibrated on the real unit
  (§10.5), and the device acceptance leg (parked by the owner, see `progress.txt`).
  **Unit 5 executed 2026-11-26 (the tg5040 buzz census; no emitted sample changed).** The owner's
  report: braverats on Simbuino4Web at the title, no presses = no sound ("correct"); the same title on
  tg5040 = repeating short buzzes faster than 1/s. Measured, per frame, never per instruction:
  braverats' title DOES drive OC2B (469 OCR2B writes in 120 frames from PC word `0x17F2` = the library's
  `ISR(TIMER1_COMPA_vect)` → `Sound::generateOutput()`, `0x00`/`0xFC` every 30 800 cycles = a ~260 Hz
  square wave at the volume-9 amplitude 252; the jingle comes from `Sound::begin()`'s startup pattern,
  `Gamebuino.cpp:64-73`, played by `gb.begin()` before `ui.showTitle()`), and golden's own AudioPlayer
  prints AC rms 7 681..8 056 there, so the golden model is not silent either — the web app gates its
  audio behind the `#unmute` `context.resume()` click (`AudioPlayer.js:16-18`). What our side adds on
  top of the tone is the DC-block's ramp: the running mean's time constant IS `dc_n` samples and grows,
  so a step peaks at **16 384** (twice the mapping's ±8 192) and the frame's samples change at **every
  sample** (`chg` max **734** on all five titles) where the golden engine never exceeds **17** (measured
  on all five, 120 frames); `GBUC_AUDIO_DCBLOCK = 0` measures 17..18 and peak 8 192, and joins golden
  **exact** on `first/last/min/max/peak/chg/tr` in **49/120** frames per title with `ac` delta mean
  95..126 and `tone` delta mean 8.4..9.4 Hz. Census added, nothing else: `struct gbuc_audio` gained
  `mean_frame`, `chg_frame`, `chg_max`, `tone_hz100` (derived: `44 100·chg/(2n)`) and the write-gap
  census `gap_min/sum/max`; `gbuc_audio_ac_frame()` = `sqrt(rms² − mean²)` is one shared definition of
  "loud"; both `AF` lines (`tests/probe_audio --perframe`, `tests/golden/golden_trace.js --audio`) print
  `ac=` and `tone=`, `tools/audio-compare.sh` compares them (ACTOL 300, TONETOL 10 Hz) and prints each
  side's max `chg`; the core's DEBUG audio line carries the same columns and the **INFO** perf line now
  ends with `audio w=… chg=… ac=… tone=…Hz rms=… peak=… gaps=min/mean/max`, with a `WARN` when a frame
  exceeds the measured bound `GBUC_AUDIO_CHG_ALARM = 17` (first 3 lines, then a suppression count,
  `GBUC_AUDIO_WARN_MAX = 3`). Gates: `make -j8` warning-free; `tests/run-tests.sh` rc=1 = the same two
  by-design `PC=0x3FFE` stalls, `tests/board_test` **432 checks / 2 failures** (the baseline, unchanged);
  `./tools/freeze-golden.sh --check` all five titles "600 frames compared, no diff frame" rc=0 — proof
  the census moved no sample. `flaws §F11` (with the repro commands), decision **D27** below.
  **Re-trod the stale-object trap (progress.txt 2026-11-24):** `make BUILDDIR=<knob dir>` also links
  `tests/board_test`, `tests/lcd_test` and friends into the repo with the knob flags, and
  `tests/run-tests.sh` runs whatever is sitting there — a DCBLOCK=0 `tests/board_test` produced two
  audio FAILs that vanished after `make clean && make -j8`. Delete/rebuild the test binaries after any
  knob build.
**Unit 6 executed 2026-11-26 (the delivery axis: the buzz's cause).** The exclusion ladder's device
  nulls (flaws **§F11** items 6-8: DC-block side, `gbuc_audio_enabled`, `gbuc_audio_volume`, logging —
  all NULL, and other cores/native PICO-8 on the same device sound fine) left one difference between
  us and the cores that are clean: how the frame's audio is handed over. The libretro batch contract
  (docs.libretro.com → "Batch audio") counts **stereo** frames: `num_frames` pairs of `int16_t`,
  left then right. `src/libretro.c` passed its mono `int16_t g_audio[735]` with `num_frames = 735`, so
  every frontend read 367 stereo frames = **half the frame's 16.7 ms of audio** (ring underrun twice
  per frame at any frame rate) and put a tune's odd samples on one channel and even on the other
  (pitch an octave low). Fixed in the glue: a 16-byte-aligned `int32_t` pair buffer, `L = R =` the
  sample, `g_audio_batch(st, n)`. Measured with `tests/hostview`'s new delivery census (it reads the
  batch as a frontend does, and `run-tests.sh` stage 2b now fails if the census is not
  `min 735 max 735` + `L!=R in 0 of …`): after the fix `735 frames/batch (min 735 max 735)`,
  `L!=R in 0 of 88200`. The residual deficit at the device's frame rate is R1's speed axis, measured
  on the host with `tests/hostview --dwell MS` (the tg5040 rate reproduced: 22.1 fps wall):
  **pace off 37 %** of the audio the frontend consumes, **pace on 95 %** (120 frames, mean 1892 stereo
  frames/batch, max 2000 = 44 100 × the measured frame time). Pacing (`gbuc_audio_pace`, option 8,
  default `off`) duplicates each frame's 735 samples over that frame's measured wall time — nearest
  neighbour, clamped to [735, 4410], so it is inert at 60 fps: measured `735 frames/batch
  (min 735 max 735)` with mean RMS 4296.0, identical to `off` on the same run. The pacing clock is
  `CLOCK_MONOTONIC` (`mono_seconds()`), not `wall_seconds()`: with the perf interface absent,
  `clock()` stood still during the dwell and the pacing never engaged (measured).
  *(2026-11-30, §12 **OD-14**: the option and this whole path are removed — `gbuc_audio_emit_frames()`,
  `GBUC_AUDIO_EMIT_MAX`, the `g_pace_*` census and `mono_seconds()`; 735 stereo frames per frame is the
  contract, so the 37 % row is the shipped behaviour.)*
  Files: `src/libretro.c`, `src/options.c` (+`gbuc_audio_pace`, `GBUC_NOPTS` 7→8),
  `tests/hostview.c` (census + `--dwell`), `tests/run-tests.sh` (stage 2b: 8 options + the delivery
  gate). Gates: `make -j8` warning-free; `tests/run-tests.sh` rc=1 = the same two by-design
  `PC=0x3FFE` stalls; `tests/board_test` 439 checks / 2 failures (the baseline). Device leg to run:
  `doc/device_runs.md`. Decision **D28** below, flaws **§F11** items 9-10.

* **P4 `src/sd_stub.c`** (plan.md §6.7): PB2 CS active → `sd_freeze`, notice in the framebuffer,
  one log line, silent audio, MISO stays 0xFF so Fat16 probe loops terminate; optional P4b =
  `SdDevice.cs` read-only CMD0/8/16/17/23/55/58 over the P0.1 SPI module (needs an image path on
  argv — no stdin on device).
  **DEFERRED 2026-11-26 (plan.md §12 OD-8): P4 does not run in this plan's sequence.** Measured reason: no
  shipped title drives CS active (`sd cs=170..183 active=no` ×5, 120 frames, `tests/probe_restart`); the
  `.SAV` is written by `LOADER.HEX` (not shipped, and blind on this core: `DDRC=00`, `in_reset=1`,
  `ignored=4141`, `lit=0` at 20 frames — `tests/probe_lcdpins /tmp/LOADER.hex 20`); persistence is already
  shipped twice over (§6.6 `.SAV` file, `.eeprom` before 2026-11-29 + §6.11 state v2, which carries the array and re-syncs the file).
  Accepted shape for reopening: shared `Saves/GBUC/sdcard.img`, the guest keeps owning FAT16; unit split
  P4a freeze → P4b read-only golden port (`GBUC_SD_GOLDEN` maps the CMD8/CMD58 axes) → P4c writes + CSD,
  beyond upstream. Design, comparison and repro commands: **`doc/sdcard.md`**.
  **CLOSED 2026-11-26 (plan.md §12 OD-11): P4 is not deferred any more, it is out of scope.** `change_game()` is not
  supported, the 2015 library contains **no SD code at all** (`grep -n "sd\." Gamebuino.cpp` = the printed strings at
  `:136` and `:516`) and `.SAV` was the LOADER's product, so a card has no consumer. The `sd_freeze` behaviour of
  §6.7 (CS active → notice + silent audio + MISO 0xFF) stays as the shipped answer for a title outside the corpus.
* **P4-S self-programming: `bios/gbuc_boot_shim.S` + `src/cpu.c` (plan.md §12 **OD-26**, the axis P4b
  unlocked; `doc/simulation-flaws.md` §F20 + its addendum 2 are the measurements).** The read-only card made
  `COMMUNIT.HEX` reach the erased jump slot at word `0x3FFD` — the bootloader's `write_flash_page` — and stop:
  answering it with `ret` un-freezes the game and leaves the song out of flash (silent). Owner ruling
  2026-12-05: no bootloader image is distributed or read, so the slot is answered by **our own** MIT routine
  (assembled from `bios/`, generated into `src/boot_shim_bytes.h`, installed into **erased cells only** behind
  `GBUC_BOOT_SHIM = 1`; `-DGBUC_BOOT_SHIM=0` is the OD-10 measuring stick), and the `spm` instructions under it
  are modelled from DS40011 §7.6 (`GBUC_SPM_MODEL = 1`): load/erase/write/CT, a mutable `flash[]`, the 4-cycle
  self-timeout window, the 4.6 ms internal write time as CPU standby with the timers live, boot-section PC
  privilege with `SELFPRMEN` recorded unenforced, the SPMEE/EEPROM-busy refusal, the lock byte.
  **Measured** (`tests/probe_restart ~/Arduino/hex/COMMUNIT.HEX 120 60=256 62=0 --sdimg=Saves/GBUC/SDCARD.IMG`):
  `erase=8 page=8 fuse=8 load=512 exec=536 stall=1 766 400 cy`, `halted=0`, `lit=523`, panel `frames=48`,
  `audio w=1017` (7 with nothing written), `s=0`; with no card `exec=0` on both shim sides, so the card wait
  precedes the flash call. Cost: 8 pages × 3 ops × 4.6 ms = **8.3 %** of the 120-frame budget.
  **Gate:** `tests/spm_test` as stage 3f, `rc=0` with 63 `ok` and all §10.1 hashes matching; cross build AUDIT PASS.
  **Not closed here:** samples stay 0 with the page written (the song-page semantics at `0x7380`), and
  `GBUC_STATE_FLASH` stays 0, so a restore loses a written page — the P5 block table is where that ruling lands.
* **P5 `src/state.c`** (plan.md §6.11, after P2+P3): **EXECUTED 2026-11-25** — `src/state.c` +
  `src/state.h` (1023 + 186 lines, 12 blocks, `GBUC_STATE_MAGIC` "GBUC", `GBUC_STATE_VERSION = 2`,
  `GBUC_STATE_FLASH` axis), `src/libretro.c` wired to it (`retro_serialize_size` / `_serialize` /
  `_unserialize` + the `gbuc_savestate_*` control API + the EEPROM-file re-sync on restore),
  `gbuc_board_hooks_attach()` added in `src/board.c` for the post-restore hooks, refusal
  classification + census, `tests/board_test` **stage 19**, `tests/probe_restart --state= --restore=
  --stateframe= --panelhash`.
  Layout measured at **both** knob values: **7 890 B** (`GBUC_STATE_FLASH = 0`, shipped) and
  **40 658 B** (`= 1`); `retro_serialize_size` reports 7 890. Acceptance met and exceeded: save →
  60 frames → restore reproduces the LCD hash **frame by frame for 60 frames**, cross-game state
  refused, and the refusal is proven to change NOTHING (checked field by field: panel hash, lcd,
  cycles, PC, SREG, SP, SPS, SRAM, EEPROM array + model, audio, SPI, USART, PIN/PORT/DDR, the timer
  accumulators, `next_timer_event`). Corpus A/B, five titles, 7 890 B **and** 40 658 B: **0 differing
  frames of 59** (`--panelhash` streams diffed frame by frame). `tests/board_test` 481 checks /
  2 failures (the baseline stalls 503/501) at both values; in-flight-EEPROM leg measured on the
  `GBUC_EE_DELAY = 52800` side. Decision **D29**, `THIRD-PARTY.md` §6 row + divergence row.
  Original bar, for the record: the §6.11 block layout, hooks re-attached after `unserialize`,
  ~35 KB, `rom_crc32`/`rom_size` refusal, no forward compat (risk R10).
* **P6 gray temporal blend** (plan.md §6.4/§6.10, not a Simbuino port — the golden engine has no
  4-level model): the blend depth `gbuc_opt.gray_blend` + the menu's `gbuc_lcd_contrast_ramp`,
  calibrated on the unit. **The depth is a code default, not a menu option** (plan.md §12 **OD-17**,
  2026-11-28: every value of the old `gbuc_lcd_gray_blend` composed the same 1-bit picture — the option
  had no consumer — so the axis is now measured by building the blend and A/B-ing two builds on the
  device, not by a menu pick). P6 is the unit that gives the field its consumer.

## 5. Order and dependencies

```
P0 (parity: 0.1 SPI+fan-out → 0.2 bus/Active → 0.3 ctx/SP → 0.4 ioport → 0.5 legality →
   0.6 panel → 0.7 interrupt re-arm)   ← FIRST STEP, gates all the rest
P-doc (any time, no gate impact; ships with P0's doc rows)
P1 USART ─┐
P2 EEPROM ─┼─ P5 state (needs EEPROM + audio)
P3 audio ─┘
P4 SD (needs P0.1's SPI fan-out)   ← CLOSED 2026-11-26 (plan.md §12 OD-11; deferred earlier as OD-8); design in doc/sdcard.md
P6 gray (needs a device run that does not self-reset → after the P0.3/F1 hunt lands)
```

Recommended sequence: **P0.1 → P0.2 → P0.3 (with the F1 hunt) → P0.4 → P0.5 → P0.6 → P0.7 →
P1 → P2 → P3 → P5 → P6**, P-doc interleaved. (**P4 = SD is CLOSED 2026-11-26, plan.md §12 OD-11** — deferred as OD-8 on 2026-11-26, then found to have no consumer once `change_game()` left the scope.)

## 6. Rules that bind every phase

MIT→MIT translation file-by-file with the upstream file + lines in the header and a
`THIRD-PARTY.md` row (plan.md §4); no simavr/gbsim code, headers or ABI. Quirks ported verbatim
behind a knob with **both** knob values measured. Measure before designing (PC + opcode +
registers), probes attach/detach their hooks and stay `probe_*`. Fidelity order: real hardware >
golden engine > invent, and name which one a value came from. A ported module is "done" only when
its skipped semantics are implemented or ratified — a green gate alone is not closure.

## 7. Open items this plan does not resolve

Flaws F2's gate acceptance (user's call); the F9 stub list beyond P1-P4 (backlight, I2C,
watchdog, real `spm`); **the SD card model — deferred 2026-11-26 as plan.md §12 OD-8: no shipped title drives
CS active, the `.SAV` is the LOADER's EEPROM dump of another game, and persistence is covered by §6.6 +
§6.11; the accepted shape (shared `Saves/GBUC/sdcard.img`, not a folder) and the reopen triggers are in
`doc/sdcard.md`**; the F3 hardware test at level 9 (owner's DIY board, visual only).

## 8. P-doc — docs hygiene, executed 2026-11-23

Run first, no gate impact. Rules that applied: no `src/` edit (one comment-only exception,
`tests/probe_restart.c`'s log filename), every doc claim keeps its repro command, nothing deleted
before its content was verifiably present elsewhere.

| Step | Result (measured) |
|---|---|
| Journal freeze | `doc/journal/2026-11.md` = 1107 lines / 100 351 B, header says "FROZEN 2026-11-23"; `progress.txt` restarted with the format header + source-of-truth pointers |
| HANDOFF-M1b | `doc/HANDOFF-M1b.md` restored (13 867 B, §1-§11); verified with `grep -rhoE "handoff §[0-9]+(\.[0-9]+)?" src tests tools \| sort -u` — every cited section (§2 §3 §4 §6 §7.1 §7.2 §7.3 §7.5 §8 §8.1-§8.6 §9 §11) resolves |
| Flaws fold | `doc/simulation-flaws.md` §F1a; `doc/handoff-blocks-a-press.md` (18 960 B) removed; 22/22 unique claims verified present (`grep -c "blocks.hex"`) |
| Device logs | `xz -9`: 76 063→6 176, 52 024→5 472, 28 894→4 464 B; `GBUC-2026-11-21-crash.txt` kept plain (cited by `src/libretro.c` + `src/options.c`) |
| GRILL-ME | 32 170→28 239 B: 51 "Recommended answer" paragraphs dropped, 51 "User answer" blocks kept verbatim |
| plan.md | options table → prose; module-status line (not written: `audio.c eeprom.c sd_stub.c state.c`); milestone-status line; §11 R1/R4 carry measured speeds (host 66.4 M = 415 %, tg5040 5.26-5.97 M = 33-37 %); §12 lists the open decisions D1-D9 of §2 |
| AGENTS.md | routing now points at `doc/journal/`, `doc/HANDOFF-M1b.md`, `doc/plan2-port.md`, `doc/port-simbuino-gaps.md`, `doc/simulation-flaws.md` |
| Gates | `make -j8` warning-free; `tests/run-tests.sh` rc=1 with only the three PC=0x3FFE halts (503/501/383 stalls) — identical to the pre-P-doc baseline |

Not done on purpose: the §12 decision ledger of plan.md is **not** renumbered (code cites
`plan.md §N`); D1-D9 are listed there as open, awaiting ratification as OD-2…OD-10.

**Addendum 21 (2026-11-27, owner ruling — PROMOTED): `GBUC_SP_NEXT_FREE = 1` is the shipped default**
(ratified as plan.md §12 **OD-13**). `src/cpu.c` `gbuc_push_u16/gbuc_pop_u16` write SP then decrement (SP = next free),
`SP_INIT = 0x08FF` and `gbuc_sp_get()` unchanged; `-DGBUC_SP_NEXT_FREE=0` reproduces the pre-2026-11-27 engine.
Gate: `rc=0`, `halts=0`, ten golden hashes green. Baseline regenerated (`tools/freeze-golden.sh --approve=...`):
**only `blocks.hex` moved** (fbhash `6E9BD7DC→A879BF66`, fnv `8908F7E9→04313651`); `a2k`, `braverats`, `moumou`,
`sndfx` identical on both machines. 101STARS: frame 1 `fb=74AD4F25 lit=1032`, frame 599 `lit=325`, `halts=0`
(`tests/smoke tests/games/101STARS.HEX 600`); at `=0` the same command gives `fb=CB600A45 lit=0` on every frame.
Display fields at `0x04E4` = its `.bss` home, `DCPin=11`.

**Addendum 22 (2026-11-27): the same promotion closes §F12 (braverats), host-measured; owner confirms on device.**
Same repro as §F12 §2 (`tests/probe_restart tests/games/braverats.ino.hex 1100 60=256 63=0 360=256 363=0 660=256
663=0 --panelhash`, tree wiped per rule per side): `GBUC_SP_NEXT_FREE=0` → panel hash constant `0x5C3FFF94` over
frames 668-1100 (**1** distinct picture in 433 frames, `lit=955`); `=1` → **7** distinct pictures in frames 668-1100
(`0x5C3FFF94` → `0x3C64C842` → …), panel `frames=436 lit=754 data=183456`. The app-internal causal path is not
bisected (nothing left to bisect: the shipped default does not stall). Owner's device report, 2026-11-27: 101STARS
works, braverats freeze gone, **BUB and BUB-2023 work** (no log recorded). Host twin: `~/Arduino/hex/BUB.HEX` ≡
`~/Arduino/gb/bub/bub-2023/BUB-2023.HEX` (md5 `9e504bb9…`, 600 f `halts=0 fbhash=811C6379 lit=903`); 2014
`~/Arduino/gb/bub/BUB.HEX` (md5 `e1f05063…`) 600 f `halts=0 fbhash=FDF98F9E lit=929`. Corpus membership of these
four titles = owner's call (§10.1).
