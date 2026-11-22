# Simulation flaws — the open list (parked 2026-11-22, to be addressed later)

Why this file exists: the blocks.hex "press A → console restarts" investigation (`
`doc/handoff-blocks-a-press.md`) produced a **named** crash chain and a set of model gaps, and real
hardware evidence arrived that reclassified several of them. Rather than keep digging, the blocks
struggle is parked here: every item below is a measured defect with its repro command, the evidence
that convicts it, and what is still missing. Nothing here is a fix, and **no gate was weakened**.

## 0. The evidence base (new 2026-11-22, from the owner's real hardware)

Owner's DIY Gamebuino (ATmega328P, **battery sensor not wired** — no PCB space; **no serial
console**, so all observations are visual). Same binaries as the corpus:

| binary | md5 | real DIY hardware | Simbuino4Web (golden) | our engine (host, today) |
|---|---|---|---|---|
| `tests/games/blocks.hex` | `c6aa52ab479191dceff3d841831d65f8` | title screen → press A → **the Tetris board appears**; keys move and rotate pieces; **pieces never fall on their own**; **no restart** | plays the game correctly (pieces fall) | lands at `PC=0x0000` (the app's `setup()` reruns) at **frame 33 with no key pressed at all**; frame 12 when A is pressed at frame 8 |
| `tests/games/a2k.hex` | `b341a3e245fae4eb81f7e2024da1e98a` | **plays correctly** | n/a | ends at `PC=0x3FFE` (executing past its own image), 501 of 600 frames stalled |
| `tests/games/moumou.ino.hex` | `5754c87c2ab9aa0ef75c94f76ee1f890` | **plays correctly** | n/a | ends at `PC=0x3FFE`, 383 of 600 frames stalled |

Frame = 266 666 AVR cycles = 16.7 ms at 16 MHz, so frame 12/33 = 0.2 s / 0.55 s after the app starts.

Consequence for our gate vocabulary: the stage-8 `PC=0x3FFE` halts in `tests/run-tests.sh`
(blocks/a2k/moumou, "by design, the 0xFFFF tail word of a 4-word `jmp`") are **not by design** —
real hardware plays a2k and moumou. They are engine-side divergences (item F2). Changing what the
gate accepts stays the user's decision, so it is untouched.

Repro for every number in this file:

```
make -j8 && tests/run-tests.sh                                             # gates (rc=1 = 3 halts)
tests/probe_restart tests/games/blocks.hex 600                            # no presses -> PC=0x0000 frame 33
tests/probe_restart tests/games/blocks.hex 120 8=256 20=0                 # A at frame 8  -> PC=0x0000 frame 12
tests/probe_restart tests/games/blocks.hex 120 8=256 20=0 --watchpc=0x22B8,0x22D4,0x22E6,0x22EA --dumpwild
node tests/golden/golden_trace.js tests/games/blocks.hex 120 0x100        # golden: no reset, SP 0x8CC..0x8DC
```

## 0a. The binaries: md5, decoded size, host paths

Measured with `md5sum` and `avr-objcopy -I ihex -O binary` (read-only; corpus `.hex` are never
modified — plan.md §10.4). "decoded" = the flat flash image the core loads (word-addressed: word =
byte/2).

| file (repo) | md5 | decoded | top byte | byte-identical copies on this host |
|---|---|---|---|---|
| `tests/games/blocks.hex` | `c6aa52ab479191dceff3d841831d65f8` | 20 078 B (words `0x2737`) | `0x4E6D` | `~/Arduino/hex/BLOCKS.HEX` · `~/Arduino/Simbuino4Web-patched/hex/blocks.hex` · **the rebuild of `~/Arduino/gb/BlocksBuino @ 436ae7e`** |
| `tests/games/a2k.hex` | `b341a3e245fae4eb81f7e2024da1e98a` | 11 266 B (words `0x1601`) | `0x2BA5` | `~/Arduino/Simbuino4Web-patched/hex/a2k.hex` (the 2015 twin `~/Arduino/hex/A2K.HEX` = `~/Arduino/libraries/A2K.HEX`, md5 `267759f2…`) |
| `tests/games/braverats.ino.hex` | `e984eacd501bb037863d5f0381146aa4` | 17 270 B (words `0x21BB`) | `0x4356` | `~/Arduino/Simbuino4Web-patched/hex/braverats.ino.hex` |
| `tests/games/moumou.ino.hex` | `5754c87c2ab9aa0ef75c94f76ee1f890` | 17 960 B (words `0x2314`) | `0x4628` | `~/Arduino/Simbuino4Web-patched/hex/moumou.ino.hex` |
| `tests/games/sndfx.ino.hex` | `120116e6dad33fa5b32fa42b2c355085` | 6 872 B (words `0x0D6C`) | `0x1ACB` | `~/Arduino/Simbuino4Web-patched/hex/sndfx.ino.hex` |
| `LOADER.HEX` | `09cfd2fbb4c12dafe0f9fc3ef43c5b90` | 32 768 B | — | `~/Arduino/libraries/LOADER.HEX` == `~/Arduino/Gamebuino-master/hex/LOADER.HEX` |
| `SETTINGS.HEX` | `b89260bbb563e348511ee08af8e803f2` | — | — | `~/Arduino/libraries/SETTINGS.HEX` == `~/Arduino/Gamebuino-master/hex/SETTINGS.HEX` |

**blocks.hex provenance is closed (2026-11-22).** The app source is on this host and rebuilds the
corpus binary exactly:

```sh
mkdir -p /tmp/gb/src/BlocksBuino && cp ~/Arduino/gb/BlocksBuino/*.ino /tmp/gb/src/BlocksBuino/
arduino-cli compile --fqbn arduino:avr:uno --libraries "$HOME/Arduino/libraries" \
  --build-path /tmp/gb/build --output-dir /tmp/gb/out /tmp/gb/src/BlocksBuino
avr-objcopy -I ihex -O binary /tmp/gb/out/BlocksBuino.ino.hex /tmp/gb/new.bin
avr-objcopy -I ihex -O binary tests/games/blocks.hex /tmp/gb/corpus.bin
cmp /tmp/gb/new.bin /tmp/gb/corpus.bin     # 20 078 B each, cmp clean -> byte-for-byte identical
md5sum /tmp/gb/out/BlocksBuino.ino.hex     # c6aa52ab479191dceff3d841831d65f8 == tests/games/blocks.hex
```

The rebuild's `.hex` is md5-identical to the corpus file, so the toolchain (core 1.8.7,
`arduino:avr:uno`) reproduces the shipped binary exactly — not approximately.

Source: `~/Arduino/gb/BlocksBuino` git **`436ae7e`** "UPDATE (animation), clean code" (2014-09-11),
files `BlocksBuino.ino rotation.ino sounds.ino sprites.ino`. Toolchain: arduino-cli 1.4.1 + arduino
AVR core 1.8.7, `--fqbn arduino:avr:uno` (atmega328p / 16 MHz / arduino core / standard variant =
what `~/Arduino/hardware/gamebuino/boards.txt` declares) + `--libraries "$HOME/Arduino/libraries"`
(the corpus build root, plan.md §13). What this buys: **named symbols** for the corpus binary
(`avr-nm` on `/tmp/gb/out/BlocksBuino.ino.elf`) and instrumented variant builds in `/tmp`.
Not the corpus binary: `~/Arduino/gb/BlocksBuino/bin/BLOCKSBUINO.HEX` (md5
`035f2a07887178eb4dab0a5b0e0c4537`, 28 192 B decoded) — the owner's "newer version, graphics
different" build; its own `.elf` is `bin/blocksBuino.cpp.elf` (`.text 0x6D64`).

## 0b. Word vs byte, once and for all (this unit has burned hours)

The probe and the CPU speak **word addresses**; `avr-objdump` on a flat binary speaks **bytes**.
`word = byte / 2`. So the fatal `out SPH` is word `0x22EA` = byte `0x45D4`, and "`PC = 0x4618`
executes erased flash" means **word** `0x4618` = **byte** `0x8C30`, which is past the top of the image
(`blocks.hex` ends at byte `0x4E6D`) — the core fills the rest of the 32 768-word flash with `0xFFFF`.
Byte `0x4618..0x463A` is *real code* (`ret`s, `movw`s — the tail of the epilogue ladder), so never
read a probe word as a byte. Disassembly recipe:
`avr-objcopy -I ihex -O binary <hex> flash.bin && avr-objdump -b binary -m avr5 -D
--start-address=0x<(2*word)> --stop-address=0x<…> flash.bin`.

## 0c. Symbol map of the fatal addresses (blocks.hex, from the rebuild's .elf)

```
word 0x22B8 = byte 0x4570  __prologue_saves__        (avr-libc/libgcc, .text identical)
word 0x22D4 = byte 0x45A8  __epilogue_restores__
word 0x22E6 = byte 0x45CC  __epilogue_restores__+36  (the `adiw r28, r30` SP math)
word 0x22EA = byte 0x45D4  __epilogue_restores__+44  (the fatal `out SPH, r29`)
word 0x22EE = byte 0x45DC  __epilogue_restores__+52  (the `ret` that pops 0x0000 -> PC=0)
word 0x2066 = byte 0x40CC  _GLOBAL__sub_I_gb + 54    (the 360 000-instruction loop landing)
word 0x20B8 = byte 0x4170  malloc + 96               (where the wild `ret` lands: NOT a float compare)
word 0x1216 = byte 0x242C  __vector_16               (Timer0 overflow = Arduino millis ISR)
word 0x1259 = byte 0x24B2  __vector_16 + 134         (its `reti`)
byte 0x48B4                                        vfprintf  (the `ldi r26,0x0B; ldi r27,0x01` exit stub)
```

The `__fpcmp_parts_flt_cmp` / `__udivmodsi4` attributions in `doc/handoff-blocks-a-press.md` §2 came
from word/byte confusion and are **superseded by this table**; re-measure the 360 000-instruction loop
identity before reusing any of those names.


## F1. Phantom CPU reset in blocks.hex — engine-side, unfixed (the parked bug)

Real hardware runs the game (owner's DIY board, 2026-11-22). Our engine resets the CPU 0.2-0.55 s
after the app starts, with or without the press: with A pressed at frame 8 it lands at `PC=0x0000` at
frame 12; with **no key at all** it lands there at frame 33 (`tests/probe_restart
tests/games/blocks.hex 600`, `reset-area landings=1 (first at frame 33, PC=0x0000)`, `SP range
0x48C..0x8FF`). So the engine produces a crash that real hardware does not have.

The chain is fully named (`doc/handoff-blocks-a-press.md` §2, symbol names in §0c above): `adiw r28,
0x0E` (word `0x22E6`, `SP 0x0486->0x0494`) -> `jmp __epilogue_restores__` (word `0x22E8`) -> `out
SPH, r29` with `r29 = 0x94` (word `0x22EA`) -> `SP = 0x0494` -> `ret` (word `0x22EE`) pops `0x00 0x00`
-> `PC = 0` -> `setup()` + `Display::begin()` run again (the tg5040 log's `RST low -> reset` +
`Set VOP = 60` + title redraw).

`SP = 0x0494` is ~1000 bytes below the app's legit stack range (`0x8AA..0x8D4`). The `Y` that produces
it is the app's own frame bookkeeping: avr-libc's `__epilogue_restores__` restores the caller's `Y`
from the callee's frame (the saved `r28`/`r29` come back through `r26`/`r27`), and the `adiw r28, k`
that follows hands `Y` to `SP`. Because the corpus binary now rebuilds byte-for-byte from its source
(§0a), this chain is readable in C and instrumentable: `vfprintf`/`sprintf` frame bookkeeping is
involved (the exit stub at byte `0x48B4` is `vfprintf`), and an instrumented rebuild in `/tmp` can
print the exact `Y` at each epilogue entry.

Leads already killed, each by one measurement (`doc/handoff-blocks-a-press.md` §3): no phantom USART
Rx (blocks.hex has **no** USART Rx handler — vector word `0x24` = `jmp 0x536`, the default bad-ISR;
the 16/frame landing at word `0x20` is the Timer0-overflow row whose handler is `__vector_16`, byte
`0x242C` = Arduino's `millis` ISR, ending in `reti` at byte `0x24B2`); `r15`/`r31` irrelevant (the
epilogue frees the frame with `add r28,r30` + `adc r29,r1`); the ADC/battery lead is dead (`blocks`
never starts a conversion: `diag: adc w=8 r=8 conv=0`, and the battery code is compiled out of the
corpus builds — `ENABLE_BATTERY 0` in the corpus build root's `settings.c`); unwired-above-RAMEND (F5)
changes nothing; the 11-bit SP (F4) is worse.

What is still missing: the first state difference from real hardware. Golden (no interrupts at all)
plays 120 frames with A held, keeps `SP = 0x8CC..0x8DC`, never resets — so the trigger is
interrupt-path-bound and golden cannot arbitrate it (F8). Next move (handoff §9): walk outward from
the callee at word `0x22EA` and find the first epilogue that returns a wild `Y`, now with names
attached and an instrumented rebuild available.

## F2. `PC=0x3FFE` tails: a2k and moumou play on real hardware

Our engine ends at `PC=0x3FFE` in blocks/a2k/moumou and spends most of a 600-frame run stalled
(503/501/383 frames). Real hardware plays a2k and moumou. `0x3FFE` is the tail of a 4-word `jmp`
built from erased-flash words (`0xFFFF` = `ijmp` into `0xFFFF` = halt, `ret` → `PC=0`), i.e. our
engine executes **past the end of the loaded image** — the same phenomenon as F1's wild `SP`, one
step further. Candidate causes, unmeasured: the jump-target computation for a 4-word `jmp`
(`JMP k, 22 bits`, `src/cpu.c`), the RAMPZ/Z handling of `ijmp`/`jmp` in the tail region, and the
`spm`/`SPM`-free assumption. Ask: which instruction first computes a PC above the app's last real
word, and what was its input state.

Gate note: today's `tests/run-tests.sh` rc=1 **accepts** these three halts as expected. Given this
item, that acceptance is wrong on the facts; only the user can change what a gate accepts.

## F3. blocks.hex on real hardware: pieces never fall — explained by the app's own code

Owner's observation (DIY board, 2026-11-22): title → press A → the board appears, keys move and
rotate pieces, **the pieces never fall on their own**. Simbuino4Web plays the same binary with the
pieces falling.

With the source now in hand (§0a) the drop rule is readable, and it has a suppression condition:

```c
/* ~/Arduino/gb/BlocksBuino/BlocksBuino.ino (436ae7e) */
22:  int game_levels[GAME_LEVEL_MAX] = { 800, 750, 700, 650, 600, 500, 400, 300, 200 };
149: game_delai = game_levels[game_level - 1];              /* level 1 = 800 ms ... level 9 = 200 ms */
270: boolean action = false;
271-286: if (gb.buttons.repeat(BTN_RIGHT, 1)) { ... action = true; }
         if (gb.buttons.repeat(BTN_LEFT,  1)) { ... action = true; }
         if (gb.buttons.repeat(BTN_DOWN,  1)) { ... action = true; }
293: unsigned long game_currentTime = millis();
294: if (!action && (game_currentTime - game_prevTime) >= game_delai) { /* drop / lock / game over */ }
317:   game_prevTime = game_currentTime;                    /* only inside the drop branch */
```

So the auto-drop is skipped for **every frame in which a direction key reads as pressed**
(`gb.buttons.repeat(key, 1)` = the 40 ms repeat), and the timer is never re-armed while suppressed.
On a board whose input lines are unwired/floating (this DIY build has pins left unpopulated — the
battery pin among them), a direction line that reads as pressed suppresses the drop permanently,
which is exactly "keys move and rotate, pieces never fall". `millis()` itself must be running on the
DIY board: the library's `gb.update()` paces frames on the same counter, and the keys are read every
frame — so the old "the time source is stuck" theory is not needed.

DIY checks that decide it (visual only): (1) start at **level 9** (`game_delai` 200 ms) with **no key
held at all** and watch 3 s — the piece must drop every 0.2 s; (2) if it never drops with every key
released, a direction input line reads as pressed → wiring/pull-up check on LEFT/RIGHT/DOWN; (3) if it
drops at level 9 and not at level 1, nothing is broken — level 1 is 800 ms per row.

Engine-side note: our core cannot observe F3 at all while F1 is alive — F1 resets the app at frame 33
(0.55 s), *before* the first drop (800 ms at level 1), which is why our engine only ever shows the
"board just appeared" state. Golden plays it falling because golden never dies.

## F4. SP width: modelled 12-bit, datasheet says 11 bits

`src/ctx.h`: `GBUC_SP_MASK 0xFFF`, `GBUC_SPH_MASK 0x0F` (12-bit), with `-DGBUC_SP_16BIT` for the
16-bit variant. The ATmega328P SRAM is 2 KB (`0x0100..0x08FF`), so `SP` is 11 bits wide and `SPH`
keeps 3 bits. Measured (2026-11-22, blocks press run): the 11-bit mask (`0x7FF`/`0x07`) does **not**
fix F1 and makes it worse — `SP` range `0x075..0x496`, i.e. into the register file/IO space, same
single reset landing at frame 12. The 12-bit default stays, but the width is a known deviation from
the datasheet, kept because it measures better. Recorded so nobody re-derives it as a bug.

## F5. Data space above RAMEND (fixed 2026-11-22, deviation noted)

`src/ctx.c`: the ATmega328P decodes SRAM at `0x0100..0x08FF` and nothing above it, so
`0x0900..0xFFFF` now reads `0x00` and writes nowhere. The core used to *wrap* (`0x100 + ((addr-0x100)
& 0x7FF)`), which fed games their own `.data` back; the mirror is kept behind `-DGBUC_SRAM_WRAP=1`.
Simbuino4Web returns `undefined` for such addresses (sparse JS array) — a divergence from both of our
models. Measured: gates unchanged, and blocks' F1 chain byte-for-byte identical (the 0x416x window was
already 0x00 with the wrap on).

## F6. Input: two encodings, one pad bit with no consumer

Probe masks are joypad bit ids (B=0 A=8 UP=4 DOWN=5 LEFT=6 RIGHT=7 X=9, plan §6.9); tg5040 pads are
10 GPIOs → bits 2,3,4,5,6,7,9,10,11,13. **START (pad bit 13) has no joypad bit in `src/input.c`**, so
a START press is invisible to every consumer — unverifiable, and "no crash with START held" proves
nothing. UP = pad bit 4 (probe bit 3 is dead). Fix = map START to something a consumer reads, with a
device-visible effect, or document it as unsupported.

## F7. ADC: modelled with fixed codes, unexercised by the corpus

`src/adc.c` (plan §6.8, 2026-11-22): a conversion start with `ADEN` on completes immediately
(`ADSC` self-clears, `ADIF` set, dispatcher woken, `ADIE` gates the vector); channel 6 answers
`0x308` (battery = "max", the user's standing rule and Simbuino `ADC.js`'s value), channel 7 answers
`0` (ambient), `ADLAR` splits `ADCH`/`ADCL`, `ADEN` off starts nothing. Measured: **no corpus title
starts a conversion** (`blocks` `adc w=8 r=8 conv=0`; `braverats` `w=4 r=5 conv=0`; `sndfx`
`w=4 r=4 conv=0`) — the writes are Arduino's `ADEN`/`ADPS` startup writes. So the model is a
no-op for the corpus, and the "battery = max" choice is untested against hardware. Note the owner's
DIY board has the **battery pin unwired** (floating), which is what a real device's channel 6 would
read — the fixed `0x308` is a deliberate model choice, not a hardware match.

## F8. Golden engine: no interrupts, and a different LCD fill

Simbuino4Web (`Index_files/MCU.js`, interrupt wiring commented out) takes **no interrupts at all**, so
it cannot arbitrate anything on the interrupt path (F1, F2). Its per-frame picture also differs: for
blocks its `lit = 1021` vs our `986` (its own panel model). Golden is a behaviour reference
(plan §4), not an authority for these two items.

## F9. Unmodelled / simplified (the standing short list)

USART (`RXC`/`TXC` never raised; only `diag.c` counts `UDR0` writes) · SD card (stub) · EEPROM
timing (`EEWE`/`EEMWE` accepted, no write delay; plan §6.6) · backlight (writes ignored) · I2C ·
`SLEEP`/`WDR` treated as NOP (no power management) · `spm` decoded with minimal behaviour · no
watchdog · interrupt latency fixed at 7/8 cycles · `out SPL`/`out SPH` non-atomicity per datasheet
(the pair is applied per byte, which F1's chain depends on) · SRAM below `0x0100` is the register
file (measured as a consequence of F4: the 11-bit experiment put `SP = 0x075` there).

## Rules for whoever picks these up

- Measure before designing: name the exact instruction (PC + opcode + register state). Start from
  `tests/probe_restart tests/games/blocks.hex 120 8=256 20=0 --dumpwild --deep=0x22EA`.
- Real hardware is the tiebreaker, and we now have real-hardware answers (F1, F2, F3) — record new
  observations in `doc/device-logs/` with the binary's md5 and the visual sequence; without a serial
  console, the observable is *which screen appears and when*.
- Compare engines **per frame, never per instruction** (golden advances 4 cycles per instruction;
  our frame is ~2× its instruction count) — `tests/golden/golden_trace.js` prints the same line on
  both sides.
- Gates stay as they are until the user changes them (F2's acceptance is under review).
- Dev tools are not the library: probes attach bus hooks and detach them; new probe APIs stay
  `probe_*` in the probe binary.
