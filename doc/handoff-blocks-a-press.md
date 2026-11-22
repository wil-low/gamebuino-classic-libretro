# Handoff: blocks.hex "press A → console restarts" (PARKED 2026-11-22)

**Status: PARKED by the owner — the open items now live in `doc/simulation-flaws.md` (F1 = this crash,
F2 = the `0x3FFE` tails, F3 = the no-falling-pieces question).** Real hardware (the owner's DIY
Gamebuino) **plays** blocks: title → A → the board, keys move and rotate. Our engine resets the CPU
0.2–0.55 s after the app starts, with or without the press → the crash is engine-side, not app-side.
Read `doc/simulation-flaws.md` §0a first: `blocks.hex` **rebuilds byte-for-byte** from
`~/Arduino/gb/BlocksBuino @ 436ae7e`, so the app has source, symbols and instrumentable variants.

The fatal instruction is named, all three leads are dead, the crash is NOT fixed. Everything below is
measured on the current build; the 2026-08-10 handoff's chain was **refuted** (§2) — kept as
provenance only.

Origin: tg5040 device log `doc/device/logs` (2026-08-06), blocks.hex with `gbuc_libretro.so`
(gbuc 0.2.0) + LOADER + SETTINGS on a 2026-06-02 pack. On the device: menu → Gamebuino Classic →
blocks → title → gameplay → **press A → console restarts** (battery icon, "TIME GET READY", then the
blocks title screen). Repro log: `doc/device/logs/gamebuino-classic_2026-08-06_01-06-02.txt`
(lines 4–25 are the sequence; the battery/RST/VOP lines 17–22 are the reset signature — see §7).

## 1. What the 2026-08-10 handoff claimed, and what replaced it

The old chain — `SP = 0x0400 → .data wrap (0x0400+0x800 = 0x0C00) → 0xC22 ret (r28 = 0xC2)` — was
built while SRAM accesses above RAMEND wrapped. The host probe reaches the reset in 120 frames
**without** any such wrap: the fatal `ret` pops from `SP = 0x0494`, in SRAM. Keep from that handoff:
the probe recipe (probes are probe-only, never engine APIs), the key-encoding trap (§6), the
`--stream`/`--deep`/`--ywatch`/`--dumpwild` knobs (§5), and the golden-comparison discipline.

**What has changed in the engine since 2026-08-10** (all gates green; re-run the probe before
trusting old numbers — §7):

| Change | Effect |
|---|---|
| plan §6.9 input rewrite (2026-08-10) | 10 bits, bit ids = joypad bits (B=0 A=8 UP=4 DOWN=5 LEFT=6 RIGHT=7 X=9); the old "bit 4 = UP" note is dead |
| RST + CE/DC wiring in `src/board.c` (2026-11-21) | `SPDR` hook + `gbuc_lcd_pin()` read `PORTC` bits 0/2/3 → **RST low resets the CPU** (device-visible: `RST low -> reset`); CE/DC gate panel bytes |
| LCD byte model (2026-11-21) | real 4-wire timing; panel bytes/frame: blocks 172, a2k 176, braverats 89 |
| ADC model, plan §6.8 (2026-11-22, `src/adc.c`) | conversion starts complete at once; channel 6 = 0x308, channel 7 = 0; measured `conv=0` for every corpus title (none sets ADSC) → no effect on this crash (§3, lead C) |
| data space above RAMEND (2026-11-22, `src/ctx.c`) | `0x0900..0xFFFF` reads 0x00 / writes nowhere; the old 0x800-byte mirror is behind `-DGBUC_SRAM_WRAP=1`. Measured: **no effect** on this crash (§4) |
| dev tool | `probe_restart --ywatch=N` + `--dumpwild`, `diag.adc_conv`, `gbuc_diag_adc_write/conv` |

## 2. The crash chain, named (measured 2026-11-22, current build)

```
tests/probe_restart tests/games/blocks.hex 120 8=256 20=0
```

```
reset-area landings=1 (first at frame 12, PC=0x0000)
SP range over the run: 0x494 .. 0x8FF (SRAM is 0x0100..0x08FF, RAMEND=0x8FF)
```

Four instructions, all inside libgcc's `__epilogue_restores__` (blocks.hex word `0x22D4` = byte
`0x45A8`), reached from an exit stub that freed a big frame:

| word | byte | instruction | effect |
|---|---|---|---|
| `0x22E6` | `0x45CC` | `adiw r28, 0x0E` | `SP: 0x0486 -> 0x0494` |
| `0x22E8` | `0x45D0` | `jmp 0x22D4` | into `__epilogue_restores__` |
| `0x22EA` | `0x45D4` | `out SPH, r29` (`r29 = 0x94`) | **`SP = 0x0494`** |
| `0x22EE` | `0x45DC` | `ret` | pops `0x00 0x00` → **`PC = 0`** → `setup()` runs again |

With `SP = 0x0892` the same `ret` 13 instructions earlier lands at byte `0x4170`, which the rebuild's
symbol table puts at **`malloc + 96`** (the older note here called it `__fpcmp_parts_flt_cmp` —
word/byte confusion, see `doc/simulation-flaws.md` §0b/§0c). From there the probe measured ~360 000
instructions of `sbiw r30,1` + `breq` (31 passes, each a landing at word `0x2066` = byte `0x40CC`)
before the chain reaches the epilogue tail and then **word** `0x4618` = **byte** `0x8C30`, past the end
of the image (`blocks.hex` ends at byte `0x4E6D`) — the core fills the rest of the 32 768-word flash
with `0xFFFF`, and `0xFFFF` = `ijmp` into erased flash (`halt`) / `ret` to `0x0000` (`reset`). That is
why a 4-word `jmp` of erased flash terminates at `PC = 0x3FFE` (word), the stage-8 signature. Byte
`0x4618..0x463A` is **real code** (`ret`/`movw` — the tail of the epilogue ladder), so never read a
probe word as a byte. The chain is deterministic: the 13-instruction gap `0x22EE → 0x22E6` repeats
identically in frames 4, 7, 9 and 12; only the last one pops zeros.

**The state that decides the crash is `Y` (r28:r29) in the caller of `gfx.draw_pixel`.**
`__epilogue_restores__` restores `r2..r17` from `Y+18..Y+3`, `r26` from `Y+2`, `r27` from `Y+1`, then
`movw r28, r26` — the *caller's* `Y` returns as the callee's `(r17, r28)`, and the `adiw r28, k` that
follows sets `SP = Y + k`. Measured on the healthy side (`SP = 0x0892`, restore area
`Y+1..Y+18 = 0x881..0x892`, i.e. one byte above the 18 bytes the prologue pushed at `SP = 0x89A..0x8AB`):
`r26 = M[0x891] = 0x94`, `r27 = M[0x892] = 0x82` → `Y = 0x9482` → `SP = 0x0494`. The bytes that feed
it are the app's own; no engine write touches that area at that moment.

Both halves are libgcc's (`__prologue_saves__` = blocks.hex word `0x22B8` = byte `0x4570`: push
`r2..r17, r28, r29`, `Y = SP − X` with `X` = frame size, allocate by writing `SPL`/`SPH`, `ijmp` to
the skip table at `0x4592 + 2k`), so the caller's `Y` is destroyed by design and only the epilogue
brings it back. Exit stubs that free a big frame (`ldi r26, 0x0B; ldi r27, 0x01; adiw r28, 0x0E;
jmp __epilogue_restores__+32`, byte `0x48B4`) are the fatal shape: they hand `Y` straight to `SP`.

## 3. Leads A, B and C: all dead (each killed by one measurement)

**Lead A — a phantom USART Rx interrupt: DEAD.**
- Nothing raises it: `grep -n "RXC\|USART\|GBUC_IRQ_UDR" src/*.c` returns only the plan §6.8 stub
  note, `cpu.c`'s IRQ vector table rows (the vectors exist; no model sets a USART flag) and
  `diag.c`'s TX counter. No model touches UCSR0A/UCSR0B/UCSR0C/UDR0 (`src/bus.h:48`).
- blocks.hex has **no USART Rx handler**: vector word `0x24` (USART Rx, vector 18) = `jmp 0x536`, the
  default bad-interrupt stub. The 16-per-frame landing at word `0x20` (4 096-cycle period) is the
  **Timer0 overflow** row (`src/cpu.c:43`, `GBUC_IRQ_OVF0`), whose app handler at byte `0x242C` is
  Arduino's `TIMER0_OVF_vect` = `millis()` maintenance (32-bit counter at SRAM `0x0287..0x028B`,
  `cpi r24,0x7D` tick correction, ends in `reti` at `0x24B2`). It never reaches the trampoline.

**Lead B — `r15 = 0xFF` at the exit stub feeding `adiw r28, r31`: DEAD.** The epilogue frees the
frame with `add r28, r30` + `adc r29, r1` (word `0x22D6`, byte `0x45AC`) — `r31` is not involved, and
the `adiw r28, k` exit stubs use literal `k` (0x0E, 0x0C, 0x07, 0x03, 0x02).

**Lead C — battery/ADC → `randomSeed`: not the trigger.** Implemented per plan §6.8
(`src/adc.c`, `tests/board_test.c` stage 10): `blocks.hex` performs 8 `ADCSRA` writes and 8 reads in
120 frames, **none with `ADSC`** (`diag: adc w=8 r=8 conv=0`) — no conversion is ever started. The
battery code is compiled out of the corpus builds (`ENABLE_BATTERY 0`, plan §13) and the RNG seed
reads the *cached* `battery.voltage`, not the ADC. Chain unchanged.

**Also measured:** an 11-bit `SP` model (`GBUC_SP_MASK 0x7FF`, `GBUC_SPH_MASK 0x07`, the datasheet
width) does **not** fix it and is worse: `SP` range `0x075..0x496` — into the register file — with the
same single reset landing at frame 12. The 12-bit default (`0xFFF`/`0x0F`) stays.

## 4. Wild `Y` is routine app behaviour, not an engine event

```
tests/probe_restart tests/games/blocks.hex 120 8=256 20=0 --ywatch=20
```

Per-frame `Y > RAMEND` transition counts (2432 over 120 frames, most in frame 0):

```
frame  0 Y>RAMEND=45   frame  1 Y>RAMEND=31   frame  2 Y>RAMEND=41   frame  3 Y>RAMEND=20
frame  4 Y>RAMEND=19   frame  7 Y>RAMEND=30   frame 12 Y>RAMEND=19
```

The title lives with a wild `Y` from frame 0; the fatal one is the one an exit stub turns into `SP`.
"So the app has a wild `Y`" is not a finding — the finding is *which* `Y` reaches `SP`, and why the
words popped there are 0x0000.

`--dumpwild` prints the 16 words around every reset-area landing, decoded as a return address plus
the ISR epilogue tail:

```
  sp=0x890  Y=0x9482  r26=0x94 r27=0x82 r28=0x89 r29=0x08
  0x416e: 60 2f 0f b6 0f b6 0f b6 0f b6 0f b6 3f d9 | 00 00 00 00   <- the ret popped 0x0000
  0x415e: 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00
```

The 0x416x area held **0x00 bytes in the pre-fix build too** — measured with `-DGBUC_SRAM_WRAP=1`
(`0x415e: 80 00 00 00 20 91 9f ef ...`, same zeros) — so the old wrap was not masking this, and
removing it leaves the chain byte-for-byte identical.

## 5. What the probes can do (measured on the 2026-11-22 build)

```
make tests/probe_restart   # probe-only (src/board.c's frame loop + diag), NOT linked into the core
tests/probe_restart <hex> <frames> [bit=mask ...] [--deep=ADDR] [--watchpc=w1,w2,...] \
                                                [--stream=from,to] [--ywatch=N] [--dumpwild]
```

- positional args: `bit=mask` key presses, bit ids = joypad bits (B=0 A=8 UP=4 DOWN=5 LEFT=6 RIGHT=7
  X=9, plan §6.9); tg5040 pads use bits 2,3,4,5,6,7,9,10,11,13, so UP = bit 4 and START = bit 13 has
  no consumer (plan §6.9) — silent input is not proof.
- `--deep=0x22EA` decodes the landing PC at every execution of that **word** address; `--stream`
  prints an instruction stream (word, byte, 16-bit opcode, SP, the word at SP, `pc=SP` overlap flag)
  with `... (n same)` collapsing.
- `--ywatch=N` prints every N-th `Y > RAMEND` transition (frame + count). `--dumpwild` prints the 16
  words around every reset-area landing with `SP`/`Y`/`r26..r29`.
- `--watchpc=0x22B8,0x22D4,0x22E6,0x22EA` counts prologue / epilogue / `adiw` / `out SPH`: each
  exactly 1 in the 120-frame press run, all at frame 12.
- Tail-line counters that matter: `reset-area landings`, the `SP range` line, `diag: ... conv=`,
  `illegal=`.
- Host disassembly (no `-I ihex` in this binutils' plain `objcopy`):
  `avr-objcopy -I ihex -O binary tests/games/blocks.hex /tmp/gb/b.bin` then
  `avr-objdump -b binary -m avr5 -D --start-address=0x… --stop-address=0x… /tmp/gb/b.bin`.
  Vector-table words 0x00–0x32 say which ISR a reset lands in (0x16 = Timer1 COMPA, 0x20 = Timer0 OVF,
  0x24 = USART Rx, 0x2A = ADC).

## 6. Key encodings — two systems (this trap has fired twice, do not skip)

- Probe masks are **joypad bit ids**: B=0 A=8 UP=4 DOWN=5 LEFT=6 RIGHT=7 X=9.
  `8=256` (bit 8 = A, mask 0x100) is the press that reproduces the device.
- tg5040 pads are 10 GPIOs → bits 2,3,4,5,6,7,9,10,11,13. So UP = **bit 4** (probe bit 3 is dead) and
  START = **bit 13**, which has **no joypad bit** in `src/input.c` → START presses do nothing. Pad
  wiring: `tools/tg5040/gamebuino-classic_*/launch.sh` (`K_UP=26 K_A=25 ...`, `GPIOS=26,24,21,13,6,5,4,3,2,1`).
- Consequence: "no crash in 120 frames with UP held" is not evidence — UP was never delivered.

## 7. Device logs: what they prove (and what they are *not*)

`doc/device-logs/GBUC-blocks.txt` (785 lines) and `GBUC-blocks2.txt` (507 lines) are logs of **our
core running on tg5040**, not of a real Gamebuino — the `RST low -> reset` line is our own breadcrumb
(`src/log.c`, the plan §6.4 RST wiring). They show the same restart the host probe shows:

```
gbuc: frame 31: 266666 AVR cycles (budget 266666), PC=0xB76
gbuc: keys: B=00 C=00 D=10 -> PINB=D7 PINC=FB PIND=E7      <- tg5040 bit 4 held (= UP pad bit)
gbuc: lcd: RST low -> reset                                <- the core resets the CPU
gbuc: frame 32: 266666 AVR cycles (budget 266666), PC=0x550 <- setup()/Display::begin() again
gbuc: lcd: RST high -> out of reset
gbuc: lcd: Set VOP = 60 (contrast)                          <- log line 453 = "Set VOP = 60"
gbuc: frame 33: ... 986 lit, 6552 data bytes               <- the title redraw
```

Battery lines (`battery ADC raw=510 mV=1991 level=3/3 (max=5000)`) are the app's own ADC loop on the
deveice build, not our model (our model fixes the battery at max, plan §6.8).

**Consequence: there is no real-Gamebuino evidence on this host.** Every log here is our core, so the
logs prove "our engine resets on that input" — they cannot prove "real hardware restarts", and the
rule "real hardware is the tiebreaker" has no data behind it for this bug. State that plainly before
arguing from it.

## 7b. The golden engine does NOT restart (measured)

```
node tests/golden/golden_trace.js tests/games/blocks.hex 120 0x100    # block 8 = A = 256
```

```
frame 47: PC=16C8 SP=8D2 x=0 y=0 lit=1021 v16=0 v20=0
frame 52: PC=16   SP=8CC x=0 y=0 lit=1021 v16=1 v20=0
frame 59: PC=16D1 SP=8D2 x=0 y=0 lit=1021 v16=0 v20=0
landing PC histogram: 0x16D1=3 0x16C9=3 0x175C=2 0x20C5=2 0x16A9=2 0x1758=2 0x20C8=2 0x133D=1
```

Golden runs the same 120 frames with A pressed, keeps `SP = 0x8CC..0x8DC`, never reaches `PC = 0`;
our engine reaches `PC = 0` at frame 12. Golden takes **no interrupts at all** (the interrupt wiring
is commented out in `Index_files/MCU.js`), so the trigger is interrupt-path-bound and golden cannot
arbitrate it (plan §4: golden = behaviour reference, not authority for the interrupt path). Golden's
`lit = 1021` vs our 986 is its own known LCD-model difference, not this bug.

Both engines agree on one thing: blocks.hex runs off the end of its own image — golden's tail PC is
`0x3FFE`, and our stage-8 by-design halts are `PC=0x3FFE` (blocks/a2k/moumou). The image tail
`0x4618..0x463A` is 19 pairs of `0xFFFF` (erased flash).

## 8. Golden engine side (read-only, plan §4)

`tests/golden/golden_trace.js tests/games/blocks.hex 120 0x100` (block 8 = A = 256; golden's
`ButtonA` is bit 8 of the 16-bit `joypad` in `Index_files/Gamebuino.js:105`) prints the golden side's
`pc=` tail: golden's PC at frame end is `0x3FFE` for this title, same signature as our stage-8 halts.
Golden takes **no interrupts** (the interrupt wiring is commented out in `Index_files/MCU.js`), so it
cannot arbitrate an interrupt-path hypothesis; use it for per-frame LCD state only.

## 9. Next moves (PARKED — pick them up in `doc/simulation-flaws.md`)

1. Use the source: `blocks.hex` == a byte-identical rebuild of `~/Arduino/gb/BlocksBuino @ 436ae7e`
   (command in `doc/simulation-flaws.md` §0a). Build instrumented variants in `/tmp` (print `Y` at each
   epilogue entry, log `game_prevTime`/`millis`) and diff the engine's state against the source's
   intent; `avr-nm` on `/tmp/gb/out/BlocksBuino.ino.elf` names every address in §2.
2. Interrupt-path diff, since golden (no interrupts) survives: our engine takes Timer0-overflow 16/frame
   (`millis`) + Timer1-COMPA 16/frame (Sound). Count the ISR call depth: SP min over the run is 0x494
   (the fatal point) with the legit range ~0x8AA..0x8D4 — i.e. the fatal `SP` is ~1000 bytes below
   anything the app ever legitimately used. That is the app's ISR→draw call chain being entered with a
   frame already pointing at scratch `Y`.
3. Accept-or-chase is the user's call (§7b): the engine resets because the app's own frame bookkeeping
   lands `SP` in SRAM that is 0x00 on any faithful model (nothing ever writes `0x0494`), so the reset
   may be a faithful reproduction of a 2015 app bug, not an engine defect. Say so with the measurement.
4. START pad bit (tg5040 bit 13 has no consumer in `src/input.c`) — a pad wired to a bit no consumer
   reads presses invisibly (§6).
5. Do **not** weaken any gate: the stage-8 by-design `PC=0x3FFE` halts (blocks/a2k/moumou) are the
   only expected failures today.

## 10. Gotchas (measured, cost hours)

- `src/cpu.c`'s `out SPL/SPH` path calls `gbuc_sp_set` and **returns**; the generic io write lands in
  `ctx->io[]` only. Do not add an SRAM mirror there (`sp_min` lives in `struct gbuc_ctx`).
- **`avr-objdump -d` is word-addressed**: `--start-address=0x2200` is **byte** 0x4400. Convert
  `word*2`, or you compare two different windows and conclude registers are identical (2026-08-10).
- `SPL` is I/O 0x24 = **global addr 0x64** (`bus.h`'s 0x60..0x7F note) — disassembler text like
  "in r0, 0x64" near `__epilogue_restores__` is the SP, not a second timer.
- `sr==0x3ffe` in the probe means "the word at SP was erased flash", not a PC value.
- 0x412E and 0x2182 in blocks.hex are **erased flash** (0xFFFF = `ijmp`/`ret` into 0xFFFF), not code.
- `in r0, 0x64` = `in r0, SPL` is the `cli`/`out SPL`/`out SREG` sequence in `__epilogue_restores__`.
- 0x4170 = **`malloc + 96`** in the rebuild's symbol table (not `__fpcmp_parts_flt_cmp`); the
  `__epilogue_restores__+42` arithmetic in the 2026-08/11 notes mixed words and bytes — epilogue
  offsets count **words**, and "flash tail 0x4618" means **word** 0x4618 = byte 0x8C30 (past the image
  end 0x4E6E). See `doc/simulation-flaws.md` §0b.

## 11. Tests / gates (all current)

```
make -j8
tests/run-tests.sh
tests/probe_restart tests/games/blocks.hex 120 8=256 20=0
tests/probe_restart tests/games/blocks.hex 120 8=256 20=0 --ywatch=20 --dumpwild
```

`rc=0` = every game ran at full speed; `rc=1` = per-game halt lines + final tally. Today rc=1 with
**only** the three by-design `PC=0x3FFE` halts (blocks, a2k, moumou) + board_test's stage-8 copy of
the same. `tests/flow/flow.js` blocks 18/19/20 (UP=256, A=0x100, START=0x2000) in
`tests/hostview/run.js`. `tests/golden/golden_trace.js` prints golden's per-frame LCD hash + PC.
`tests/board_test.c` stage 10 checks the ADC model contract.

## 12. Files

- `src/board.c` — RST/CE/DC wiring, `pin_publish`, the `SPDR` hook, model attach order
- `src/lcd.c` / `src/lcd.h` — PCD8544 4-wire byte model, `gbuc_lcd_pin`, `bytes_data`
- `src/adc.c` / `src/adc.h` — plan §6.8 ADC model (new 2026-11-22)
- `src/ctx.c` / `src/ctx.h` — SP masks (`GBUC_SP_MASK` 0xFFF, `GBUC_SPH_MASK` 0x0F,
  `-DGBUC_SP_16BIT`), RAMEND data-space rule
- `src/cpu.c` — io/SPL-SPH path, `sp_mask`
- `src/diag.c` / `src/diag.h` — counters (`adc_conv`), RST breadcrumb, watch
- `tests/probe_restart.c` — `--deep`, `--watchpc`, `--stream`, `--ywatch`, `--dumpwild`
- `tests/board_test.c`, `tests/hostview/run.js`, `tests/flow/flow.js`, `tests/golden/golden_trace.js`
- `doc/device-logs/*.txt` — logs of **our core on tg5040** (only the first key press in a log matters)
- `doc/plan.md` — §2 pin map, §5 frame budget, §6.8 stubs, §6.9 input, §13 corpus/evidence
