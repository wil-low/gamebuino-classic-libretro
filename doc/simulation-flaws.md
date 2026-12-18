# Simulation flaws — the open list (parked 2026-11-22, to be addressed later)

Why this file exists: the blocks.hex "press A → console restarts" investigation (journal entries
2026-11-22 in `doc/journal/2026-11.md`, kit in §F1a below) produced a **named** crash chain and a
set of model gaps, and real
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
node tests/golden/golden_trace.js tests/games/blocks.hex 30 42 120 2>/dev/null | head -1
                                                                            # golden: the APP decoded (10039 words) — see §F10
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

The `__fpcmp_parts_flt_cmp` / `__udivmodsi4` attributions in the 2026-08/11 notes (the removed
`doc/handoff-blocks-a-press.md`, folded into §F1a) came
from word/byte confusion and are **superseded by this table**; re-measure the 360 000-instruction loop
identity before reusing any of those names.


## F1. Phantom CPU reset in blocks.hex — engine-side, unfixed (the parked bug)

Real hardware runs the game (owner's DIY board, 2026-11-22). Our engine resets the CPU 0.2-0.55 s
after the app starts, with or without the press: with A pressed at frame 8 it lands at `PC=0x0000` at
frame 12; with **no key at all** it lands there at frame 33 (`tests/probe_restart
tests/games/blocks.hex 600`, `reset-area landings=1 (first at frame 33, PC=0x0000)`, `SP range
0x48C..0x8FF`). So the engine produces a crash that real hardware does not have.

The chain is fully named (§2 table in §F1a, symbol names in §0c above): `adiw r28,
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

Leads already killed, each by one measurement (§F1a item 3): no phantom USART
Rx (blocks.hex has **no** USART Rx handler — vector word `0x24` = `jmp 0x536`, the default bad-ISR;
the 16/frame landing at word `0x20` is the Timer0-overflow row whose handler is `__vector_16`, byte
`0x242C` = Arduino's `millis` ISR, ending in `reti` at byte `0x24B2`); `r15`/`r31` irrelevant (the
epilogue frees the frame with `add r28,r30` + `adc r29,r1`); the ADC/battery lead is dead (`blocks`
never starts a conversion: `diag: adc w=8 r=8 conv=0`, and the battery code is compiled out of the
corpus builds — `ENABLE_BATTERY 0` in the corpus build root's `settings.c`); unwired-above-RAMEND (F5)
changes nothing; the 11-bit SP (F4) is worse.

What is still missing: the first state difference from real hardware. Golden (no interrupts at all)
plays 120 frames with A held, keeps `SP = 0x8CC..0x8DC`, never resets — so the trigger is
interrupt-path-bound and golden cannot arbitrate it (F8). Next move (§F1a item 9): walk outward from
the callee at word `0x22EA` and find the first epilogue that returns a wild `Y`, now with names
attached and an instrumented rebuild available.

## F1a. The blocks investigation kit

Folded 2026-11-23 from `doc/handoff-blocks-a-press.md`, which was removed the same day (its
history is in `doc/journal/2026-11.md`). Everything below is measured on the current build; re-run
the probe before trusting any number. Origin: the tg5040 device log of 2026-08-06 (blocks.hex,
gbuc 0.2.0 + LOADER + SETTINGS): menu → Gamebuino Classic → blocks → title → gameplay → **press A →
console restarts** (battery icon, "TIME GET READY", the blocks title again). The 2026-08-10 chain
(`SP = 0x0400` → the `.data` wrap → `0xC22 ret`) is **refuted**: the host probe reaches the reset in
120 frames with no wrap, and the fatal `ret` pops from `SP = 0x0494`, inside SRAM.

**1. The chain, four instructions, all inside libgcc's `__epilogue_restores__`**
(blocks.hex word `0x22D4` = byte `0x45A8`), from an exit stub that freed a big frame:

```
tests/probe_restart tests/games/blocks.hex 120 8=256 20=0
reset-area landings=1 (first at frame 12, PC=0x0000)   SP range 0x494..0x8FF   (RAMEND = 0x8FF)
```

| word | byte | instruction | effect |
|---|---|---|---|
| `0x22E6` | `0x45CC` | `adiw r28, 0x0E` | `SP 0x0486 → 0x0494` |
| `0x22E8` | `0x45D0` | `jmp 0x22D4` | into `__epilogue_restores__` |
| `0x22EA` | `0x45D4` | `out SPH, r29` (`r29 = 0x94`) | **`SP = 0x0494`** |
| `0x22EE` | `0x45DC` | `ret` | pops `0x00 0x00` → **`PC = 0`** → `setup()` reruns |

With `SP = 0x0892` the same `ret` 13 instructions earlier lands at byte `0x4170` = **`malloc + 96`**
(the rebuild's symbol table; the older note called it `__fpcmp_parts_flt_cmp`). From there ~360 000
instructions of `sbiw r30,1` + `breq` (31 passes, each a landing at word `0x2066` = byte `0x40CC`)
before the epilogue tail, then **word** `0x4618` = **byte** `0x8C30`, past the image end (byte
`0x4E6D`): the core fills the rest of the 32 768-word flash with `0xFFFF`, and `0xFFFF` = `ijmp`
into erased flash (halt) / `ret` to `0x0000` (reset) — which is why a 4-word erased `jmp` terminates
at `PC = 0x3FFE` (F2). Byte `0x4618..0x463A` is **real code** (`ret`/`movw`, the epilogue ladder), so
never read a probe word as a byte. The chain is deterministic: the 13-instruction gap `0x22EE →
0x22E6` repeats identically in frames 4, 7, 9 and 12; only the last one pops zeros.

**2. Why `Y` decides it.** `__prologue_saves__` (word `0x22B8` = byte `0x4570`) pushes
`r2..r17, r28, r29`, sets `Y = SP − X` (`X` = frame size), allocates by writing `SPL`/`SPH`, then
`ijmp` to the skip table at `0x4592 + 2k`. `__epilogue_restores__` restores `r2..r17` from
`Y+18..Y+3`, `r26` from `Y+2`, `r27` from `Y+1`, then `movw r28, r26` — the *caller's* `Y` returns as
the callee's `(r17, r28)`, and the following `adiw r28, k` sets `SP = Y + k`. Measured healthy side:
`SP = 0x0892`, restore area `Y+1..Y+18 = 0x881..0x892` (one byte above the 18 bytes the prologue
pushed at `SP = 0x89A..0x8AB`), `r26 = M[0x891] = 0x94`, `r27 = M[0x892] = 0x82` → `Y = 0x9482` →
`SP = 0x0494`. The bytes that feed it are the app's own; no engine write touches that area then. Exit
stubs that free a big frame (`ldi r26,0x0B; ldi r27,0x01; adiw r28,0x0E; jmp
__epilogue_restores__+32`, byte `0x48B4`) are the fatal shape: they hand `Y` straight to `SP`.

**3. Leads A/B/C, each killed by one measurement.** (A) phantom USART Rx: `grep -n
"RXC\|USART\|GBUC_IRQ_UDR" src/*.c` shows no model raises a USART flag; blocks.hex has **no** USART
Rx handler (vector word `0x24` = `jmp 0x536`, the default bad-ISR); the 16-per-frame landing at word
`0x20` (4 096-cycle period) is the **Timer0 overflow** row (`GBUC_IRQ_OVF0`) whose handler at byte
`0x242C` is Arduino's `millis()` ISR (32-bit counter at SRAM `0x0287..0x028B`, `cpi r24,0x7D`, `reti`
at `0x24B2`) — it never reaches the trampoline. (B) `r15 = 0xFF` feeding `adiw r28, r31`: the
epilogue frees the frame with `add r28, r30` + `adc r29, r1` (word `0x22D6`, byte `0x45AC`) and the
exit stubs use literal `k` (0x0E, 0x0C, 0x07, 0x03, 0x02). (C) battery/ADC → `randomSeed`: blocks
performs 8 `ADCSRA` writes + 8 reads in 120 frames, **none with `ADSC`** (`diag: adc w=8 r=8 conv=0`),
the battery code is compiled out of the corpus builds (`ENABLE_BATTERY 0`), and the RNG seed reads the
cached `battery.voltage`. Also measured: the 11-bit `SP` (`GBUC_SP_MASK 0x7FF`, `GBUC_SPH_MASK 0x07`)
does **not** fix it and is worse (`SP 0x075..0x496`, into the register file) — the 12-bit default
stays (F4).

**4. Wild `Y` is routine app behaviour, not an engine event.**
`tests/probe_restart tests/games/blocks.hex 120 8=256 20=0 --ywatch=20` → 2432 `Y > RAMEND`
transitions in 120 frames: frame 0 = 45, 1 = 31, 2 = 41, 3 = 20, 4 = 19, 7 = 30, 12 = 19. The title
lives with a wild `Y` from frame 0; the fatal one is the one an exit stub turns into `SP`. The
finding is *which* `Y` reaches `SP` and why the words popped there are `0x0000`.
`--dumpwild` sample (16 words around a reset-area landing):

```
  sp=0x890  Y=0x9482  r26=0x94 r27=0x82 r28=0x89 r29=0x08
  0x416e: 60 2f 0f b6 0f b6 0f b6 0f b6 0f b6 3f d9 | 00 00 00 00   <- the ret popped 0x0000
  0x415e: 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00
```

The same window was already zeros with `-DGBUC_SRAM_WRAP=1` (`0x415e: 80 00 00 00 20 91 9f ef …`),
so the old mirror masked nothing and removing it (F5) leaves the chain byte-for-byte identical.

**5. Probe menu** (probe-only, `make tests/probe_restart`; never an engine API):

```
tests/probe_restart <hex> <frames> [bit=mask ...] [--deep=ADDR] [--watchpc=w1,w2,...] \
                                              [--stream=from,to] [--ywatch=N] [--dumpwild]
```

`bit=mask` are **joypad bit ids**; `--deep=0x22EA` decodes the landing PC at every execution of that
**word**; `--stream` prints (word, byte, opcode, SP, the word at SP, `pc=SP` overlap) with `... (n
same)` collapsing; `--ywatch=N` prints every N-th `Y > RAMEND` transition; `--watchpc` counts
prologue/epilogue/`adiw`/`out SPH` (each exactly 1 in the 120-frame press run, all at frame 12);
the tail lines that matter are `reset-area landings`, the `SP range` line, `diag: … conv=`, `illegal=`.
Host disassembly (plain `objcopy` has no `-I ihex`): `avr-objcopy -I ihex -O binary
tests/games/blocks.hex /tmp/gb/b.bin` then `avr-objdump -b binary -m avr5 -D
--start-address=0x… --stop-address=0x… /tmp/gb/b.bin`; vector words 0x00–0x32 say which ISR a reset
lands in (0x16 = Timer1 COMPA, 0x20 = Timer0 OVF, 0x24 = USART Rx, 0x2A = ADC).

**6. Key encodings — two systems (this trap has fired twice).** Probe masks are joypad bit ids
(B=0 A=8 UP=4 DOWN=5 LEFT=6 RIGHT=7 X=9), so `8=256` is the A press that reproduces the device.
tg5040 pads are 10 GPIOs → bits 2,3,4,5,6,7,9,10,11,13: UP = **bit 4** (probe bit 3 is dead), START =
**bit 13**, which has **no joypad bit** in `src/input.c` → a START press does nothing (F6). Pad wiring:
`tools/tg5040/gamebuino-classic_*/launch.sh` (`K_UP=26 K_A=25 …`, `GPIOS=26,24,21,13,6,5,4,3,2,1`).
Consequence: "no crash in 120 frames with UP held" is not evidence — UP was never delivered.

**7. Device logs prove our engine resets; they cannot prove hardware restarts.**
`doc/device-logs/GBUC-blocks.txt.xz` (785 lines) and `GBUC-blocks2.txt.xz` (507) are logs of **our
core on tg5040**; `RST low -> reset` is our own breadcrumb (`src/log.c`, the §6.4 RST wiring):

```
gbuc: frame 31: 266666 AVR cycles (budget 266666), PC=0xB76
gbuc: keys: B=00 C=00 D=10 -> PINB=D7 PINC=FB PIND=E7      <- tg5040 bit 4 held (= UP pad bit)
gbuc: lcd: RST low -> reset                                <- the core resets the CPU
gbuc: frame 32: 266666 AVR cycles (budget 266666), PC=0x550 <- setup()/Display::begin() again
gbuc: lcd: Set VOP = 60 (contrast)                          <- title redraw follows
```

Battery lines (`battery ADC raw=510 mV=1991 level=3/3 (max=5000)`) are the **app's own** ADC loop on
the device build, not our model (ours fixes the battery at max, §6.8). So: there is no
real-Gamebuino evidence on this host, and "real hardware is the tiebreaker" has no data behind it
for this bug — say that plainly before arguing from it.

**8. The golden engine does not restart.**
`node tests/golden/golden_trace.js tests/games/blocks.hex 120 0x100` (block 8 = A = 256; golden's
`ButtonA` is bit 8 of the 16-bit `joypad`, `Index_files/Gamebuino.js:105`):

```
frame 47: PC=16C8 SP=8D2 x=0 y=0 lit=1021 v16=0 v20=0
frame 52: PC=16   SP=8CC x=0 y=0 lit=1021 v16=1 v20=0
frame 59: PC=16D1 SP=8D2 x=0 y=0 lit=1021 v16=0 v20=0
landing PC histogram: 0x16D1=3 0x16C9=3 0x175C=2 0x20C5=2 0x16A9=2 0x1758=2 0x20C8=2 0x133D=1
```

Golden keeps `SP = 0x8CC..0x8DC` and never reaches `PC = 0`; we reach it at frame 12. Golden takes
**no interrupts at all** (wiring commented out in `Index_files/MCU.js`), so the trigger is
interrupt-path-bound and golden cannot arbitrate it (F8). Golden's `lit = 1021` vs our 986 is its own
LCD-model difference. Both engines run off the end of the image: golden's tail PC is `0x3FFE`, and
the image tail `0x4618..0x463A` is 19 pairs of `0xFFFF`.

> **Re-dated 2026-11-25 (plan2-port P3 unit 3): every number in this item is a BOOTLOADER run, see
> §F10.** The harness passed the file as one string where `HexDecoder.Decode` walks LINES, so the app
> never entered flash; `lit = 1021` is the bootloader's logo, not blocks' picture, and the tail PC is
> the bootloader's. With the app decoded the same command shape gives, per title, a distinct decode
> census (`blocks.hex lines=1258 ok=true 0x0000..0x4E6D (10039 flash words)`) and `lit = 986` on
> frames 1-11 — **identical to our 986** — plus a Timer1 landing (`v16=1`, PC=0x16 at frame 114). So
> "no interrupts" and "its own LCD model" are both re-opened: the re-audit of F1's golden side is
> open work, not settled here.
> `node tests/golden/golden_trace.js tests/games/blocks.hex 30 42 120`

**9. Next moves.** (i) Use the source: blocks.hex is a byte-identical rebuild of
`~/Arduino/gb/BlocksBuino @ 436ae7e` (§0a) — build instrumented variants in `/tmp` (print `Y` at each
epilogue entry, log `game_prevTime`/`millis`) and diff engine state against the source's intent;
`avr-nm` on `/tmp/gb/out/BlocksBuino.ino.elf` names every address in item 1. (ii) Interrupt-path diff, since golden (no interrupts) survives: we take Timer0-overflow 16/frame
(`millis`) + Timer1-COMPA 16/frame (Sound); count the ISR call depth — the fatal `SP = 0x494` is
~1000 bytes below the legit range `0x8AA..0x8D4`, i.e. the ISR→draw chain is entered with a frame
already pointing at a scratch `Y`. (iii) Accept-or-chase is the **user's** call: the app's own frame
bookkeeping lands `SP` in SRAM that is 0x00 on any faithful model (nothing ever writes to `0x0494`),
so the reset may be a faithful reproduction of a 2015 app bug rather than an engine defect — say so
with the measurement. (iv) START pad bit (F6). (v) **Do not weaken any gate**: the `PC=0x3FFE` halts
are the only expected failures today, and their acceptance is the user's to change (F2).

**10. Gotchas that cost hours.** `avr-objdump -d` is **word-addressed**: `--start-address=0x2200` is
**byte** 0x4400 — convert `word*2` or you compare two different windows. `SPL` is I/O 0x24 = global
addr **0x64** (`bus.h`'s 0x60..0x7F note), so "`in r0, 0x64`" near `__epilogue_restores__` is the
stack pointer, not a second timer (it is the `cli`/`out SPL`/`out SREG` sequence). `sr==0x3ffe` in the
probe means "the word at SP was erased flash", not a PC. `0x412E` and `0x2182` in blocks.hex are
erased flash, not code. `0x4170 = malloc + 96`. Epilogue offsets count **words**; "flash tail 0x4618"
is byte 0x8C30. In `src/cpu.c` the `out SPL/SPH` path calls `gbuc_sp_set` and **returns** — do not add
an SRAM mirror on the generic io write path (`sp_min` lives in `struct gbuc_ctx`). **New 2026-11-24
(P0.6):** the panel census (lit pixels, data/command bytes, command groups, CE/RST/D-C edges, the
new `ce_high`/`rst_low`/`ignored`/`sety_oob`) is read from `struct gbuc_lcd` through `tests/probe_*`
tools that call `gbuc_lcd_attach()` after `gbuc_load_ihex()` — the board attaches the panel *before*
`gbuc_reset()`, which zeroes the census, so a probe that wants real census numbers registers the
panel itself; `tests/probe_restart`'s `panel census:` line is the census and its `lcd pins:` line is
the PC0/PC1/PC2 edge count from the board's own panel subscriber. `tests/probe_lcdpins` (the 2026-11-21
dev probe, host-only, a Makefile target outside `all`) is the tool that answers "does this title drive
PC0/PC1/PC2 at all?", which a census-only claim cannot settle: it prints every PORTC/DDRC/PORTB/DDRB
write with the PC and the line states, plus a PC histogram per event kind. `stderr` is line-buffered and
`stdout` is **not** (AGENTS): a tool that traces to `stderr` and summarises on `stdout` must flush
`stderr` first, or the log order lies.

**11. Repro block for this item.**

```
make -j8 && tests/run-tests.sh
# rc=0 = every game ran at full speed; rc=1 = per-game halt lines + the tally. Today rc=1 with ONLY
# the three by-design PC=0x3FFE halts (blocks/a2k/moumou) + board_test stage 8's copy of the same.
tests/probe_restart tests/games/blocks.hex 120 8=256 20=0
tests/probe_restart tests/games/blocks.hex 120 8=256 20=0 --ywatch=20 --dumpwild
node tests/golden/golden_trace.js tests/games/blocks.hex 120 0x100
```

## F2. `PC=0x3FFE` tails: a2k and moumou play on real hardware

> **Device note (`doc/device-logs/GBUC-2026-11-23-moumou.txt.xz`, P2 build, 249 frames):
> `moumou.ino.hex` runs correctly on TrimUI/tg5040, with reduced performance — `stalls=0 halted=0`
> on all 8 `perf:` lines, 6.00 / 5.81 / 5.68 M AVR cycles/s = 37 / 36 / 35 % of 16 MHz at frames
> 120 / 180 / 240, panel moving (lit 319 → 603, 41 328 data bytes, 98 page frames sent,
> `0 ignored (in reset)`, `0 with CE high`).** The tail is a shape of *our* engine, not a property of
> the game: hardware always played it, and since plan2-port P2 unit 1 (the EEPROM model + its EERDY
> vector row) the host run plays moumou 600 frames with **no halt** (159 999 869 cycles, PC 0x0016)
> — so host and device now agree on moumou. Host cross-check at the same length
> (`tests/probe_restart tests/games/moumou.ino.hex 248`, no keys): `data=41832 frames=99 lit=319`
> against the device's `41328 / 98 / 603` — one page refresh (504 B) apart, and the `lit` gap is the
> device's first key press at **frame 36 (C, PIND 0xF7 → 0xE7)** that the host run did not have.
> The performance half belongs to plan.md §9 **R1/R4**, not to this row, and the remedy (the §6.10
> four-option speed menu + turbo, plan2-port §7) is not built: at 35–37 % a 60 s wall run is ~22 s of
> gameplay, so the owner cannot finish moumou in it. blocks and a2k keep their host tails (503/501)
> and hardware plays a2k, so this row and its acceptance question stay open — and the device evidence
> that would pin them (a blocks run, logging on, ~60 s) is **parked**: see `doc/device_runs.md`.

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

Measured 2026-11-24 (plan2-port P0.5 census, `make tests/board_test BUILDDIR=build/census
EXTRA_CFLAGS=-DGBUC_EXEC_CENSUS=1` + `tests/board_test`): the tail is the **only** word on the
corpus that reaches the illegal path — `word exec=1 illegal=1` on blocks/a2k/moumou and `0/0` on
braverats/sndfx, while `sleep/spm/xch` execute **zero** times, so no legality knob changes this
shape. In the `-DGBUC_LEGALITY_GOLDEN=1` build the same three halts carry tag `golden-throw`
(upstream's map has no handler for `0xFFFF` either), stalls unchanged 503/501/383.

Re-dated 2026-11-24 (plan2-port P0.7, `make -j8 BUILDDIR=build/census0 EXTRA_CFLAGS=-DGBUC_EXEC_CENSUS=1
tests/board_test tests/probe_restart` + `tests/board_test`): the interrupt census names **one
state difference that decides moumou's tail**. Our 20-row table fires the EEPROM-ready vector
(word 0x2C) on `EECR.EERE` — the write-enable bit — because that row uses `EERE` as both flag and
enable; the chip's enable is `EERIE` (EECR bit 3) and EERDY has no readable flag bit. Census on the
600-frame key-sequence run: `gated = 1` on blocks and moumou (one ready source with nothing in
upstream's queue), 0 on a2k/braverats/sndfx; the corpus's other vectors are only `oca1`
(word 0x16) and `ovf0` (word 0x20). Suppress that single vector — `make -j8 BUILDDIR=build/q1
EXTRA_CFLAGS=-DGBUC_IRQ_QUEUE=1 tests/board_test` — and moumou runs 600 frames with **no halt**
(panel bytes 34 776, `tests/board_test` stage 8 goes from 3 failures to 2), while blocks/a2k keep
their tails (503/501). So on moumou the tail is downstream of a vector the hardware rule should not
have taken: the row's flag/enable pairing is the thing to fix, with the EEPROM model
(plan2-port §4 P2), and the acceptance question (three halts vs two) is unchanged and stays the
user's call.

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

**Measured 2026-11-24 (plan2-port P0.4, decision D4): the "reads as pressed" level is reproducible
now, in the engine, as a knob.** A floating line reading 0 is not a state our default model has:
plan.md §6.3 reads every released input as high. Upstream's does have it — `ClearRAM()` zeroes the
register file, `Buttons.Reset()` (Buttons.cs:33-42) lifts only the seven key bits, and a PORT write
mirrors only the output bits (`AtmelRegisters.cs:36-44`), so a released board reads
`PINB 0x03 / PINC 0x08 / PIND 0xD4` and every other input bit is 0. `-DGBUC_PIN_IDLE_LOW=1` reproduces
that level; swept case by case against upstream's own formulas in `tests/board_test` stage 12
(131 072 DDR×PORT×key cases per port, idle-input divergence 0xFC/0xF7/0x2B at the default knob,
**0x00** at knob 1). What the corpus reads: diag's new `pin` census shows every title reading PINB in
frame 0 with DDR=0 (`first=B@f0 FF ddr=00 pc=0x4C5` on blocks; `obs=FF/FF/FF` default vs
`07/0B/F4` at knob 1), and 600 frames move on braverats only (159 999 866/PC 0x0A5A → 159 999 871/
PC 0x0A38). So F3 stays a hardware diagnosis (the DIY board's unpopulated pins), and the knob is the
tool that can now ask the engine the question F3 asks: with a direction line reading 0, does the
piece fall?

## F4. SP width: modelled 12-bit, datasheet says 11 bits

`src/ctx.h`: `GBUC_SP_MASK 0xFFF`, `GBUC_SPH_MASK 0x0F` (12-bit), with `-DGBUC_SP_16BIT` for the
16-bit variant. The ATmega328P SRAM is 2 KB (`0x0100..0x08FF`), so `SP` is 11 bits wide and `SPH`
keeps 3 bits. Measured (2026-11-22, blocks press run): the 11-bit mask (`0x7FF`/`0x07`) does **not**
fix F1 and makes it worse — `SP` range `0x075..0x496`, i.e. into the register file/IO space, same
single reset landing at frame 12. The 12-bit default stays, but the width is a known deviation from
the datasheet, kept because it measures better. Recorded so nobody re-derives it as a bug.

**Measured 2026-11-24 (plan2-port P0.3): the 11-bit width is a build knob now (`GBUC_SP_11BIT`), and
the datasheet sentence behind it contradicts itself.** Read from
`vendor/simbuino/reference/ATMega328p_data_sheet.pdf`: §6.5 "Initial Stack Pointer value equals the
last address of the internal SRAM" + §7.3 fig. 7-3 (328P SRAM top `0x08FF`) require bit 11, while
the Register Summary "Memory Map" row `0x3E (0x5E) SPH – – – – – (SP10)5. SP9 SP8` carries note 5
"Only valid for ATmega88PA/168PA", i.e. 11 bits for the 328P, and §6.5.1's own table prints
SP15..SP8 all R/W with initial value RAMEND ("the number of bits actually used is implementation
dependent"). So 12 bits is the only width that can hold this part's reset value. Re-measured with
the knob, `tests/probe_restart tests/games/blocks.hex 120 8=256 20=0 --ywatch=20 --dumpwild`:
11-bit → `SP range 0x075 .. 0x496`, `landings=1 (first at frame 12, PC=0x0000)`, `usart tx=2676`
(12-bit: `0x494..0x8FF`, `usart tx=0`) — the reset SP truncates to 0x0FF (the extended I/O window),
the stack runs through the register file/I/O space and the app starts printing the console: same
landing, strictly worse. The golden-parity `-DGBUC_SP_16BIT` run keeps `SP 0x896..0x8FF` (no
truncation at all) and lands at PC 0 the same way, so **F1 is not produced by the SP mask**. Pinned
by `tests/cpu_test` stage 5 on every knob value.

## F5. Data space above RAMEND (fixed 2026-11-22, deviation noted)

`src/ctx.c`: the ATmega328P decodes SRAM at `0x0100..0x08FF` and nothing above it, so
`0x0900..0xFFFF` now reads `0x00` and writes nowhere. The core used to *wrap* (`0x100 + ((addr-0x100)
& 0x7FF)`), which fed games their own `.data` back; the mirror is kept behind `-DGBUC_SRAM_WRAP=1`.
Simbuino4Web returns `undefined` for such addresses (sparse JS array) — a divergence from both of our
models. Measured: gates unchanged, and blocks' F1 chain byte-for-byte identical (the 0x416x window was
already 0x00 with the wrap on).

**Measured 2026-11-24 (plan2-port P0.3, the A/B on the current build):** `-DGBUC_SRAM_WRAP=1` changes
nothing on any title — `tests/board_test` stage 5, 600 frames: blocks 159 999 934 / PC 0x152C, a2k
159 999 854 / 0x095A, braverats 159 999 866 / 0x0A5A, moumou 159 999 808 / 0x222E, sndfx
159 999 833 / 0x09B7, i.e. the plan2 §0 baseline exactly, and the blocks probe run is byte-identical
too (`landings=1` frame 12, `Y-out-of-SRAM transitions: 2432`). The unwired window is therefore kept
as the model and the mirror stays a measuring knob; `tests/cpu_test` stage 5 asserts both sides
(above RAMEND: write lost/read 0x00 vs the 0x0100 mirror feeding the guest its own `.data`).

## F6. Input: two encodings, one pad bit with no consumer

Probe masks are joypad bit ids (B=0 A=8 UP=4 DOWN=5 LEFT=6 RIGHT=7 X=9, plan §6.9); tg5040 pads are
10 GPIOs → bits 2,3,4,5,6,7,9,10,11,13. **START (pad bit 13) has no joypad bit in `src/input.c`**, so
a START press is invisible to every consumer — unverifiable, and "no crash with START held" proves
nothing. UP = pad bit 4 (probe bit 3 is dead). Fix = map START to something a consumer reads, with a
device-visible effect, or document it as unsupported.

**Device evidence 2026-11-30 — my first reading of it was wrong, and here is the correction.** In
`GBUC-2026-11-26-101stars-notitle-new-emu2.txt` (the 11:56 build, MASK-only read) the owner pressed **A twice** and the log
prints `keys: B=00 C=00 D=10 -> PINB=DF PINC=FB PIND=E7` **6×** — the press reached the keypad model and the app's `PIND`
read. The same line appears **9×** in `…-new-emu3.txt` (the 11:03 union build). What is 0 in every perf line is the
**`pad=` sample**: a perf line is printed once per 60 frames (`GBUC_PERF_LOG_FRAMES`, `src/libretro.c:64`) and reports the
pad at that instant, so a short press usually misses it. My sentence "an A press on tg5040 reached the core not at all" is
**withdrawn**: presses are visible on device in both builds, and the reliable press record in a tg5040 log is the `keys:`
change line, not `pad=`.

**What shipped, and what it is (shape ratified by the owner 2026-11-30: the "middle").** `retro_run` reads the MASK when
the frontend advertises bitmasks and polls the 14 per-bit ids **only when the MASK reports nothing** (`src/libretro.c`,
plan.md §6.9). It is a hedge for frontends that advertise bitmasks and answer the MASK with 0 — proven on the host
(`tests/hostview --mask off`): `blocks.hex`, 120 frames, the scripted key cycle, gives the same eight key states in both
modes. The new `--bits-stub=VAL` shows the property the union had and this shape does not: with `--mask on --bits-stub=64`
(a spurious LEFT the MASK never reports) **no key line shows two keys at once** (24× `D=10`, 24× `D=00`, 12× each of
`B=01 B=02 C=08 D=80`, 12× `D=40` = the fallback firing in the idle frames), while `--mask off --bits-stub=64` lets the
LEFT land. Cost: 3 `input_state` calls/frame while a key is pressed, 17 only in no-key frames. It is **not** a device fix —
tg5040's MASK works. START stays unmapped by design (plan.md §2/§6.9).

```bash
tests/hostview build/gbuc_libretro.so tests/games/blocks.hex 120 /tmp/hv --mask on --bits-stub=64 \
  | grep -oE "keys: B=[0-9A-F]+ C=[0-9A-F]+ D=[0-9A-F]+" | sort | uniq -c      # no two keys in one line
tests/hostview build/gbuc_libretro.so tests/games/blocks.hex 120 /tmp/hv --mask off --bits-stub=64 \
  | grep -oE "keys: .*D=40" | head -2                                          # the hedge fires
grep -oE "keys: B=[0-9A-F]+ C=[0-9A-F]+ D=[0-9A-F]+ -> PINB=[0-9A-F]+ PINC=[0-9A-F]+ PIND=[0-9A-F]+" \
  doc/device-logs/GBUC-2026-11-26-101stars-notitle-new-emu2.txt | sort | uniq -c    # 6x D=10 -> PIND=E7
grep -c "pad=0x0000" doc/device-logs/GBUC-2026-11-26-101stars-notitle-new-emu2.txt  # the 60-frame sample, not a lost press
```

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

**Re-dated 2026-11-24 (plan2-port P0.6): the panel model is not the residual.** `tests/lcd_test`
stage 6 pins the golden panel's own rules byte-for-byte against ours: one 504-byte frame paints the
**identical 4032 pixels** and ends at the same (x, y); the page wrap agrees (upstream's
`Refresh(true)` there is its frame clock, ours is the trailing `SETYADDR`); 510 of 512 (mode ×
command) decode cases agree on the (`x`, `y`, `extended`) axis — the 2 exceptions are upstream's
Set-Y clamp to 47 rows (`0x46`/`0x47`, divergence D13). Its three panel divergences (D8 CE gate,
D12 RST edge, D13 clamp) are **inert on this corpus**: `ignored=0`, `ce_high=0`, `rst_low=0`,
`sety_oob=0` on all five titles. So the 1021-vs-986 gap is a **byte-stream** difference: upstream's
engine takes no interrupts, so the game state producing its `Display::update()` bytes diverges from
ours at the first Timer1 tick — F1's ground. Per-frame numbers (`node tests/golden/golden_trace.js
tests/games/blocks.hex 8 20 120`): lit 1021 on frames 1-10, 1165 at frame 11, 685 at frame 119; our
120-frame run is 986.

> **Re-dated 2026-11-25 (plan2-port P3 unit 3): the 1021-vs-986 gap does not exist — see §F10.**
> 1021 was the BOOTLOADER's picture (the harness decoded no app, so the golden side ran the
> bootloader for the whole 120 frames), and 986 is what the golden engine produces with the app in
> flash: `node tests/golden/golden_trace.js tests/games/blocks.hex 30 42 120` prints `lit=986` on
> frames 1-11 and `lit=294` from frame ~100, and the same command's per-frame lines show
> `v16=1` landings (PC=0x16 = Timer1 COMPA), so **this engine does take interrupts** — the
> "no interrupts, therefore a byte-stream divergence" reading is void. `Index_files/MCU.js` is not
> even one of the files the harness loads (`AtmelProcessor.js` + `AtmelContext.js` are). What stays:
> the panel-rule parity of `tests/lcd_test` stage 6 (byte-for-byte, measured) and the audio parity of
> plan2-port §4 P3 unit 3 (sample-for-sample, `tests/board_test` stage 18).

## F10. The golden harness decoded NO app: every pre-2026-11-25 golden number is a BOOTLOADER run

Found while building the per-frame audio compare (plan2-port §4 P3 unit 3), because the two sides had
the same five write counts.

`tests/golden/golden_trace.js` called `HexDecoder.Decode(fs.readFileSync(hex, 'utf8'))` — a **string**.
`HexDecoder.Decode` walks `code[i]` as RECORD LINES (`Index_files/HexDecoder.js:31`, `:37-64`) and
`Simulation.js:138` is the split that feeds it an array. A whole file as one "line" passes `code[0] ==
':'`, then fails `byteCount != data.length` (`:59`) → `Decode` returns on its first iteration → **no
app words are written**. `HexDecoder.Decode(Bootloader)` runs first, so the machine kept running the
BOOTLOADER (its logo is `lit = 1021`) while the log said the title's name.

Proof, and the command that shows it (identical output for five different binaries is the tell):

```
$ for t in blocks a2k moumou.ino sndfx.ino; do node tests/golden/golden_trace.js tests/games/$t.hex \
      30 42 120 --audio 2>&1 | grep -E '^decode|writes_seen|landing PC'; done     # BEFORE the fix
  blocks:    landing PC histogram: 0xFB7=5 0x16=3 0xFB9=3 …   writes_seen=448  (all four identical)
  a2k:       landing PC histogram: 0xFB7=5 0x16=3 0xFB9=3 …   writes_seen=448
  moumou.ino:… same …                                          writes_seen=448
  sndfx.ino: … same …                                          writes_seen=448
$ … 2>&1 | grep -E '^decode|writes_seen'                                          # AFTER the fix
  blocks:   decode: app "tests/games/blocks.hex" lines=1258 ok=true 0x0000..0x4E6D (10039 words) writes_seen=441
  a2k:      decode: … lines=707 ok=true 0x0000..0x2C01 (5633 words)   writes_seen=433
  moumou:   decode: … lines=1126 ok=true 0x0000..0x4627 (8980 words)   writes_seen=439
  sndfx:    decode: … lines=433 ok=true 0x0000..0x1AD7 (3436 words)    writes_seen=710
```

What it convicts and what it does not:
* **Convicts** every golden-side number this repo has ever quoted from `golden_trace.js`: F1 item 8
  (`lit=1021`, the SP window, the tail PC, "golden takes no interrupts"), F8's `lit` sequence, the
  `blocks.hex 120 0x100` lines in §0's repro block, and the journal's golden watch streams
  (`doc/journal/2026-11.md:840,861,865,890,923,944` — frozen history, left as written).
* **Does not convict** our own gates: nothing in `make -j8` / `tests/run-tests.sh` / the `probe_*`
  binaries reads the golden tree, and `tests/lcd_test` compares the engine's rules directly
  (`Lcd.js`/`LcdDevice.cs` semantics), not a golden run. No gate, number or decision was changed by
  this finding — it removes evidence, it does not add any.
* **Re-opened** (open work, not settled): F8's golden-side claims (its own re-dating above), F1's
  "golden does not restart / takes no interrupts", and the F1/F3/F4 golden SP windows. Per frame,
  with the app in flash, golden's blocks `lit` is **986 = ours**, and its Timer1 vector fires.

Fix in the same commit as this row: the harness now passes `text.replace(/\r/g,'').split('\n')`
(mirroring `Simulation.js:138`) and prints the decode census on every run —
`decode: bootloader 0x0000..0x7FFF app "…" lines=N ok=true 0x0000..0x4E6D (10039 flash words)` —
with a loud `THE APP IS NOT IN FLASH` line when `ok=false`, so this failure mode cannot recur
silently.

## F9. Unmodelled / simplified (the standing short list)

USART: modelled 2026-11-24 (plan2-port P1, `src/usart.c`) — TXC0 is raised by the `UDR0` write, the `UCSR0A` byte is live (`GBUC_USART_GOLDEN` ships upstream's constant), UDRIE0 arms the vector; what stays unmodelled is the **10 bit times per character** (10 420 cycles at UBRR0 = 103, U2X0 halves it) and the receiver (`RXC0` reads 0, no Rx on PD0, plan.md §6.8) — plan.md §12 **D16** · SD card (stub) · EEPROM:
modelled 2026-11-24 (plan2-port P2 unit 1, `src/eeprom.c`) — `EERE` loads `eeprom[EEAR]` into the
EEDR register byte, the `EEMPE`+`EEPE` handshake with its four-cycle window and its guard is enforced
(one-write `EEMPE|EEPE` refused), the strobes self-clear, every completed access raises EERDY, and the
reset fill is the erased 0xFF; what stays unmodelled is **the 3.3 ms write window** (shipped as the
measured knob `GBUC_EE_DELAY`, default 0 = instantaneous, plan.md §12 **D7**), the **Table 7-1 erase
modes** (`EEPM1/EEPM0` are counted by `diag.c`, never honoured — the model always does the atomic
erase+write), §6.6 **file persistence**, and the `EEAR` above 1 KB (clamped, not faulted) · backlight (writes ignored) · I2C ·
`SLEEP`/`WDR` treated as NOP (no power management) · `spm` decoded with minimal behaviour · no
watchdog · interrupt latency fixed at 7/8 cycles · `out SPL`/`out SPH` non-atomicity per datasheet
(the pair is applied per byte, which F1's chain depends on) · SRAM below `0x0100` is the register
file (measured as a consequence of F4: the 11-bit experiment put `SP = 0x075` there).

## F11. RESOLVED 2026-11-26 (device): braverats buzzed because the core handed MONO samples to a contract that counts STEREO frames (plan2-port §4 P3 units 5-6, D28)

Report (owner, 2026-11-26): braverats in Simbuino4Web, no key presses, sitting on the title —
**no sound** ("correct"); the same title on the TrimUI/tg5040 — **repeating short buzzes, faster
than 1 per second**. Items 1-8 are the walk that got here (each ruled one axis out, all device A/B
nulls); items 9-10 are the cause and the fix. Cause in one line: `retro_audio_sample_batch_t` counts
**stereo** frames (2 × `int16_t`), the core passed 735 mono `int16_t` with `num_frames = 735`, so every
frontend read half the frame's audio, underrunning its ring twice per frame — and played each tune an
octave low.

**1. The title is NOT silent on the machine, and golden agrees.** braverats writes OCR2B 469 times in
120 frames with no key pressed, alternating `0x00`/`0xFC` from PC = word `0x17F2` = byte `0x2FE4`,
which is inside `ISR(TIMER1_COMPA_vect)` (`avr-objdump -b binary -m avr5 -D --start-address=0x2FC0` on
the corpus hex shows `sts 0x00B4, r24` then `reti`). The ISR is the library's
`Sound::generateOutput()` → `updateOutput()` (`~/Arduino/libraries/Gamebuino/Sound.cpp:455,523`),
which writes OC2B only at a half-period toggle. Toggling every 30 800 cycles = 110 Timer1 ticks at
OCR1A = 280 → a **~260 Hz square wave at amplitude 252** (the library's volume-9 rail, 9 × 28).
Where the tone comes from: `braverats.ino` calls `gb.begin()`, and the library's `begin()` plays the
startup pattern on every channel (`Gamebuino.cpp:64-73`, `sound.playPattern(startupSound, N)`), so the
jingle is still running through `ui.showTitle()` → `titleScreen()` → `menu()`. The golden engine's own
AudioPlayer, run headless on the same hex, prints AC rms 7 681..8 056 with 3..17 transitions in frames
1..34 of the same 120 — **a loud square wave on the golden axis too**.

> Repro (no key presses on either side; the golden side's press frames are out of range):
> ```
> $ tests/probe_audio tests/games/braverats.ino.hex 120 0=0 --first=30      # 469 writes, PC 0x17F2
> $ node tests/golden/golden_trace.js tests/games/braverats.ino.hex -1 -1 120 --audio | grep '^AF' | head
> ```

So "the title has no sound" is a property of the **web app's audio path**, not of the model:
`AudioPlayer.js:11-18` creates the `AudioContext` at page load and wires `context.resume()` to a click
on `#unmute`; a suspended context never calls `onaudioprocess`, so nothing is audible. The hardware side
(§6.1) is the tiebreaker and it says the real Gamebuino plays this jingle.

**2. What makes our stream buzz is our own DC-block, measured on all five titles.**
`GBUC_AUDIO_DCBLOCK = 1` (the shipped default) subtracts the running mean of every level the model has
played, so its time constant **is `dc_n` samples and it grows for the whole run** (dc_n = 88 200 after
120 frames = 2 s). A level step therefore swings against a mean that never catches up:

| 120 frames, no keys | peak | max transitions/frame (`chg`) | avg rms |
|---|---|---|---|
| golden's own AudioPlayer, all five titles | 8 192 | **17** (every title, frames 14-17) | ~7 831 (braverats) |
| ours, shipped default (DCBLOCK=1) | **16 384** | **734** (every title, frame 1) | 3 132 (braverats) |
| ours, DCBLOCK=0 | 8 192 | 17..18 | 7 282 (braverats) |

> ```
> $ tools/audio-compare.sh tests/games/braverats.ino.hex 120 999 999      # ours vs golden, per frame
>   chg (sample transitions/frame): ours max 734 (f=1) | golden max 17 (f=16)
> $ make BUILDDIR=/tmp/gbuc-dc0 EXTRA_CFLAGS=-DGBUC_AUDIO_DCBLOCK=0        # then relink the probe WITH the
> $ gcc … -DGBUC_AUDIO_DCBLOCK=0 -o /tmp/probe_dc0 tests/probe_audio.c /tmp/gbuc-dc0/obj/*.o -lm   # same -D flags
> ```

Per frame, with the DC term removed (the `ac=` column unit 5 added, `sqrt(rms² − mean²)`), the shipped
build tracks golden closely — braverats `ac` delta mean **97.3** int16 units, so the ENVELOPE is right;
what is wrong is the shape inside each frame: golden emits flat plateaus (3-17 sample changes), we emit
a ramp that changes at **every** sample, peaking at twice the mapping's full scale (16 384 against the
mapping's ±8 192). Every level change is therefore a long low-frequency "boing", and the title's tone
bursts arrive a few times per second. That is the reported symptom.

**3. The device axis is a second, independent amplifier (open).** tg5040 runs the core at 35-37 % of
real time (moumou, 2026-11-23: 6.00/5.81/5.68 M AVR cycles/s). One libretro frame emits exactly 735
samples (plan.md §5), so ~21 frames/s produce ~15 400 samples/s while the device consumes 44 100/s:
two thirds of the audio buffer has nothing in it, which is a gap-and-repeat at ~39/s — literally
"repeating short buzzes, faster than 1 per second". Measured on host, our stream is complete; the
underrun is a property of running a 16 MHz machine at 5.7 MHz on this device. The perf line now carries
the audio census (`audio w=… chg=… ac=… tone=…Hz rms=… peak=… gaps=…`) and a WARN at chg > 17 fires on
device with logging off, so the next braverats run separates the two effects.

**4. The device log separates them (owner's run 2026-11-24, `doc/device-logs/GBUC-2026-11-24-braverats-buzz.txt.xz`,
406 frames, `gbuc_logging` on, no key press until the exit).** The audio line prints every frame, so the two
axes can be read apart:
- The game goes SILENT at frame 38: cumulative OCR2B writes `w` = 468 at frame 37, 469 at frame ~78, and **0 for
  the remaining 368 frames** (`gaps=41/42321/9827165` cycles — 37 frames with no write). Golden's own stream is
  bit-exact flat `-8192` from frame 38 on (`AF f=38… chg=0 ac=0`), i.e. silence on a piezo.
- Our shipped side is not silent there: rms 1841 (f=38) → 1475 (f=120) → 739 (f=240) → 443 (f=405), `chg` 47 → 1
  transitions per frame, `ac` ≈ 0..17: the running mean chases the last level for seconds.
- The device axis runs the whole log: `perf:` 5.95/6.03/6.05/5.96 M AVR cycles/s = **37-38 %** of 16 MHz at frames
  120-360, and the transition WARN fired at frame 60 (`chg=20`, visible with logging off too).

**5. The PITCH axis: the tune is in our stream, on both sides of the knob.** `tone=44100*chg/(2n)` counts
transitions, so a 130 Hz note and a 1050 Hz one both read 60 Hz at `chg=1`; the pitch has to be measured off the
samples, which is what `tests/probe_audio --wav=FILE` (added with this unit) dumps. Zero-crossing period of each
frame's AC part, braverats, no presses:

| frames | DCBLOCK=1 (shipped) | DCBLOCK=0 | golden's AudioPlayer (transition spacing) |
|---|---|---|---|
| 1..3    | 130 Hz | 130 Hz | 169 samples = 130 Hz (`tone=89.9`) |
| 7..10   | 259 Hz | 259 Hz | 85 samples = 259 Hz (`tone=239.7`) |
| 13..37  | 513..525 Hz | 513..525 Hz | 42 samples = 525 Hz (`tone=479..509`) |
| 38..405 | ramp, `ac` 1..17 | **flat: `chg=0`, min = max = -8192** | flat `-8192`, `ac=0.0` |

An octave-ascending 3-note jingle, present on **both** sides, ending at frame 38 in all three streams. That
matches the owner's own listening (2026-11-26: "sounds resembling actual game tunes in correct moments, but the
repeating buzz is always present"): the buzz does not follow the content, so it is the item 3 underrun. What the
DC-block demonstrably adds is energy in the frames the guest leaves a level HELD — `ac` 321/229 in f=4/5,
126/107 in f=11/12, 1..17 in the tail, where golden's `ac` is exactly 0.0 — plus the 2× peak (16 384 vs 8 192).

> Repro (no presses on both sides: the press frame is out of range):
> ```
> $ tests/probe_audio tests/games/braverats.ino.hex 406 999=0 --wav=/tmp/dc1.wav
> $ make BUILDDIR=/tmp/gbuc-dc0 EXTRA_CFLAGS=-DGBUC_AUDIO_DCBLOCK=0     # then relink the probe WITH the knob
> $ gcc <CFLAGS> -DGBUC_AUDIO_DCBLOCK=0 -o /tmp/probe_dc0 tests/probe_audio.c /tmp/gbuc-dc0/obj/*.o -lm
> $ /tmp/probe_dc0 tests/games/braverats.ino.hex 406 999=0 --wav=/tmp/dc0.wav
> $ node tests/golden/golden_trace.js tests/games/braverats.ino.hex -1 -1 60 --audio | grep '^AF'
> $ ./tools/audio-compare.sh tests/games/braverats.ino.hex 406 999 999
>   ours max chg 734 (f=1) | golden max 17 (f=16); 406 frames: ac delta mean 29.7, tone delta mean 1231.67 Hz
> ```
> The pitch column is the zero-crossing period of each 735-sample window of the two `.wav` files (python).

The device-side A/B is now a core option: **`gbuc_audio_dcblock`** (enabled/disabled, default enabled = the
shipped side), wired `gbuc_audio_set_dcblock()` ← `gbuc_opt.audio_dcblock` in `src/libretro.c`; switching sides
RESETS the running mean (`src/audio.h` contract, `tests/board_test.c` stage 16 A12). The DEBUG audio line and the
transition WARN print `dcblock=`.

> **Addendum 2026-11-30 (§12 OD-14): that menu option is gone.** The shipped side is
> `GBUC_AUDIO_DCBLOCK = 1` (`src/audio.h`) and the A/B is now two builds, commands:
> `rm -rf build/obj && make -j8 EXTRA_CFLAGS=-DGBUC_AUDIO_DCBLOCK=0 && ./tests/board_test tests/games`
> (and the same host probes above on that build). `gbuc_audio_set_dcblock()` is removed with its only caller,
> so `dcblock=` in the log lines is the machine's side, read off `g_board.audio.dcblock`.

**6. The device A/B is a NULL — the shape axis is not the buzz (owner, 2026-11-26).** Flipping `gbuc_audio_dcblock`
on the same title and build: **the buzz is present on both sides**. Combined with item 5 (the notes are at the same
pitch on both sides), the running-mean DC-block is out as an explanation of the reported symptom; D27 remains open
as a pure fidelity question (host: `= 0` is golden's own output and is bit-exact silent in the flat frames). The
remaining candidate is the delivery axis (item 3), and the ladder that walks it by exclusion — menu switches only,
one at a time: volume 0 → audio disabled → logging off (frame rate rises, so the buzz rate must rise with it) →
another title → a native game → another core — is written in `doc/device_runs.md`. Steps 2+3 are the fork: if
all-zero samples still buzz, no knob inside `src/audio.c` can be the cause.

**7. Steps 2+3 are NULL too — the buzz is not in the samples our core emits (owner, 2026-11-26).** On the device,
**Emulator → Audio** (enabled/disabled) and **Emulator → Audio Volume** change *the game's sounds* (so the option
path, the model and the `retro_sample_batch` wiring are all live and audible) and **change nothing about the buzz**.
Combined with item 6 that closes the model side: with `audio=disabled` every sample the core hands the frontend is `0`
(`emit()`'s `!enabled` branch, the `muted=` counter climbs), and the buzz is still there. So it is generated
**downstream** of our samples — the audio pipeline fed in frame-sized bursts: at 22.5 frames/s the core delivers
735 × 22.5 = 16 500 samples/s while the path consumes 44 100/s, so ~22.5 times per second the consumer is handed an
under-filled buffer. Nothing in `src/audio.c` can change that rate; only the frame rate can (R1's speed axis), or the
frontend's own buffering. Ladder status: steps 1, 2, 3 done (all NULL); 4-7 to run, and step 4 (logging off → fps
rises) is the one that names the rate.

**8. Ladder step 4 is NULL, and the device audio path is healthy (owner, 2026-11-26).** With `gbuc_logging=disabled`
the buzz rate does not move — and it does not move because the logging cost is not what sets the frame rate, so the
step did not change the variable it was meant to sweep (recorded as inconclusive, not as a falsification). The
sharper fact from the same session: **other libretro cores and the native simulators (PICO-8) on the same device
sound perfectly fine**, so the device's audio path, the DAC and minarch's ring are not defective — the difference is
specific to our core.

**9. Root cause found: the core was handing MONO samples to a contract that counts STEREO frames.** libretro's
batch callback (docs.libretro.com → "Batch audio") defines one audio frame as **two `int16_t`, left then right**, and
`num_frames` counts those pairs. `src/libretro.c` kept `int16_t g_audio[735]` and called
`g_audio_batch(g_audio, 735)`, so every frontend read 735 `int16_t` = **367 stereo frames**: (a) the frame put
735/44100 = 16.7 ms of machine time on the wire as **8.3 ms of audio** — the ring is fed half of each frame's time,
which starves twice per frame at any frame rate, and (b) every other sample of a tune went to the left channel and
every other one to the right, i.e. the tune plays **an octave low**. That is item 7's "downstream of our samples"
named: the buzz is the underrun artifact, and it survives audio-disabled/volume-0 exactly because those change the
*values*, not the *framing*. Host-side proof, `tests/hostview`'s delivery census (it now reads the batch as the
frontend does): after the fix `735 frames/batch (min 735 max 735), L!=R in 0 of 88200 frames`; before the fix the
same call carried 367 stereo frames. `run-tests.sh` stage 2b now fails on that census, so a mono regression cannot
come back.

**10. Half the deficit is not the framing: at 22 fps the ring still starves, and `gbuc_audio_pace` is the delivery
knob for it (plan2-port §2 D28).** `tests/hostview --dwell MS` reproduces the device's frame rate on the host
(22.1 fps wall at 41 ms/frame). Census, braverats, 120 frames: **pace off → 37 %** of the audio the frontend
consumes; **pace on → 95 %** (mean 1892 stereo frames/batch, min 735 max 2000 = 44 100 × the measured frame time).
Pacing duplicates each frame's 735 samples over the wall time the frame really took (nearest neighbour, clamped to
[735, 4410]), so the pitch is preserved and the tempo is stretched; at full speed it is inert — measured: with
`pace=on` and no dwell the census is `735 frames/batch (min 735 max 735)` and mean RMS 4296.0, identical to
`pace=off` on the same run. The pacing clock is `CLOCK_MONOTONIC` (`mono_seconds()`), NOT `wall_seconds()`:
measured, the perf interface is absent in the host harness, so `clock()` stood still during the dwell and pacing
stayed clamped.

> **Addendum 2026-11-30 (§12 OD-14): the pacing knob is removed, the `off` stream is the contract.**
> `gbuc_audio_pace` left the menu with the device verdict of item 11, so the core emits one batch of
> 735 stereo frames per frame and nothing else; `gbuc_audio_emit_frames()`, `GBUC_AUDIO_EMIT_MAX`, the
> `g_pace_*` census and `mono_seconds()` are gone from `src/libretro.c`. Repro of the 37 % row on the
> shipped build: `tests/hostview build/gbuc_libretro.so tests/games/blocks.hex 120 /tmp/hv 4 --dwell 41`
> → `av=735 stereo frames/frame (1470 int16)`, `37% of the audio the frontend consumes`, 22 fps wall.

**11. Device confirmation: the buzz is GONE, and the exact frame stream sounds better than the paced one
(owner, 2026-11-26, new pakz).** Installed the build with the stereo pairing: **no buzz** on braverats (the symptom
that survived every audio knob, every DCBLOCK side, volume 0, audio disabled, logging off). With
**`gbuc_audio_pace = off`** (735 stereo frames per frame, the plan.md §5 stream) the sound is **more accurate** than
with `pace = on`, which is the expected direction: pacing duplicates samples to fill the ring, so it trades accuracy
for continuity. Shipped default stays **off**; the option stays as the mitigation for a title whose frame rate is
low enough that the gaps matter. *(Superseded 2026-11-30, §12 **OD-14**: `off` is no longer a default, it is the
only delivery shape — the option and the pacing code are removed.)* What remains is the frame-rate axis (R1: ~22 fps on tg5040), which shows as game
speed, not as buzz. F11's cause is closed on device evidence; the D27 DC-block ruling and §10.5's `k` stay open
as fidelity calls, untouched by this.

What it convicts: plan2-port §12 **D18**'s "measured why it must be the default" (it measured DC and
rms at idle, not the per-frame SHAPE) → see the new **D27**. It convicts nothing in the gates: the frozen
600-frame snapshot still matches frame for frame (`./tools/freeze-golden.sh --check`, all five titles,
rc=0), because unit 5 added census only — no emitted sample changed. Item 5 convicts part of item 2's own wording: the
dense ramp is not "what the tg5040 hears as buzzes" — the notes survive it at the right pitch — it is what makes
the frames that should be SILENT hum, at twice the mapping's scale.

Open: the D27 ruling (fix the time constant vs ship `GBUC_AUDIO_DCBLOCK = 0` — the device A/B is a NULL, so it is
now a fidelity call, not a buzz fix), the §10.5 RC calibration (the same device leg as D20), and the exclusion ladder
in `doc/device_runs.md` (steps 2+3 decide: delivery axis or our samples).

## F12. CLOSED 2026-11-27 by the SP-convention promotion (§12 OD-13) — the frame-668 picture-stall was the `SP` = last-written layout; with `SP` = next free the game keeps animating (device log 2026-11-24 + host 2026-11-27)

Log: `doc/device-logs/GBUC-2026-11-24-braverats-freeze.txt` (owner, recorded 2026-11-24, in the
tree from 2026-11-27). The device sequence is the SAME every time (owner, 2026-11-27):
**1 title → A → 3 menu → A → 5 game board → A → 7 the card moves, then the grey pixel animation
stops and nothing responds**. This is §F3 ("system menu" freeze) with the title/menu path walked.

**1. The log says frozen screen, live emulator.** 5233 frame lines = 87.2 s at 60 fps, 27 input
lines, **0 halt lines**, `last = 0` and `n = 18` on every frame line, log truncated mid-line at
293897 bytes. Screen changes at 113 (title animation), 757 (menu), 1012 (board), 1622 (the card
moves) and never again; the 25 A presses after that (frames 1404…4757, Δ = 118.6 ± 0.4) change
nothing. §F1 is the same §F3 with the title skipped.

**2. Host reproduces it.** Presses A at 60, 360, 660 (3 frames each; masks are base 0, A = 256):
the screens walk the device sequence — 729 = title logo (frame 1), 326 → 422 = the title fade and
the menu (65/68), 186 → 103 → 46 → 0 = the fade to black and 751 = the game board (360 → 382),
then the grey animation 866↔867 — and at **frame 668 the panel stops changing**: `lit = 956` and
`fbhash = 0x22ED4AD5` for every frame from 668 to 1100. Golden, same schedule, keeps animating:
its last transition is frame 1199 (754↔755). Device = step 7 = our frame 668.

**3. The machine runs, the game's frame tick stops.** The library's own frame counter
`gb.frameCount` (SRAM `0x3E8`, uint16) advances +1 every **3** display frames (the library default
`timePerFrame = 50` ms → 20 fps, `Gamebuino.cpp:42`) and **freezes at 0xDB (219) at frame 671** —
the last tick. In the frozen window (1000-1100) millis (`0x18A`) advances normally, the PC sits in
the display routines (`0x910` = drawPixel, `0x9D2`/`0x9E0..0x9E6` = the line routine), px ≈ 5700,
line ≈ 519, iters ≈ 6140 per frame, and only **19** SRAM bytes move (millis `0x11E/0x11F/0x120/
0x18A/0x18B` + the panel status line `0x841..0x84E`), against **497** in frames 640-700. That is
`Gamebuino::update()`'s **else branch** (`Gamebuino.cpp:174-187`: `display.update(); display.clear();
frameEndMicros = micros();`) spinning on the same buffer — the "grey pixel animation" the owner sees.

**3a. The gate that closes, in the corpus source.** `Gamebuino.cpp:160`:
`if (((nextFrameMillis - millis()) > timePerFrame) && frameEndMicros) { ... frameCount++; ... return true; }`.
millis keeps advancing in our model, so the clause that can stay false forever is the µs one:
`frameEndMicros` is written at `Gamebuino.cpp:185` as `micros()` and must be non-zero for the next
tick. The game's own gate is `if (gb.update())` (`braverats.ino:20`) and
`if (ui._mode != MODE_ANIMATE && ui._mode != MODE_PAUSE && pending_cmd != CMD_NONE) process_command(...)`
(`braverats.ino:21-24`), so while the tick is dead the card flip/compare/remove block
(`core.cpp:221-243`, CMD_RESOLVE_ROUND) can never run and keys are ignored
(`handleSelectingButtons()` runs only in MODE_PLAYER_MOVE). The pause is ruled out: MODE_PAUSE's
`_pauseTimer--` (`braverats.ino:62-66`) runs per tick, and no `_pauseTimer` byte moves in the
frozen window.

**4. Our core is exactly 3 frames (one game loop iteration) ahead of golden at every transition**
of §2: 65/68, 68/71, 360/363, 382/385, 665/668. Frames are comparable (CPF = ClockSpeed/60 =
266666 on both sides, millis agrees to 1 ms), and the lit chains match value for value, so the
sequence is right and only its phase and its end differ.

**5. Real defect found on the way (independent of the freeze): phantom presses.** With NO key
pressed, our core's `Buttons::states[]` bytes (`0x39F`, `0x3A0`, `0x3A2`, `0x3A3` = LEFT, UP,
DOWN, A of the 7-byte array at 0x39F) increment exactly like a press: `0x3A3: f0 00->02, f3
02->03, f6 03->04, f9 04->05, f12 05->FF, f15 FF->00`, then the same cascade on 0x3A0 (f25),
0x3A2 (f37), 0x39F (f49). Golden with no key pressed writes NOTHING in 0x39F..0x3A6 in 140 frames.
Our pin read path reports a closed key switch when `gbuc_keys` says open
(`Buttons.cpp:43-70`: +1 per `update()`, `pressed()` only at `states == 1`).

**Repro commands**
```
./tests/probe_draw tests/games/braverats.ino.hex 1100 60=256 63=0 360=256 363=0 660=256 663=0 --fbhash
    #   fbhash constant from frame 668 (0x22ED4AD5) = the freeze
node tests/golden/golden_trace.js tests/games/braverats.ino.hex -1 -1 1200 \
     --keys=60=256,63=0,360=256,363=0,660=256,663=0
    #   golden transitions continue to frame 1199
./tests/probe_draw tests/games/braverats.ino.hex 1100 60=256 63=0 360=256 363=0 660=256 663=0 --sramdiff \
  | grep "sram f=" | awk '{f=$2} 1'    # count bytes moving per window: 497 in 640-700, 19 in 1000-1100
./tests/probe_draw tests/games/braverats.ino.hex 720 60=256 63=0 360=256 363=0 660=256 663=0 --fbdump=1,100,400,700
node tests/golden/golden_trace.js tests/games/braverats.ino.hex -1 -1 720 --keys=60=256,63=0,360=256,363=0,660=256,663=0 --fbdump=1,100,400,700
./tests/probe_draw tests/games/braverats.ino.hex 140 --sramdiff | grep -E '0x39[F-F]|0x3A[0-6]'   # phantom presses
node tests/golden/golden_trace.js tests/games/braverats.ino.hex -1 -1 140 --sramdiff | grep -E '0x39[f-f]|0x3a[0-6]'   # golden: no writes
```

**Handoff: `doc/braverats_freeze_handoff.md`** (2026-11-25) — the three exact repros, the nine
measured facts, the ruled-out list (speed: host 4.3× and device 0.35× freeze at the same AVR frame;
no SPI byte after ~frame 700, so no transfer loop; no halt; `_pauseTimer` inert), the two open
candidate mechanisms **C-A** (`frameEndMicros` stores 0 at `Gamebuino.cpp:185`) and **C-B** (the
`nextFrameMillis - millis()` wrap clause never becomes true), the measurement that decides them, and
the patch plan P-1..P-3 with its acceptance bar. `frameEndMicros` is reset to 0 only inside the tick
branch (`Gamebuino.cpp:170-172`), which is why a dead tick is irreversible.
Masks are joypad bit ids in **base 0** (A = 256, B = 1, UP = 16, DOWN = 32, LEFT = 64, RIGHT = 128,
X/C = 512); `--keys=frame=mask` in the golden harness uses the same numbers and writes the PIN
through `Buttons.js:44-84` (active low). `--fbdump=N[,N…]` prints the 84x48 panel (`#` = ink;
`gbuc_lcd_compose()` returns RGB565, so dark = ink, and `white = 31` is the bright background —
`pack5(31) = 0x7FFF`). `probe_draw` parsed masks in base 16 before 2026-11-27: that is why early
"presses ignored" readings on this box were pressing START/SELECT, not A.

**Device keys for the next run** (log table: `key 4 = GPIO22 UP`, so bit = GPIO − 17): A = **bit 25
(GPIO 36)**, B = 24, UP = 22, DOWN = 23, LEFT = 27, RIGHT = 26, SELECT = 21, START = 13.

**Open:** (a) name the two gate variables in SRAM (`nextFrameMillis`, `frameEndMicros`,
`frameStartMicros`, `frameDurationMicros` in `Gamebuino.h:60,77,78`) and read them across the
frozen window, then check our `micros()` (the Timer0 → `System::micros` path) at the frame-end
store `Gamebuino.cpp:185` — that is the prime suspect for the permanently-closed tick; (b) the
golden divergence at the third press: golden enters a new animation (754↔755) where our core goes
stale at 956; (c) the phantom presses of §5; (d) our one-loop-iteration lead over golden (§4).

**Closure (2026-11-27, §12 OD-13, owner's device confirmation).** The same axis as §F14 add. 19-20, run on
this repro (`rm -rf build/obj tests/probe_restart && make -j8 EXTRA_CFLAGS=-DGBUC_SP_NEXT_FREE=<k>` then
`tests/probe_restart tests/games/braverats.ino.hex 1100 60=256 63=0 360=256 363=0 660=256 663=0 --panelhash`):

| `GBUC_SP_NEXT_FREE` | frames 668-1100 | panel summary |
|---|---|---|
| 0 (the old layout) | **1** distinct `fbhash` — `0x5C3FFF94` on all 433 frames (`0x22ED4AD5` at 664-666, the §2 stall) | `frames=266 lit=955 data=111888 cmd=2891` |
| 1 (shipped) | **7** distinct `fbhash` — `0x5C3FFF94` (667-669) → `0x3C64C842` (670-672) → … | `frames=436 lit=754 data=183456 cmd=4737` |

Owner on the device, 2026-11-27 (no log recorded, evidence level = owner report): **"braverats freeze is gone"**.
What is measured is that the axis is the convention: same image, same key schedule, same build flags, and the
frame tick survives. The app-internal causal path (which gate variable the low frame pointer corrupted) is
**not bisected** — the §10 bisect and open items (a)-(d) are not carried further, because there is nothing left
to bisect: the shipped default no longer produces the stall.

## F13. RESOLVED 2026-11-27 (host): flag registers were stored verbatim, so a guest write could arm a vector

`src/ctx.c` (flag table + `gbuc_io_write_guest()`), funnels `src/cpu.c` OUT/SBI/CBI and
`gbuc_mem_write`; the models keep `gbuc_io_write()` (their own, verbatim store). Rule
(DS40011): TIFR0/1/2, PCIFR, EIFR and ADCSRA.ADIF are **write-1-to-clear** (a guest write
can only clear them); SPSR.SPIF/WCOL are **hardware-only**; every other bit of the register
takes the byte written, and SBI/CBI inherit that — they write back the byte they read, so
every flag bit that byte carries as 1 is cleared. `tests/cpu_test` **stage 10** pins it bit
by bit (20 checks: TIFR0/1/2 incl. ICF1 = bit 5, PCIFR = data 0x3B, EIFR, ADCSRA.ADIF with
ADSC/ADEN as the guest's bits, SPSR, TIMSK2/DDRB verbatim, the model-store exemption, and
the TOV2 + TOIE2 + SREG.I → `__vector_9` (word 0x12) firing **once** and never re-armed by
the guest's ack write).

**What it changed, measured (and it is not 101STARS — that is F14).** It was opened as the
empty-screen cause on the strength of a same-day measurement (a `TIFR2 = 0x01` write at
PC=0x511C arming `__vector_9`, whose slot in that title is avr-libc's `__bad_interrupt =
jmp 0`, giving PC 0x06F4 → 0x0000). **That chain does not reproduce on this build**, and
the rule changes no observable on it:

```
$ tests/probe_irq tests/games/101STARS.HEX 300 2=1 8=256 20=0 30=16 40=0 60=1 70=0 --writes=100000
  the only TIFR2 write in 300 frames:  W f2  pc=0x288F  TIFR2  00 -> 00   (no 0x01 write at all)
$ tests/probe_restart tests/games/101STARS.HEX 120 8=256 20=0
  reset-area landings=0   sent=504   panel mode=blank lit=0      # identical before and after
$ tests/run-tests.sh   # before and after, byte-identical:
  stage 5  159999934 / 159999854 / 159999842 / 159999869 / 159999833 AVR cycles, halts=0
  stage 8  the same two PC=0x3FFE halt lines (blocks stalls=503, a2k stalls=501)
  board_test: 481 checks, 2 failures          cpu_test: 278 checks, 0 failures
```

So the row records a datasheet rule the core did not honour (it is what makes our 26-row
vector table safe: with the verbatim store a `std`/`out`/`sbi` can arm a vector on a flag no
hardware raised), the measurement that it is **not** the 101STARS cause, and the commands
that show that. Ratification: queue entry for the W1C rule (§12).

## F14. OPEN (device 2026-11-24 + host 2026-11-27): 101STARS.HEX — golden draws the title, we never do
Device: `doc/device-logs/GBUC-2026-11-24-101stars-notitle.txt` (owner): empty screen, no
sound; panel RST pulses, VOP written twice, then vop=0. Real hardware and the golden engine
**show the title**: `node tests/golden/golden_trace.js tests/games/101STARS.HEX 30 42 60`
decodes the app (`ok=true 0x0000..0x6B53 (13738 flash words)`) and prints `lit=1032` from
frame 1 on. Our core, `tests/probe_restart tests/games/101STARS.HEX 120 8=256 20=0`:
`sent=504` (one frame's worth, in frame 0-1), then nothing for 118 frames, `lit=0`, and the
CPU spins (`CALL=279343`).

**1. The picture stream stops arriving as picture.** `tests/probe_lcdpins tests/games/101STARS.HEX 6 -c`:
from frame 2 every `SPDR` write arrives with `PORTC=03` = RST=1, **CE=1**, **DC=0**, so the CE
gate drops it (`ce_high=88924` of 88942 commands accepted, `data` stays 504) and DC=0 decodes
the picture bytes as commands (`cmd C0`, `cmd 3C`, `cmd 78`, `cmd 1C`, `cmd 7F`, `PD FF [=7]`,
`VP 42 [=2]` …). The panel census ends `mode=blank` — the display-control byte 0x08
(="all segments displayed" on the PCD8544, the library's display-off) is in that stream, and
a blank panel **is** the owner's "empty screen". Golden has no blank mode, so its `lit=1032`
cannot settle this axis; the ledger's panel-rule parity (`tests/lcd_test` stage 6) says our
decode is not the residual.
**Correction 2026-11-30, measured:** the CE clause is **not a drop** — our shipped gate drops
nothing on CE by design (`src/lcd.c:340-366`, the a2k measurement of 2026-11-21 recorded there:
a2k asserts CE low once in `begin()`, raises it and never lowers it, and it *paints* → so CE is
recorded in `bytes_ce_high`, not acted on). The live axis is **DC**: `probe_lcdpins … 8 -c` counts the
DC assertions per title — **blocks/braverats/moumou: 9 DC-high windows in 8 frames, `data=1512 = 3 pages`;
sndfx: `data=1008 = 2 pages`; 101STARS: 6 DC-high windows, `data=504 = 1 page`, `cmd=3102`,
`frames_sent=1`**. The app's per-byte idiom is `PORTC 03→01` (CE low) → `SPDR byte` → `PORTC 01→03`
(CE high) at `pc=0x2BC3`, the byte written with CE low; the DC line rises only in those 6 windows.
DDRC = 0x07, DDRB = 0x2C, DDRD = 0x28 — the same direction setup as the five gate titles, so this is
**not** a pin-map/build difference (that hypothesis was measured out on the same day).

**6. Device 2026-11-26, the OD-11+OD-12 build, `gbuc_loader = shim` (`doc/device-logs/GBUC-2026-11-26-101stars-notitle-new-emu2.txt`, owner's
sequence: one blink, 2 presses of A, exit).** One continuous run, frames 0..507 (no reset), 25 % of 16 MHz.
Frame-end PCs are the app's own loop cluster (`0x1F0C/0x1F0E/0x1F11/0x1F1E/0x1F2D`, plus `0x6F6/0x6FB`,
`0x1C17/0x1C2B`) — it is **not** spinning in a delay, which is what the erased-machine host run of §F14 shows.
Panel: `frame 0-1: normal, vop=116` → `frame 2..507: blank, vop=96, lit=0`, `data=504`, `1 frames sent`.
That single page **is the owner's "one blink"** (§2.3 above, same axis). `spi w=43950` at frame 60 = 732
SPDR bytes/frame, `ports c=76` total (the control lines move only in the first frames), and the core's own
breadcrumb fires: "no panel refresh for ~3 s". **Key axis, corrected 2026-11-30:** the log prints
`keys: B=00 C=00 D=10 -> PINB=DF PINC=FB PIND=E7` **6×** — the owner's A presses **did** reach the keypad model and the app's
`PIND` read (PD4 low, plan.md §6.9); `pad=0x0000` in the perf lines is the 60-frame instant sample (§F6). The app's
`PINx` polls are 172/169/267 by frame 60. `vop=96` proves the OD-12 page is read by this title (contrast 60 → VOP 96), so
the page is wired on device.

**6b. Device 2026-11-26, same title, the union-input build (`…-new-emu3.txt`, 1.5 MB, 20 845 lines, mtime 11:12; the log
carries the build's own traces, incl. the OD-12 page line).** Shorter run: frames 0..187, `perf 4.06 M cycles/s = 25%`,
`spi w=134425`, `ports c=76 d=6495`. Panel unchanged from 6 above: `frame 186: lcd blank, 0 lit, vop=96, x=0 y=0, data=504,
1 frames sent, 139073 with CE high`. Keys: `D=10 -> PIND=E7` **9×**, i.e. the presses land exactly as in emu2 — the input
read change moved nothing observable, and the owner reports the same behaviour. What the log adds: the app keeps sending
decodable bytes (`0x03`, `0x0E`, `0x02` display-control bytes flagged outside plan.md §6.4 → normal) while the panel stays
blank, i.e. it is *talking* to the LCD and the panel model follows the protocol; the content axis is F14 items 2/7 (the dead
Timer1 tick), not the LCD path.
Host reproduces the device machine exactly, and the settings page is inert here: `tests/probe_restart
tests/games/101STARS.HEX 300 --settings=defaults` and `--settings=erased` give **identical** numbers
(`data=504 cmd=224396 ce_high=224378 mode=blank vop=96 lit=0`, 300 frames). The probe gained that switch
(`--settings=defaults|erased`, same as `tests/smoke`'s) precisely to make the device machine measurable in
the probe; `tests/probe_irq` gained PORTC/PINC/DDRC/PORTB rows in its watched table for the idiom above.

**7. C-B named end to end (host 2026-11-30, the device machine `--settings=defaults`).** The routine entered at
word `0x22C4` takes its base in `r25:r24` (`movw r28, r24` at word `0x2339` = byte `0x4672`). Measured, frames 0..5:
frame 0 enters with `Y=0x048A, Z=0x0508` (the stores land in SRAM: words `0x233A..0x233D` = bytes `0x4674..0x467B` are
`st Z,r22 / std Z+1,r23 / std Z+2,r24 / std Z+3,r25`, a 4-byte little-endian store at `Z = Y+0x7E`); from frame 1 it
enters with **`Y=0x0000, Z=0x007E`** and the same stores land on **data
`0x7E..0x86` = the extended-I/O window**, which is item 2's `TCCR1A 00->00 / TCCR1B 09->00 / TCCR1C 00->00 /
TIMSK2 …` — Timer1 CTC prescale-1 **off**, and with it `__vector_10` (261/755 executions in frames 0-1, 0 from frame 2),
which is the tick the title draws with. Where the base comes from: the `ret` at byte `0x549A` (word `0x2A4D`) returns
from the helper at byte `0x5484`, whose body is `in r18,0x3f / cli / lds r22,0x0710 / lds r23,0x0711 / lds r24,0x0712 /
lds r25,0x0713 / out 0x3f,r18 / ret` — **the base is the variable pair `0x0712:0x0713`**, and the census says that pair is
**never written after the `.bss` clear**: `tests/probe_restart tests/games/101STARS.HEX 6 --settings=defaults
--watchaddr=0x712` shows 16–17 window changes per frame, all of them byte `0x714` (the delay-loop counter, `sts` at
`pc=0x2A2F`), and no write to `0x712`/`0x713` in the whole run. So from the first entry in frame 1 the base is the
`.bss` clear fill (0), and every store of that routine goes to the chip's timer registers.
Ruled out with the command: the stack axis — `--stackshadow=20` on the same machine prints **`misses=0`,
`guest-SP-moves=1`, `final shadow=0x8C6 engine=0x8C6`**, so no instruction's stack effect is in question here.
What the axis still needs: the hardware answer for the same variable (does a real unit run this path with base 0 too?
the long 101STARS run asked in §6 above), and golden is no reference on it — golden takes **no** interrupts, so it never
executes this call chain (F8).

**8. Golden lights the SAME ROM, and the first divergence has an address (host 2026-11-30).** `node
tests/golden/golden_trace.js tests/games/101STARS.HEX -1 -1 20 --peek=0x712` prints, per frame, `lit=1032` and
`peek0x712 = 0x0114 → 0x0125 → 0x0135 → 0x0145`: in golden the pair `0x0712:0x0713` is a **live, moving SRAM cursor** and
the panel **has content**; in our core the same pair is 0 in 600 frames (no `watch:` line at all) and `lit=0`. The app's
own flash image contains **none** of the expected title strings (`python3` search over the `avr-objcopy -I ihex -O binary`
image of 27 476 bytes: `Screen Control`, `Score`, `High Score`, `John Smith` all ABSENT), and golden's harness loads only
this `.hex` (its `FILES` list is the JS engine; no loader hex) — so both engines run the same standalone app and the
content difference is an engine divergence, not a loader presence effect.

Per-frame SRAM comparison (the §F12 method, twins on purpose):
```bash
make -j8 tests/probe_draw
tests/probe_draw tests/games/101STARS.HEX 12 --sramdiff | grep "sram f=" > /tmp/ours_sram.txt
node tests/golden/golden_trace.js tests/games/101STARS.HEX -1 -1 12 --sramdiff | grep "sram f=" > /tmp/gold_sram.txt
# replay both diff streams: frame 0 diffs=0, frame 1 diffs=165, first at 0x194
```
Frame 0 ends with **identical** SRAM in both engines; at frame 1, **165 bytes** differ, starting exactly at **`0x194`** —
the byte right after the settings blob ends (plan.md §6.11). At `0x194..0x1A1` golden holds ASCII (`65 20 53 63 72 65 65 6E
20 43 6F 4E 54 I`, text-like) where our core holds `08 09 07 06 04 02 11 FF FF FF 4F FF FF` (small integers and `FF`, i.e.
erased-flash values). Both engines' frame-end PC clusters are the same routines (`0x1F13/0x1C01/0x2A44/0x1F18/0x701/0x22F9/
0x21AC` vs our `0x1F10/0x1C1A/0x2A41/0x1F1E/0x6F6/0x22F6/0x21A9`), so the code paths agree; what diverges is **what gets
stored**. Next step is the §F12 bisect inside frame 1: watch the writer of `0x194` on our side and match golden's PC at
that store.

**8b. Item 8's pointer reading is WITHDRAWN, and the seeding experiment closes C-B (host 2026-11-30).**
`--peek=0x712` prints a **32-bit little-endian** word, so `peek0x712 = 0x01140000` means `0x0712:0x0713 = 0x0000` and the
moving value is the **`0x0714:0x0715` counter** (`0x0114 → 0x0125 → 0x0135 → 0x0145`, +16/17 per frame — the library's
delay/millis counter). Confirmed from the other base: `… --peek=0x710` at frames 17..19 gives `0x0000012c,
0x0000013c, 0x0000014c` → `0x0712 = 0x0713 = 0` in golden, exactly as in our core. So **the base pair is 0 in BOTH
engines** — C-B is not a decode bug, it is the app's state in both engines, and our core is faithful on it. Per-instruction
twins confirm it: `--watchaddr=0x710` shows the counter byte moving at our `pc=0x2A1C` (`sts`, Y = 0x0090, 0x0478, 0x0860,
0x0C48, 0x1030… — the same Y walk golden reports) and the high half (`0x713:0x712`) changes **0 times** in 60 frames in
either engine.

**The seeding experiment (probe-only switch, closes the pointer hypothesis).** `tests/probe_restart` gained
`--poke=ADDR=VAL[,...]`, applied after the flash decode and before frame 0. Seeding the frame-0 base
(`--poke=0x712=0x8A --poke=0x713=0x04`) prints `poke: 0x712 = 8A (now 8A)` and then, in frame 0,
`A f=0 0x710 048A0000->04000000 @pc=0x06E1 st SP=08FF Y=08FF Z=6B54` — the app's own `.bss` clear zeroes `0x0712`
again (it is inside the cleared range), and the panel result is unchanged for every seed tried:
`lit=0, panel_bytes=504, frames=120` for `0x0712:0x0713 = 0x048A`, `0x0400` and `0x050A`. Measured conclusion: **no value
of that pair makes our panel light** — so "the app draws nothing because its base is 0" is not the mechanism, and C-B is
closed as a candidate. Commands:
```bash
tests/probe_restart tests/games/101STARS.HEX 120 --settings=defaults --poke=0x712=0x8A --poke=0x713=0x04   # lit=0
tests/probe_restart tests/games/101STARS.HEX 3   --settings=defaults --poke=0x712=0x8A --poke=0x713=0x04 \
  --watchaddr=0x710 | head -4      # the .bss clear zeroes it again, pc=0x06E1 (word 0x0370)
node tests/golden/golden_trace.js tests/games/101STARS.HEX -1 -1 20 --peek=0x710 | tail -4   # golden: 0x0712/13 = 0 too
```

**2. The guest turns its own tick off, in a path that writes registers through pointers.**
`tests/probe_irq tests/games/101STARS.HEX 120 8=256 20=0 --writes=100000`, every frame from 1:
`pc=0x233B TCCR1A 00->00`, `pc=0x233C TCCR1B 09->00` (Timer1 CTC/prescale-1 → **off**),
`pc=0x233D TCCR1C 00->00`, `pc=0x2349 TIMSK2 01->02->03->04…` (a counter, +1 per call, into
data 0x70 = TIMSK2 and its 3 reserved bytes). Those PCs are `st Z,r22 / std Z+1..3` with
`Z = r14:r15` and `Z = Y-0x190` (byte 0x4674-0x4692) — 4-byte little-endian stores whose
pointer lands in the **extended-I/O window**, i.e. the title's own variables sit at data
0x70/0x80. Effect on us: the title's only installed handler is `__vector_10` (word 0x16 =
Timer1 COMPA); it runs 261 and 755 times in frames 0-1 (`w22`) and **0 times from frame 2**.
Per frame after that: `IRQ=16`, all of it Timer0 OVF (the Arduino millis tick).

**3. The rest of the wake/interrupt story is measured empty.** `EIMSK=00 EICRA=00 PCICR=00
PCMSK0/1/2=00` for the whole run — the title arms **no** INT0 and **no** pin-change
interrupt, so the missing "wake on key" model is not what this title waits for; the image
contains **no `SLEEP` opcode** (0 words 0x9788 in 13738 words), so power management is not
the loop either. Timer2 is armed (`TIMSK2`), and its control bytes are `TCCR2A/B = 21/01`
(fast PWM, prescale 1 → an overflow every 256 cycles) with `TCNT2 = 00` frozen and `TIFR2 =
00` forever: `src/timer.c` has **no Timer2 counter** — only the write hook plan.md §6.5 needs
for OCR2B audio — so no TOV2/OCF2A/OCF2B exists to take the Timer2 vectors (F9's list).

**Ruled out, with the command that shows it:** not a reboot/`__bad_interrupt` chain
(`probe_restart … 300` → `reset-area landings=0`); not F13 (identical numbers on both sides
of that change, F13's block); not `SLEEP`/power management (no `SLEEP` word in the image);
not the key encodings (presses B@2, A@8, UP@30, START@60 change nothing, `PINx` reads FF/FF/FF,
`PIND=F7`); not the panel decode (lcd_test stage 6 byte-for-byte parity); not the golden
harness trap (the decode census line above says the app *is* in flash); not the SP width (F4:
the default 12-bit mask keeps SPH = 0x08 for SP = 0x8DB, and `in r29,SPH` reads it correctly —
`src/ctx.c:96`); not a stack overflow (`SP range 0x8A5..0x8FF`, so `base-0x190` = 0x715 is SRAM);
not the SPIF poll (frame-end PCs 0x1C02/0x1C04 are the library's `while(!(SPSR&SPIF))` and our SPI
model sets/clears SPIF per byte, so the loop exits);
not a narrow SPH/SPL read (probe_irq `--reads=400`: SPH 0x08, SPL 0xEC with sp=0x8EC at the guest's
`in r22,0x3E` sites); not a function pointer stored in the image (no word, no byte pair and no
`ldi r30/r31` pair in 101STARS.HEX builds 0x22C4, and none builds 0x21D7 except the pair at byte
0x6B49 = the tail of the `.data` load image), so both callee addresses are **computed** at runtime;
not the host rebuild (rebuilding `~/Arduino/gb/_101starships` with `arduino-cli --fqbn
arduino:avr:uno` gives 23766 B, md5 `b08e7684…`, not the corpus 27476 B `326a8f39…`, and it does
not show the symptom, so it cannot name corpus symbols); not the golden engine as reference on the
interrupt axis (golden takes **no** interrupts: `v16=0 v20=0` every frame, we take 276/772 in frames
0-1); not LPM (the 2026-11-27 block above: our flash reads equal the loaded image on every form the
corpus uses); not the `.data` copy (verified byte-for-byte against flash 0x6A30 on both sides);
not trampolines/nested functions (Harvard: code fetch is flash-only); not a missing settings page
(both engines take the same `readSettings` else branch).

**Measured 2026-11-27 (host, synthetic LPM program + per-frame `--peek`/`--sramdiff` on both
engines): the LPM path is not it, and frame 0 is the frame that diverges.**

*LPM is faithful.* Three hand-written guest programs (`/tmp/gb101/{lpmsum,pgmsample,lpmforms}.s`,
assembly at flash 0, no startup: read flash bytes with LPM, store them at SRAM 0x200,
`--peek=0x200,…`): our core returns the loaded image byte-for-byte at 0x0000/0x0020 (the
program's own `11 F0 …`) and 0xFF at every gap (`memset(flash, 0xFF, …)`, `src/ihex.c:181`,
plan.md §6.1), golden returns its own decoded image at the same addresses. The sum program
(`lpmsum.s`, 32768 `lpm r0, Z+` reads) is **not** a usable test and that is the finding: the plain
form never advances Z in either engine, so its total (ours `0x3FC0`, expected `0x7F65FB`) is
meaningless — which is what led to the per-address forms test. So on the forms the
corpus uses — 81 `lpm Rd,Z` (0x9004) + 31 `lpm Rd,Z+` (0x9005), **zero** plain `lpm` 0x95C8 —
our flash reads match the image exactly. Deviation recorded while measuring: the plain `lpm`
(0x95C8 = `lpm r0, Z+`) does **not** post-increment Z in our core (`src/cpu.c:1523` increments
only nibble 5), the datasheet's LPM row says `Z+`; golden is identical (measured: Z stays
0x0090 after a plain `lpm` at Z=0x90 in both engines), and the corpus contains no 0x95C8 word,
so it is not F14's cause. Do not re-derive it as one.

*The guest's own init is right.* `.data` verified byte-for-byte against its flash image (the
`lpm r0,Z+ / st X+,r0` loop at byte 0xDB0): `101STARS`
`--peek=0x100..0x11C` = `071C0000 00010080 01650000 49480030 43534847 3A45524F 4D414700 564F2045`
on **both** sides, equal to the file's bytes.

*Correction, measured 2026-11-28 (`--watchaddr=0x124,0x128,0x12c`): the `.data` image is **292 bytes,
SRAM 0x0100..0x0224**, not 36.* The startup's copy loop ends where its own `cpi/cpc` pair says
(`ldi r26,0x00; ldi r27,0x01` = start 0x0100; `cpi r26,0x24; cpc r27,r17` with `r17=2` = stop at
0x0224), and the clear-bss loop runs 0x0224 → 0x071C (`cpi r26,0x1C; cpc r27,r18` with `r18=7`). So
`__data_end = 0x0224`, `__bss_start = 0x0224` and **`__bss_end = 0x071C` = the heap start** — which is
also why the delay loop's cycle counter sits at 0x0714, the tail of `.bss`. The copied bytes are the
title's initialised strings, and the copy is identical on both engines (ours writes 4F 4D 50 4C /
45 54 45 21 / 00 53 68 69 into 0x124..; golden's `--watchaddr` leaves the same words). The "36 bytes
at 0x100..0x123" above was read off the loop's start, not its end. What that opens: the app's heap is
0x071C..(SP−1) — with our `SP range 0x8A4..0x8FF` that is ~390 bytes, while golden's frames sit higher
(`SP=8C2/8C4/8CD/8B6/8CF`), i.e. golden keeps ~18 more bytes free at the same moment. On a 2 KB part
with 292 bytes of `.data` and 1272 of `.bss`, a failed `new`/`malloc` (return 0) is a live mechanism,
and a null `this` is exactly C-B's shape: the callee at word 0x22C4 entered by icall with base 0, whose
`base+0x7E/0x7F/0x80/0x86` stores land on TCCR1A/TCCR1B/TCCR1C/TIMSK2 — the chip's own data-space I/O
window (`sts 0x0081` = TCCR1B, see the C-E block). Next measurement, both engines, frames 0-6: watch
the malloc bookkeeping at the heap start (`--watchaddr=0x71c,0x720,0x724`) and the SP low-water per
frame; the title's own `.data`/`.bss` map is now known, so a null allocation is checkable in the bytes.

*That measurement came back empty, and what it leaves is sharper.* `--watchaddr=0x71c,0x71e,0x720`
(malloc's free-list head sits at `__heap_start` = 0x071C) changes **nothing** in frames 0-5 on either
engine — the app allocates nothing in this window, so the null `this` is not a failed `new` here. Then
the executed-call census: `tests/probe_restart tests/games/101STARS.HEX 6 8=256 20=0 --stream=0,5` vs
`node tests/golden/golden_trace.js tests/games/101STARS.HEX 30 42 6 0 5`, taken as sets of CALL targets
(words): **ours 52 targets, golden 20, and the two sets are disjoint**. Golden spends frames 0-5 calling
the cluster 0x1EF2/0x1F08/0x1F0C/0x1F0F/0x1F12/0x1F18/0x1F1B/0x1F1E (a table-like run of 3-word-spaced
targets: the drawing/menu dispatch that produces its `lit=1032`) plus 0x06F7, 0x1C0F, 0x218E, 0x2196,
0x21C2, 0x22BF, 0x232F, 0x2A61/0x2A67/0x2A69, 0x2B9F, 0x2BDB. We spend them in the display/SPI cluster
0x1C00/0x1C07/0x1C25/0x1C36/0x1C7B, the trampoline pair 0x1BAA/0x1BE1, and the delay helpers
0x2059/0x206D/0x2131/0x224C/0x2A4E. Two engines, same image, same `.data`/`.bss`, no shared routine in
six frames: the split happens *before* frame 0 ends, and the census is the tool that names it. Before
trusting the diff, normalize the convention (print targets as bytes on both sides and re-diff) — a
disjoint pair of sets is exactly what a convention bug looks like, so check that first.

*The census is explained by the reset decode, and that is the finding to carry forward.* **2026-11-30 update:
that landing bug is corpus-wide, not 101STARS-only — golden lands +15 words past the `jmp` target on all six
ROMs (+63 on a hand-built target); our core lands exactly on Binutils' target in all seven cases → §F15
(table + repro commands).** Both engines
print word addresses, so the sets are comparable; what is not comparable is the **first instruction**.
The image's reset word is `0C 94 CC 06` = `jmp 0x06CC` (the avr-libc `__start`: copy .data 0x0100..0x0224
from flash 0x6A30, clear .bss 0x0224..0x071C, call the ctors at byte 0x63F2, then `main`). Golden's
`jmp` decode lands at **0x06DB** = byte 0xDB6 = *inside the .data copy loop* (`cpi r26,0x24` at 0xDB4,
`cpc r27,r17` at 0xDB6, `brne -10` at 0xDB8 → back to the `lpm r0,Z+ / st X+,r0` pair at 0xDB0), so
golden enters the startup mid-loop with registers it did not set (its frame-0 first step shows Y=0x08FF,
Z=0x6A3A) and skips the loop's setup. Every downstream path — which constructor runs with which
registers, which routine the title reaches in frame 1 — follows from that. The disjoint call sets are
therefore **expected**, not a tool bug: golden's app is a different app from frame 0.

That demotes golden on this axis (plan.md's order: hardware > golden > invent) and leaves the hardware
question as the one that decides F14: **on a real Gamebuino, does 101STARS draw its title, and after how
much real time?** The ledger's own timing measurement says the guest spends ~1000 Timer0 ticks per
EEPROM byte in the startup delay loop (our counter: 16 ticks/frame → ~62 frames = ~1 s of emulated time
per byte), and the 3000-frame host run (50 s of gameplay) shows `lit=0`, `mode=blank` and a landing at
PC 0 at frame 1966. So the device observation to ask for is a *long* run of this title — well past the
60 s log budget (doc/device_runs.md), ideally with the key pressed at the start — and the answer decides
whether our core is faithfully slow (and F14 is "the title takes minutes, the log window is too short")
or faithfully stuck (and F14 is a real state bug to keep hunting in C-B).

*Frame 0 is where the app state splits.* `tests/probe_draw tests/games/101STARS.HEX 2 8=256 20=0
--peek=…` vs `node tests/golden/golden_trace.js tests/games/101STARS.HEX 30 42 2 --peek=…` (frame 0
end, 32-bit LE words): equal at 0x4A4 `0DAC0000`, 0x4A8 `0E740DDE`, 0x4AC `00000F3C`, 0x4D8
`00000219`, 0x4F8 `0001FF01`; **ours zero where golden is filled**: 0x4B0 `01000001`/0,
0x4BC `0BAD0B4E`/0, 0x4C4 `00000900`/0, 0x4CC `0BB50000`/0, 0x4D4 `04000000`/0, 0x4DC
`00000604`/0, 0x4E4 `0f100b0d`/0, 0x4E8 `0x2500250e`/0, 0x4EC `28002800`/0, 0x4F0 `02200800`/0,
0x4F4 `010c1504`/`01000000`, 0x500 `00003118`/`00002D14`. Golden's values are 16-bit *flash*
pointers (0x0B4E, 0x0BAD, 0x0BB5) plus small ints = the Sound-class pattern/instrument state the
app fills in `setup()`; ours never fills them. Frame 0 ends at PC `0x731` (our core, still in the
app's early code) vs `0x1F13` (golden, in the loop), and golden's `lit` goes 0 → 1032 at frame 1
while ours stays 0 through frame 3.

*The I/O-window writes are ours alone.* `--sramdiff` per frame, counted by 256-byte block: we write
in block 0x000 (data 0x00..0xFF = register file + I/O + extended I/O) **255 bytes in frame 0**,
147, 251, 205 in frames 1-3; golden writes **0** bytes below 0x100 in any frame. That is C-B's
pointer (base 0) landing in the I/O window, and it is measurable from frame 0.

*C-B, named.* The register path is the routine entered at **word 0x22C4** (byte 0x4588): prologue
pushes r8-r17/r28-r29, `movw r28, r24` (Y = arg), then 32-bit stores at base+0x7E/0x7F/0x80 and
reads at base+0x4E/0x53/0x86/0xAA with `Z/Y = base-0x1AC`, `-0x18C`, `-0x190` (byte 0x4628-0x4692:
`movw r30,r28; subi r30,0xAC; sbci r31,0xFF`; `subi r28,0x8A`) — a ~428-byte frame reached through a
pointer argument, 32-bit division helpers (`call 0x5484/0x549C`). Watched on both engines
(`--watchpc=0x22C4,0x2339` vs golden's 7th positional `22c4,2339`): **frame 0 is identical**
(Y=0x048A, Z=0x0508 = Y+0x7E, X=0, SP=0x08CF, r24:r29 = 0,0,0,0,0x8A,4); from frame 1 we enter it
with **Y=0x0000, Z=0x007E** (base 0 → the stores land at data 0x70/0x7F/0x80/0x86) and we enter it
many times per frame while golden enters it **once in six frames** with the frame-0 registers. The
caller's Y at the entry is 0x08DB in frame 0 and **0x00DB** in frames 1+ — the 0x800 bit of a stack
address is gone (0x8DB−0x800), so a pointer of the app's loses its high byte in frames 1+.
No `call`/`rjmp`/`jmp` in the image targets 0x22C4; the only indirect sites are icall words
0x238F (never executed in frames 0-10; it is `ldi r24,0x1D; ldi r25,0x02; ldi r30,0xFE;
ldi r31,0x3F; icall` = a call to **word 0x3FFE**, the erased tail = F2's shape), 0x2C1E (not
executed) and 0x2C5A (executes with Z=0x21D7 constant, Y = 0,1,2 counter, X=0x04D9), ijmp words
0x2C3E/0x2C74/0x2C7D (Z=0x21D7, Y=0x04D8, r14:r17 = 0x04E2…) and 0x2D07/0x31FC/0x34FA (one wild
entry: Y=0x0D96, Z=0x1B88). So the callee is reached through a **function pointer**, not a call, and
the callee-entry stack bytes are saved registers, not a return address. Trampolines/nested functions
are out: the AVR is Harvard (code fetch is flash-only), so no self-modifying stack code is possible.

*The settings-page axis, from the library source.* `~/Arduino/libraries/Gamebuino/settings.c:45-60`:
`START_MENU_TIMER 255`, `SETTINGS_PAGE = (const char *)(0x7800-128)` = 0x7780, `SETTINGS_TOKEN
0xC001`, `OFFSET_CONTRAST`, `OFFSET_START_MENU_TIMER 31`. `Gamebuino.cpp:526-561` (`readSettings`)
reads the whole block when `pgm_read_word(SETTINGS_PAGE) == SETTINGS_TOKEN` and takes the defaults
(`SCR_CONTRAST`, `START_MENU_TIMER`) in the else branch; **`Gamebuino::titleScreen` (line 90-91)
draws nothing at all unless `startMenuTimer` is non-zero**. The corpus image ends at 0x6B53, so the
page is erased flash (0xFF, token mismatch) for us and 0x00-padded for golden — both take the else
branch, so this axis does not separate us from golden; the device's `Set VOP = 116` (contrast 52)
matches neither default (60 → 124; `constrain(255,30,80)` = 80 → 144), so the device app read a
settings page our image does not contain. Kept as a device-side difference, not as the host repro.

Tool fixed while measuring: `tests/probe_restart --watchpc` printed only **one** stack byte (the
first `sprintf(&stack[0], "%02X")` terminated the string at index 2), so the callee-entry stack was
unreadable; now 8 bytes.

*The truncated pointer is not an SPH read.* `tests/probe_irq` grew a `--reads=<n>` census
(`tests/probe_irq.c:note_read` — a read hook at SPL/SPH/SREG that mirrors ctx.c's special case and
logs the value the guest gets). On 101STARS: `R pc=0x2B9A read SPL -> EC`, `R pc=0x2B9B read SPH ->
08`, `sp=0x8EC` — the guest reads the **full 12-bit SP** at the `in r22,0x3E` sites, so the
`0x08DB → 0x00DB` frame pointer in frames 1+ is produced by the app's own arithmetic/memory, not by
a narrow SPH read. (Attaching a read hook bypasses ctx.c's SPL/SPH/SREG special case —
`src/ctx.c:89-101` serves it only when no listener claims the address — which is why the hook
recomputes the same value.)

**Candidates, in the order the evidence puts them:** **C-A** the CE/DC state of the picture
transfer (why does the update loop run with CE high and DC low from frame 2 — the CE/DC/RST
write PCs in frame 0 are `pc=0x5716`/`0x5786` (byte) via `pc=0x2B8C`/`0x2BC4`, and the frame-2
stream is the same code with the pins in the other state); **C-B** the register-restore path
at `pc=0x233B..0x2349` (what function is it — `System::sleep`/`display(false)`? — and why does
its pointer arithmetic reach the I/O window: is the title's data structure address computed
from something we compute differently?); **C-C** Timer2 unmodelled (F9) as the source the
title is polling. Next step (narrowed by the 2026-11-27 block above): **name the callee at word
0x22C4 and the site that enters it with base 0** — its base is identical to golden's in frame 0
(Y=0x048A, Z=0x0508, SP=0x08CF) and 0 from frame 1 on ours, the caller's frame pointer loses its
0x800 bit (0x08DB → 0x00DB), and we enter the routine many times per frame where golden enters it
once in six. Read the app's own frame-pointer words across the frame-1 boundary on both sides
(`probe_draw … --peek=<caller frame words>` vs `golden_trace.js … --peek=<same>`, and
`--watchpc=0x22C4` for the entry registers), which is the F12 recipe applied one frame earlier.

*Measured 2026-11-28 (host): the golden harness was reading SRAM 256 bytes low, the transfer
encodings in both probes were dead, and the spin has a name.*

**Harness bug, and what it invalidates.** The twin's `sram()` helper indexed
`AtmelContext.RAM[a - 0x100]`; the engine indexes RAM **by address** (`AtmelContext.js:113` builds
`R = range(0, NumRegs + NumIO + RAMSize)`, `AtmelProcessor.js:174` reads `RAM[Z.get()]`, the
harness's own `--peek` uses `RAM[a]`, and the `.data` copy at 0x100 peeks byte-for-byte). Every
stack byte and SRAM word printed through that helper was read **256 addresses below** the one
asked for — including the callee-entry stack dumps quoted above. `--peek` and `--sramdiff` were
already direct-indexed, so the `.data` verification and F12's SRAM diffs stand; the
`--watchpc`/`--watchaddr` lines on the golden side are only trustworthy from this fix on.

**Encodings measured, not remembered.** A plain `avr-gcc -O1` ISR ends in bytes `18 95` =
`reti`, so **reti = 0x9518** (the engine's own table row `src/cpu.c:184` agrees); **ret = 0x9508**;
**icall = 0x9509** (the 0x9405 both probes tested first is not an ATmega328P opcode at all), and
0x95F8 is the legacy `spm Z+`, reserved here — the image contains 0x9518 ×2, 0x95F8 ×0. The probe
counters were therefore matching nothing: the same 5-frame run that printed `RET=0 RETI=0 ICALL=0`
now prints `RET=14656 RETI=1097 ICALL=60`. Vector axis closed the same way: avr-libc `_VECTOR(N)`
= 2·N words, so word 0x16 = `_VECTOR(11)` = Timer1 COMPA and 0x20 = `_VECTOR(16)` = Timer0 OVF —
the core's table is right.

**The two engines do not start at the same word.** The image's reset word is `0C 94 CC 06` =
`jmp 0x06CC`; our core jumps to word **0x06CC**, golden's `jmp` decode lands at **0x06DB** (15
words into the same startup). So event streams cannot be aligned from event 0, and golden's
startup executes strictly less code than ours.

**The callee at 0x22C4: the frames under the spin are the startup frames.**
`tests/probe_restart tests/games/101STARS.HEX 3 8=256 20=0 --watchpc=0x22C4` — frame 0:
`SP=08D1 X=002A Y=08DB Z=0AFA r24:r25=8A:04 stack=04 D8 04 E2 04 AF 04 94`; frames 1+:
`X=0000 Y=00DB Z=049A r24:r25=00:00`, **the same 8 stack bytes**. Those bytes are return
addresses in words 0x04D8/0x04E2/0x04AF/0x0494 (bytes 0x9B0/0x9C4/0x95E/0x928) = the `.init` /
constructor region below the app start (word 0x6CC): the call chain under the spin never changes
from frame 0 to frame 3, and it is the app's **startup**, not its loop.

**Where the frame pointer loses its high byte.** `--ywatch` (new probe leg: every transition of Y
across the 0x100 boundary, with PC + opcode + SP + X/Z + r24:r25). In frames 1-7 the Y<0x100
transitions are `pop r29` (0x91DF) at words **0x2BC6, 0x220B, 0x2BF1, 0x2B92** — epilogues that
restore a saved frame pointer, reading **0x00** where frame 0 read 0x04. The app-level one is word
0x220B (byte 0x4416), the epilogue `pop r29 / pop r28 / pop r16 / ret` of the routine whose body
is the `ldd r24,Y+10 … std Y+10,r24` struct at bytes 0x43C0-0x441C: `Y (frame pointer) = 0x00D8
(< 0x100, was 0x04D8) after PC=0x220B 91DF pop: SP=0x08CF X=04D9 Z=FFFF r24:r25=01:00`.

**The spin is a Timer0-timed delay loop, not an EEPROM access.** Frame-0 stream histogram (3
frames): `CALL 2A4E ×2501`, `CALL 1C00 ×522` (the SPI transfer), `CALL 2996 ×261` (= w22, the
Timer1 ISR count). Word 0x2A4E = byte 0x549C = `in r19,SREG / cli / lds r24..r27 from SRAM
0x0714..0x0717 / in r18,0x26 (PINC) / sbis 0x15,0 (TIFR0 · TOV0) / adiw r24,1 / adc r26,r1 / adc
r27,r1 / out SREG,r19 / ret` — avr-libc's cycle-measured helper: it times itself on the **Timer0
overflow flag** with a 32-bit counter in SRAM 0x714. Its caller (bytes 0x54E2-0x5522) is
`call 0x549C; movw r28,r22; if (r12:r15 == 0) → out; call 0x5DC8 (__tablejump); call 0x549C; sub
r22,r28; cpi r22,0xE8; sbci r23,0x03; brcs back` — it loops **until the measured span reaches
1000** and only then decrements the 32-bit counter r12:r15. `--watchaddr=0x714` counts the
increments: ~16/frame on ours (each at pc 0x2A2F), ~7/frame in golden (each at pc 0x0020 = the
Timer0 vector). The EEPROM module sees none of it: `eeprom w=0 r=0 … EEPE=0 EEMPE=0` across 3000
frames. So the guest is spending its frames in a software delay calibrated by Timer0 overflows,
at a rate set by the prescale the app programs.

**Long run, no title.** `tests/probe_restart tests/games/101STARS.HEX 3000 8=256 20=0` (50 s of
gameplay, 27 s wall): `lit=0`, panel `data=1008 frames=2 mode=blank ce_high=2256398`,
`CALL=6909521`, and **`reset-area landings=1 (first at frame 1966, PC=0x0000)`** — it does not
eventually draw; it spins and lands at PC 0 after 1966 frames.

**The frame-0 split, written per instruction** (`--watchaddr=<12 words>`, new flag on both engines,
same line format `A f=0 0x4BC 00000000->0BAD0000 @pc=0x1C22 SP=08ED Y=0101`): ours writes only
0x4F4 (a `std` at word 0x1C7C, Y=0x08DB) and 0x500 (`st`/`std` at words 0x2357/0x2358, Y=0x048A,
Z=0x0500; then `st` at 0x2B8B with Y=0x0503 in frames 1-2). Golden writes the whole set from
words 0x1BD3, 0x206A, 0x20BD, 0x2100, **0x1C22** (its object base there is **Y=0x0101**, the
.data/.bss region), 0x27B9, 0x23D5, 0x2339, 0x2879, 0x28C0 — a family of routines our core never
reaches. Golden's 0x500 = 0x00003118 (written at 0x2339), ours 0x00002D14.

**Candidates, updated:** **C-D (engine, TESTED 2026-11-28, measured out — see the C-D block at the
end of this entry)** the PC stack width: our core pushes 2
bytes for the return address (`src/cpu.c:1443` CALL, `:1457` ICALL, `:2020` interrupt entry) and
pops 2 (`src/cpu.c:1498-1501`); the ATmega328P with a 12-bit SP pushes/pops **3** (PC pair +
filler byte, filler at the top). Push/pop are self-consistent for the guest, so it bites only code
that reaches the stack through a *computed* pointer — which is exactly the shape item 6 shows
(`pop r29` of a saved frame pointer reading 0x00 where frame 0 read 0x04). **C-E (engine, TESTED
2026-11-28, REFUTED — see below)** the data 0x20..0xFF → I/O alias: it is not an alias, it is the
chip's map (`sts 0x0081` = TCCR1B in avr-libc's own output). **C-A, C-B, C-C unchanged.** Next step,
in this order: (1) **C-B** — name the routine at word 0x22C4 from the corpus library source
(`~/Arduino/libraries/Gamebuino` = Rodot/Gamebuino @ 599123a): a ~428-byte frame, 32-bit divisions,
stores at base+0x7E/0x7F/0x80 and reads at base+0x4E/0x53/0x86/0xAA, reached through a pointer
argument that is 0x048A in frame 0 and 0 from frame 1 → it reads like `Sound::play`/`playLoop` over a
Sound object, i.e. the app is calling a member function whose `this` has become 0; the question is
which store zeroes it, and the 12 watched words (0x4B0..0x500, `--watchaddr=`, both engines) are its
body. (2) The **Timer0 tick rate** the delay helper measures: our counter increments 16×/frame,
golden 7×/frame, and `src/timer.c:103`'s table is golden's (`{0,1,8,64,256,1024,1,1}` — selects 6/7 =
1), while the ATmega328P's Timer0 selects 6/7 are /128 and /32; measure `TCCR0B`/`TCNT0`/`TIMSK0`
with `tests/probe_irq tests/games/101STARS.HEX 6 8=256 20=0 --writes=100000` and print the same in
`golden_trace.js`, per frame.

**C-D measured out (host, 2026-11-28, engine change implemented, measured, reverted).** The 3-byte
PC frame is datasheet-true, so I implemented it in `src/cpu.c` (a `gbuc_push_pc`/`gbuc_pop_pc` pair
behind `GBUC_PC_PUSH3`, used by CALL/RCALL/ICALL/interrupt entry/RET/RETI: push high, low, then the
filler, pop the word at SP+1/SP+2 with SP += 3) and measured it against the gate. Result: the corpus
gets **worse**: blocks.hex halts at `PC=0x2E03 (word) opcode=0xFFFF illegal=1` (frame 600, stalls=523)
with `SP range 0x112..0x8FF` in a 120-frame probe run (baseline: clean, `lit=986`), moumou.ino.hex
halts at `PC=0x0094 (word) opcode=0x0004 illegal=1`, 101STARS halts on the undecoded word 0x0003, a2k
stays at 0x3FFE — `board_test: 481 checks, 12 failures` vs the baseline 2. The width is self-consistent
for the guest (push and pop match), so all it does is shift every stack address by the number of live
call frames — which reshuffles where these titles' wild pointers land. Reverted (engine back at the
2-byte layout, gate back to 2 failures). What that buys: C-D is not F14's cause, and it is not free to
adopt — it is a corpus-visible change that needs the wild-pointer behaviour explained first (C-B), not
the other way round.

**C-E refuted (host, 2026-11-28): the data 0x20..0xFF → I/O alias IS the hardware map.** avr-libc's
own addressing settles it — compile for the 328P and disassemble (`avr-gcc -mmcu=atmega328p -Os -c`
on writes to `TCCR1B`, `TIMSK2`, `TCNT1`, `TCCR1A`, `PRR`, `ADCH`): `sts 0x0081` (TCCR1B),
`sts 0x0070` (TIMSK2), `lds 0x0084/0x0085` (TCNT1L/H), `sts 0x0080` (TCCR1A), `sts 0x0064` (PRR),
`lds 0x0079` (ADCH): `TCCR1B = _SFR_MEM8(0x81)`, `TIMSK2 = _SFR_MEM8(0x70)`. The LDS/STS window of
the whole I/O space **is** data 0x20..0xFF (= I/O + 0x20), which is exactly the handoff §6 map the
port verified, and SRAM starts at 0x100 (`RAMSTART 0x100`, `RAMEND 0x8FF`), so the two never collide.
Implementing the 0x20-0x80 / 0x161-0x1C7 split I had hypothesised (behind a `GBUC_DATA_IOMAP=1`
scratch knob) breaks the title immediately: `tests/probe_restart tests/games/101STARS.HEX 30
8=256 20=0` → **`reset-area landings=773`, first at frame 0**, `SP range 0x8F9..0x8FF`, panel
`data=0` — the boot sequence re-runs because the registers C compiles to are no longer reachable.
Knob removed with the experiment (`git checkout src/ctx.c`). Item 2's base-0 stores therefore land on
TCCR1B/TIMSK2 **on real hardware too**: the app writes to data 0x81 and the chip writes TCCR1B. That
moves C-B (why is the pointer 0) to the front, and takes the "our alias kills the tick" story off the
ledger.

**The press masks were never A (host, 2026-11-28). The whole "presses change nothing" ruling is
void.** `tests/probe_restart` takes `frame=bits` as a joypad **mask**, not a bit id: `pad_at()`'s value
feeds `gbuc_keys_update()`'s bitmask. So every mask in this ledger pressed a different key — `8` =
bit 3 = **START**, which `input.c:57` maps to no Gamebuino key at all; `2` = bit 1 = Y (no key);
`30` = bits 1..4 = Y+SELECT+START+UP; `256` = bit 8 = **BTN_A = PD4**, and the default script (no
mask args) is the only one that presses A (`add_press(30, 1 << GBUC_PAD_A)`). Proof, with the PINx
census now carrying both accumulators (`obs=` is the OR, useless for a press: a bit that goes 1→0
leaves an OR at 1; **`low=` is the AND, and a bit the guest ever read LOW shows as 0**):
```
$ tests/probe_restart tests/games/101STARS.HEX 400 8=100      # the ledger's "A"
  pin r=1164/1161/1755 obs=FF/FF/FF low=DE/FB/B7   # PIND bit 4 never LOW -> A never seen
$ tests/probe_restart tests/games/101STARS.HEX 300 100=256    # A, correctly
  pin r=872/869/1317  obs=FF/FF/FF low=DF/FB/E7    # PIND bit 4 LOW: the app DID read A
  frames=300 lit=0 panel data=504 mode=blank ce_high=224378  # and the panel is still blank
```
So the input axis is measured **not** to be F14's gate on host: with A held from frame 100 the app
reads it (`low=` bit 4 = 0) and the picture is still 504 bytes in one frame, `lit=0`, `mode=blank`.
**Confirmed on hardware 2026-11-30**: the 101STARS device logs print `keys: B=00 C=00 D=10 -> PINB=DF PINC=FB PIND=E7`
(6× in `…-new-emu2.txt`, 9× in `…-new-emu3.txt`), i.e. the same PD4-low read happens on tg5040 and the panel is unchanged
(`frame 186: … 0 lit, vop=96, data=504, 1 frames sent`). Device-side reading rule: presses are recorded by the `keys:`
change lines; `pad=` in a perf line is a once-per-60-frames instant (§F6), so `pad=0x0000` is not a lost press.

**The routine map, named (host, 2026-11-28).** Two naming methods were tried; the mechanical one
fails and is recorded so nobody repeats it: rebuild the app with `arduino-cli compile --library
~/Arduino/libraries/Gamebuino` (it needs `libraries/` as the package root; a copy of tree A + its
`Arduino.h` in `~/.arduino15/packages/builtin/hardware/avr/1.0.0/` works, version dir must not
contain `-`) and match names to the corpus by *byte-identical function bodies* — 46 of the image's 116
functions matched, **all of them avr-libc** (`_udivmodsi4`, `_divmodsi4`, `__pro_saves/__pro_ret`,
`_udivqsi4`, `pow10`); not one Gamebuino/Arduino/Print function did, because the rebuild is a
different build. What works is **call-census + corpus source shape**, and that is how the image is now
named (all byte addresses; `avr-objcopy -I ihex -O binary` then `avr-objdump -b binary -m avr5 -D`;
call sites = regex over `0e 94 <word & ff> <word >> 8>`):

| byte | named | how |
|---|---|---|
| `0x549C` | `micros()` | reads `TCNT2` twice (`in r18,0x36; in r19,0x37`) + prescaler maths + `mulw` |
| `0x54E2` | `delay()` | `delay.h:50` inlined: `__udivmodqi4(16000000, ms)`, MSB≥2 → loop over the 4-byte form |
| `0x572A` | `digitalWrite()` | Arduino: reads the PROGMEM pin tables, `sbi/cbi` on the computed port bit |
| `0x3800` | `Display::spi_transfer()` | `out 0x2e,r24` = **SPDR**, then `in r0,0x2d; sbrs r0,7; rjmp` = the **SPSR.SPIF** poll — this is the frame-end PC 0x1C02/0x1C04 the ledger watched |
| `0x380E` | `Display::write/command` shape | `ldd r24,Y+14`/`+15` = the Display field offsets in the corpus-era library |
| `0x5884` | `Print::write(flash string)` | per char: `lpm`, `Z-0xFFFF` = the PROGMEM length, `ld Z,[this]` = the **vtable** (the image has `_ZTV7Display` in .data, confirmed in the rebuild's `nm`), `icall`, sum of bytes written in r28:r29 |
| `0x46E4` | **`Gamebuino::changeGame()` tail** | `while(1){ buttons.update(); if (buttons.pressed(BTN_A)) break; delay(50); }` (`Gamebuino.cpp:516-524`): `ldi r22,0x04` = `BTN_A` = `D4`, `rcall 0x54e2` with `r24=0x32` = `delay(50)`; **1 call site: byte `0x49B2`** |
| `0x384A` | `Display::clear()` | clears 504 bytes at `_displayBuffer` 0x0511 (= 84×48/8); 2 call sites |
| `0x4588` (word **0x22C4**) | a `Gamebuino::update()`-shaped routine: calls `Display::clear`, `micros()` ×2, `__udivmodsi4`, the flash-string writer, and reads 32-bit fields at base+0x4E/0x53/0x70..0x7F | 346-byte frame, the ledger's base-0 callee |

The image also contains the loader strings `"No SD card"` @0xA7E, `"LOADER"` @0xA8F, `"Flashing"`
@0xAA4, `"DON'T"` @0xAB4 → the SD/changeGame path **is linked in**, so the device log's blank panel
after `gb.begin()` ran twice is the loader path, not the title path (see below, host ≠ device).

**Object map, from the rebuild's own `.bss` (`avr-nm -n`):** `_displayBuffer` and `gb` are adjacent, the
buffer before the object; in the corpus the clear loop's buffer starts at 0x0511 and the frame-0 base
is 0x048A → **0x048A is `&gb`** (135 B), and the 32-bit fields the routine at 0x22C4 reads at
base+0x70..0x7F are inside `gb`'s later members (`gb.sound`; the frame-0 peek at 0x4A4/0x4A8/0x4AC is
4-byte values, and golden fills 0x4B0..0x500). `Display`'s own field offsets are the rebuild's DWARF
(`avr-readelf --debug-dump=info`): Print base 0, `fontWidth` +4, `persistence` +6, `fontSize` +8,
`cursorX` +9, `contrast` +11, `frameCount` +12, `sclk` +13, `din` +14, then `dc, cs, rst`, the four
port pointers and masks — i.e. the panel's `dcport/dcpinmask` live at gb+0x28..0x31, and `--peek=48a`
reports **0x00000000 at 0x48A, 0x496, 0x498, 0x49A, 0x4A2 in every frame 0-3**: the object's fields
are zero at the end of frame 0, which is why `digitalWrite` is called with pin **0** (PD0 → the
PORTD writes at the same PCs that write PORTC, 31/37 in 4 frames) and why PORTC's DC bit (0x04) is
**never** set in 16 082 PORTD writes and 86 PORTC writes.

**Where the frame-0 base comes from (new probe leg `--findptr=`).** `probe_restart
--findptr=0x48a,0x04,0x8a04,0x048a` over 6 frames finds **one** SRAM copy: a single stack slot at
**0x8E3**, frame 0, written at frame 0 by PC 0x34A2 (word). Nothing in .data/.bss holds 0x048A, so
the base is passed **by value** — which is consistent with the ledger's `pop r29` reading 0x00 where
frame 0 read 0x04, and leaves C-B as "the callee is entered with 0 by a caller whose saved pointer is
gone", not "a global pointer got zeroed".

**Host ≠ device, measured:** the changeGame tail (byte 0x473C = word **0x239E**) **never executes**
here: `tests/probe_restart tests/games/101STARS.HEX 40 100=256 --watchpc=0x239e` prints 0 entries in
40 frames, while the device log has RST pulsed twice (twice `gb.begin()`, i.e. the tail's
`settings=0; begin()` after the break) and transfers stopping after frame 5. So the device run is in
the loader tail and the host run is in the title/frame loop — the two are **not** in the same place.

**Build rule earned the hard way (it invalidated one measurement, and it is in AGENTS' spirit):**
`make EXTRA_CFLAGS=-D<knob>=1` does **not** recompile anything — the objects are current against the
sources, so a knob flip needs `make clean` first, and the dev probes link the library objects, so they
need relinking (`make tests/probe_restart`) too. My first C-D numbers (`101STARS unchanged`) came from
a probe binary that still held the pre-change objects; the gate numbers (12 failures) were real
because `tests/run-tests.sh` rebuilds. Re-measured with clean rebuilds, the numbers above are the
true ones.

**The base-0 chain is traced to a named site; both stack-width candidates are measured out (host,
2026-11-28 — C-B progress, no engine behaviour change: the two knobs below are default-off).**

*Tools earned* (`tests/probe_restart`): `ret2=`/`ret3=` on every `--watchpc` line name the caller under
this core's 2-byte PC push and under the 328P's 3-byte push; `prev=` prints the 10 PCs that lead to the
watched PC (slot 1 is the instruction that landed there, so a call site is named by its fall-through);
`--watchy=<val>` logs every step that SETS Y to that value, with its prev chain; the `stack ledger` line
counts PUSH (0x9200..0x921F) and POP (0x9000..0x901F) against the call/return net. The `--watchpc` lines
also print **r18:r23** on both engines now (the argument registers of an avr-gcc call site — that is what
names what a caller passes).

*The entry to the base-0 routine, named.* The routine at word **0x22BC** (byte 0x4578: push r8..r17,
r28, r29, then `movw r28,r24` = the object base) has **exactly two** call sites and no indirect entry
(`0e 94 bc 22` at bytes **0x327E** and **0x4838**; zero `jmp` sites): 0x327A is
`ldi r24,0x8A; ldi r25,0x04; call 0x4578` = a **constant &gb** (the frame-0 entry), and 0x4834 is
`ldd r24,Y+8; ldd r25,Y+9; call 0x4578` = the base **read from the caller's frame slot**. `prev=` shows
frames 1+ arriving through 0x4838 with **Y = 0x00DB**, so the base is read from data 0x00E3/0x00E4 = the
register file → 0. The caller is the title-screen-shaped function at byte **0x4766** (18-register
prologue; it calls the `buttons.pressed()` helper at 0x37C2, calls **0x46E4 = the changeGame delay(50)
tail** at its only call site 0x49B2, and jumps back to its 0x4820 loop).

*Where Y = 0x00DB comes from.* `--watchy=0xdb` catches `pop r29` (0x91DF) in epilogues at words
**0x1F35, 0x2BC6, 0x2C61, 0x2CA0** setting Y to 0x00xx with the **low byte correct**
(`Y = 0x00C2 (was 0x08C2) after PC=0x1F35 91DF pop: SP=0x08C8`, frame 1; the same shape at 0x2BC6 in
frame 2; frame 0 has no such event). `--watchaddr=0x8c8` names the writers of the slot those pops read
in frame 1: pushes from words 0x2131-0x2134 (byte 0x4262) with Y = 0x04D8, and from words **0x21D7 /
0x21D8** (byte **0x43AE**) with **Y = 0x0000/0x0001/0x0002**, entered by the `icall` at word **0x2C5A**
(byte **0x58B4**) with `Z = 0x21D7`, `r24:r25 = 0x04D8` (a **valid** `this` = gb+0x4E) and `X = 0x04D9`.
Byte 0x43AE is an object method (`push r28/r29; movw r28,r24`, fields at Y+5/+8/+9/+10, `cpi r22,0x0A`
and `0x0D`, `mul` = the note→timer arithmetic), and 0x2C5A sits in the **vtable dispatch loop at byte
0x5884** (4 call sites) whose loop counter lives in **r28:r29 (Y)**. A legitimate counter is therefore
what the epilogue pops into a caller's frame pointer; from then on that frame's `Y+8` is a register-file
address → base 0 → the I/O-window writes (TCCR1B = 0 → no sound) and the panel pin fields = 0 (CE high,
DC low, `lit=0`, `mode=blank`).

**C-D is closed on both variants (measured; knobs default-off; gate back at 2 board_test failures).**
`GBUC_PC_PUSH3=1` (3-byte PC frame for every CALL/RCALL/ICALL/interrupt, via `gbuc_push_pc`/
`gbuc_pop_pc` in `src/cpu.c`) moves the stack by 4 bytes and Y from 0x00DB to 0x00D8 and changes nothing
else: `r24:r25 = 00:00`, `lit=0`, `mode=blank`, `ce_high=88924`. `GBUC_IRQ_PC3=1` (3-byte frame for the
**interrupt entry alone**, RETI popping 3) gives byte-identical observables:
```
$ for k in "" -DGBUC_PC_PUSH3=1 -DGBUC_IRQ_PC3=1; do make clean; make EXTRA_CFLAGS="$k"; \
    make tests/probe_restart; tests/probe_restart tests/games/101STARS.HEX 120 100=256; done
  frames=120 lit=0 panel_bytes=504  CALL=279343 RET=281420 RETI=2969 ICALL=2076   (all three runs)
  stack ledger: PUSH=101209 POP=17389  register net = 83820                      (all three runs)
```
That ledger line is a fact worth keeping on its own: 83 820 more register pushes than pops in 120
frames while SP stays inside 0x8A5..0x8FF means the app's big save-sets are restored by **writing
SPL/SPH**, not by popping — the ISR wrapper at byte **0x530A** (`push r1; push r0; in r0,0x3f; push r0;
eor r1,r1; push r18..r31; call 0x52B6`) and the shared epilogue with **five `pop r0`** padding at byte
**0x3E60** are avr-libc's `__pro_saves__/__epilogue_restores__` shape. Slots in the 0x8C0 range
therefore legitimately hold counters, not saved frame pointers — which is what the measurement above
relies on.

**Golden-vs-us on that exact site (2026-11-28): the divergence is a VALUE, not a layout.** The golden
twin harness takes the same watch list, and its per-instruction hooks run only in the traced frame range
(`traceFrom traceTo` args), so the comparison frames are chosen from golden's own frame-end PCs
(0x22C3/0x22D2/0x22D5/0x22DD — inside the same routine):
```
$ node tests/golden/golden_trace.js tests/games/101STARS.HEX 52 42 60 50 51 22bc,22c4
  watch PC=0x22BC SP=08D9 X=000C Y=08DB Z=0504 r24:r29=138:4:12:0:219:8 stack=94 1E 24 DC 04 DD 04 FA
  watch PC=0x22C4 SP=08D1 X=000C Y=08DB Z=0504 r24:r29=138:4:12:0:219:8 stack=DB 04 D8 04 E2 04 AF 04
$ node tests/golden/golden_trace.js tests/games/101STARS.HEX 52 42 60 50 51 21d7
  watch PC=0x21D7 SP=08CD X=04D9 Y=04D8 Z=21D7 r24:r29=216:4:217:4:216:4 stack=03 8B 2C 04 D8 00 03 9D
```
Golden, frames 50-51 (lit=167..177, the title is drawn): enters word **0x22BC** with
**r24:r25 = 0x048A** (the base = &gb) and **Y = 0x08DB**, SP = 0x8D9; at the icall callee word
**0x21D7** it has **Y = 0x04D8** (a valid `this`). Our core in frames 1+ has **r24:r25 = 0x0000**,
**Y = 0x00DB** at 0x22BC/0x22C4 (SP 0x8D1, the same depth) and **Y = 0x0000/0x0001/0x0002** at 0x21D7.
Golden's stack word at its SP 0x8D1 is 0x04DB (a saved Y), ours is 0x04D8.

*Decode suspicion closed by measurement:* our MOVW is objdump-identical over the whole 0x0100..0x01FF
space — `d = 2*((w>>4)&0xF)`, `s = 2*(w&0xF)` in `src/cpu.c` — checked against
`avr-objdump -b binary -m avr5 -D` on `eb 01`=movw r28,r22, `c0 01`=movw r24,r0, `40 01`=movw r8,r0,
`77 01`=movw r14,r14, `f7 01`=movw r30,r14, `fe 01`=movw r30,r28 (the classic "movw r24.." mnemonics are
the same encoding, so the 0xff00/0x0100 table row is complete). The Y = counter at the icall is therefore
a value our core computed, not a mis-decoded pair move.

**The counter-Y is normal code, not corruption (host + golden, 2026-11-28).** The writer of our
Y = 0x0001 at the icall is named by `--watchy=1`:
```
$ tests/probe_restart tests/games/101STARS.HEX 3 100=256 --watchy=1
  frame 1: Y SET to 0x0001 (was 0x0000) by PC=0x2C5B 0FC8 add: SP=08D3 X=04D9 Z=FFFF r24:r25=01:00
  frame 1: Y SET to 0x0001 (was 0x00D8) by PC=0x220C 91CF pop: SP=08CA X=04D9 Z=FFFF r24:r25=01:00
```
Byte 0x58B6/0x58B8 are `add r28,r24` / `adc r29,r25` (objdump at 0x5898: `lpm r22,Z`,
`movw r14,r30`, `movw r26,r16`, `ld r30,X+ / ld r31,X`, `ld r0,Z+ / ld r31,Z / mov r30,r0`,
`movw r24,r16`, `icall`, `add r28,r24`, `adc r29,r25`, `movw r30,r14`, `rjmp 0x5898`,
and at 0x58BE `movw r24,r28` = the return value). That is `Print::write(flash string)`: **the counter of
bytes written lives in r28:r29 (Y) and is returned**, so a callee that pushes Y and pops it back
restores a counter — in both engines. Golden's Y = 0x04D8 at the same callee is the *same* counter, just
large (1240 chars printed); ours is small (0x00DB = 219), so "Y = 0x00DB with the correct low byte" is a
short print, not a damaged frame pointer. What follows from it (the base read from a frame slot that
holds a counter) is therefore a **path difference**, not a stack-layout difference.

**Golden does not run the function I had named as the title-screen caller.** Watching word 0x23B3
(byte 0x4766, the 18-register prologue that calls 0x46E4) in golden's frames 50-51 — where golden has
`lit=1032` — gives **zero hits**; golden's frame-end PCs in that window are 0x22C3, 0x22E7, 0x0707,
0x193D, 0x22DD, 0x1CD3, 0x22D5, 0x1CB2, 0x22D2, 0x2A42, 0x1D1D.

**The two harnesses are now comparable per frame (probe: the frame-boundary PC on its per-frame line,
the twin of golden's `frame N: PC=.. SP=.. lit=..`):**
```
$ tests/probe_restart tests/games/101STARS.HEX 8 100=256
  frame 0: PC=073C IRQ=276 w22=261 w32=15  SP=08AD..8FF  sent=504
  frame 1: PC=1F14 IRQ=772 w22=755 w32=17  SP=08A5..8DB  sent=504
  frame 2..7: PC=1F0F 1EE7 1F18 1C5E 1F08 21EA  IRQ=16/frame  SP=08B5..8DB  sent=504
$ node tests/golden/golden_trace.js tests/games/101STARS.HEX 52 42 60
  frame 47..59: PC=22C3 22E7 0707 193D 22DD 1CD3 22D5 1CB2 22D2 2A42 1D1D  SP=8C5..8EB  lit=167->1032
```
Both engines idle in the same app region (word 0x1C00..0x2420 = byte 0x3800..0x4840); golden's lit
grows and ours stays 0, and golden's IRQ/frame and SP band differ from ours
(ours 16 IRQ/frame, SP 0x8B5..0x8DB; golden's SP band 0x8C5..0x8EB).

**Per-frame trajectories and the same PC in both engines (host, 2026-11-28).** Frames 0-15, both
harnesses printing PC/SP at the frame boundary:
```
   frame  ours PC   golden PC  golden lit
     0    073C      1F13        0
     1    1F14      1C01     1032  (golden draws the title here; ours: sent=504, lit=0)
     2    1F0F      2A44     1032
     3    1EE7      1F18     1032
     4    1F18       701     1032
     5    1C5E      22F9     1032
     6    1F08       700     1032
     7    21EA      21AC     1032
   8..15  1F08 1F22 1F1B 1F10 1F12 1F08 1F1B 1F26   (ours: every frame ends inside words
        0x1F08..0x1F26 = byte 0x3E10..0x3E4C; golden: 1F1E 1F1A 22E2 1F24 1F1D 22C3 22C2 1F0B)
```
Ours is inside one routine at every frame boundary from frame 2 on, with SP pinned to 0x8B5..0x8DB and
16 IRQ/frame; golden walks the app. That routine (objdump 0x3E0C..0x3E5A) is a **drawing loop**: `ldd
r22,Y+4 / ldd r23,Y+5`, a 16-bit address build (`mul r24,r22`, `mul r24,r23`, `mul r25,r22`, adds from
r4..r7), `lpm r30,Z`, `ldi r31,0x00`, `and r30,r8 / and r31,r9 / or r30,r31 / breq` (skip if the masked
glyph byte is 0), `std Y+1/Y+2/Y+3`, `call 0xDEC`, then `inc r3 / rjmp 0x3e0c`.

The same PC in both engines, watched (`--watchpc=0x1f1a` = the `lpm r30,Z` at byte 0x3E34; golden's twin
watch list):
```
 ours   SP=08C2 Y=08C2 Z=0AE0 0AEF->0AF6 0B01 0B0C ...  r24:r25=0,1,2,3,4,5   X=0029
 golden SP=08C2 Y=08C2 Z=0AF7 0B01 0B0C 0B18 0B23 ...    r24:r29=2:0:38:0:194:8  X=0026
 golden stack at SP = 14 00 C4 1E 0B 00 08 DB   (return word 0x1EC4 at SP+1..SP+2 -> golden
 pushes 3 bytes for a call, ours 2: our ret3= decodes to the same 0x1EC4, our ret2= to 0x00C4)
```
Same SP, same Y, same table stride (11), same counter sequence; X differs by 3 (41 vs 38) and golden's
stack bytes are shifted by one (its 3-byte return frame). **Both engines run this loop; only golden
leaves it and lights pixels** (golden's LCD reaches column 82 / row 5 with lit=1032 in frame 1; ours
has x=0 y=0 lit=0 in every frame).

**Direction of causality, settled.** The print loop at byte 0x5898 (`Print::write(flash)`) *inherits*
Y from its caller and accumulates into it (`add r28,r24 / adc r29,r25`, returned by `movw r24,r28` at
0x58BE). Golden's Y in that loop = 0x04D8 = the **object pointer `this`**, ours = 0x0000/0x0001/... =
`this` = 0 plus the count. So every measurement in this row that looked like "the frame pointer became a
counter" (Y = 0x00DB, the pops restoring 0x00xx, the base read from a register-file address) is
**downstream of base = 0**, not an independent stack corruption: with `this` = 0 the mask fields the
drawing loop reads (`and r30,r8 / and r31,r9`) are 0, so the 504 panel data bytes our core does send
carry no lit bits (`lit=0`, x=0, y=0), and TCCR1B stays 0 (no sound) — the two F14 symptoms.

**Next step, named:** find where the frame slot that holds the object pointer (the `Y+8/Y+9` pair the
call at byte 0x4834 reads) is **stored**: our `--watchaddr=` names the storing `std` and its source
register; golden's `--watchaddr=` twin prints the same line for the same address in a traced frame
window. Compare the stored word (0x048A expected) between engines in the first frame where it is
written. That is the last site before the base-0 path, and it is a value, not a layout.

**First run of that leg (slot 0x8E3, both engines, frame 0).**
```
$ tests/probe_restart tests/games/101STARS.HEX 3 100=256 --watchaddr=0x8e3
  A f=0 0x8E3 012BE000->D82BE000 @pc=0x2B97 push SP=08E6 Y=01D8 Z=0C06
  A f=0 0x8E3 D801002B->D8012A7B @pc=0x2A79 call SP=08E3 Y=01D8 Z=0C06
  A f=0 0x8E3 D8012A83->D8012A85 @pc=0x2A83 call SP=08E3 Y=008C Z=0C06
$ node tests/golden/golden_trace.js tests/games/101STARS.HEX 2 42 60 0 1 "" --watchaddr=0x8e3
  A f=0 0x8e3 00000000->2BE00000 @pc=0x2B77 SP=08EA Y=0495 Z=0495
  A f=0 0x8e3 04012BB1->042A7BB1 @pc=0x2BA2 SP=08E3 Y=04D8 Z=0C06
  A f=0 0x8e3 042A85B1->042A83B1 @pc=0x2A6F SP=08E3 Y=0288 Z=0C06
```
Both engines are in the same code here (words 0x2A65..0x2BDE = bytes 0x54CA..0x57BC, SP 0x8E1..0x8EA) and
the slot content differs (golden's bytes 04 2A 85 B1, ours D8 01 2A 83). The **frame depths** differ too:
our Y in frame 0 is 0x01D8/0x0194/0x008C (a stack ~900 bytes deep, near SRAM's bottom), golden's is
0x04D8/0x0495/0x0288. Slot 0x8E3 is stack traffic, so the comparison must pin the caller's own frame slot
from the moment its prologue reserves it (the frame whose epilogue leaves Y = 0x08DB) — not a raw stack
address.

**Frame 0 is where the engines part (host, 2026-11-28).** Watch the call site itself, word **0x241C**
(byte 0x4838 = `ldd r24,Y+8; ldd r25,Y+9; call 0x4578`):
```
$ tests/probe_restart tests/games/101STARS.HEX 4 100=256 --watchpc=0x241c
  hit1 (frame 0):  SP=08DB Y=08DB r24:r25=8A:04 X=002A Z=0AFA prev=2414..241B 241C   <- golden's values
  hit2+ (frame 1): SP=08DB Y=00DB r24:r25=00:00 X=0000 Z=049A prev=29A2..29A8 241B 241C
  hit3+ (frame 1): ... prev=1BE7 1BE8 1BE9 24D4 24D5 24D6 241A 241B 241C
$ node tests/golden/golden_trace.js tests/games/101STARS.HEX 52 42 60 50 51 241a,241c
  watch PC=0x241A SP=08DB Y=08DB X=000C Z=0504 r24:r29=0:245:12:0:219:8 stack=24 DC 04 DD 04 FA 04 06
  watch PC=0x241C SP=08DB Y=08DB X=000C Z=0504 r24:r29=138:4:12:0:219:8   (r24:r25 = 0x048A)
```
**Our first pass through that site is byte-for-byte golden's state** (Y = 0x08DB, base = 0x048A). From
the second pass on we arrive with Y = 0x00DB and the slot reads 0. The `prev=` chains name the arrivals:
frame 0 falls through from 0x2414..0x241B; frames 1+ arrive through the loop back-edge at word **0x24D6**
(byte 0x49AC) and through 0x29A8 / 0x1BE7 / 0x236E.

**Two candidates closed by measurement the same day.**
1. *LPM semantics — correct.* Words 0x2B74/0x2B75 are the 16-bit LPM idiom (avr-objdump at byte 0x56E8:
   `c5 91 lpm r28, Z+` then `d4 91 lpm r29, Z`). Measured with Z = 0x0C03: r28 = 0x25 = image byte
   0x0C03 ✓, Z then 0x0C04, r29 = 0x00 = image byte 0x0C04 ✓ (the image has `25 00` at 0x0C03; the pair
   `25 01` occurs **nowhere** in the 27476 bytes). Our `src/cpu.c` byte phase
   (`word = flash[z>>1]; byte = (z&1) ? word>>8 : word`), the `nib==5` Z+ increment and the table row
   labels all match objdump, including 0x91C0..0x91DF (LPM, not LDS16 — LDS16 starts at 0x9200).
2. *SPM self-programming — not exercised.* 101STARS contains **zero** SPM words (0x95C8, 0x95E8, 0x95F8
   all 0 occurrences), so our "flash is never touched by SPM" model (plan.md §6.2) cannot be F14's cause.

**The measured frame-0 split** (both harnesses, frame-boundary PC): ours **PC=0x073C** (byte 0xE78) with
frame pointers 0x01D8/0x0194/0x008C (≈900 bytes of stack) and 276 interrupts; golden's **PC=0x1F13**
(byte 0x3E26) with frame pointers 0x04D8/0x0495/0x0288. Golden never executes words **0x2AD8, 0x2B74,
0x2B75** in its traced windows (frames 0-1 and 50-51) — our core runs all three repeatedly, and two of
them are exactly where our Y first drops below SRAM (`--ywatch`:
`Y = 0x00FF (< 0x100, was 0x048A) after PC=0x2AD8 01EB movw` = `movw r28,r22` at byte 0x55B0, inside the
function at byte 0x55A8 = `push r17,r28,r29; mov r17,r24; movw r28,r22; ldi r22,1; call 0x56B8;
sbiw r28,0`).

**The frame-0 streams are diffed; the first line differs and it is golden's convention, not our bug.**
```
$ tests/probe_restart tests/games/101STARS.HEX 1 100=256 --stream=0,0 | grep '^E ' | head
  E JMP 06CC @0000 SP=08FF        <- us
  E CALL 31F9 @06EB SP=08FD
  E CALL 2BF5 @06F0 SP=08FD       <- the init_array call (word 0x06F0, target word 0x2BF5 = byte 0x57EA)
  E CALL 2A99 @2BF5 SP=08FB
  E CALL 12F2 @2BF9 SP=08FB       <- the C++ global constructors
$ node tests/golden/golden_trace.js tests/games/101STARS.HEX 1 42 60 0 0 | grep '^E ' | head
  E JMP 06DB @0000 SP=08FF        <- golden
  E RET @2BF4 SP=08EF
```
Our target is what the image contains: word 1 = 0x06CC = byte 0xD98, and objdump there reads
`eor r1,r1 / out 0x3f,r1 / ldi r28,0xFF / ldi r29,0x08 / out 0x3e,r29 / out 0x3d,r28 / ldi r17,2 /
ldi r26,0 / ldi r27,1 / ldi r30,0x30 / ldi r31,0x6A / rjmp +4 / lpm r0,Z+ / st X+,r0 …` = **the avr-libc
`_start`** (SP set, `.data` copied from flash 0x6A30). Golden's 0x06DB = byte 0xDB6 = the `cpse r27,r17`
*inside that `.data` copy loop*: golden's engine enters the app mid-init (it presets SP itself and skips
the copy). So the reset-vector difference is golden's app-start convention; our start is the hardware-true
one, and the streams cannot be compared line by line (golden also runs ~4 cycles/instruction, so its
frame-0 stream has 682 events against our 13 296).

**The object base is not in SRAM in either engine.** Watched at 0x048A (the value the app uses as `this`,
and the constant `ldi r24,0x8A; ldi r25,0x04` at byte 0x327A): both engines show `FFFFFFFF->00000000` at
the reset and **no further write** in frames 0-1, so 0x048A travels as a code constant and reaches the
frame slot through the `std Y+8,r24 / std Y+9,r25` pair — which is the write the next leg must name.

**The store site and the caller are now named (host, 2026-11-28).** Assembling the encoding with
`avr-as -mmcu=atmega328p` (`std Y+8, r24` = `88 87`, `std Y+9, r25` = `99 87`) and scanning the image
gives only four `std Y+8, r24` sites: words **0x2078, 0x23CE, 0x2525, 0x2556** (bytes 0x40F0, **0x479C**,
0x4A4A, 0x4AAC). The one inside the routine that owns the call site 0x4838 is **word 0x23CE (byte
0x479C)**, and the four `movw` right after it (`movw r2,r22 / movw r4,r20 / movw r6,r24` + `ldi r24,0x6F;
add r6,r24`) show the routine takes **three 16-bit arguments**, the last (r24:r25) being the pointer
stored at Y+8. Its only call site is **word 0x122D (byte 0x245A)** (`0e 94 b3 23`), and measured there
our core has **r24:r25 = 0x048A — golden's base, correct**, Y = 0x0D96, SP = 0x08F8 (one execution, in
frame 0):
```
$ tests/probe_restart tests/games/101STARS.HEX 3 100=256 --watchpc=0x122d
  watch PC=0x122D 940E call SP=08F8 X=002A Y=0D96 Z=01AF r18:r23=B5:0B:00:00:01:00 r24:r25=8A:04
```
**The loop that re-enters it mid-function, disassembled (0x49A0..0x49B6):** `ldi r22,0x06; movw r24,r8;
call 0x37C2` (the buttons test with mask 6), `and r24,r24; breq +2`, then
`49ac: 43 cf rjmp -378 ; 0x4834` (the back-edge = the draw call) and
`49ae: ldd r24,Y+8; ldd r25,Y+9; call 0x46E4` (**changeGame**) `; rjmp -408 ; 0x4820`.
So frames 1+ reach the draw call through the back-edge with Y carried from the loop body, and measured
Y = 0x00DB there (frame 0: 0x08DB).

**Where our Y first leaves SRAM, in the same leg:** the first `--ywatch` event is
`Y = 0x00FF (< 0x100, was 0x048A) after PC=0x2AD8 01EB movw` = `movw r28, r22` (byte 0x55B0) in the
routine at byte **0x55A8** (`push r17,r28,r29; mov r17,r24; movw r28,r22; ldi r22,1; call 0x56B8;
sbiw r28,0`), i.e. the routine's frame pointer becomes its **second argument** r22:r23; measured at its
call site word **0x272E** (byte 0x4E5C, the only `call` site; a second entry comes by a tail `jmp` from
word 0x2EDF): `r22:r23 = 0x0001`, `r24:r25 = 0x0103`, `Y = 0x01AF`, `Z = 0x0001`. Golden has **no hits**
at 0x272E in its traced windows (0-1, 50-51).

**Function boundaries from a linear disassembly are not trustworthy** (measured twice today): the
`jmp 0x6a2c` that objdump reads at byte 0xDE4 as `_start`'s tail is never executed by **either** engine
(watch on word 0x6A2C: zero hits in both), and golden never hits word 0x23B3 (the prologue I attributed to
the function containing the call site 0x4838) while it does execute 0x241A/0x241C. Name routines by their
**call targets** (the `0e 94 lo hi` pairs) — as with the callee at word 0x22BC, which has exactly two call
sites and no indirect entry.

**Next step, named:** name the `std Y+8,r24 / std Y+9,r25` that stores the object base into the frame the
call at byte 0x4838 reads, with `--watchaddr=` on the *slot in the callee's frame* (start from the SP the
callee's own prologue leaves, not from a stack address), and golden's `--watchaddr=` twin on the same
address in a traced window; compare the stored word. Frame 0's `_start`/constructor leg is now known
good on our side, so the target is that store.

**The same title rebuilt from source runs CLEAN on this core (host, 2026-11-28): F14 is image-specific,
not engine-shape-specific.** `tests/probe_restart /tmp/gb101/out/_101starships.ino.hex 120 100=256` (md5
`b08e7684ac0022ec38dfd4c46a51e69c`, 23766 B, built from `~/Arduino/gb/_101starships`) →
`panel: data=17640 cmd=460 ignored=0 ce_high=0 rst_low=0 frames=42 lit=1032 mode=normal vop=60` — **golden's
own `lit` number, on our engine, with `ce_high=0` and `mode=normal`**. The corpus image on the same command
(md5 `326a8f39239acbb66c58249ee0c66038`, 27476 B): `data=504 lit=0 mode=blank ce_high=88924`. Three things
this buys: (a) the engine runs this app's shape — title screen, panel pins, sound ISR, draw loop — to a lit
panel, so "our core cannot run 101STARS" is **measured out**; (b) the rebuild ships symbols
(`_101starships.ino.elf`), which the corpus image does not: it is the naming sibling for this title; (c) the
residual is inside the corpus image's content/flow, not in a missing model.

**Timer0's prescale axis closed on this title (measured 2026-11-28).** `tests/probe_irq tests/games/
101STARS.HEX 6 100=256 --writes=100000` → `W f0 pc=0x2A9C TCCR0A 00->02`, `pc=0x2A9F TCCR0A 02->03`,
`pc=0x2AA2 TCCR0B 00->02`, `pc=0x2AA5 TCCR0B 02->03`, `pc=0x2AAA TIMSK0 00->01`: the app programs Timer0
**select 3 = /64** with TOIE0, and 3 is 64 in both golden's table (`src/timer.c:103` `{0,1,8,64,256,1024,1,1}`)
and the chip's (DS40011 Table 18-8: 1, 8, 64, **128, 256, 1024**, ext). The measured rate agrees: 16 Timer0
overflows/frame = 266 667 / (256·64) ✓. So the table's selects-4/5/6/7 divergence from the chip is real
(it is F9-list material) but **cannot be F14's cause on this title**.

**The Timer1 ISR preserves Y and SP exactly (measured 2026-11-28): the "ISR destroys the frame pointer"
reading is out.** `tests/probe_restart tests/games/101STARS.HEX 2 100=256 --watchpc=0x2985,0x29a8` — the ISR's
first instruction (word 0x2985 = byte 0x530A `push r1`) against its `reti` (word 0x29A8 = byte 0x5350): every
pair has **SP in == SP out** (0x8E2, 0x8CD, 0x8C4, 0x8C0, 0x8C2) and **Y in == Y out** (0x08DB, 0x048A, 0x0494,
0x0495, 0x0496, 0x0104), r18:r23 and r24:r25 identical. The prologue pushes 15 bytes (r1, r0, SREG, r18..r27,
r30, r31) and the epilogue pops those 15 (`pop r31..r18`, `pop r0`, `out 0x3f,r0`, `pop r0`, `pop r1`);
**r28/r29 are never touched** — which is what "the compiler proved the ISR body does not use Y" looks like.

**The Y < 0x100 traffic is the app's own, legitimate (measured 2026-11-28): it is a PIN INDEX, not a frame
pointer.** `tests/probe_restart tests/games/101STARS.HEX 6 100=256 --watchpc=0x2ad6` — the routine at byte
0x55A8 (`push r17,r28,r29; mov r17,r24; movw r28,r22` = **Y := the pin argument**, entered by `call` at word
0x272E and by a tail `jmp` from word 0x2EDF): 2 entries in 6 frames, with **r22:r23 = 0x00FF** (tail path,
prev 258C…2EDD 2EDE 2EDF) and **r22:r23 = 0x0001** (call path, prev 271C…272E). The routine tests the sentinel
`sbiw r28,0` / `cpi r28,0xFF / cpc r29,r1` (Y == 0x00FF = the app's "no pin"), reads its pin tables with
`lpm` (bases `subi/sbci 0xF41F`, `0xF433`, `0xF447` → byte addresses 0xBFE1/0xBBCD/0xBBB9), bounds-checks at
byte 0x56CE (`lpm r24, Z; and r24,r24; breq <return>`), then **pops r29/r28/r17 back and tail-jumps
`jmp 0x572a` = `digitalWrite`**. So the ledger's "our Y first leaves SRAM at PC=0x2AD8" is normal app traffic
inside a routine that restores Y before it jumps, and the `pop r29`-restores-0x00xx events are that index
travelling through save/restore — **not** a frame pointer losing its 0x800 bit.

**Golden is not in this code where it draws (2026-11-28).** `node tests/golden/golden_trace.js tests/games/
101STARS.HEX 52 42 60 50 51 2ad6,241b` → **zero hits on both words** in frames 50-51 (its watch lines land on
0x16/0x20 = its two vectors, and on 0x731, 0x1EE2, 0x1EFF, 0x1F17, 0x1F1B, 0x1F21); our core hits word 0x241B
(the draw call, byte 0x4836) many times a frame with `r24:r25 = 00:00`, Y = 0x00DB. Our first pass through
that site is golden's state exactly (`--watchpc=0x241b`: `Y=08DB r24:r25=8A:04`), every later pass has 0.

**What is left, named.** Engine-shape out (rebuild clean), ISR axis out, Timer0 tick axis out, LPM/SPM axes out,
C-D/C-E out, input axis out, golden demoted on the start convention. F14 is now one question: **why does this
image reach the draw call (byte 0x4836) with the object pointer = 0 from our frame 1 on, when its own frame-0
pass — and the rebuild's whole run — has 0x048A?** Golden can no longer answer it (zero hits in the frames
where it draws), so the tools are: (1) the rebuild's **symbols** — name the corpus routine by call-graph shape
against the rebuild's named functions (the method that worked, above), and read the app source
`~/Arduino/gb/_101starships/*.ino` for the object whose pointer is stored by the `std Y+8,r24` at word 0x23CE
(byte 0x479C, three 16-bit args, only call site word 0x122D = byte 0x245A, measured r24:r25 = 0x048A once in
frame 0) and read at byte 0x4836; (2) the pin-sentinel path: `avr-objcopy -I ihex -O binary tests/games/
101STARS.HEX /tmp/hv/101.bin && dd if=/tmp/hv/101.bin bs=1 skip=49376 count=16 | hexdump -C` — the guard byte
at Z = pin + 0x10000 − 0xF41F for pin = 0xFF (0xC0E0), the byte that decides whether the path returns or walks
into `digitalWrite` with Y = 0xFF; (3) the object's own bytes: `tests/probe_restart tests/games/101STARS.HEX
40 100=256 --peek=0x48a,0x492` (the field pair the draw call reads) against the same peek on the rebuild.

**The pin wrapper's two exits, and the erased-flash axis is inert on them (measured 2026-11-28).** Of the two
wrapper entries measured above, the **sentinel** one (Y = 0x00FF) takes the branch at byte 0x55B8/0x55C0
(`sbiw r28,0` then `cpi r28,0xFF / cpc r29,r1`) that **skips the callee entirely** and pops back to the tail
`jmp 0x572a`: `--watchpc=0x2b5c,0x2b67,0x2b69,0x2b92,0x2ba5` (the callee at byte 0x56B8, its guard at 0x56CE,
its proceed/return targets and the tail block) counts **0 hits on all five in 6 frames**. The pin path (Y = 1)
reads the mode table at byte 0x55D4: `mov r30,r17; ldi r31,0; subi r30,0x47; sbci r31,0xF4; lpm r30, Z` =
Z = value + 0x10000 − 0xF447 = **0x0BB9/0x0BBA**, i.e. **inside** the 27476-byte image — so the erased-flash
fill (our 0xFF vs golden's 0x00 pad, plan.md §6.2) is not what separates the engines at this site; the LPM
parity measured 2026-11-27 covers it. The out-of-image reads of this title therefore stay where the 2026-11-27
block put them, and the next leg remains the object pointer at byte 0x4836. The dispatch that path reaches
(objdump 0x55D4..0x5600) is a **mode switch on the table byte** — `cpi r30,0x01/0x02/0x03`, `brcc` to the
`cpi 0x07 / cpi 0x08 / cpi 0x04` arm — and one arm ends in `out 0x28, r28` = **DDRD ← the low byte of Y**,
another in `in r24,0x24 / ori 0x20 / out 0x24` = the read-modify-write of **TCCR0A** (I/O 0x24 is TCCR0A;
PIND is 0x29). So this routine writes timer/port registers **from a value derived from its pin argument**,
which is the mechanism behind the "we write 255 bytes in block 0x000 in frame 0" measurement above.

**The delay loop's span source is a RESERVED address, so Timer2 (F9) is not what the loop waits on
(measured 2026-11-28, and it corrects the routine's name).** The routine at byte 0x549C was put in the map as
`micros()` because it "reads `TCNT2` twice (`in r18,0x36; in r19,0x37`)". Those are the **ATmega8** I/O
addresses; on the ATmega328P `in` addresses map to MEM = I/O + 0x20 (`TCNT0 = _SFR_IO8(0x26)` is our
`GBUC_IO_TCNT0 = 0x46`, `TCNT2 = _SFR_MEM8(0xB2)`), so I/O 0x36/0x37 are **MEM 0x56/0x57, and iom328p.h
(Arduino 1.5.8's own copy, `/home/willow/program/arduino-1.5.8/hardware/tools/avr/avr/include/avr/`)
defines NOTHING at 0x56/0x57**: they are reserved, so the chip reads 0 there, and so do we
(`src/ctx.h` models no index 0x56/0x57). Consequence for F14: the loop the ledger named
(`call 0x549C; …; cpi r22,0xE8; sbci r23,0x03; brcs back`) accumulates a 32-bit counter that increments once
per iteration while its span source is a **constant 0**, so it is a fixed **1000-iteration count loop**, not a
wait on a frozen timer: implementing the Timer2 counter (F9) cannot release it. Keep F9 open on its own merits
(the TOV2/OCF2A/OCF2B vectors, `micros()` on a 328P build, the OC2B audio duty edges), not as an F14 lead.

**Golden's start convention is paired with register presets, so it is not reproducible as a reset-word knob
(measured 2026-11-28; the knob was built, measured and removed).** `GBUC_RESET_WORD` (a dev-only
`ctx->pc = <word>` in `gbuc_ctx_reset()`, default off = PC 0 = the chip) run at golden's word:
`make clean && make EXTRA_CFLAGS=-DGBUC_RESET_WORD=0x06DB && make tests/probe_restart &&
tests/probe_restart tests/games/101STARS.HEX 120 100=256` → `PC=0x0000(word) SP=0x0382 SREG=42
frames=120 cycles=0 lit=0 panel data=173 frames=0` — it **halts on the undecoded word 0 in frame 0**, because
the mid-loop entry needs the loop's own registers (`r17 = 2`, `X = 0x0100`, `Z = 0x6A30`, `SP = 0x8FF`, and the
JS harness's frame-0 first step shows Y = 0x08FF, Z = 0x6A3A). So golden's "flawless" frame 0 is a **preset
state**, not the reset the chip performs, and copying it would mean inventing the presets. The knob is removed;
PC = 0 stays the model.

**Addendum 2026-11-28 (plan.md §12 OD-10 implemented): the mechanism of the `PC=0x3FFE` landings is measured, and the
`shim` removes the stalls this row repros.** What the library does is fixed by its own code
(`Gamebuino.cpp`'s `load_game()` is `void (*func_ptr)(const char*) = (void*)0x3FFE;` + call): the compiled shape is
the word triple `EFEE E3FF 9509` = `ldi r30,0xFE / ldi r31,0x3F / icall`. `gbuc_board_find_loader_call()` finds it
per ROM at byte **0x1CD0 (blocks)**, **0x1774 (a2k)**, **0x471A (101STARS)**; **braverats and sndfx contain no
idiom** and moumou reaches 0x3FFE another way — so this row's stall is a per-ROM property, not a pak property.
With `bootlen=2048` word 0x3FFE **is the ATmega328P reset vector**: in golden's `Bootloader.js` (byte-identical to
the board package's `gamebuino_boot.hex` over 0x7800..0x7FFF, 2048/2048) it is `1A CD` =
`avr-objdump -b binary -m avr5`: `rjmp .-1484` → **byte 0x7A0A**, i.e. the call lands in the loader code; a plain
app `.hex` leaves it `0xFFFF`, and our legality gate halts on that word — the stall this row and §F2 carry.
`gbuc_loader=shim` (default) writes **our own** `ret` (word `0x9508`) into the erased vector at every
`gbuc_board_load_flash()`, meaning "no LOADER present" (the case the library's own "No SD card or no LOADER.HEX"
path handles). Measured, 600 frames: `tests/hostview build/gbuc_libretro.so tests/games/blocks.hex 600 /tmp/hvout 8
--opts gbuc_loader=off` → **halt, lit=223**; same command with `shim` → **no halt, lit=439**; a2k identical
(223→439). Gate effect: `board_test 481 checks, 2 failures` → **489/0** (stage 20 = the idiom census + the shim
policy trio), `tests/run-tests.sh` **rc=0** with all golden frame hashes matching.
**Two things this row must not over-claim** (measured the same day): the idiom is *in the image*, it is not the
proven path of these halts — moumou has no idiom and lands at `PC=0x3FFE`, and in 600 frames no mode ends a frame
with `PC` in `0x7800..0x7FFF`; and with the user's file fully overlaid (`bios`, 20472 bytes, vector `0xCD1A`)
`blocks` does **not** halt and ends at `lit=223`, i.e. the loader hands control to code that needs the SD model
(OD-8 P4) and the panel stream stops there — `shim` (lit=439) is the better default for this corpus. What this does **not** close: F12's freeze mechanism (the picture-stale window at
frame 668 with the card moving) is a *frame-clock* question, untouched by the vector; and `shim` is not the
loader — the loader's own path needs SD/self-programming (plan.md §12 OD-8, P4, deferred).

**Addendum 2026-11-28 (plan.md §12 OD-10): the loader vector is now answered, and 101STARS is still `lit=0` — measured
in all three shapes.** `tests/hostview build/gbuc_libretro.so tests/games/101STARS.HEX 600 /tmp/hvout 8
--opts gbuc_loader=<mode>`: `shim` → `lit=0`, no halt; `bios` (the user's
`gamebuino_boot.hex` overlaid under the app, `<sysdir>/gamebuino_boot.hex`) → `lit=0`, no halt, the loader code
really runs (word 0x3FFE = `1A CD` = `rjmp` → byte 0x7A0A); `off` → `lit=0`, no halt. The idiom scan locates this
ROM's loader call at byte **0x471A**. So the erased-vector halt is **not** 101STARS' cause (it never reaches the
vector in 600 frames, halt-free in every mode), which keeps this row open on the SPI/CE+DC axis (§1-§2 of this
section) and on the 1000-iteration count loop (§F9 note above); and `bios` equality with `shim` is a measurement
of "the loader runs and gets nowhere without the SD model", not a claim that the LOADER worked. Licence line: the
loader file is GPL-2.0+ and GBUC ships **none** of it — input only (`THIRD-PARTY.md` §6 D31).

**Addendum 2026-11-26 (plan.md §12 OD-11 ratified: the loader vector is settled, and it is not F14):** the owner's
ruling — "the active game doesn't need `load_game()`; we won't support `change_game()`" — is measured, not assumed.
The library's only caller of `changeGame()` is the title-screen loop (`Gamebuino.cpp:150-151`
`if(buttons.pressed(BTN_C)) changeGame();`), so the vector at word `0x3FFE` is reached **only by pressing C**
(`RETRO_DEVICE_ID_JOYPAD_X`, `src/libretro.c:314`). `tests/probe_restart <rom> 600 --watchpc=<word>`: with **no key**,
**0 hits** for blocks (`0x0E68`), a2k (`0x0BBA`), moumou (`0x3FFE`), 101STARS (`0x238D`); with `5=512` (C) blocks hits
and continues `lit=439`, a2k hits twice (`lit=439`), moumou hits once **by `icall` with `Z=3FFE`** — it carries **no**
idiom — and **101STARS stays at 0 hits with and without C**, so this whole axis leaves §F14 untouched. Two rows this
closes: the `PC=0x3FFE` stall class (§F12's and the gate's) is answered by `shim` — `tests/run-tests.sh` **rc=0,
halts=0 on all five titles, golden hashes match** — and `write_flash_page` (word `0x3FFD`) has **zero call sites in all
six ROMs**, so the second bootloader export is never needed. Dropped from the product with OD-11: `gbuc_loader=bios`
and `require`, and the `gamebuino_boot.hex` read; **kept**: `shim` (our own `0x9508 ret`) and `off` as the measuring
stick (`off` = blocks/a2k halt `lit=223`, `shim` = `lit=439`). **Number correction, applies to §F14 above, plan.md
OD-10, plan2 §2 D31 and THIRD-PARTY §6 D31:** the `1A CD` at word `0x3FFE` is `rjmp` with `imm7 = -742` → word
`0x3D19` = **byte `0x7A32`**, not `0x7A0A` (`avr-objdump -b binary -m avr5 -D --start-address=0x7F5E` prints
`7ffc: 1a cd rjmp .-1484 ; 0x7a32`; byte `0x7A32` = `load_game()`'s body: `cli / clr r1 / X=0x08F7 /
copy 9 / EEAR=0x08F6 = RAMEND-9 / rcall load_file 0x7C8E / rjmp reboot 0x7A04`). **What stays open here is unchanged:**
§F14 on the SPI/CE+DC axis and the frame-0 state split; §F12's frame-clock freeze.

**Addendum 2026-11-30 (§12 OD-14): `gbuc_loader` is off the menu, `shim` is the machine's build default.**
`GBUC_LOADER_SHIM = 1` (`src/board.h`) is read by `gbuc_board_load_flash()` exactly as before, so the probes and
the device run one machine and **no vector behaviour changes**; `gbuc_board_set_loader_shim()` is removed with
its only caller. The measuring stick is now a build — `rm -rf build/obj && make -j8 EXTRA_CFLAGS=-DGBUC_LOADER_SHIM=0`
— and its gate is `tests/board_test` stage 20, measured 2026-11-30: **517 checks, 1 failure = a2k.hex HALTED at
frame 600 `PC=0x3FFE`, opcode `0xFFFF`, `stalls=501`** (the shim build: 523/0). So the `--opts gbuc_loader=<mode>`
commands quoted in the two addenda above are **menu-era commands** and no longer select the axis; today's host
twin of that measurement is the same hostview command run on the two builds, and it is **identical on both sides**
(`lit=380 stalls=0` at frame 600): hostview's scripted key cycle does not reach the vector on the OD-13 machine,
so the `lit=223`/`stalls=503` halt census is reproducible through `board_test`'s leg, not that command.

**Addendum 2026-11-30 (owner's device report measured): the "blinking every 5 s" IS in our panel stream — it is a
one-frame mode flip, and the byte that decides the mode is the 0x00 the app streams.** The owner re-ran 101STARS on
tg5040 with the OD-11+OD-12 build and reported "no visible changes: empty screen, blinking every 5 s,
`gbuc_loader=shim`". Both halves read off the logs we already have:

*The blink.* `doc/device-logs/GBUC-2026-11-26-101stars-notitle-new-emu2.txt` prints the panel mode once per frame.
It says **blank for 505 of 507 frames** and flips for exactly one frame each at **228, 263, 355, 390, 436** —
spacings **35, 92, 35, 46 frames** = 0.58/1.53/0.58/0.77 s of gameplay = **2.3/6.1/2.3/3.1 s of wall time** at the
25 % this title reaches. That is the owner's "every 5 sec": a one-frame flash inside a long blank stretch. The
shorter `-new-emu3.txt` (186 frames) contains only the frame-2 flip, so it shows no blink — the period is longer
than that run.

*The mode.* New dev probe `tests/probe_panelstream.c` (reads `struct gbuc_lcd`'s P0.6 census, adds no engine API;
`tests/probe_panelstream tests/games/101STARS.HEX 1800 --settings=defaults`): **546–756 of the ~750 command bytes
per frame are `0x00`** (census `nop00=990121` of `cmd=1354558` in 1800 frames), and `gbuc_lcd_command()` sends them
through `display_control()` → mode 0 = **blank** — which is the branch this section's §2/§6 census and `src/lcd.c`
already name as our divergence from upstream (LcdDevice.cs:262-264 = NOP) and from the chip (the Display Instruction
carries base bit `0x08`, Nokia5110.pdf / plan.md §6.4). The host reproduces the blink shape: flips at frames 101,
324, 440, 475, 545, 580, 685, 790, 825, 1000, 1151, 1186, 1221, 1256, 1291, 1361, 1466, 1501, 1536, 1676 —
spacings 34–222 frames = 2.3–14.8 s wall at 25 %, i.e. the same one-frame-flash shape as the device.

*The knob, measured, default unchanged.* `GBUC_LCD_NOP00_NOP` in `src/lcd.c` (0 = shipped reading, 1 = upstream/chip
NOP). Measured, 300 frames, `--settings=defaults`, both builds:

| ROM | shipped (knob 0) | knob 1 (NOP) |
|---|---|---|
| 101STARS | 297 blank / 2 normal, flips 3 | 0 blank (mode = **all-on**, from the 5 Function-Set bytes' TD bit), normal 4, flips 3 |
| blocks / a2k / braverats / moumou / sndfx | normal 300/300, `nop00=0` | identical (`nop00=0`: these five send **no** `0x00` command byte) |

`make -j8 BUILDDIR=build-nop EXTRA_CFLAGS=-DGBUC_LCD_NOP00_NOP=1` + the same 10 smoke rows (5 titles × erased/page):
**every golden hash matches** — the axis is inert on the gate set and live only on this title. Repro:
`make -j8 && make tests/probe_panelstream && tests/probe_panelstream tests/games/101STARS.HEX 300 --settings=defaults --every=300`.
**What it does not fix:** the content axis stays, because the panel RAM is empty in every reading — `lit=0` with the
mode forced, `data=504` = exactly one page (all zeros) in 1800 frames, `frames_sent=1`. Removing the blank would show
a panel with nothing on it, not a title. `lit>0` needs §1-§2/§7-§8 (the DC-high page stream and the dead Timer1 tick).

*And the LOADER setting the owner named is inert for this title — re-measured on the device machine:* with
`--settings=defaults --watchpc=0x3FFE,0x238D` (the vector word and this ROM's idiom word, byte `0x471A`) the app
**never executes either** in 300 or 1800 frames (`shim` answers a call that is never made), so `shim` vs `off` cannot
change what 101STARS shows. Same command on blocks: 0 hits on its idiom word `0x0E68` too, so the watch is not the
limit — only a C press reaches the vector (the OD-11 addendum above).

**Addendum 2026-11-27 (owner's ask: "I want 101STARS to show the title whatever it takes. Compare with JS engine"): our core DOES draw the title — the page that carries it is never sent.**

Tools added for this comparison (dev only, no engine symbol, no gate touched): `tests/probe_fbwatch.c` (+ its Makefile
rule) and four flags in `tests/golden/golden_trace.js` — `--lcdstream=1` (per-frame byte census at the engine's own
`SPI.OnReceivedByte` → `Lcd.spi_OnReceivedByte`, split by the *pins*: SCE = port C bit 1 drops the byte, DC = port C bit 2
selects data vs command, plus the command histogram and the `SetPixel` count), `--streambytes=N` (dump frame N's ordered
stream and locate it in the guest's SRAM), `--frange=LO,HI` (per-step sample of a RAM range, naming the store PC),
`--pcstats` (the histogram of *executed* flash words in traced frames — the frame-end PC line the harness always printed
keeps one PC per frame, which is why §F14's engine comparison could only compare clusters).

**1. Golden's frame 1 is the title screen.** `node tests/golden/golden_trace.js tests/games/101STARS.HEX -1 -1 6 --fbdump=1`
prints 84x48 ASCII art: "101 STARS" in the library's large font, the ship, the stars, "Press Start". `lit=1032` from frame 1.

**2. The page is the Classic library's 504-byte RAM frame buffer, and it lives at 0x50D in both engines.**
`node tests/golden/golden_trace.js tests/games/101STARS.HEX -1 -1 2 0 1 --lcdstream=1 --streambytes=1`:
frame 1 = **1006 data bytes = a 504-byte all-zero page (the `display.clear()`) + a 504-byte content page**, and the content
window matches guest SRAM **0x50D..0x700 byte-for-byte** (`stream f=1 window 500..1003 == SRAM 0x50d (len 504)`). Our core
writes the same range (item 4), so the buffer is not an engine-specific address.

**3. Per-frame stream, engine vs engine (same ROM, `--settings=defaults` / `-1 -1` no keys):**

| frame | golden (`--lcdstream=1`) | ours (`tests/probe_panelstream`) |
|---|---|---|
| 0 | data=504 all zero, cmd=18, pixels_changed=0 | data=504 (all zero), cmd=18, lit=0 |
| 1 | data=502, **329 non-zero**, `data_sum=30295`, pixels_changed=**1032** | data=504 **all zero**, lit=**0** |
| 2 | n=3 (one `0x40`) | data=0, ~750 command bytes |
| 3,4,6,7,9 | **n=0** (no byte at all) | data=0, ~750 command bytes |
| 5, 8 | data=504, same content (`data_sum=30295`) | data=0 |

So golden's app streams the *drawn* page in frame 1 and repeats it every ~3 frames (the `delay(50)` period); our app
streams one zero page in frame 0-1 and then **only commands** — the content page is never sent. That is the whole visible
gap: our panel is not empty because the app drew nothing, it is empty because the app's second `update()` never runs.

**4. Our core draws the title into the same buffer, with the same writer ramp.** `tests/probe_fbwatch tests/games/101STARS.HEX
3 --settings=defaults` (twin: `golden_trace.js … 0 2 --frange=0x50d,0x700`) — stores into 0x50D..0x700:

| frame | ours | golden |
|---|---|---|
| 0 | 277 stores, **0 zeros**, valsum 12190 (`0x513=0>10>30>70>f0`, `0x514=0>4>c>1c>3c>7c>fc`, `0x515=0>2>6>e`) | 242 stores, same ramp at `0x513/0x514/0x515`, writer PCs `0x1EFC..0x1F2B`, `0x6F7..0x735` |
| 1 | 680 stores, **0 zeros**, valsum 42177 | 775 stores, same PCs |
| 2 | (no stores in the window) | 324 stores at `0x1C2B`/`0x1C2D`, all → 0 (the clear) |

The bit-shifting ramp is `drawPixel` setting one bit at a time. The content is in our machine (`valsum > 0`, `zeros = 0`)
and `lit` stays 0 because the app never streams that page: our SPI stream carries the *zero* page (item 3). **The title is
not missing from our RAM; it is missing from the wire.**

**5. The tick: golden is inside the Timer1 COMPA handler ~944 times per frame, we are not there at all from frame 2.**
The harness's `v16` column (landings at word `0x16` = byte `0x2C` = Timer1 Compare Match A): golden `frame 0: v16=0`,
`frame 1: v16=944`, `frame 2: v16=952`; ours `v16=0` in every frame (`§F14 §2`: our app's own stores land on `TCCR1B` and
prescale Timer1 to 0 from frame 2). Frame 0 has no interrupt in either engine, so the split is *frame 1*.

**6. The app's object pointer is the state that parts.** `--watchpc=0x2bc9` (word; byte `0x5792`, the caller of the
animation/tween routine at byte `0x3734`) — golden: `SP=08E2 X=0028 **Y=04D8**`; ours: `SP=08F0 X=002B **Y=018A**` (and
`0x1D8` in other passes). Golden's object sits in `.bss` 0x35 below the frame buffer; ours points **inside the `.data`
copy region 0x100..0x224**. The RAM bytes *at* those addresses are identical in both engines (`--peek=0x1d8,0x4d8`:
`0x00444553` and `0x00000219` in both, all four frames) and the millis pair `0x0710..0x0713` tracks closely (ours 15, 31,
49, 65; golden 16, 32, 49, 66), so this is a **register/call-argument** split, not a memory-image split.

**7. Consequence we can see in the app's own strings.** In frame 0 our app writes 8 bytes over its copied strings at
**0x194..0x19B** (`--watchaddr=0x194,0x198,0x1a0`): `63532065->63532008->63530908->63070908->06070908`, the stores at
`pc=0x1B9C..0x1BA8` (byte `0x3738..0x3750`, `Z=0x194`, `Y=0x18A`) — i.e. the tween routine called from `0x5792` with the
bogus base scribbles over "e Screen CONTI…" (the `.data` strings at flash `0x6AC0..`). Golden writes to `0x194` **only from
the `.data` copy loop** (`pc=0x06D9/0x06DA/0x06DB`). The copy itself is identical: watched at `pc=0x06D9` with
`Z=0x6AC1..0x6ACC`, our stores land the same bytes golden peeks (`…Titl` at `0x190`).

**8. The knob is inert for this title (re-measured, so the mode axis is excluded).** `GBUC_LCD_NOP00_NOP=1
tests/probe_panelstream tests/games/101STARS.HEX 24 --settings=defaults` and the same with the knob at 0 give **the same
census row for row** (`0/1: normal, lit 0, data 504/0; 16+: blank, lit 0, cmd 517–1034, nop00 378–756`). Treating `0x00` as
the NOP the engine's own `Lcd.js:129` treats it changes the panel *mode*, never the *content*: `lit` stays 0. The
shipped default (0) is left as the owner ruled.

**9. Reading, with F15's caveat stated.** F15 measured that this golden engine enters the app 15 words *past* the reset
`jmp` target, so golden's title is drawn by an app that skipped `__start`'s `cli`/SP/`.data`-loop set-up. Golden is
therefore proof that the app *can* paint this screen (and it names the frame buffer, the writer ramp and the tick regime),
not a state reference for frame 0. Both engines draw in frame 0; golden additionally runs its Timer1 COMPA handler ~944x
per frame from frame 1, and only in the frames where it does does it stream the drawn page.

**10. The next measurement (the bisect, §F12 discipline).** Name the instruction where the call argument parts: our
`Y = 0x18A/0x1D8` vs golden's `Y = 0x4D8` at word `0x2BC9`. Commands: `tests/probe_restart tests/games/101STARS.HEX 2
--settings=defaults --watchpc=0x2bc9,0x2590 --deep=8` against `node tests/golden/golden_trace.js tests/games/101STARS.HEX
-1 -1 2 0 1 0x2bc9,0x2590`; then walk up the return chain (`0x2590` = byte `0x4B20`) to the branch that chose the object,
and check the writer of the pointer variable in both engines. Candidate ordering follows §5's fidelity rule: find the
state split first, then decide — the interrupt regime (item 5) and the pointer (item 6) are both *consequences* to explain,
not knobs to turn.

**11. Gate note (a trap worth recording).** `./tests/run-tests.sh` failed in a dirty tree with
`FAIL: blank: no black pixel on the panel: got 4030 want 0 (tests/lcd_test.c:267)` and
`board_test: 523 checks` — the build directory held objects from the knob-ON experiment (`BUILDDIR=build-nop` work,
2026-11-26) and `make` judged `all` up to date. After `make clean && make -j8` (warning-free) the gate is **rc=0, halts=0
on all five titles, all ten golden frame hashes matching**; `git worktree add /tmp/gbuc-head HEAD` + a clean build in it
reproduces rc=0, which is how the staleness was proved. Rebuild before believing a red gate.

**Addendum 2 2026-11-27 (host): a byte-level SRAM diff at every frame boundary, and it starts at 0x194 — the
"frame 0 SRAM is identical" line in §4/§5 is measured false.**

New twin flags: `--sramdump=N` in **both** `tests/probe_draw.c` (the whole 2 KB SRAM as one hex line at the end of frame N;
`--peek=` is also uncapped from 8 to 640 words, its print buffer grew to match) and `tests/golden/golden_trace.js`. One
comparison is then one `diff`:
`tests/probe_draw tests/games/101STARS.HEX 4 --settings=defaults --sramdump=1` vs
`node tests/golden/golden_trace.js tests/games/101STARS.HEX -1 -1 4 --sramdump=1`.

| frame end | SRAM bytes differing | first divergence | clusters of >= 4 bytes |
|---|---|---|---|
| 0 | **163** | **0x194** | `0x194-0x1A1`:13, `0x1BC-0x1D3`:18, `0x1DC-0x1E0`:4, `0x1E4-0x1F8`:20, `0x494-0x49A`:7, `0x4BC-0x4BF`:4, `0x4CE-0x4D1`:4, `0x4E4-0x4F6`:15, `0x549-0x54D`:5, `0x8AD-0x8DB`:42, `0x8F6-0x8FF`:10 |
| 1 | 439 | 0x194 | same `.data`/`.bss` clusters + frame buffer `0x565-0x581`:27 |
| 2 | 311 | 0x194 | + frame buffer `0x513-0x545`:47, `0x549-0x562`:25 |
| 3 | 235 | 0x194 | + frame buffer `0x519-0x538`:30 |

* The `.data` clusters `0x194-0x1A1`, `0x1BC-0x1D3`, `0x1E4-0x1F8` (the app's copied strings: ours `08 09 07 06 …`, golden
  `e Screen CONTI…`) are present in **every** frame: the app's own strings stay destroyed in our machine.
* The `.bss` clusters `0x494-0x49A`, `0x4BC-0x4C9`, `0x4CE-0x4D7`, `0x4E2-0x4F6` bracket **golden's object at 0x4D8**, the
  pointer §F14 addendum 2 item 6 measured on golden's side; our writes from the same routine land at `0x194`.
* The frame buffer diverges in *content* from frame 1 (7 → 253 → 126 → 52 bytes): both engines draw, they draw different
  pictures — consistent with our app drawing through destroyed strings.
* The stack region (`0x8AD-0x8DB`, 42 bytes at frame 0) diverges from the first frame.

**The settings-page axis is measured out for this symptom.** `tests/probe_panelstream tests/games/101STARS.HEX 12
--settings=erased` and `--settings=defaults` give the **same rows** (`0/1: normal, lit 0, data 504; 2+: blank,
nop00 139-756`), i.e. the page content (our OD-12 defaults vs an erased page, which is what golden's flash holds at
0x7780..) changes nothing in this window.

**And the code the two engines run is largely disjoint, as F15 predicts.** `--watchpc=0x256e` (word; byte `0x4ADC`, the
virtual-`update()` prologue `push r12,r13,r14,r16,r28,r29 / movw r28,r24`, whose argument is the object pointer): our core
is there in frame 0 with `SP=08F9 X=071C Y=0D96 Z=007A r24:r25=8A:04` (the chain `0x256E ← 0x12F2 ← 0x2BF9 ← 0x2AD1`,
bytes `0x25E4 ← 0x57F2 ← 0x55A2`) — note `Y = 0x0D96`, **past the 2 KB SRAM's top at 0x08FF**; the golden engine never
executes that word in frames 0-2 at all, and its hot PCs in those frames are `0x2A6C..0x2A6E`, `0x22C2..0x22DD`,
`0x1F07..0x1F2D`, `0x2EE4` plus ~950 landings at the `0x16` vector. Reading the app's own code confirms the mechanism:
nothing calls `0x4ADC` — it is reached through `icall`/`ijmp` (C++ virtual dispatch), and `0x46E4`'s prologue computes
`X = arg − 0x1FB2`, i.e. the app's objects are addressed by pointer arithmetic on a base the startup is supposed to set up.
Golden's app skipped that startup (F15), so its "title" comes from a control flow our machine cannot and should not copy.

**Addendum 3 2026-11-27 (host): the app's object base is a ROM immediate (`0x048A`), its addressing idiom is
`(RAM pointer + 0xBB9)` PROGMEM addressing, and our pointer sits `0x34E` below golden's.**

* The call site is at byte `0x25E4`: `ldi r24,0x8A / ldi r25,0x04 / call 0x4adc` — the app's global object is at
  **SRAM 0x048A**, a link-time immediate, identical for both engines; `lds r24,0x0485` (byte `0x2606`) confirms the app's
  `.bss` globals live in `0x48x..0x4Fx`. Golden's `Y = 0x04D8` = `0x048A + 0x4E`, and `+0x4E` is exactly what the prologue
  at byte `0x46E4` computes (`subi r28,0xB2 / sbci r29,0xFF` ≡ `+0x4E` mod 0x10000).
* The app's idiom, decoded from bytes `0x5740..0x57A8`: `subi r30,0x33; sbci r31,0xF4` (≡ `+0xBCD`), `subi r30,0x1F;
  sbci r31,0xF4` (≡ `+0xBE1`), `subi r30,0x01; sbci r31,0xF4` (≡ `+0xBBF`), `subi r30,0x47; sbci r31,0xF4` (≡ `+0xBB9`)
  — i.e. **a PROGMEM address is computed as (RAM pointer + 0xBB9)**; and bytes `0x5770..0x5786` load a **RAM address out of
  flash** (`lpm r26,Z+ / lpm r27,Z`, then `in r25,0x3f / cli / ld r24,X / … / st X,r24 / out 0x3f,r25`). So one wrong
  pointer immediately becomes a wrong *flash* read: that is why the frame-buffer content diverges (§F14 addendum 2: 7 → 253
  → 126 → 52 bytes) and why our app's strings at `0x194..0x1F8` get overwritten.
* Measured at word `0x2BC9` (byte `0x5792`) with the **full register file** now printed by `tests/probe_restart.c`
  (`r0:r15=… r16:r31=…`, added this pass to match golden's watch line):
  ours `SP=08F0 X=002B Y=018A Z=0C08 r24:r25=0x018A r28:r29=0x018A`, and a second landing `Y=01D8 Z=0C04`;
  golden `X=0028 Y=04D8 Z=0101 r24:r25=0x04D8 r28:r29=0x04D8 r30:r31=0x0115`.
  **Our pointer is golden's minus 0x34E, and our Z lands past SRAM (0x0C08 > 0x08FF) where golden's Z = 0x0101 is inside
  `.data`.** In our machine the stores from that routine land in the `.data` image (the copied strings, `0x194..0x1F8`);
  golden's land in `.bss` (`0x4BC..0x4F7`), and `--watchaddr=0x4bc..0x4f7` gets **zero hits in our core in frames 0-2** —
  our app never touches the region golden's app is building.
* Next probe (instrumented, not run): with full registers on both sides, compare the chain that produces `r24:r25`
  (`0x048A → +0x4E → …`) instruction by instruction from `0x4adc` / `0x46E4` down to `0x5792`, and name the instruction
  where `0x34E` enters. Fidelity order applies: hardware > golden > invent.

**Addendum 4 2026-11-27 (host): the pointer chain is the app's own `lpm`-loaded table, and golden is not a
tiebreaker for 101STARS' boot screen.**

* The routine at byte `0x5796` is the app's **ldm/PROGMEM-pointer** idiom, fully decoded:
  `push r28,r29 / mov r18,r24 (ptr) / ldi r19,0 / movw r30,r18 / subi r30,0x47; sbci r31,0xF4 / lpm r24,Z` then the same
  with `0x33` into `r29` and with `0x1F` into `r28` — i.e. it reads three bytes at `ptr+0xBB9`, `ptr+0xBCD`, `ptr+0xBE1`,
  and **the last two become Y* (`lpm r29,Z` / `lpm r28,Z`). So `Y = (uint16) *(uint16*)(ptr + 0xBB9 + 20)` — a RAM address
  stored in flash. Our core runs it in frame 0 (`--watchpc=0x2bcb`: `SP=08E8 X=0024 Y=0194 Z=0C04 r24:r25=0x0008`,
  successive landings `Y = 0x0194, 0x0195, 0x0196`); **golden never executes that word in frames 0-2.**
* Consequence, stated as a rule for this title: the two engines execute disjoint code in frames 0-2 — golden's hot PCs are
  `0x2A6C..0x2A6E`, `0x22C2..0x22DD`, `0x1F07..0x1F2D`, `0x2EE4` plus ~950 landings at the vector word `0x16`, and it never
  reaches `0x473E`, `0x4ADC`, `0x5796`, `0x3734`; ours runs exactly those. F15 (golden starts the app 15 words late, so no
  global constructor, no `.noinit` clear, no `main` setup) is why. **Golden's "title at frame 1" is therefore not a
  behaviour to copy: for 101STARS the tiebreaker is real hardware** (fidelity order: hardware > golden > invent), and the
  hardware evidence we hold says the app draws content for 701 frames and then streams blanks (the 2026-11-24 log,
  §F14 §2) — i.e. hardware shows the same *content-then-blank* shape as our core, not golden's static title.
* What is *not* wild any more: the stores at `0x194..0x1F8` are reached through the app's own table (`lpm`-loaded pointers,
  `+0xBB9` arithmetic), not through stray writes — C-B's "wild pointer" wording is replaced by this chain. The pointer our
  chain yields is `0x018A/0x0194` (inside the app's copied `.data` image, `0x100..0x224`), golden's is `0x04D8` (in `.bss`),
  and `0x4D8 − 0x18A = 0x34E`.
* Open, hardware-decidable candidates, renamed:
  - **C-A (kept):** `__stackmark = SP` — the app's local objects live below SP; our core starts SP at `0x8FF`.
  - **C-C (new, replaces C-B):** the app's PROGMEM-relative addressing (`ptr + 0xBB9`) resolves against *our* object
    placement. It is exact only if the object the app passes to these routines is at the linked address; our chain passes
    `0x018A` (a `.data`-image address), so the table read lands at flash `0xD43` — inside the app's *text*, i.e. the app
    reads its own code as data. The question to answer is which of the app's own stores wrote `0x018A` into the cell this
    routine dereferences, and why golden's chain never reaches that state (it skips the constructor that writes it).

**Addendum 5 2026-11-30 (host): our core DOES draw the title — the frame buffer is written and never consumed.**
The content axis was "the title is in the RAM buffer and never streamed"; the second half of that sentence is now
measured on both engines with one new twin census, `tests/probe_draw --fbnz=LO,HI` (non-zero bytes of an SRAM range at
every frame END; golden's number for the same range comes from its `--sramdump=N` line):
```bash
make -j8 tests/probe_draw
tests/probe_draw tests/games/101STARS.HEX 12 --fbnz=0x50d,0x700
#   f=0 nz=94 sum=7138 · f=1 nz=274 sum=33957 · f=2 nz=126 · f=3 nz=10 · f=4..7,9,11 nz=126 (sum=9871, first=0x513 last=0x5B4)
for f in 1 2 5; do node tests/golden/golden_trace.js tests/games/101STARS.HEX -1 -1 11 $f $f --sramdump=$f \
  | grep "sramdump" > /tmp/gdump_$f.txt; done   # both dumps start at SRAM 0x100
#   golden 0x50D..0x700: f=1 nz=324 sum=40843 · f=2 nz=0 · f=5 nz=0
```
* So at the frame-1 boundary our buffer holds **274** non-zero bytes (sum 33 957, span 0x513..0x6E0) against golden's
  **324** (sum 40 843): the app's draw loop (the `0x1EEB..0x1F2D` PC band golden's own writer census shows for the same
  range, `--frange=0x50d,0x700`: 775 writes from 100 PCs, first at `0x549=0>8@pc=0x1F26`) **runs on our core too**, and it
  writes the same glyph bytes (`92 F2 62` at 0x549 against golden's `9F 9F 96 10`).
* The difference is the **third** step: golden's buffer is **empty from frame 2 on** (nz=0 at f=2 and f=5) because
  `update()` streamed the page (frame 1: 502 bytes, 329 non-zero, `lit=1032`) and cleared it; ours keeps the same 126
  bytes from frame 2 to frame 11 — written, never consumed, never cleared, `sent=504` in frame 0 only.
* Not the source of the bytes: the 32-bit counter at `0x08F0..0x08F3` (the operand of the `TCCR1B` store at word `0x233C`,
  §F17) is `00 00 00 00` in **both** engines at the frame-1, -2 and -5 boundaries, so "TCCR1B=9 on golden" is not that
  counter's content; it is the value the *loader* left in the register (OD-11 territory), and the seeding experiment of
  §F14 item 8b plus `GBUC_INHERIT_SEED` (§F17) both measured inert.
* Consequence for the hunt: **stop bisecting the drawing.** The remaining axis is the consume step — who calls the
  library's page-stream (`0x1C02/0x1C03` write `SPDR`, golden frame 1) and what gate stops it here (§F17's frozen tick).

**Addendum 6 2026-11-30 (host): the base pair seeded BEHIND the .bss clear revives the tick and streams a
second page — the first content-axis lever measured with a device-visible signature.**

§F14 item 8b closed the seeding experiment because a `--poke=` seed is applied **before frame 0**, and the app's own
`.bss` clear re-zeroes `0x0712:0x0713` in frame 0 (`@pc=0x06E1`). So `tests/probe_restart` gained `--pokeframe1=`
(the same seed applied **after frame 0**, i.e. behind the clear), and `--fbnz=LO,HI` (frame-END non-zero census,
twin of `tests/probe_draw --fbnz=`, addendum 5):
```bash
touch tests/probe_restart.c && make tests/probe_restart
tests/probe_restart tests/games/101STARS.HEX 120 8=256 20=0 --pokeframe1=0x712=8A,0x713=04 \
  --watchaddr=0x80 --fbnz=0x50d,0x700        # 8A/04 = 0x048A, the base the app itself computes in frame 0
tests/probe_restart tests/games/101STARS.HEX 120 8=256 20=0                      # control, no seed
```
* The store that was killing Timer1 is the base dereference itself: `pc=0x233C st Z,r22` with `Z = Y+0x7E`, `Y` = the
  base. With base 0 it writes `0x7E..0x81` = `TCCR1A`/`TCCR1B` (watched word `0x080`: `00000900->00000000`, §F17).
  With the frame-1 seed the same two instructions write `00000900->00008A00` (word `0x080`) and `00008A00->00048A00`
  (word `0x081` = **TCCR1B = 0x04**, prescale 4) — the value lands in the object at base+0x7E = 0x0508, not in the
  register file. **§F17's tick death and §F14 item 7's base 0 are one instruction.**
* Effect on the machine (120 frames, `8=256 20=0`, seeded vs control): IRQ **136/frame vs 16/frame**, TCCR1B stays
  0x04 (no later write), **panel `data=1008`, `frames=2`** (control: `data=504`, `frames=1`) — our core streams a
  **second page** for the first time; `--fbnz` shows the buffer being consumed and refilled (f=1 274, f=2..3 126,
  f=80 28, f=119 126). `lit=0` persists, mode=normal: the streamed page is zeros, so the title is still not shown.
* Probe bug found and fixed on the way (worth knowing): with `strtoul(base 0)`, `"8A"` parses as the single digit `8`
  and stops on `A`, so a hex byte seed silently produced `08` plus a bogus `0x000` entry. `--poke*=` now parse values
  base 16; the 2026-11-30 item-8b conclusion (panel stays `lit=0`) was measured through that parser, with
  `0x0712 = 08`, `0x0713 = 04` — re-test if that axis is ever reopened.
* Open, and it is a hardware question: does the app's own PROGMEM chain (`ptr + 0xBB9`, C-C) fill the base cell with a
  valid pointer on a real unit (the loader-era machine, with a card) — our core computes the base 0 in frame 0, and the
  device-visible signature of the seed is now measurable on tg5040 (`frames=2`, `data=1008`, ~136 IRQ/frame).
* The device lever exists: `src/libretro.c` gained **`GBUC_SEED_F1` (compile-time, shipped default 0 = no seed, no code)**.
  With `-DGBUC_SEED_F1=1` the core writes `0x0712=0x8A, 0x0713=0x04` at the frame-0/frame-1 boundary and logs
  `seed: 0x712=8A 0x713=04 at frame 1 (now 8A:04) — §F14 addendum 6 experiment`; the census rows are the measurement
  (`sent`/`frames sent` should reach 1008/2, mode normal, `lit` is the content question). Build it without editing the
  script: `GBUC_EXTRA_CFLAGS=-DGBUC_SEED_F1=1 ./build-tg5040.sh` (the Makefile appends `$(GBUC_EXTRA_CFLAGS)` to
  `CFLAGS`; host default build stays identical — `libretro.o` 118 072 B, no seed string, vs 119 096 B seeded).
  Gate with the knob off: rc=0, 54 ok lines, ten golden hashes.

**Device corroboration 2026-11-30 (`GBUC-2026-11-26-101stars-notitle-seed.txt`, owner: "screen empty").** The seeded
build reproduces the host machine exactly, and the knob is visible in the log: `seed: 0x712=8A 0x713=04 at frame 1
(now 0x8A:04)`; every perf row from frame 60 to 360 reads `lcd normal lit=0 sent=1008 dc_hi=1008 byte=0x0C` against
the control's `sent=504` — i.e. the device also streams **2 pages and then stops**, frames 2..376 all `normal, 0 lit`.
Frame 2 shows the one `blank` row (`byte 0x08`, display-off, rule 3). `keys: B=00 C=00 D=00` in **all 376 rows**
(PINB=DF, the owner's pad reads) — no press reached the app, so this run does not test the press→title axis (§F14's
rule: silent input is not proof).

**Hardware baseline (owner, 2026-11-30): "On a real Gamebuino Classic with a card (loader era) 101STARS plays
normally, shows its title."** So the title is a hardware fact; our loader-less core (OD-11) is the machine that does
not show it, and golden agrees with hardware on the *outcome* while disagreeing on the *path* (addendum 4).

**Tick-rate measurement (host, same seed).** `tests/probe_irq` gained `--pokeframe1=` for exactly this question:
```bash
make -j8 tests/probe_irq
tests/probe_irq tests/games/101STARS.HEX 5 --take=6000 --pokeframe1=0x712=8A,0x713=04 | awk '/^TAKEN/{v[$2" "$3]++} END{for(k in v) print k, v[k]}'
node tests/golden/golden_trace.js tests/games/101STARS.HEX -1 -1 6 0 5 --pcstats | grep -oE "pcstats f=[0-9]+|0x16=[0-9]+"
```
Unseeded: `f1 vec=0x16 755`, then **0** in frames 2-4 (only `vec=0x20` = ADC, 16/frame) — §F17's dead tick.
Seeded: `vec=0x16` **120/frame in frames 2-4** (TCCR1B=0x04 = prescale 4, OCR1A=0x118). Golden's own census:
**944-953** landings at `0x16` per frame, and it re-streams the title page every 4 frames (§F14 addendum 5).
So after the seed our app ticks at ~1/8 of golden's rate and streams 2 pages in 120 frames; the drawn glyphs
(126 non-zero at 0x513..0x5B4) stay in the buffer, never streamed. **Open axis: the app's own "send the next page"
gate** — which counter/tick it needs, at which PC, and why 120 ticks/frame do not satisfy it.

**Device run WITH presses 2026-11-27 (`GBUC-2026-11-27-101stars-notitle-seed-keys.txt`, owner: seeded build, 668 frames,
`contrast=1 logging=0 loader=0`).** The presses reached the app this time: `keys: B=00 C=00 D=10 -> PINB=DF PINC=FB
PIND=E7` in 33 of 668 rows (frames ~480-600). The panel result is unchanged: every perf row from frame 60 to 660 reads
`lcd normal lit=0 sent=1008 dc_hi=1008 byte=0x0C`, and no census row has lit>0 — **presses alone do not open the gate.**
Frame-level shape (host, same seed): `tests/probe_panelstream` reports frame 0 `data+=504 sent+=1`, frame 1 `data+=504
sent+=1` (second page, all zeros), frames 2+ `data+=0 sent+=0` — our app streams **two empty pages** and never a third.
Golden's twin (`--lcdstream=1`) prints frame 0 `data=504 data_nz=0`, frame 1 `data=502 data_nz=329 pixels_changed=1032`
(the title, in the SAME frame it draws), frame 5 `data=504 data_nz=329`, then `data=0` in frames 6-7: golden also
streams almost nothing, **but one of its pages carries the glyphs**, and the PCD8544 keeps what it was given
(`pixels_changed=0` afterwards, the picture persists). **Axis, restated: order, not rate** — the page our app sends is
written before the drawing, and no page is sent after it.

**Addendum 7 2026-11-27 (host): the send window has a shape, and it closes in frame 4.** `tests/probe_restart` gained
`--spdrstream=N` (log the first N `out SPDR` writes with PORTC/PC — the "who sends a page" census):
```bash
make -j8 tests/probe_restart
tests/probe_restart tests/games/101STARS.HEX 60 8=256 20=0 --pokeframe1=0x712=8A,0x713=04 --spdrstream=1400   | awk '/spdr f=/{split($2,a,"f="); c[a[2]]++} END{for(k in c) print "frame", k, c[k]}'
```
**SPDR writes per frame (seeded): frame 0 = 522, frame 2 = 517, frame 3 = 361, frames 4..59 = 0.** The app's frame
index is not the frame-boundary census: `sent=1008` (the device's number too) is frame 0's page + frame 2's page.
Send sites (word addresses): `0x2ED0/0x2ED3` (control: 0x10, 0x50), `0x2089/0x208C/0x208F`, the SPI spin `0x1C00`;
the LCD send routine is at word `0x2059` (byte `0x40B2`), entered through a `call Z` **dispatch at word `0x207F`**
(the app's 163 computed-`ijmp/icall` idiom, §F14 addendum 4), reached from `0x2079..0x207F`.
* The time gate is ruled out: the library's delay counter `0x0714:0x0715` (written at `pc=0x2A2F`) **keeps advancing**
  in the frames with no send — `0x7C→0x82` during frame 7, `--watchaddr=0x714`.
* The sent page is not the drawn buffer: 490 of frame 0's 522 bytes are `00` (`page nz=10`) and that byte string
  matches **no** SRAM window at the frame-1 boundary (`python3` scan of the `--sramdump=1` image) — i.e. the source
  buffer was written, sent, and cleared inside the frame.
* So the open question is now narrow and named: **which predicate at/around the dispatch `0x207F` stops being true
  from frame 4 on** (the counter moves, the tick runs, the drawing runs, the presses arrive — none of them opens it).
**Correction to addendum 6's wording:** "the page is sent before the drawing" holds for frame 0 only; frame 2 sends
*after* frame 1's drawing and still sends zeros, so the ordering claim is not the mechanism — the send window's
closing is.

**Addendum 8 2026-11-27 (host): the window is kept open by the TICK, and when it is open the app streams with
D/C LOW — the bytes arrive as commands.** Seeding `TCCR1B = 0x09` at the frame-0/frame-1 boundary (prescale 1, the
loader's value; `base = 0`, i.e. the app's own `st Z,r22` at `0x233C` zeroes it later in frame 1):
```bash
tests/probe_irq     tests/games/101STARS.HEX 5  --take=6000 --pokeframe1=0x81=9   # vec=0x16: 755 in f1, 0 later (app kills it)
tests/probe_restart tests/games/101STARS.HEX 60 8=256 20=0 --pokeframe1=0x81=9 --spdrstream=4000 \
  | awk '/spdr f=/{split($2,a,"f="); c[a[2]]++} END{for(k in c) print "frame", k, c[k]}'
#   frame 0: 522 · 2: 517 · 3: 1034 · 4: 517 · 5: 1013 · 6: 397   (base-seed run stopped after frame 3)
```
* **The send window is tick-driven**: with the extra tick the app keeps sending in frames 2..6 (3 000 SPDR bytes),
  where the base-seeded run fell silent after frame 3.
* **The gate is the D/C line, not the send**: the frame-3..6 writes all carry `PORTC=0x03` (RST high, CE low,
  **D/C low**) → every byte decodes as a command: `data=504 cmd=43446 ignored=36793`, `frames=1`, `lit=0`.
  Frame 0's page was sent with `PORTC=0x05` (D/C high) for its 504 bytes and `0x01` for the 18 commands. This is
  §F17's axis, seen from the sender's side: **the app stops driving D/C high after its first page.**
* All 522 `out SPDR` writes of frame 0 come from ONE site, word `0x1C00` (the SPI spin); the page is
  **6 groups of 84 bytes** (`byte=0x00` × 6 × 84 = 504). `0x2059` (word reached by the `call Z` at `0x207F`) is the
  LCD **init** call, not the per-frame stream — addendum 7's gate site narrows to the dispatch chain
  `0x1C17/0x1C18 → 0x1C00` (reachable only through the app's 163 computed-goto sites, addendum 4).
* Rate comparison of the app's frame-advance cluster (`0x22C2..0x22C6`, the hot cluster of golden's frame 5, the
  frame whose page carries the glyphs): golden **37 landings/frame**, our core (seeded) **18 landings in 8 frames**
  (`--watchpc=0x22c2`); Timer1 ticks 120/frame vs golden's 944-953/frame. The app's cluster runs at ~1/15 of
  golden's rate — the tick drives it, and the tick rate is inherited state (plan2-port §F17: loader-era TCCR1B).
* Tooling added: `tests/probe_restart --pcall=N` (histogram dump, top 10), `tests/golden/golden_trace.js
  --pcstats=N` (was hard-capped at 10 words), `tests/probe_irq --pokeframe1=`.
* Device lever: `GBUC_SEED_F1` in `src/libretro.c` seeds at the frame-0/frame-1 boundary — the natural next
  experiment is to seed the **tick** (`TCCR1B = 0x09`) there and read the census: host predicts `cmd` grows by
  ~3 000/frame while `data` stays 504 (`lit=0`), i.e. the device should show the same white panel.

**Device corroboration 2026-11-27 (`GBUC-2026-11-27-101stars-notitle-seedT1.txt`, 783 frames; `…-seedT1_F1.txt`,
re-run 06:48 with both knobs, 4 820 lines).** `seedT1` prints `seedT1: TCCR1B=0x09 at frame 1 (now 0x09)`; the `_F1`
log prints **both** lines — `seedT1: …` at line 359 and `seed: 0x712=8A 0x713=04 at frame 1 (now 0x8A:04)` at line 360
(an earlier reading of ours said the second line was missing: **false**, the log has been re-written by the owner's
re-run; grep for the pattern `seed: 0x712` in a line that also carries an `[INFO]` prefix — the device interleaves the
two log streams). Census, last rows (cumulative):
```
seedT1          : 504 data bytes, 1 frames sent, ignored 502 048, CE-high 588 863   (783 frames → ~676/frame)
seedT1 + seedF1 : 1008 data bytes, 2 frames sent, ignored …, CE-high …, 368 such rows, byte=0x0C, lit=0 (white)
host, 60 frames : seedT1 data=504 cmd=43 446 frames=1 | seedF1 data=1008 cmd=41 913 frames=2
                  seedT1+seedF1 data=1008 cmd=41 913 frames=2   ← IDENTICAL to seedF1, byte for byte
```
So on the device the combined seed lands exactly on the host's combined numbers, and the host shows the tick seed is
**inert once the base is seeded**: the app's own frame-1 `st Z,r22` (Z = base+0x7E = 0x0508) overwrites `TCCR1B` with
the summed counter bytes, so the seeded 0x09 is replaced by the app's value (TCCR1B=0x04 → 120 Timer1 ticks/frame).
These are also the **first device rows under the shipped rule-3 Display-Control** (OD-13): `mode=normal byte=0x0C`,
`lit=0` — the panel is on (white) and the two streamed pages are zero-content, exactly as the host predicts.
So the device reproduces the host: **the tick seed keeps ~2 pages/frame flowing, but as commands (D/C low), not
picture** — `data` stays 504, `lit=0`, panel white, exactly as predicted. No `RST low -> reset` line appears in any
of these logs (`rst_low=0`): the app never drives the panel's RST low, so it never resets the CPU (that breadcrumb is
the core's own, `src/log.c`, plan2-port §6.4 — it is not a key press, so Run 3 needs no action).
**The paradox, stated plainly (host + device, same two seeds):** `TCCR1B=0x09` seeded → the app's own `st Z,r22` in
frame 1 writes **0** (base 0 → register file) → tick dies, yet the stream keeps flowing to frames 2..6 **with D/C low**;
`base=0x048A` seeded → the same store writes **0x04** → tick lives (120/frame), the stream sends 2 pages **with D/C
high** and stops after frame 3. Real hardware (owner: 101STARS plays and shows its title) has the counter live, so the
frame-1 store writes the counter value, not 0, and drives D/C high for every page. **Open axis: the byte the app stores
into TCCR1B (the 32-bit sum at `pc=0x4666..0x4674`, `st Z,r22` with `Z = base+0x7E`) and the D/C drive, together.**

**Addendum 9 2026-11-27 (host, instruction level): the byte is named, the D/C drive is named, and the sender's own
poll loop is named.** Tooling added for this: `tests/golden/golden_trace.js --watchregs=10,11,…` (extra registers on
the golden `watch PC=` line; the probe's watch line already carries `r0:r31`), and `tests/probe_restart --pokeframe2=`
(seed applied **after frame 1**, the twin of `--pokeframe1=`).
```
node tests/golden/golden_trace.js tests/games/101STARS.HEX -1 -1 4 0 3 \
     2333,2334,2335,2336,2337,2338,2339,233A,233B,233C --watchregs=10,11,12,13,14,15,22,23,24,25
  watch PC=0x2339 SP=08CF X=0000 Y=048A Z=0508 r18:r23=50:255:244:255:62:0 …
  regs  PC=0x2339 r10=08 r11=05 r12=E1 r13=04 r14=09 r15=05 r22=3E r23=00 r24=00 r25=00
tests/probe_restart tests/games/101STARS.HEX 4 --watchaddr=0x508      # the field the store writes
  f=0 0x508 00000000->00000032 @pc=0x2579 st  Y=048A Z=0508           # both engines: 50
  f=0 0x508 00000032->00003D32 @pc=0x233A st  Y=048A Z=0509           # ours -> 61
node … -1 -1 4 0 3 --watchaddr=0x508
  f=0 0x508 00000000->00000032 @pc=0x2BF4 st  Y=048A Z=04E3           # golden: 50
  f=0 0x508 00000032->00003E32 @pc=0x2339 st  Y=048A Z=0500           # golden -> 62
```
1. **The stored byte is the app's own uptime field** `base+0x7E` = 0x0508 (a 32-bit ms counter, same units as
   golden's `millis`): both engines write 50 there in frame 0, golden's frame-1 sum lands on **62**, ours on **61**.
   The sum is `ld r18,Z / add r22,r18 / adc r23..r25 / st Z,r22` (words 0x2334..0x233A) — so `TCCR1B` is fed by a
   *content* byte, not by a prescale constant, and a value ≥ 8 (bit3 = WGM12) is what the app asks for.
2. **Ruled out (measured):** seeding that field changes nothing — `--pokeframe1=0x508=32`,
   `0x508=32,0x81=9`, `0x508=32,0x509=0,0x81=9`, `0x508=62` and `--pokeframe2=0x81=9` all give the control census
   `data=504 cmd=43446 frames=1`. Seeding `TCCR1B` **after frame 1** (`--pokeframe2=0x81=9`) is inert: the window
   closes in frame 1, so only the frame-1 seed (`--pokeframe1=0x81=9`) keeps it open.
3. **The sender's poll loop is named:** with the frame-1 tick seed, `TCCR1B` is toggled at words
   `0x1F06/0x1F25/0x1F26/0x1F2B` (values 01↔09, 02, 03, 80, 81, 82, F6) in frame 1 — the `st SP=08C0 Y=08C2 Z=0040/0081`
   pair that turns the timer on and off. Golden never writes `TCCR1B` in frames 0-3: its engine keeps the I/O registers
   outside the SRAM window our `--watchaddr` reads, so golden's `TCCR1B=9` is an **engine-init fact**, not an
   instruction we can copy (plan.md §12 OD-11: the loader era is not in our core).
4. **The D/C drive, census (SPDR writes grouped by PORTC, frame-1 tick seed):**
   frame 0: `PORTC=0x01 ×18` (init commands) + **`PORTC=0x05 ×504` (D/C high — the only page the app ever sends as data)**;
   frames 2..7: `PORTC=0x03` only (517, 1034, 517, 1013, 538, 517) — **CE low, D/C low, RST high, no D/C rise at all**.
   That is the whole §F17 remaining axis in one line: *the sender keeps working every frame, and raises D/C only once,
   in frame 0.* Device rows agree (`data=504 dc_hi=504`, and `1008/2` with the base seed).
**What is NOT the axis (measured):** the tick rate, the drawing, key presses, the Display-Control reading (rule 3 ships),
the `0x00`-as-NOP reading, `PORTD` D/C sources, the LPM window, seeding `base+0x7E`, seeding after frame 1.

## F15. MEASURED 2026-11-30 (host): golden's `jmp` decode lands **past the target on every corpus ROM** — every golden comparison starts from a different app

All six corpus ROMs begin with the same reset word `0C 94 <lo> <hi>` = `0x940C` = `jmp k`
(our row `{ 0xfe0f, 0x940c, "jmp", GBUC_OP_JMP, 2, 3 }`, `src/cpu.c:230`), and `k` is the **second word,
read as a word address**: Binutils prints `0c 94 cc 06` as `jmp 0xd98`, a **byte** address = word `0x6CC`.
`tests/enc` discipline: `avr-as` is the oracle (plan.md §6.2).

| ROM | reset words | true target (word) | our landing | golden's landing | delta |
|---|---|---|---|---|---|
| a2k.hex | `0C 94 14 03` | `0x0314` | `0x0314` | `0x0323` | +15 |
| blocks.hex | `0C 94 73 02` | `0x0273` | `0x0273` | `0x0282` | +15 |
| braverats.ino.hex | `0C 94 1D 04` | `0x041D` | `0x041D` | `0x042C` | +15 |
| moumou.ino.hex | `0C 94 95 02` | `0x0295` | `0x0295` | `0x02A4` | +15 |
| sndfx.ino.hex | `0C 94 4E 01` | `0x014E` | `0x014E` | `0x015D` | +15 |
| 101STARS.HEX | `0C 94 CC 06` | `0x06CC` | `0x06CC` | `0x06DB` | +15 |
| `tools/enc/probes/jmp-landing.s` probe | `.word 0x940C / .word 0x0100` | `0x0100` | `0x0100` | `0x013F` | **+63** |

Repro (one line per row): `tests/probe_restart <rom> 1 --watchpc=0x<target>` for our core, and
`node tests/golden/golden_trace.js <rom> 30 42 1 0 0` → its own trace line `E JMP 0323 @0000`.
The probe's 24 x `adiw r24,1` from word 0x100 + `rjmp loop` make the landing readable off the
`watch PC=` chain (words before the landing never execute). Target word list: build with
`avr-as -mmcu=atmega328p` + `avr-objcopy -O ihex -j .text` (header of the probe file).

**What golden's landing word is.** In both titles checked, the +15 word is the **branch test of the
`.data` copy loop**: a2k word `0x323` = byte `0x646` `cpc r27, r17`; 101STARS word `0x6DB` = byte
`0xDB6` `cpc r27, r17`. The words it skips are avr-libc `__start`'s setup —
`eor r1,r1 / out 0x3f,r1 (cli) / ldi r28,FF / ldi r29,08 / out SPH / out SPL / ldi r17,<hi(data_end)> /
ldi r26,r27 (0x0100) / ldi r30,r31 (flash image) / rjmp +4` — so golden runs the copy loop test with X, Z
and r17 as **engine leftovers**, not as the compiler set them (§F14 measured `Y=0x08FF, Z=0x6A3A` at the
callee on its side). Side effect of the same bug: golden's reset leaves `SP = 0` (the probe trace prints
`SP=0000`, and a `PUSH` then dies in `AtmelProcessor.js:1462`); the corpus runs show `SP=08FF` only because
the late landing happens to be **after** the app's own `out SPL/SPH`. Our model sets `SP = RAMEND` at reset
(the chip's hardware reset, `src/ctx.c` `GBUC_SP_INIT`).

**Consequence, and it is corpus-wide, not 101STARS-only.** On every title golden's app skips its
`.data`/`.bss` init set-up and reaches `main()` with foreign registers, so §F14's "the split happens
before frame 0 ends" and its **disjoint call-target census** (ours 52 / golden 20, no intersection in
frames 0-5) are the *expected* result of a different first instruction, not a tool bug and not a state
bug in our core. Golden's `lit=1032` title screen is drawn by an app that never ran its own startup.
Every behaviour comparison against this engine (panel census, frame-0 state, audio shape) inherits that.

**Ruling (fidelity order: hardware > golden > invent, plan.md).** Our decode is the one Binutils and
the compiler agree on, so on this axis golden is **not** the reference; no change to `src/cpu.c`.
Recorded, not fixed, because the reference engine is read-only (plan.md §4) and we do not port its bugs.

**What this does NOT settle.** It does not answer §F14's hardware question (real hardware and the golden
engine show the title; the open ask is a *long* device run of 101STARS — §F14's block keeps that). It does
not touch the gate: plan.md §10.1's hashes are self-generated from our core (plan2 §0), not golden output,
so all ten rows and `tests/run-tests.sh` **rc=0 with all golden hashes matching** stand unchanged (re-run
2026-11-30 after this measurement: green).

## Rules for whoever picks these up

## F16. NAMED 2026-11-27 (host), knob implemented, default unchanged: a program-memory read at Z ≥ 0x8000 (past ATmega328P FLASHEND) — we wrap, golden answers 0xFF, hardware reads 0x00

**The gap.** `GBUC_OP_LPM` used `ctx->flash[(z >> 1) % GBUC_FLASH_WORDS]`: a 16-bit Z operand above
`FLASHEND = 0x7FFF` wraps into the app's own image, i.e. **the app reads its own code as data**. The
golden engine (after F13's twin fix) indexes a 0x8000-word array and answers `0xFF` (erased); real
hardware answers `0x00` for a program-memory read above FLASHEND. Nothing in the corpus is measured
to hit it (below), so this is a **named model gap with a unit witness**, not a title symptom.

**The knob** (`src/ctx.h` field `lpm_overflash`, helper `gbuc_pm_byte()` in `src/cpu.c`; the engine reads
no environment — the probes set the field): `0` wrap (today's, shipped, gate-green), `1` → `0xFF`
(golden's answer), `2` → `0x00` (hardware). Dev knob `GBUC_LPM_OVERFLASH=` in `tests/probe_restart.c`
(read **after** `gbuc_board_load_flash()`, which ends in `gbuc_ctx_reset()` — read earlier and the reset
wipes it; that is how the first attempt silently failed) and `--overflash=0|1|2` in `tests/probe_panelstream.c`.

**Unit witness** (`/tmp/over.hex`: `nop` at word 0, then `ldi r30,0x04 / ldi r31,0x80 / lpm r8,Z+ /
rjmp +1 / nop / rjmp -6`, so Z = `0x8004` every pass):
`GBUC_LPM_OVERFLASH=k tests/probe_restart /tmp/over.hex 1 --watchpc=0x0004` and read r8:

| k | answer | meaning |
|---|---|---|
| 0 | `F0` | wraps to byte 0x0004 = the app's own opcode byte (hardware has no such wrap) |
| 1 | `FF` | erased cell — the golden engine's answer |
| 2 | `00` | out of range — the hardware answer |

**Corpus census:** 101STARS with each answer is indistinguishable — `tests/probe_panelstream
tests/games/101STARS.HEX 40 --settings=defaults --overflash=k` gives `lit sum=3880, data sum=28455,
sent sum=0` for k = 0, 1 **and** 2. Its `lpm` Z values stay inside the image (measured `Z = 0x0C04/0x0C08`
at §F14's chain), so §F16 is **not** the 101STARS axis; §F14's C-C bisect stands, and this closes the
"the app reads flash out of range" branch of it. Measured with the engine's own census (`ctx.pm_census/pm_reads/pm_over/pm_z_max`, enabled by
`GBUC_PM_CENSUS=1` in the probe — the flag is 0 in the shipped machine, so the LPM path pays one test):
60 frames, `--settings=defaults` — 101STARS `reads=256498 over0x8000=0 zmax=0x77A7`; blocks.hex `18545/0/0x77A7`;
a2k.hex `11644/0/0x77A7`; sndfx.ino.hex `13728/0/0x77A7`. The highest program-memory read in every corpus title is
**0x77A7 = the settings page's last byte** (plan.md §12 OD-12's window `0x7780..0x77A6`+1), and **no ROM reads at or
above 0x8000**. No corpus ROM is measured to cross FLASHEND at all:
`tests/probe_restart tests/games/<each> 60 --settings=defaults --watchpc=0x0016` answers the same reset-vector
landing count at k = 0, 1 and 2 (blocks/a2k/101STARS/sndfx 300, moumou 0), and the gate's ten golden hashes
match under the default (k = 0).

**Gate after the change:** `make -j8` warning-free; `tests/run-tests.sh` rc=0 with all ten golden frame
hashes matching (default `k = 0`, so the shipped machine is unchanged).

## F17. OPEN (host 2026-11-27): 101STARS' panel is blanked by the app's **own command stream**, and the byte that does it is now named (`0x00`); with `0x00` read as a NOP the panel is **all-on** by frame 3, not the title

New census (dev): `struct gbuc_lcd.mode_byte` records the last byte that went through
`display_control()`, and `tests/probe_panelstream` prints it in its per-frame row (new `byte` column). Runtime twin
`l->nop00_nop` (default from the `GBUC_LCD_NOP00_NOP` macro, set by `--nop00=nop|blank`) so both readings run in **one**
binary. **Set both switches AFTER `gbuc_board_load_flash()`** — that call ends in `gbuc_ctx_reset()` + `models_attach()`
(`gbuc_lcd_init`), which zero a field set earlier (measured: set before, the knob silently did nothing).

`tests/probe_panelstream tests/games/101STARS.HEX 8 --settings=defaults --nop00=…`

| frame | `--nop00=blank` (shipped) | `--nop00=nop` (upstream + chip) |
|---|---|---|
| 0-1 | normal, lit 0, data 504, `byte 0x0C` | normal, lit 0, data 504, `byte 0x0C` |
| 2 | **blank**, cmd 517, nop00 139, **`byte 0x00`** | **normal**, cmd 517, nop00 139, **`byte 0x03`** |
| 3 | blank, cmd 1034, nop00 756, `byte 0x00` | **all-on**, cmd 1034, nop00 756, **`byte 0x01`** |
| 4-5 | blank, `byte 0x00` | all-on, `byte 0x01` |

So: the byte holding the shipped panel blank **is `0x00`** (546/756 per frame, D/C low), and the app's stream is a
*sequence of display-mode bytes* — `0x0C` (normal, from the library's `begin()`), then `0x00`, `0x03` (inverted),
`0x01` (all-on). `0x00` is not a PCD8544 instruction (§F17's knob reads it as a NOP), and reading it that way does not
produce the title: the panel goes **all-on** (every pixel lit) at frame 3. lit stays 0 in both readings (all-on is
"all pixels on", not the frame buffer's content).

Supporting interrupt/register census (`tests/probe_irq tests/games/101STARS.HEX 6 --settings=defaults --vectors=24 --take=14 --from=2`):
frames 2-5 take **16 interrupts per frame, all Timer0 overflow (vec 0x20)**; **Timer1 is stopped by the app itself**
(`TCCR1A/B = 00`, `TCNT1` frozen at `0x00D9`, `OCR1A = 0x0118`, `TIMSK1` rising 02→06) — so Timer1 COMPA can never fire
in this machine, which is the measured reason behind "golden 944 COMPA/frame vs ours 0". The app's SPI loop is visible in
the same census: `SPSR 01 -> 81` + `SPDR = 40/80/00/F0` at **pc 0x1C00** (the `SPI.transfer` spin), and in frames 2+ the
app writes **no PORTC at all** — the control lines (RST/CE/**D/C**) are never re-asserted there, while PORTD bit5
(0x20 ↔ 0x21, pc 0x2BC3) toggles around those transfers.

**Measured, 2026-11-27, and the PORTD D/C hypothesis is INERT (dev knob `--dc=portc|portd5|portd0`, `l->dc_source`,
default `GBUC_LCD_DC_PORTC`)**: taking D/C from PORTD bit5 or bit0 makes the census **worse**, not better — frame 0 becomes
blank with `data 0 / cmd 504` (the 504 display-data bytes of the startup page are read as commands), frames 2+ are
identical to the shipped reading (`blank`, `nop00 139→756`). So the app's PORTD bit5/bit0 toggles are **not** this panel's
D/C line, and the shipped PC2 reading is the only one that ever lets display data through (`data 504` in frames 0-1).
The mechanism behind those PORTD writes is named: `st X,r24` at word 0x2BC3 with **X loaded from a PROGMEM table**
(word 0x5770 `lpm r26,Z+ / lpm r27,Z`), i.e. the app writes a port register through a pointer it read out of flash
(the `portOutputRegister` idiom, plan.md §2) — and the port it reaches is PORTD, whose bits 5/0/6 are also what the
backlight/speaker pins are on this hardware.

**Negative results, 2026-11-27 (the engine's own LPM window census: `ctx.pm_win_lo/pm_win_hi/pm_hist[256]`, probe
`--pmwin=LO=HI`, 128-byte buckets; census implied by the window)**

`tests/probe_restart tests/games/101STARS.HEX 20 --settings=defaults --pmwin=0x0=0x7fff` — 20 frames, 82321 LPM reads,
all in low program memory: `0x0680=27683, 0x0700=22272, 0x0B00=16576, 0x0A80=7324, 0x0B80=2825, 0x0C00=2805,
0x0600=2006, 0x0C80=378, 0x0080=136, 0x6A80=128, 0x6B00=84, 0x6A00=80, 0x07780=20`. So the app's `lpm` traffic is its
**data blobs in 0x0600-0x0C80** (read every frame) plus the settings page (0x7780, 20 reads/frame = the OD-12 window);
no code region is `lpm`'d. The pointer chain therefore does NOT come from a flash table.

**And the C-C arithmetic has no ROM source** (byte search over the whole image, word-aligned 16-bit patterns):
`8A 01` (ours Y=0x018A) occurs **once**, at byte 0x5B5C; `D8 04` (golden's Y=0x04D8) occurs **once**, at byte 0x3722;
`8A 04` (the "app base 0x048A" of §F14 addendum 2) and `96 11` (the pointer 0x1196 that yields 0x018A) occur **zero**
times. Both engines' Y is therefore *computed*, not table-loaded, and §F14 addendum 2's "the base is a ROM immediate
0x048A (call site byte 0x25E4)" is **measured false** — that name must not be reused. The 0x34E deficit stays unnamed.

**Bisect tooling + the pointer-cell answer, 2026-11-27**

New twins on both engines (probe `tests/probe_restart`): `--ytrace[=N]` (log every step that SETS Y, with X/Z/SP),
`--yset=<hex>` (only the steps that set Y to a given value) and `--ramwatch=LO,HI[,VAL]` — the twin of golden's
`--frange`/`--frmatch`, over the whole address space (register file 0x00-0x1F = R0..R31, I/O, SRAM), attributed to the
instruction that made the change. On the golden side `tests/golden/golden_trace.js --frange` now covers 0x000..0x8FF
(`frRead`: registers via `.get()`, SRAM via the flat array) and `--frmatch=CELL,VAL` prints the writer instruction with
`flash=`, `next=`, X/Y/Z/SP.

Measured, on the cells §F14 named as the pointer's home:
- `--frange=0x8cc,0x8cd --frmatch=0x8cc,0xd8` (golden, frames 0-1): golden's `0x04D8` lands in **cell 0x08CC** at
  frame 1 by `push r29,r28`-shaped prologue writes at words 0x2C79 / 0x21D8 (`SP=0x08CD`) — i.e. **cell 0x08CC/0x08CD is
  the stack** (our `SP = 0x08CD` at the same moment, `--ramwatch=0x8cc,0x8cd`: `push` at word 0x1BAA writes 0x04 there).
- The **content** golden's Y points at, `0x04D8`, holds the word `0x0219` in **both** engines (frame-1 SRAM dump), and
  the first 5 words from `0x048A` are identical (`0x0, 0x0, 0xFF00, 0x320, 0x3D4`); the 6th differs (golden `0x0908`,
  ours `0x0000`). `0x04D8 - 0x048A = 0x4E` = 78 bytes = 39 words.
- `--ytrace`: our first Y writes are `0x00FF, 0x08FF, 0x0D96` (startup, words 0x06CE..0x06E9) then **`0x048A` at word
  0x2574 (`movw r28,r24`, r24:r25 = 8A:04)**; golden's `--frange` reconstruction sets the same `0x048A` (change
  attributed to the following instruction, words 0x2553 → our 0x2574). So **both engines reach Y = 0x048A at the same
  app instructions**; the divergence is in what is *pushed* later (golden pushes `0x04D8`, we push `0x048A`), i.e. the
  0x34E offset enters through a value that a callee leaves in r24:r25, not through the base.
- Frame-1 SRAM at frame end: **439 cells differ of 2048, first divergence 0x0194** (re-measured, matches §F14).

**PORTD census names the app's frame-2+ port traffic (dev): `tests/probe_irq tests/games/101STARS.HEX 12 --writes=60 --take=60 --from=2`**
`PIND/PORTD/DDRD = F7/20/28` (steady), `F7/21/28`, `F7/60/28`, `F7/41/28` — the toggling bits are **PD5 (0x20, output:
the backlight), PD0 (0x01) and PD6 (0x40)**, with DDRD = 0x28 (PD5 + PD3 outputs). No PORTC write appears in the whole
frame-2+ census, and `sent+` (bytes the panel accepted as a completed frame) is **0 from frame 1 on**, so the library's
`Display::update()` sequence is never run there: the app draws into its RAM page (measured in §F14) and never streams it.
That is the shape of the device symptom — content in the buffer, no frame streamed, panel held by the last command.

**The mechanism is now named (2026-11-27): the app feeds `TCCR1B` from the top byte of a 32-bit counter, and its 5th byte is 0**

`--ramwatch` covers the SFR window now (`ctx->io[]`), and `--ctxat/--ctxring/--ctxhits` print the N last executed steps
before a PC; `--pcstats=FROM,TO` is the twin of golden's `--pcstats` (per-frame landing histogram).

- `tests/probe_restart tests/games/101STARS.HEX 3 --settings=defaults --ramwatch=0x80,0x81` names **every writer of
  Timer1's control registers**: frame 0 `TCCR1B 00->02->03` (words 0x2AB0/0x2AB3, `st X,r24` with `Z=0x0081`),
  `TCCR1A 00->01->00` (0x2AB8, 0x2737), `TCCR1B 03->00` (0x273B), `00->08->09` (0x2748/0x274B) — Timer1 ends frame 0 on
  `CS1 = clk/8`. Golden's `--frange=0x81,0x81` shows the same two legs (`0>3` at word 0x2BF4, `3>9` at 0x1BE9):
  **the engines agree here**.
- In frame 1 our core writes `TCCR1B = 00` at **word 0x233C = byte 0x4678 `std Z+2, r24` (Z = 0x0081)**. `--ctxat=0x233C`
  shows the code: the app loads **four bytes from `Z-0x90` = SRAM 0x08F0..0x08F3**, adds 1 (`subi/sbci ×4`) and writes the
  four bytes back, so the byte stored into `TCCR1B` is **the counter's most significant byte**. `--sramdump=0`: that
  counter is `0x00000000` in **both** engines, so its byte3 **is 0** — writing 0 into `TCCR1B` means `CS1 = 0`,
  **Timer1 stopped**. It is not an invented value and not a control-flow difference: same instruction, same operand.
- Consequence, measured per frame (`--pcstats` vs golden `--pcstats`, frames 2-5): golden takes **944-953 landings at word
  0x16 (Timer1 COMPA) every frame** and its hot code is the app loop at words **0x22C2-0x22C6** (30-47 hits/frame); our
  core takes **0** Timer1 interrupts and its hot spots are the startup busy-wait at words **0x1F06-0x1F0C** with
  **~4300 hits/frame** (golden: 50-90). Golden's LCD stream (`--lcdstream`) shows the title page streamed in **frames 1
  and 5**: `data=504, data_nz=329, pixels_changed=1032, lit=1032`; our core streams data in frames 0-1 only and then the
  command-only loop (§F17's census above).

**Resolved the "why does golden keep Timer1 running" question (2026-11-27): golden executes the same instruction and writes `9`, because its counter byte is 9**

Golden-side dev flags added to `tests/golden/golden_trace.js`: `--vtregs` (the engine's own TCCR1A/B, TIFR1, TIMSK1,
TCNT1, OCR1A, SREG, NextTimerEvent at every word-0x16 landing) and `--ttrace=LO,HI` (print every change of that timer
state, with the PC that made it).

- `--ttrace=0,2`: golden's `TCCR1B` is `0` at reset → `3` (word 0x6ED, the app's startup) → **`9` at word 0x2AE1, and it
  stays 9 through frames 1 and 2**. Golden's `--frange=0x81,0x81` reports **no write to `TCCR1B` in frames 1-4**, and the
  word-0x16 landings are 944-953/frame (`OCR1A = 0x0118`, `TIMSK1 = 0` at the landings).
- Golden **does reach** our counter code (`--ttrace` shows it stepping at words 0x232F/0x236E/0x2371 in frame 2), and at
  word 0x233C it stores the counter's MSB — in golden that byte is **9**, so the write leaves `TCCR1B = 9` (clk/8,
  Timer1 runs). In our core the same instruction stores **0** (counter at SRAM 0x08F0..0x08F3 = `0x00000000`),
  i.e. `CS1 = 0`, Timer1 stops — which is what the datasheet says a `TCCR1B = 0` write means (plan.md §6.4).
- So this is **not** an engine-model difference: the operand differs because the value the app pushed on the stack differs,
  and the stack value traces back to the app's own data — §F14's frame-0 divergence at SRAM 0x0194 (golden `65 20 53 63 72
  65`= "e s c r e", ours `08 09 07 06 04 02`). F14's first-divergence cell is upstream of the counter, and the counter's
  MSB decides `CS1`.

**And the frame-0 ordering is now named (2026-11-27): the same string copy runs in both engines; our core then runs a code the app does not run in golden's frame 0**

`--pcfirst=<word list>` (golden, dev): the first execution of each watched word in a traced frame, with X/Y/Z/SP/r24:r25.

- `--frange=0x194,0x199` (golden) → the bytes `65 20 53 63 72 65` are written at words 0x6D9/0x6DA (`std Y+k, r24`, the
  app's string copy). `--ramwatch=0x194,0x199` (ours) → **the same writes, same words, same bytes** (`st X,r24` with
  `X = 0x0194..`, `Z = 0x6AC5..`), and then, in our frame 0, **word 0x1B9C `st Z,r24` (Z = 0x0194, Y = 0x018A, SP = 0x08F1)
  overwrites them with `08 09 07 06 04 02`**.
- `--pcfirst=0x6d9,0x1b9c,0x1c00` (golden, frame 0): word 0x6D9 runs (`X=0x130 Y=0x8FF Z=0x6A60`), and **word 0x1B9C is
  not executed in golden's frame 0 at all**. Golden's frame 0 is busy elsewhere (`--pcstats`: 237 word-0x16 landings and
  the hot words 0x2A66-0x2A6F with 80+ hits each), i.e. golden spends frame 0 in its bootloader/loader context
  (plan.md §12 OD-11: our core ships no bootloader, so our app starts at cycle 0 of frame 0).
- Consequence, stated as a fact, not a fix: the frame-0 SRAM content difference at 0x0194 (and the 439-cell frame-1
  difference) is a **timeline** difference — golden's app runs its init sequence later in the frame — and the counter byte
  that decides `CS1` (§F17 above) is downstream of it.

**"Same words, different data" — the code axis is closed (2026-11-27)**

`--flashdump=word[,word]` (golden, dev) prints golden's own flash words. At words 0x0, 0x1, 0x2, 0x4, 0x6DB, 0x6DC and at
the words the bisect cared about (0x6E1/0x6E2/0x6E6/0x6E7/0x6E9, 0x2553, 0x2573, 0x1B9C, 0x233C) golden's flash equals our
decoded image word for word. The reset vector is `jmp 0x06CC` on both (decoded from word 0x0 = `940C 06CC`), and the
startup code is the standard avr-gcc prologue at bytes 0xD98.. (SP=0x08FF, `.init8` copy `lpm r0,Z+ / st X+,r0` from
`Z = 0x6A30` to `X = 0x0100..0x0124`, then the `.init3` clear `st X+,r1` from `X = 0x024C..0x02CB`).
`GBUC_PM_CENSUS=1 --pmwin=0x6a30=0x6b53`: our core reads 292 bytes there and the copied block is **identical** to golden
(`0x0100: 00 00 1C 07 80 00 01 00 00 00 65 01 30 00 48 49 47 48 53 43 4F 52 45 3A 00 47 41 4D 45 20 4F 56 45 52 00 43` =
the "HIGHSCORE:" strings) — the app's data at 0x6A30 is inside the `.hex` (app ends at word 0x6B53), not in erased flash.

`--pcfirst` word "misses" were attribution artefacts: golden's `--frange` attributes a change to the instruction
**executed after** it, so 0x6E1 (the `.init3` body `st X+,r1`) appears as 0x6E2, word 0x2573 appears as 0x2553-0x2554 and
word 0x233C appears as 0x236E/0x2371. Both engines run the same instructions; the differences this section has named are
**operand values** (the counter byte that decides `CS1`, the value pushed into the stack slot at 0x08F3: golden `0x25`,
ours `0x0D`) and the **frame in which** a code runs (word 0x1B9C in our frame 0, golden's frame 1) — i.e. the timeline
set by golden running the bootloader first (plan.md §12 OD-11: we ship none).

**The D/C question is CLOSED by the next device run (`GBUC-2026-11-26-101stars-notitle-new-emu5.txt.xz`, 38 420 lines, frame 300 reached at 26 %)**

- The new census answers it: every `perf:` row reads **`lcd blank lit=0 sent=504 dc_hi=504 byte=0x00`** (10/10 samples,
  identical from frame 30 to frame 300). So **D/C DOES go high** and **504 display-data bytes are delivered** (one full
  page), then the panel's mode is set by **byte 0x00** = our display-control 0 = BLANK. 25 536 display-control bytes in the
  log, top `0x03 (mode 0x03)` = 13 516; `pad=0x0000` in all 12 samples; audio flat, as in emu4.
- ⇒ the axis is not the pins, it is **the reading of the app's `0x00`/`0x02`/`0x03` stream** (the §F17 open owner call, now
  with hardware evidence for the panel state).

**Three Display-Control readings, measured side by side (`gbuc_lcd_set_dc_rule(0|1|2)`, probe `--strict=0|1|2`)**

| reading | filter | 101STARS (40 f) | blocks (12 f) | a2k (20 f) |
|---|---|---|---|---|
| 0 = shipped loose | `(b & 0xF0) == 0` accepts 0x00..0x0F | `blank=38 normal=2` (byte 0x00) | `12/12 normal` | `20/20 normal` |
| 1 = reference driver (Adafruit) | bit 5 only (`b & 0x20 == 0x20`) | `blank=3 normal=37` | **`12/12 BLANK`** (library's 0x0C/0x08 ignored) | `20/20 BLANK` |
| 2 = group OR library base | `(b & 0x28) != 0` (bit 5 = Adafruit's group, bit 3 = Display.h base 0x08) | **`blank=1 normal=39`** | **`12/12 normal`** | **`20/20 normal`** |
| **3 = SHIPPED (§12 OD-13)** | rule 2 **and not** Function Set (`(b & 0xF8) != 0x20`, so `0x21` H=1 acts) | **`blank=1 normal=39`** | **`12/12 normal`** | **`20/20 normal`** |

Rule 3 is what ships: rules 1/2 without the Function-Set guard swallow `0x21`, the byte `Display::begin()` uses to enter the
extended set — measured as `tests/lcd_test` "Function Set 0x21 enters the extended set" failing and the 512-case addressing
census moving 2 -> 97 divergences. The guard changes no title census.

Reading 2 is the one that satisfies **both** drivers at once: it accepts Adafruit's 0x20/0x24/0x25/0x21 and the
library's 0x08/0x0C/0x2C, and it **ignores 101STARS' whole census** (`0x00 0x02 0x03 0x06 0x07` carry neither bit).
`--nop00=nop` is inert under 2 (identical census), because 0x00 is already not an instruction. Unit witness:
`tests/lcd_test` stage 5 pins all three readings. Shipped default is now **3** (plan.md §12 OD-13, ratified 2026-11-27; gate rc=0, ten golden hashes green,
`tests/lcd_test` witnesses it). Device repro of the old behaviour, for a paired run: `-DGBUC_LCD_STRICT=0`.

**The content axis, measured on both engines (2026-11-27): golden streams a non-zero page, we never do**

`node tests/golden/golden_trace.js tests/games/101STARS.HEX -1 -1 6 --lcdstream=1` (per-frame panel stream census):
```
frame 0: data=504 data_nz=0   cmd=18  pixels=4032 pixels_changed=0     <- the same all-zero page BOTH engines stream
frame 1: data=502 data_nz=329 cmd=12  pixels=4016 pixels_changed=1032  <- golden's title page (sum 30295)
frame 2: data=2   data_nz=0   cmd=1
frame 5: data=504 data_nz=329 cmd=13  pixels=4032 pixels_changed=0     <- the title re-streamed, unchanged
```
Ours (`tests/probe_panelstream tests/games/101STARS.HEX 8`): `data=504` at frame 0 **and nothing after** (frames 2+:
`data+=0`, `sent+=0`), so we stream only the zero page and the panel shows white. Frame 0 agrees with golden;
**frame 1 is where the frame buffer is empty in our run and full in golden's.**

**Inherited-state experiment (`GBUC_INHERIT_SEED` + `GBUC_SFR_SEED_PAIRS`, `src/board.c`; default 0)**

Seeding the loader-inherited state after the image load (the app starts *inside* the loader's machine: golden's
`--peek=0x81` = 0x08000009 at frame 0, ours 0x00000000) is **measured inert** on the panel stream:
```
seed TCCR1B=9                      : frames=8 blank=6 normal=2 (nop00=2785 display=509 data=504)  == default
seed TCCR1B=9 + counter 0x08F0..03 = 09 00 00 00 : identical census (nop00=2785 display=509 data=504)
```
`--watchaddr=0x81` explains part of it: in **our** frame 0 the app's own init writes TCCR1B (`0x2AB0 st` -> 2,
`0x2AB3 st` -> 3, then bytes 0x05/0x0D/0x13), so a seeded value is overwritten at frame 0 — the seed is not where
golden's page comes from. The knob stays (default 0, log line `inherit seed: N SFR byte(s) applied`) for the owner's
experiments; the axis that remains is the frame-1 frame-buffer content, i.e. §F14's content axis in the frame-0/1
timeline (§F12's C-B: base 0 from a failed `new`).

**Strict reading confirmed on the device (`GBUC-2026-11-26-101stars-notitle-new-emu6.txt.xz`, 5 932 lines, `-DGBUC_LCD_STRICT=1`)**

All 8 census rows read **`lcd normal lit=0 sent=504 dc_hi=504 byte=0x0C`** — the panel is in **normal** (not blank),
the 504-byte page is delivered, `lit=0`. Owner's report, asked explicitly: **"empty screen, white"** — i.e. segments driven, LCD on, nothing drawn. That is
the predicted outcome, and it separates the two axes:
- the MODE axis is real and the strict reading fixes it (loose: blank/`byte 0x00`; strict: normal/`byte 0x0C`);
- the CONTENT axis is what is left: the page the app streams at frame 0 **is zeros** —
  `tests/probe_irq tests/games/101STARS.HEX 2 --writes=600 --take=600 --from=0 | grep SPDR` →
  `21 14 F4 20 0C 40 80` then `00` x163 (172 bytes, 163 zero). A lit panel showing an all-zero page is a white screen.
  The title pixels are in the frame buffer (addendum 2) but never streamed: after frame 1 no page is streamed (§F17
  Timer1 chain). Note this run has `logging=0` (thin log) — keep `logging=1` for census runs, and `ce_high=3084`
  (probe census) records that a discrete CE gate would have dropped the whole page.
- The TCCR1B write is a **register-file read-back**: the app's base-0 object stores at `base+0x7F` → data 0x7F, which
  IS TCCR1B (C-E: data 0x20..0xFF = I/O+0x20), so the app copies TCCR1B into itself. Golden's copy carries 0x09
  (Timer1 CTC/prescale-1, as the loader left it), ours 0x00 (cold boot, nothing set Timer1) — the value is inherited
  state, i.e. plan.md OD-11 ("no bootloader, no loader") seen from the app side. No D/C reading can change it.

**Build-rule gotcha, measured the hard way 2026-11-27**

Changing a compile-time knob does NOT rebuild anything: `CFLAGS ?= ... ; CFLAGS += $(EXTRA_CFLAGS)`, so
`make EXTRA_CFLAGS=-DGBUC_LCD_STRICT=1` reuses `build/obj/*.o` (no flag in the `.d` files) and the probe binaries land in
`tests/`, not under `BUILDDIR`. Symptom: a "knobbed" measurement byte-identical to the default, plus 32 `lcd_test`
failures from a half-knobbed tree. Rule: wipe the object tree (and the probe binaries) **before and after** any flag
experiment: `rm -rf build/obj && make -j8 && make tests/lcd_test tests/probe_panelstream`.

The device-buildable knob is `GBUC_LCD_STRICT` (`gbuc_lcd_init` seeds `l->strict` from it, `src/lcd.c`);
`tests/probe_panelstream --strict=1` is the runtime twin. Clean-tree measurement: `-DGBUC_LCD_STRICT=1` gives
101STARS `frames=40 blank=3 normal=37` (lit panel) and blocks `12/12 BLANK`; the default gives 101STARS
`blank=38 normal=2` and blocks `12/12 normal`; `tests/lcd_test` passes with the default (it pins both readings).

**Reference-driver reading added as a knob (`gbuc_lcd_set_strict`, probe `--strict=1`; shipped default unchanged)**

`Adafruit_PCD8544.cpp` (the reference driver, https://github.com/adafruit/Adafruit-PCD8544-Nokia-5110-LCD-library/blob/master/Adafruit_PCD8544.cpp)
sends Display Control as `0x20` BLANK, `0x24` NORMAL, `0x25` INVERSE, `0x21` ALL-ON: the group marker is **bit 5** and
bit 2 is "display on". The Gamebuino library's `DISPLAYCONTROL` base is `0x08`, and `begin()` ends with `0x20|0x0C = 0x2C`.
So the strict filter is `b & 0x20 == 0x20` (bit 5): it **accepts both** 0x2C and Adafruit's four, and **rejects
101STARS' whole census** (0x00, 0x02, 0x03, 0x06, 0x07 — no bit 5), which the shipped loose decode turns into blank/inverted.
Measured (host, `tests/probe_panelstream`):
- 101STARS, 40 frames: loose = 38 blank / 2 normal, mode byte 0x00; **strict = 37 normal / 3 blank, mode byte 0x0C**
  (the panel stays lit on the page it streamed at frame 0) — the device-visible difference the owner's log asks for.
- 101STARS, `--nop00=nop` (the chip's NOP reading, not strict): frames 3+ = **all-on** (byte 0x01), i.e. a dark screen,
  so the NOP reading alone is NOT the title.
- blocks/a2k (library-driven): loose = all frames normal (lit 986 / 686); **strict = all frames blank**, because the
  library's `0x0C`/`0x08` have no bit 5 and are ignored. Strict is therefore a per-title reading, not a library-wide
  default: `gbuc_lcd_set_strict()` defaults 0 and `gbuc_lcd_init()` re-zeroes it (per instance, measured — a file-scope
  flag leaked the reading from one stage into the next).
- Unit witness in `tests/lcd_test` stage 5 pins all of it, including the loose decode's own shape: it accepts `0x0C`
  (branch `(b & 0xF0) == 0x00`) and reads the library's `0x2C` as **Function Set**, not as display control.

**Device corroboration, 2026-11-26 (`doc/device-logs/GBUC-2026-11-26-101stars-notitle-new-emu4.txt.xz`, 38 193 lines, owner: "no visible improvement")**

`crc 0x5536FA58`, 27 476 bytes, options `audio=1 vol=80 dcblock=1 gray=3 contrast=0 rng=1 logging=1 loader=0`.
- Panel census in the log: **25 383** "display control … outside the plan.md §6.4 table → normal" and **10 996** "H==0 command
  unmodelled" — i.e. bytes with bits 3/4/5 set (`0x70 0x5C 0x4F 0x7F 0x3E 0x1F 0x78 0x1C 0x7F 0x11`, the top values are
  `0x11`=2490, `0x3F`=1508, `0x1F`=1496, `0x7F`=996, `0x7C/0x78/0x70/0x5C`=498 each) reach the panel **as commands**;
  `Set VOP` appears 62 times with 6+ different values.
- The same 84-byte block reappears **498 times** at stride ~73 bytes, identical from the first minute to the last
  (`grep -oE "(display control|H==0 command) 0x…" | sed 's/.*0x//'` then a 12-byte signature search): the app re-streams one
  static page every loop. That block is **not in the ROM** (searched raw, complemented, bit-reversed, reversed, shifted):
  it is composed at runtime.
- Audio proves the same stall: `chg/ac/tone` are alive to `samples=11760` (~21 s wall, `tone=1200 Hz`), weak at 53 655, then
  `chg=0 ac=0 tone=0 peak=rms=27` flat for the remaining ~240 s.
- No mode flip appears in the log (`display control … -> normal` every time), matching the host: the bytes that would be
  pixels arrive with **D/C low**. New census field for the next log: `bytes_dc_high` (MOSI bytes taken while D/C high) and
  `mode_byte` in the `perf:` line (`lcd <mode> lit=N sent=N dc_hi=N byte=0xNN`) — `dc_hi=0` for a whole run is the one
  number that proves the panel never received a pixel.

Open (the axis that remains): name the code that feeds pc 0x1C00's SPDR with `0x00/0x01/0x03` and prove, from the ROM,
which line that app uses as D/C (the corpus library's `Display::data()` writes `SCR_DC` = A2 = PC2, our model; this app's
transfers are its own SPI loop, not the library's, and it toggles PORTD bit5). Until that is named, no shipped default
changes: the `0x00`-as-NOP reading is **not** sufficient for the title (measured above).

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

**Addendum 10 (2026-07-31, same title, same probe kit) — the root cause is in
`Display::begin()`'s ENTRY, and it is measured instruction by instruction.**

Facts, in the order they were measured (every one reproducible):

1. `--adc=1` on golden is **irrelevant** here: `--adc=0` and `--adc=1` give the same frame-51
   `0x22C4 SP=8DF`. F13's ADC hypothesis is out for this title. `--keys=4@50,4@51` moves golden
   to frame 60 (`0x22C4 SP=8E0`); the UP-key pressure (the tg5040 log's key) is not the trigger.
2. `Gamebuino::begin()` **is** called, by both engines: `main` at byte 0x25E4 =
   `ldi r24,0x8A; ldi r25,0x04; call 0x4adc` (`--watchy=0x48a` first sets Y in frame 0 with
   SP=0x08F1, prev = `12F1 12F2 12F3 2580 2581 … 256E` = main → the call → the callee's
   `movw r28,r24`). The routine at word 0x256E is reached in our core's frame 0
   (`--watchpc=0x256e` answers, `Y=0D96` before, `r24:r25=8A:04`).
3. `Display::begin()` **is** called in our core's frame 0: call site word 0x25A7 (byte 0x4B4E,
   `0e 94 6d 20`), our landing PC = **word 0x206D** (byte 0x40DA), measured SP 0x08F0. Golden's
   first execution is at **word 0x206A** (byte 0x40D4) with SP 0x08EB, entered from PC **0x8EA**
   (the trampoline's `ijmp`), and golden **never executes word 0x25A7, nor 0x206B, nor 0x206D, in
   frame 0** (`--pcfirst=25a7,25a4,25a0,206a,206d,206b` answers only 0x206A).
   => **we enter the routine three words (six bytes) into its prologue and skip three `push`es**
   (`936E/937F/938F` at 0x40D4..0x40D9 = push r14, r15, r16). Its epilogue pops those three, so
   each such entry eats 6 bytes of the caller's frame.
4. Frame-0 SRAM proves the damage: the Display object's fields are **filled in golden and empty in
   us** — golden has, at 0x4E4..0x4E8, `0D 0B 10 0F 0E` = sclk 13, din 11, dc 16, cs 15, rst 14
   (`movw r24,r28; subi r24,0xB2; sbci r25,0xFF` = `this = Y + 0x4E` at byte 0x4B48), at
   0x4E9..0x4F0 the four port registers `25 00 25 00 28 00 28 00` (PORTB, PORTB, PORTC, PORTC) and
   at 0x4F1..0x4F4 the bit masks `08 20 02 04`. **We have 0x00 in all of 0x4E4..0x4F8**, and in the
   whole frame-0 SRAM `25 00`/`28 00` appear only at 0x1ED/0x1EF (inside the initialised .data
   blob, not a port pointer). With `dcpinmask = 0` and `dcport = 0` the D/C line can never go high
   — which is exactly the panel census's `data` group (addendum 9) and the device's blank screen.
5. The stack arithmetic is closed: `--ramwatch=0x8ed,0x8f0` writes the *saved* registers as
   `push`es, and the pair `pop r29` (word 0x2BC6) / `pop r28` (0x2BC7) of the `digitalWrite`
   epilogue (byte 0x578C/0x578E) restores **`0x01 0x8A`** where the matching pushes at word
   0x2AD5/0x2AD6 (byte 0x55AA/0x55AC) wrote **`0x8A 0x04`**: `--watchy=0x18a` answers
   `Y SET to 0x018A (was 0x01EC) by PC=0x2BC7 pop SP=0x08EF`. The slot at 0x8ED was rewritten in
   between by `cell=0x8ED 04->01 PC=0x2BAE 8369 st` = byte 0x575C `std Y+1, r22` with `Y = SP`
   (the avr-libc spill slot of `digitalWrite`'s atomic block) — legitimate, and the reason a
   6-byte frame skew turns into a *register* skew: the low byte survives, the high byte becomes
   0x01. Y (= the caller's `&gb`) becomes 0x018A, and every `this = Y + 0x4E` from then on points
   at 0x01D8 — inside the initialised .data blob — not at 0x04D7.
6. Corollary that explains addendum 9's "frames 50-51 divergence at the callee": the callee's base
   register is the damaged Y. Golden's `--frange` reconstruction and our `--watchy=0x48a` agree on
   Y = 0x048A in frames 0-50; the object writes land in .data in ours (the "block 0x00 / block 0x01"
   writes of addendum 9) and in .bss in golden.

What is NOT the cause, with the command that shows it: not the ADC (`--adc=0` ≡ `--adc=1`); not the
key (`--keys=4@50,4@51`); not `Display::begin` being skipped (call site 0x25A7 executed, landing
0x206D); not the panel model (`cmd=18 data=504 groups data=1+4` in both); not SPI (the ledger's
byte-for-byte comparison at words 0x6D6..0x6E4); not the vtable (the .data copy is byte-identical).

Falsified by the same census, so it cannot be the cause: our core executes words 0x256E, 0x25A7,
0x206D, 0x1BAA-0x1BAC, 0x1C07-0x1C09 and 0x2B95-0x2BCA in frame 0; golden executes 0x206A, 0x1BD3,
0x1BB7, 0x1BC0, 0x2BCD, 0x2BDA, 0x2B71, 0x2553, 0x2BF4.

The next measurement is the one that decides the fix: **decode the 4 bytes at byte 0x4B4E
(`0e 94 6d 20`) with the 14-bit `call k` the ATmega328P uses, and compare with what golden's
decoder computes** — our engine and objdump land at word 0x206D, golden's only executed entry to
this routine is word 0x206A. Repro:
`node tests/golden/golden_trace.js tests/games/101STARS.HEX -1 -1 1 0 0 --pcfirst=25a7,206a,206d`
vs `tests/probe_restart tests/games/101STARS.HEX 3 8=256 20=0 --watchpc=0x25a7,0x206d`.

**Addendum 11 (2026-07-31) — corrected reading of addendum 10 item 3: the two engines run the
`Display` init in *different call chains* inside frame 0, and the SRAM outcome is the thing to fix.**

1. Word 0x206A (byte 0x40D4) is **not** `Display::begin`'s prologue: the bytes there are
   `6e 93 5d 97 08 95` = `push r14 / sbiw r26,0x1D / ret` — a 3-instruction routine. The function our
   call at word 0x25A7 lands on (word 0x206D, byte 0x40DA) starts `ef 92 0f 93 cf 93 df 93 ec 01
   4d 87` = `push r14 / push r16 / push r28 / push r29 / movw r28,r24 / std Y+13, r20`, i.e. the
   **`Display` constructor**, and it is entered at its own first byte. Addendum 10 item 3's
   "three words into the prologue" is therefore **withdrawn**: `call 0x40da` is a normal entry.
2. What the `--pcfirst` census really says (frame 0, golden): golden executes 0x6DB (the reset
   `jmp`), 0x2BF4, 0x2553, 0x2B71, 0x2BD9, 0x2BCD, 0x2BDA, 0x2BC4, 0x2B62, 0x1BB7, 0x1BC0, 0x1BD3,
   0x206A — and **never** 0x12F2 (main's call to `Gamebuino::begin`), 0x256E, 0x2587, 0x258A,
   0x258E, 0x2595, 0x259C, 0x25A0, 0x25A7, 0x24FF, 0x2AD4, 0x2B95. Our core executes exactly that
   second set in frame 0 (`--watchpc=0x256e,0x2587,0x258e,0x2595,0x259c,0x25a7` all answer).
   So in frame 0 golden is still in the **init/constructor chain** (SP 0x8E4..0x8FB) and reaches
   `main` later (its panel lights in **frame 1**, `lit=1032`); our core is already in
   `main` → `Gamebuino::begin` → `pinMode`/`digitalWrite` in frame 0 (SP 0x8ED..0x8F3).
3. The load-bearing fact, independent of which chain runs, is the frame-0 SRAM: golden's Display
   object (base 0x04D7, `this = Y + 0x4E` with Y = `&gb` = 0x048A) has sclk/din/dc/cs/rst =
   `0D 0B 10 0F 0E` at 0x4E4..0x4E8, the four port registers `25 00 25 00 28 00 28 00` at
   0x4E9..0x4F0 and the bit masks `08 20 02 04` at 0x4F1..0x4F4. **In our core 0x4E4..0x4F8 is all
   zero**, and no `25 00`/`28 00` port pair exists anywhere in our frame-0 SRAM. With
   `dcport = 0`/`dcpinmask = 0` the D/C line can never go high — the panel census's `data` group
   (addendum 9) and the tg5040 blank screen.
4. Our Y (the `&gb` frame pointer) is measured as 0x048A at word 0x258E and 0x018A at word 0x2595
   in frame 0 (`--watchpc` list); `--watchy=0x18a` names the setter: `PC=0x2BC7 pop, SP=0x08EF`
   = `digitalWrite`'s `pop r28` (byte 0x578E), whose matching `push r28` at word 0x2AD5 wrote 0x8A
   at cell 0x8EF and `push r29` (word 0x2AD6) wrote **0x04** at cell 0x8EE, and
   `--ramwatch=0x8ed,0x8f0` shows the intervening rewrite
   `cell=0x8ED 04->01 PC=0x2BAE 8369 st` = byte 0x575C `std Y+1, r22` with `Y = SP` (the avr-libc
   spill slot inside `digitalWrite`'s atomic block, whose epilogue at byte 0x578A..0x5792 pops
   r0/r29/r28/r17/r16). So a `std` into the frame *below* the saved r29, followed by the epilogue,
   yields r29 = 0x01 → Y = 0x018A, and every `this = Y + 0x4E` after it = 0x01D8 (inside .data).
   The open question is the **stack slot addressing of `std Y+1` vs the `push`ed registers**: on
   real hardware the frame pointer is SP *after* the pushes, so Y+1 is the slot the pushes occupy.
   Compare our engine's `in r28,0x3d / in r29,0x3e` (byte 0x5734/0x5736 — the value it serves as
   SP) with golden's SP at the same instruction; a 2-byte difference there explains 0x04 -> 0x01.
   Repro: `tests/probe_restart tests/games/101STARS.HEX 2 8=256 20=0 --ramwatch=0x8ed,0x8f0` and
   `node tests/golden/golden_trace.js tests/games/101STARS.HEX -1 -1 1 0 0 --pcfirst=2b95,2bae,2bc7`
   (golden answers none of those three words in frame 0 — so this code path is *ours only* in
   frame 0, which is why addendum 9's twin census could not compare it).

**Addendum 12 (2026-07-31) — the slot arithmetic of `digitalWrite`'s spill, measured in our core,
plus the fact that golden runs a *different init chain*, so frame-local comparison is void here.**

1. Our core, `digitalWrite` (byte 0x572A) prologue: `--watchpc=0x2b9a,0x2b9b,0x2bae` answers
   `SP=08EC`, Y = 0x048A → `in r28,0x3d` → Y = 0x04**EC** → `in r29,0x3e` → Y = 0x**08**EC (so the
   11-bit SPH path serves 0x08 correctly), and `std Y+1, r22` at byte 0x575C stores to **0x08ED**.
   The five prologue pushes (`push r16/r17/r28/r29/r1`, bytes 0x572A..0x5732) wrote cells
   0x8F0, 0x8EF, 0x8EE, **0x8ED (r29 = 0x04)**, 0x8EC, so `Y+1` = the slot holding the saved r29;
   the epilogue (`pop r0/r29/r28/r17/r16`, bytes 0x578A..0x5792) then hands that byte to r29 →
   the caller's `&gb` high byte becomes 0x01 (`--watchy=0x18a` → PC 0x2BC7). With Y = 0x018A every
   `this = Y + 0x4E` is 0x01D8, and the Display object fields land in .data instead of 0x04D7.
   => **the open question is now exactly this: on real hardware the compiler's spill slot at `Y+1`
   is free, so the frame pointer at that instruction must be 2 bytes below ours (SP = 0x08EA, whose
   `Y+1` = 0x08EB = an untouched slot). Nothing in the app can be right with SP = 0x08EC there.**
2. Golden comparison is void for this routine: `--pcfirst=2bae,2b9a,2bc6,2ad5,2ad6,2b95` over traced
   frames 0..11 answers **none** of them — golden never executes `pinMode` (word 0x2AD4 = byte
   0x55A8) nor `digitalWrite` (word 0x2B95 = byte 0x572A) in 12 frames. What golden executes in
   frame 0 is the *inlined* copy of the same logic: words 0x2B62/0x2B71 (bytes 0x56C4/0x56E2, inside
   the routine at byte 0x56B8) and 0x2BCD/0x2BD9/0x2BDA (bytes 0x579A/0x57B2/0x57B4, inside the
   routine at byte 0x5796 = `push r28 / push r29 / mov r18,r24 / lpm r24,Z / lpm r29,Z / lpm r28,Z /
   and r28,r28 / breq / cpse r24,r1 / call 0x5666`), reached through the trampoline pair
   (words 0x1BB7..0x1BD3, bytes 0x376E..0x37A6) at SP 0x8E6, plus the 3-instruction routine at word
   0x206A. Both copies exist in the ROM; the engines take different ones in the same frames because
   golden advances ~4 cycles per instruction and we are cycle-exact (plan.md §"per frame, never per
   instruction") — golden's panel lights in **frame 1**, ours in frame 0 (frame 0: `w22=261`
   SPDR writes, 504 panel bytes, `SP=08AD..0x8FF`).
3. So the defect list for 101STARS is now, in order: (a) the `std Y+1` frame-slot question in (1)
   — a *calling-convention-level* engine bug candidate, the only one that explains the zeroed
   Display object; (b) consequence: dcpinmask/dcport = 0 ⇒ the D/C line never rises ⇒ the panel
   census `data` group ⇒ blank screen on the device; (c) the `push`/`pop` ledger imbalance
   (1365 net pops per 120 frames) is the same mechanism, so fixing (a) should close it too.
   Repro set: `tests/probe_restart tests/games/101STARS.HEX 2 8=256 20=0
   --watchpc=0x2b9a,0x2b9b,0x2bae`, `--ramwatch=0x8ed,0x8f0`, `--watchy=0x18a`, and
   `node tests/golden/golden_trace.js tests/games/101STARS.HEX -1 -1 12 0 11
   --pcfirst=2bae,2b95,2ad5,206a`.

**Addendum 13 (2026-07-31) — the causal chain to the blank screen is closed at SRAM level, and the
`Y` damage predates `main` in our core.**

1. Located the field byte-sequence `0D 0B 10 0F 0E 25 00 25 00 28 00 28 00 08 20 02 04` (sclk, din,
   dc, cs, rst, PORTB, PORTB, PORTC, PORTC, MOSI/SCK/CS/DC masks) in both frame-0 dumps:
   **ours at 0x01E4, golden's at 0x04E4** — the same 17 bytes, offset by exactly 0x0300, i.e. by the
   high byte of Y (0x01 vs 0x04). Our core's 0x04E4..0x04F8 is zero, so the object the display path
   reads later (`lds 0x4ef` = dcport, `lds 0x4f4` = dcpinmask) is **empty in us** and the D/C line can
   never go high. That is the mechanism of the device's blank screen, at byte level.
2. `--watchy=0x18a` in frame 0 shows our Y already high-half 0x01 *before* the `digitalWrite` epilogue
   (the first hit reads "was 0x01EC"), and golden executes **none** of `pinMode` (word 0x2AD4),
   `digitalWrite` (0x2B95), its `std Y+1` spill (0x2BAE), its epilogue (0x2BC6), the Display ctor entry
   (0x206D) nor main's call site (0x25A7) **in 60 frames**; golden never executes main's word 0x12F2
   in 60 frames at all, and its per-frame landing repeats `PC=0x22C4/0x22DB SP=0x8DF` — golden is
   looping in the init/constructor chain, panel lit in frame 1, while our core runs `main` inside
   frame 0. Frame-local engine comparison is therefore void for this region (golden ~4 cycles per
   instruction, we are cycle-exact); the SRAM *content* comparison above is the valid one.
3. Consequence for the plan: the fix target is the **Y/register-restore chain in our core during the
   pre-`main` init** (the value 0x04 that golden keeps in the saved-r29 slot and we turn into 0x01),
   not `Display::begin`, not the panel, not the ADC, not SPI. Every downstream symptom (fields at
   0x01E4, `dcpinmask = 0`, `data=504 cmd=18` panel census, no title on the device) follows from it.
4. Repro set for the next session (all host-only, all deterministic):
   `tests/probe_restart tests/games/101STARS.HEX 2 8=256 20=0 --watchy=0x18a`
   `--ramwatch=0x8ed,0x8f0` `--watchpc=0x2b9a,0x2b9b,0x2bae` `--stackshadow` (misses=0,
   guest-SP-moves=1, final shadow = engine SP), the SRAM dumps in `/tmp/s101/dump0.txt` (ours) and
   `/tmp/s101/gdump0.txt` (golden), and
   `node tests/golden/golden_trace.js tests/games/101STARS.HEX -1 -1 60 0 59
   --pcfirst=2bae,2b95,2ad4,2bc6,206d,25a7,12f2`.

**Addendum 14 (2026-07-31) — RETRACTION + corrected golden facts. Addenda 11 item 2, 12 item 2 and
13 item 2 are withdrawn: they were read from the harness's *SP-change log* (`watch f=… PC=… SP=…
prev=…`), which `golden_trace.js` prints on every SP move, capped at 4000 lines. `--pcfirst` prints
lines starting with `FIRST 0x… f=… op=… X= Y= Z= SP= r24:r25=` — that is the census. Re-run with
`grep FIRST`:**

1. Golden **does** execute `digitalWrite` in frame 0:
   `FIRST 0x2B95 f=0 op=930F X=28 Y=4D8 Z=C06 SP=8E8 r24:r25=D8:4` (the prologue, **Y = 0x04D8 =
   &display**, SP 0x8E8), `FIRST 0x2B9A f=0 Y=4D8 SP=8DE` (the `in r28,0x3d`),
   `FIRST 0x2BC6 f=0 op=91DF Y=4D8 SP=8E3` (the `pop r29`), and again in frame 5.
   So "golden never runs `pinMode`/`digitalWrite`/the `std Y+1` spill" is **false**.
2. Golden **does not** execute main's call site (word 0x12F2), `Gamebuino::begin` (0x256E) nor its
   call sites (0x2587, 0x258E, 0x2595, 0x259C, 0x25A7) in frames 0-7: no `FIRST` line for them.
   Our core executes all of them in frame 0.
3. The base-register divergence, measured on both sides at the same word — the Display init loop
   (bytes 0x3754..0x37C0 = `push r13..r29 / movw r14,r24 / movw r28,r24 / ld r24,Y / call 0x56b8 /
   call 0x5796 / … / adiw r28,1 / cpi r16,0x07 / brne`):
   - golden `FIRST 0x1BB7 f=0 op=E062 X=2A Y=499 Z=E3 SP=8E6`, `FIRST 0x1BD3 f=0 op=5F0F X=4F6 Y=4D8
     Z=C06 SP=8EB`;
   - ours `PC=0x1BB7 X=002B Y=0194 Z=0194 SP=08EA ret2=8A01`, then Y = 0x0195, 0x0196, 0x0197 …
   **Same loop, same words; our base = 0x01xx, golden's = 0x04xx, difference exactly 0x300, and the
   loop walks the same 7-entry table.** The loop writes with `ld r24,Y` + the helpers, which is why
   the frame-0 SRAM diff is exactly the two mirrored regions (ours 0x194..0x1F8 ↔ golden's
   0x494..0x4F6 — 163 divergent bytes, 43 regions, listed in addendum 13).
4. Both engines show the same push/pop *structure* in `digitalWrite` (5 pushes, 5 pops, the
   `std Y+1` spill landing on a push slot), so the spill is **not** the engine divergence; it is
   app code both engines run. Addendum 12 item 1's "on real hardware the frame pointer must be 2
   bytes lower" is therefore withdrawn as an explanation: the byte-level divergence is the *base
   register* in item 3, which our core carries **into** the Display init loop.
5. Remaining question, stated tightly: **who hands our core the base 0x018A/0x0194 where golden has
   0x048A/0x0499?** Both engines get the base as `r24:r25` at the loop's entry (`movw r14,r24`), so
   the next measurement is golden's `FIRST` line at the loop's *caller* (words 0x1BA2..0x1BAA and
   0x259C = the call site at byte 0x4B30, plus the trampoline dispatch at word 0x8EA) and our
   `--watchpc` on the same words, comparing r24:r25 and SP.
   Repro: `node tests/golden/golden_trace.js tests/games/101STARS.HEX -1 -1 8 0 7
   --pcfirst=1ba2,1baa,1bb7,1bd3,8ea,259c,25a7,12f2 | grep FIRST` vs
   `tests/probe_restart tests/games/101STARS.HEX 1 8=256 20=0 --watchpc=0x1ba2,0x1baa,0x1bb7,0x1bd3,0x259c`.

**Addendum 15 (2026-07-31) — the chain has a head, and it is one instruction; the remaining open
question is an avr-gcc frame-layout question, not an SRAM/SPI/panel question.**

Chronology in our core, frame 0, all measured with `--watchpc=0x256e,0x2574,0x258e,0x2bc6,0x2bd6`:
1. `PC=0x256E SP=08F9 prev=… 12F2 12F3 12F4 256E` — `main` calls `Gamebuino::begin` (word 0x12F2),
   and main is reached **after** pinMode-era code (words 0x2AD1/0x2AD3 in the same prev chain) = the
   constructor chain runs first ✓.
2. `PC=0x2574 movw` → Y = 0x048A = `&gb` ✓ (the `this` immediate `ldi r24,0x8A; ldi r25,0x04`).
3. `PC=0x258E call SP=08F3 Y=048A` → `call 0x5dba` = the `ldi r23,0; ldi r24,5; jmp 0x55a8` thunk →
   `pinMode` (byte 0x55A8) → its epilogue pops and tail-`jmp 0x572a` → `digitalWrite`.
4. `PC=0x2BC6 pop r29 SP=08ED Y=08EC` — with the slot history from `--ramwatch=0x8ed,0x8f0`:
   pushes wrote 0x8F0←r16, 0x8EF←r17(0x0D), 0x8EE←r28(0x8A), **0x8ED←r29(0x04)**, 0x8EC←r1;
   then `cell=0x8ED 04->01 PC=0x2BAE 8369 st` = `std Y+1, r22` with `Y = SP = 0x08EC` (from
   `in r28,0x3d / in r29,0x3e` at bytes 0x5734/0x5736) overwrote the saved r29, and the epilogue's
   `pop r29` restored **0x01** → Y = 0x01EC → 0x018A.
5. `PC=0x2BD6 lpm Z=0x0BD5…0xBCF Y=0194,0195,0196…` — the seven-iteration Display init loop (bytes
   0x376E..0x37B0) now runs on the damaged base; its pin argument comes from `ld r24,Y` = a byte of
   the .data string blob, so the helper at 0x5796 reads `pin - 0xF447/0xF433/0xF41F` = 0x0BCD-ish
   garbage and the Display fields land at 0x01E4 (golden: 0x04E4). Symptom: `dcport = 0`,
   `dcpinmask = 0` ⇒ D/C can never go high ⇒ panel census `data` group ⇒ device blank screen.

Golden side, same instructions, `--pcfirst` over 120 traced frames:
`FIRST 0x2BC6 f=0 op=91DF Y=4D8 SP=8E3` (and f=1 with Y=8BA), `FIRST 0x2BD6 f=9 op=91D4 Y=49A
Z=BDE SP=8C0` — golden's base stays in the 0x04xx band and its pin index for the same helper is
**17** (Z = 0x0BDE ⇒ pin 17) where ours is **5** (Z = 0x0BCD ⇒ pin 5). Golden executes **no** word of
`Gamebuino::begin` (0x256E, 0x258E, 0x2595, 0x259C, 0x25A7) and not main's call site 0x12F2 **in 120
frames**, so golden cannot serve as the reference for that routine's body; the frame-0 SRAM
comparison is only valid for the constructor chain (which both engines run).

Open question, stated as a question about the app's frame layout (not about our SRAM/SPI/panel):
`avr-gcc`'s prologue here is `push r16 / push r17 / push r28 / push r29 / push r1 / in r28,0x3d /
in r29,0x3e`, i.e. 5 slots at `Y+0..Y+4` with `Y = SP`, and the function's spill slot is `Y+1` =
**the slot holding the saved r29**, which the epilogue pops into r29. Both engines execute that
pair faithfully and both therefore return r29 = the spilled byte. The app must not depend on r29
across that call — yet `Gamebuino::begin` uses Y at bytes 0x4B20 (`movw r12,r28`), 0x4B34 and 0x4B48
(`this = Y + 0x4E`). **Settling this needs an authority: an avr-gcc-built reference function of the
same shape (known-good frame layout with one `push r1` and a `std Y+1` spill), and/or the app's own
`.hex` disassembly of every prologue that uses `std Y+q` with `Y = SP`, to see which `q` avr-gcc
emits and where it puts the spill. That is the next measurement; it decides whether the fix is in
our engine's slot addressing or in how we model this call chain at all.**

**Addendum 16 (2026-07-31) — the last thread, named: the guard at bytes 0x5752..0x5756.**

`--pcfirst=2bae,2b99,2b9a,2b9b,2bc5 --flashdump=2bae,2b99,2b9a` over 120 traced frames:
`FLASH 0x2BAE: 8369` (golden's ROM word = ours, so no ROM/decode divergence at the spill), and
golden executes 0x2B99 (f=5), 0x2B9A (f=0, f=5), 0x2B9B (f=5), 0x2BC5 (f=1) — the `digitalWrite`
prologue and epilogue — **but never 0x2BAE in 120 frames**, i.e. golden always takes the branch
`lpm r16, Z` (byte 0x5752, Z = pin − 0xF41F) → `and r16,r16` (0x5754) → `breq 0x578a` (0x5756) that
*skips* the whole port-write block, including the `std Y+1, r22` spill. Our core takes the spill
path (it executed 0x2BAE in frame 0), because in our core the LPM'd pin→timer table byte is nonzero.

So the open question is now exactly one value: **which pin number makes `lpm r16, Z` (Z = pin − 0xF41F)
nonzero in our core and zero in golden?** In golden the pin reaching this helper is 17 (its Z at
word 0x2BD6 = 0x0BDE ⇒ pin = 0x11); in ours it is 5 (Z = 0x0BCD ⇒ pin = 5) — and our pin comes from
`ld r24, Y` with the damaged base 0x0194, i.e. from a byte of the app's string blob.
Consequence chain, once written down: damaged Y → pin from .data → guard passes → the port-write
block runs → `std Y+1, r22` overwrites the saved r29 → the epilogue returns r29 = 0x01 → Y = 0x018A
→ every `this = Y + 0x4E` = 0x01D8 → Display fields at 0x01E4 → `dcport = dcpinmask = 0` at 0x04EF
and 0x04F4 → D/C never high → panel census `data=504 cmd=18`, device shows nothing.

- **Addendum 14 (2026-11-27, `tools/dev/hexdev.py`, the census that ends the chain).** The
  addendum-9 mechanism was checked against the toolchain and the ROM class:
  1. `avr-as -mmcu=atmega328p` emits `std Y+1, r22` = `69 83` = the word at 0x575C: the app's own
     spill into `Y+1` is real, so addendum 9's mechanism is in the app, not in our decode.
  2. **101STARS.HEX is not shaped like an ATmega328P image, and no other corpus title is that
     shape** (census: `python3 tools/dev/hexdev.py`, one line per title, `<1 s` each):
     33 jumps whose encoded target is past the 328P's 16K-word range, interrupt-vector entries
     past word 0x32 (the 328P table ends at 0x32 = 26 vectors), `lds/sts` absolute addresses to
     0xFFE0, and 24 + 21 non-empty vector words in 0x33..0x60. Gate titles: 0-4 such sites
     (blocks 0, snake 0, moumou 1, sndfx 4, braverats 2, a2k 1, 101STARS 33).
  3. Jump encodings (ATmega328P, three legal forms): `rcall/rjmp` 1-word; **16-bit-k
     `call`/`jmp` = word `0x940E`/`0x940F` with the word address in the next word**; 22-bit-k
     long form = bits 15..4 = `1001 0100 111s` (`0x94E0..0x94FF`) with the target word = k+1.
     binutils' decoder is looser (bits 15..8 = 0x94 + bits 11..8 = 0100) and prints
     `call 0x40da` for `0e 94 6d 20` — the site at word 0x25A7 that our core executes.
     Its k field (0x206D0) is beyond the 328P's 14-bit reach; binutils truncates to 16 bits and
     so does our core (both land at word 0x206D), golden lands at word 0x206A.
     **So `word 0x25A7` is a jump our engine takes on binutils' reading; a 328P cannot fetch
     there, which is why the Display constructor chain starts at a place no engine agrees on**
     (ours 0x206D, golden 0x206A) and why the bases downstream are garbage (addenda 11-13:
     0x0194 vs 0x0499 = exactly -0x300).
  4. Consequence for the "empty screen" report: the ROM is the suspect, not our display/SPI/ADC
     models. On tg5040 a 328P-shaped `.hex` is the supported input; 101STARS.HEX as archived is a
     foreign-device image (its vector table and jump encodings say a bigger AVR).
  Tool note: my first census used the mask `(w & 0xF40F) in (0x940E, 0x940F)`, which matches
  non-jump words and reported 575 sites — retracted; `tools/dev/hexdev.py` carries the strict
  masks. The tool caps analysis at 128 KB because `tests/games/overflash.hex` carries an extended
  linear-address record that makes an uncapped image array explode (that is what hung the census).

- **Addendum 15 (2026-11-27, decoder audit, `src/cpu.c:230-233`).** Addendum 14 item 3 is answered:
  our decoder is datasheet-faithful on jumps — `{0xfe0f,0x940c,"jmp"}`, `{0xfe0f,0x940d,"jmp"}`
  (22-bit form, k bit 16 in the low nibble), `{0xfe0f,0x940e,"call"}`, `{0xfe0f,0x940f,"call"}`
  (16-bit-k form, the word address in the following word). So **word 0x25A7 is a legal `call` to
  word 0x206D, which is inside the 27476-byte app image**: our engine takes an in-range jump, and
  binutils prints the same target. No decode defect, no out-of-range fetch.
  Golden's landing word 0x206A is the target encoded at the **preceding word** 0x25A6
  (bytes 0x4B4C = `0e 94 6a 20` = `call 0x40d4`). **The two engines are one word out of phase at
  this call pair**, i.e. the divergence is upstream control flow (an instruction executed with the
  wrong size, or one instruction executed by one engine and not the other), not the jump decode.
  Next measurement, named: align the *ordered* call/return event streams of both engines over
  frames 0-1 and report the first index where the streams are offset by one word — ours from
  `tests/probe_restart tests/games/101STARS.HEX 1 8=256 20=0 --stream=0,1`. **On the golden side
  there is no `--pcstream` flag** (the harness's flags are `pcfirst pcstats lcdstream sramdump
  sramdiff ttrace streambytes frange frmatch n peek script watchaddr audio audio-frames fbdump
  flashdump keys vtregs t0`), so an ordered golden stream must come from `--ttrace` (semantics to
  be checked) or by adding a stream flag to the harness. Tool: `tools/dev/callstream.py`
  (not written yet).

- **Addendum 16 (2026-11-27, borrowing golden's memory model — three hypotheses die here).**
  `AtmelContext.js` + `AtmelProcessor.js` read in full, against `src/ctx.c`/`src/cpu.c`:
  1. **RAM architecture is identical, not wider**: `FirstReg 0x00/NumRegs 32`, `FirstIO 0x20/NumIO 224`
     ("regular I/O 0x20-0x5f and extended I/O 0x60-0xff"), `FirstSRAM 0x100/RAMSize 2048`, one flat
     `RAM[addr]` array; `SP = MemoryMappedWordRegister.create(0x5d)` = SPL/SPH as a word register at
     data 0x5D. Same window, same 2 KB. Nothing to borrow.
  2. **LPM is identical**: `Flash[Z >> 1]`, byte selected by Z bit 0 — for *any* Z, so golden reads
     flash at the app's `lpm r24/17/16, Z` with Z = 0x0BCA/0x0BDE/0x0BE6 too. ELPM1/2/3 are
     `// not implemented` (Clock++ / PC++ only). So the pin-indexed guard tables are read the same
     way by both engines, and the guard byte differs only because the pin (r18) differs: 17 in
     golden, 5 in our core. Not a divergence.
  3. **`target = k + 1` is refuted for these ROMs.** The 16-bit-k `call` forms at 0x940E/0x940F (our
     `src/cpu.c:232-233`) are what 101STARS uses 33 times; the datasheet's k+1 offset would move
     every such target one word up. moumou/a2k carry 1 of these sites, braverats 2, sndfx 4 — all
     four run on real hardware and in our core with `target = k`. So our reading matches hardware
     here; k+1 belongs to the 22-bit form on >64 KB devices.
  Surviving facts, unchanged: at the same PC (word 0x2B95 = the app's `digitalWrite` prologue) golden
  runs with **SP = 0x8E8** and our core with **SP = 0x8EC** — four bytes of stack depth that golden
  has and we do not — and the two engines are one word out of phase at the call pair at words
  0x25A6/0x25A7 (golden lands on 0x206A = the target encoded at 0x25A6, ours on 0x206D = the target
  at 0x25A7). With golden's Y = 0x8E8 its `std Y+1, r22` writes 0x8E9, above its frame, so its
  saved r29 survives and the Display base stays 0x048A; ours writes 0x8ED, inside the frame, and
  pops 0x01 back into r29. That four-byte stack depth is now the head of the chain.
  Next measurement, named: ordered call/return stream alignment over frames 0-1 to find the first
  index where the engines are one word out of phase. Needs an ordered PC stream on the golden side:
  `golden_trace.js` has no `--pcstream` (flags: pcfirst pcstats lcdstream sramdump sramdiff ttrace
  streambytes frange frmatch n peek script watchaddr audio audio-frames fbdump flashdump keys vtregs t0),
  so add one to our driver, then `tools/dev/callstream.py` to align. 101STARS stays in the gate set
  (owner's ruling 2026-11-27: it runs on golden and on DIY hardware, so we must support it).

- **Addendum 17 (2026-11-27, `tools/dev/callstream.py`, MEASUREMENT-PLATFORM FINDING that
  invalidates §F14's golden-side PC citations).** Aligning the two engines' ordered `E CALL/RET/
  JMP/VT` event streams (both sides print the same format: golden via `golden_trace.js <hex> -1 -1
  <frames> <traceFrom> <traceTo>`, ours via `probe_restart <hex> <frames> 8=256 20=0 --stream=a,b`)
  shows event #0 already differs, on every title:
      blocks    golden lands 0x0282, ours 0x0273      moumou  golden 0x02A4, ours 0x0295
      101STARS  golden lands 0x06DB, ours 0x06CC
  **The offset is a constant +15 flash words (30 bytes), on all three.** Applying `-15` to every
  golden PC makes event #0 agree exactly: `E JMP 06CC` on both sides (SP=08FF both).
  The image is NOT shifted: golden's own `--flashdump` prints the app's words verbatim
  (`FLASH 0x2B95: 930F 931F` = the app's word 0x2B95; 0x2B84, 0x2B85, 0x206A, 0x206D likewise all
  equal), and the `.hex` has zero overlapping records (1719 records, 0 addresses written twice,
  0 conflicting bytes), so both engines load identical bytes. The +15 is in golden's execution
  space from the very first wide-k jump, not in its decoder table output.
  Consequences, and they are the reason §F14 kept circling:
  1. **Every golden PC quoted in §F14/§F17 is golden-space, i.e. app word + 15.** Golden's
     0x206A is app word 0x205B; golden's 0x2B95/0x2B9A/0x2BC6 are app words 0x2B84/0x2B89/0x2BB1.
     Addendum 16's "golden runs the app's digitalWrite prologue at SP 0x8E8 while we run it at
     0x8EC" compared golden's 0x2B95 (which holds `930F` = `pop r15`) with our 0x2B95 — two
     different instructions. That conclusion is void.
  2. With the shift applied, the Display-chain entries are app words: golden 0x205B, ours 0x206D —
     18 words apart, a real engine divergence, not an encoding artifact.
  3. **Index-wise stream alignment is not valid beyond event 0**: golden yields ~2 600 events per
     2 frames against our ~19 300 for the same window, because golden advances 4 cycles per
     instruction while we are cycle-exact. Align per frame (or normalize by instruction count),
     never by event index. `callstream.py` prints the first mismatching index and the first
     SP-only difference, with `GOLDEN_OFFSET` (default 15) applied to golden's PCs.

- **Addendum 18 (2026-11-27, the comparison platform calibrated — three claims of addendum 17
  narrowed).** New instrument, symmetric by construction:
  `tests/probe_restart <hex> <frames> 8=256 20=0 --pcset=FILE,from,to` and
  `node tests/golden/golden_trace.js <hex> -1 -1 <goldframes> <from> <to> --pcset=FILE`
  (both added this turn), diffed by `tools/dev/pcsetdiff.py`, driven by `tools/dev/run-pcset.sh`.
  Cycle-fair run (our 1 frame = 181 028 steps vs golden's 101 frames = 346 905 steps):
      101STARS  shared 484, ours-only 1085, golden-only 544
      blocks    shared 586, ours-only 1102, golden-only 298
  1. **A global -15-word shift of golden's PCs is WRONG.** With it applied, golden's interrupt
     landings became app words 0x0007/0x0011 while our core lands at words 0x0016/0x0020 — the
     same vectors, so golden's vector landings are *not* shifted. Only golden's wide-k **jmp**
     targets are: for the reset word 0x940C with word1 = 0x06CB golden lands 0x06DB (= word1+16)
     while its **call** decode is unshifted (the call at word 0x25A6, word1 = 0x206A, lands
     0x206A = word1 exactly). Our core: both forms = word1+1 (the datasheet's k+1 reading,
     0x06CC and 0x206D). So addendum 17's "+15 word PC space" is really "golden's 16-bit-k JMP
     target = word1 + 16, its CALL target = word1": a golden-side jump defect, not a layout.
     `callstream.py`/`pcsetdiff.py` apply the shift wholesale, so their shared/only counts mix
     two PC spaces and must be read with that caveat.
  2. **The set metric does not discriminate the broken title from the working one** at this
     granularity: blocks (gate-green) and 101STARS (blank panel) give the same shape, with the
     same ours-only vectors (0x0016 Timer1 COMPA, 0x0020 Timer0 OVF) and the same golden-only
     words just below each title's reset landing. So "we execute much more code early" is not
     the defect's signature.
  3. **The prologue hypothesis is dead.** `avr-objdump` at 0x572A: the app's function prologue is
     `push r16; push r17; push r28; push r29; push r1; in r28,0x3d; in r29,0x3e` — five pushes and
     Y = SP, with **no `sbiw r28,N` + `out SPL/SPH` frame allocation**, so there is no allocation
     our core could be skipping. Our `out` path routes ports 0x1D/0x1E to SPL/SPH
     (`src/cpu.c:1388` -> `gbuc_io_write_guest` -> `src/ctx.c:131/138`), and the SP width is a
     named knob (`GBUC_SP_MASK`, today 0xFFF).
  What is left standing from addendum 16: the app's own `std Y+1, r22` + `pop r29` sequence, the
  -0x300 base shift and the 0x01E4-vs-0x04E4 field placement. What is void: every golden-side PC
  claim in §F14/§F17 until re-measured with golden's jump-target defect taken into account.

- **Addendum 19 (2026-11-27, bootloader-residual question answered + the "foreign AVR" reading
  WITHDRAWN).**
  1. **101STARS is a plain, self-contained ATmega328P app; no bootloader residual state is
     involved.** Its image (bytes 0x0000..0x6B53, 27476 of 32768) carries its own complete
     vector table — words 0x00..0x32 = the 328P's 26: reset `jmp 0x06CC`, every other vector
     `jmp 0x06F4`, Timer1 COMPA (word 0x16) `jmp 0x2985`, Timer0 OVF (word 0x20) `jmp 0x29F8` —
     then its own crt0: `_start` at byte 0x0D98 = `eor r1,r1; out 0x3f,r1; ldi r28,0xFF;
     ldi r29,0x08; out 0x3e,r29; out 0x3d,r28` (SP = 0x08FF), `__do_copy_data` at 0x0DA4
     (X = 0x0100, Z = 0x6A30 = the .data LMA, stops at 0x0224), `__do_clear_bss` at 0x0DBA
     (X = 0x0224, stops at 0x071C), then `main`. Nothing in that chain reads state a bootloader
     would leave, which is exactly plan.md §12 OD-11's premise (the core ships no bootloader).
     Layout consequence, worth quoting: `.data` = SRAM 0x0100..0x0223, `.bss` = 0x0224..0x071B.
     **The Display object's correct home 0x04E4 is in the .bss; our core writes those fields at
     0x01E4, i.e. into the app's initialized .data.** That is the -0x300 base shift in one line.
  2. **Addendum 14 item 2's device-class reading is withdrawn.** The census number that suggested
     a bigger device — "45 non-empty vector words past 0x32" — is the app's own code starting at
     word 0x33 (06F4 1415 1417 141D ...), not a vector table: the 328P's table is exactly
     0x00..0x32 and 101STARS fills it exactly. The 33 wide-k jumps are the legal 16-bit-k
     `call`/`jmp` forms (0x940E/0x940F), which the 328P has; they are simply the form this
     link used. So 101STARS is a 328P image of the same shape as the gate titles, which agrees
     with the owner's ruling that it must be supported.
  3. Reset landing, settled: `_start` = word 0x06CC = byte 0x0D98 = **our** core's landing
     (`avr-objdump`: `jmp 0xd98`, and the bytes there are the crt0 prologue). Golden's reset
     lands 6 bytes lower, inside vector-table *data* (words 0x06C9..0x06CB = `and r19,r15`,
     `.word 0x003f`, `sub r24,r24`) — golden's 16-bit-k JMP target defect (add.18). So golden
     runs 101STARS by a path no 328P takes, and golden's init-side PCs are not a reference for
     this title. Our init is the hardware-faithful one.
  Consequence for the open defect: the app's own `std Y+1, r22` + `pop r29` sequence (add.9,
  confirmed by avr-as) corrupts Y in our frame layout. With our convention (PUSH = "decrement,
  then write", so SP = the last written byte) Y+1 = the saved-r29 slot; with golden's
  (write at SP, then decrement, so SP = the next free byte — the datasheet's wording "the stack
  pointer points to the least recently used location") Y+1 = the `push r1` reserved slot, i.e.
  free, r29 survives, base stays 0x048A. That axis is `src/cpu.c`'s `gbuc_push8`/`gbuc_pop8`
  (lines 963-972) and is the next A/B: the knob is the push/pop order, not the jump decode.

- **Addendum 20 (2026-11-27, THE FIX, measured A/B): the stack-pointer convention. New knob
  `GBUC_SP_NEXT_FREE` in `src/cpu.c` (the `gbuc_push8`/`gbuc_pop8` pair + the 3-byte PC-frame
  read offsets); default 0 = today's layout, = 1 selects the datasheet wording.**
  The axis: we implement PUSH as the micro-op reads it ("SP <- SP-1; (SP) <- Rd", so SP = the
  last written byte); golden's context writes at SP and then decrements (SP = the NEXT FREE
  byte), which is the datasheet's wording of what SP points at. Every `in r28,0x3d / in
  r29,0x3e` frame pointer is therefore 1 byte lower in the next-free reading, and the app's own
  `std Y+1, r22` + `pop r29` (add.9, avr-as-confirmed as real app code) decides between:
  SP = last written  -> Y+1 = the frame's saved r29  -> r29 = 0x01 -> Y = 0x018A -> fields 0x01E4
  SP = next free     -> Y+1 = the frame's reserved `push r1` slot (free) -> r29 survives -> Y = 0x048A -> fields 0x04E4
  Measurements (`make -j8 EXTRA_CFLAGS=-DGBUC_SP_NEXT_FREE=1` with `rm -rf build/obj` first, per
  the knob rule; `tests/probe_restart tests/games/101STARS.HEX 2 8=256 20=0 --watchaddr=0x4e4`):
      knob=0: 0x04E4 written 0 times, 0x01E4 written 9 times.
      knob=1: 0x04E4 written by the Display init at PC 0x2072..0x2074 with **Y=0x04D8, SP=0x08ED**;
              0x01E4 receives only the `__do_copy_data` writes (PC 0x06D9) = its proper .data content.
  Device-visible, `tests/smoke tests/games/101STARS.HEX 600`:
      knob=0: frames 0,1,2,599 all `lit=0` and fb=CB600A45 unchanged for the whole run = the
              reported empty screen, reproduced exactly. halts=0, speed 266 %.
      knob=1: frame 1 `lit=1032` (the whole panel), frame 2 lit=1032, frame 599 lit=325, per-frame
              hashes move (fb=74AD4F25 -> 7962D8A7, fbhash 4F1A5091), audio_rms 456 -> 2645
              (the game loop runs), halts=0, speed 408 %.
  Gate consequence: with knob=1 every title still finishes `frames=600 halts=0`, and
  `tests/run-tests.sh` ends **FAIL: frame-hash mismatches** - the frozen hashes in
  `tests/golden/hashes.txt` were recorded under knob=0 (moumou fbhash=E56275F1, sndfx page
  fbhash=1543BF09 ...). Per plan.md §10.1's note "frame hashes move with engine fixes", and
  AGENTS.md's rule that changing what a gate accepts is the owner's call, re-baselining the
  golden hashes is a decision for the owner, not for this file.

## F18. NAMED + CLOSED in the model (host 2026-11-28, §12 OD-16): braverats' game-over '?' = our dispatcher taking the sound ISR in avr-libc's SP-update gap, inside main's live 147-byte `GameState` temp

The owner instrumented the app to make the bug observable: 5 NOPs at `ui.cpp:160` (the
`if (hasInvalidCard)` branch of `UI::drawGameOver`), rebuilt with `lcg_seed(RANDOM_SEED)` moved
*into* `new_game()` (`~/prj/braverats/gamebuino/braverats/core.cpp`), so every game re-seeds the LCG
with 56710. Hex under test: `~/prj/braverats/gamebuino/build/braverats.ino.hex`, md5
`c973ca9dd20a09312ea44482e6263cd6`, 17102 bytes decoded.

**Marker addresses (objdump is byte-addressed, our PCs are words).** 5-NOP run = bytes
0x3E0C..0x3E15 = **words 0x1F06..0x1F0A**; the branch that guards it is byte 0x3E08
`and r5,r5` = **word 0x1F04** (r5 = `hasInvalidCard`), `breq` target byte 0x3E58 = **word 0x1F2C**
(no-'?' path); `drawGameOver` line 91 = byte 0x4058 = **word 0x202C**.

```sh
avr-objcopy -I ihex -O binary ~/prj/braverats/gamebuino/build/braverats.ino.hex /tmp/br.bin
avr-objdump -b binary -m avr5 -D --start-address=0x3e00 --stop-address=0x3e30 /tmp/br.bin
tests/probe_restart ~/prj/braverats/gamebuino/build/braverats.ino.hex 1800 60=256 62=0 \
    --watchpc=0x202c,0x1f04,0x1f06,0x1f2c --watchcap=6000 --settings=defaults
```
**A is mask 256 (`1<<GBUC_PAD_A`), not 8** — `60=8` is bit 3 = START, which `src/input.c`
`pad_key[3] = -1` maps to no key: every watchpc on the game code then reports 0 hits, which reads
exactly like "drawGameOver is never reached" (the AGENTS.md mask rule; the trap is in the old
`probe_restart` header line, now corrected).

**Confirmed 2026-11-28: the PC does reach `drawGameOver`, and our core DOES take the '?' path.**
`60=256 62=0` (press A at 1 s, release 2 frames later, then nothing): word 0x202C runs (180 watched
visits), the `hasInvalidCard` test 0x1F04 runs from **frame 333** (223 visits, all with `r5=0`), and
the NOP marker 0x1F06 first runs at **frame 1441 with `r5=1`**, then on every game over after it
(119 visits by frame 1799). `halted=0 illegal=0 IJMP=0`, Y never leaves SRAM, SP stays 0x825..0x8FF.

**Which game, named.** `gameState` is at 0x041B (size 0x93), DWARF offsets: `_players`@0 (Player is 39
B, `Pile._count`@+6, `_items`@+7 as 2-byte enums), `_rounds`@78 (7 B per round: `_cards[0]` 2B,
`_cards[1]` 2B, `_result`@+4, `_points`@+5), `_round_count`@134 = 0x04A1, `_id`@135 = 0x04A2 (the
**game counter**, incremented once per game over), `game_lcg_seed`@139 = 0x04A6, `_pending_cmd`@143 =
0x04A9, `_input_cmd`@145 = 0x04AA. `--peek=0x41b,0x4af,3` (new probe flag, see below) gives the
per-frame value the draw code reads:
```
game 1 (`_id` 0, over f=306): rounds = (3,0)(5,1)(7,5)(2,7)(0,3)(6,6)(4,4)(1,2)   -> no '?'
game 2 (`_id` 1, over f=675): identical table                                      -> no '?'
game 3 (`_id` 2, over f=1047): identical table                                      -> no '?'
game 4 (`_id` 3, over f=1416): rounds[1]._cards[1] = 102, rounds[2] = (161,164)   -> '?' + seed print
```
The LCG stream is identical per game (the seed print is 56710 every game), so the card *choices* are
identical; what differs in game 4 is that two `_rounds` **bytes were overwritten** — a wild write, not
a card decision.

**The write is named** (`--ramwatch=0x8c0,0x8cf --rwcap=8000`, 1382-frame run):
```
RW f=1381 cell=0x8C9 02->A1 PC=0x167D 920F push  SP=0x08C8
RW f=1381 cell=0x8C8 01->21 PC=0x167F 920F push  SP=0x08C7
RW f=1381 cell=0x8C6 00->04 PC=0x1682 936F push  SP=0x08C5
RW f=1381 cell=0x8C4 05->66 PC=0x1684 938F push  SP=0x08C3
RW f=1381 cell=0x8C3 00->08 PC=0x1685 939F push  SP=0x08C2
```
Those PCs are `__vector_11` (byte 0x2CF8 = word 0x167C) = **Timer1 COMPA = the sound ISR**: its
prologue is `push r1 / push r0 / in r0,0x3f / push r0 / eor r1,r1 / push r18 / push r22..r25`
(avr-gcc pushes r1/r0/SREG in software precisely because the ATmega328P hardware keeps them in
temp registers and pushes only the PC — our 2-byte interrupt frame is the hardware reading).
The copy that carries the bytes into the game state is main's `*state = resolve_round(...)`:
bytes 0x359A-0x35A0 = `ld r0,Z+ / st X+,r0 / dec r24 / brne`, 147 iterations (`ldi r24,0x93`),
X = 0x041B (gameState), Z = Y+1 = **0x0866**.

**Mechanism (the app's own ISR-vs-stack overlap, no engine defect required).** main's by-value
`GameState` temp is 147 bytes at **0x0866..0x08F9 — flush to the top of SRAM**, and it is live
precisely while main calls `resolve_round` and then runs the 147-byte copy. Any sound ISR that fires
with SP above 0x0866 pushes its return address + 8 prologue bytes *into that live temp*; offsets
93..99 of the temp are `_rounds[2]`/`_rounds[3]`, which is exactly what came out as 102/161/164.
On real hardware the same overlap is available, and the JS golden **cannot** show it: Simbuino4Web
takes no interrupts at all (§F8), so "the JS engine doesn't show '?' with this seed" is not evidence
about our CPU.

**Why "sometimes it is not the 1st game, despite a deterministic LCG".** The onset is an alignment
question (which instruction index inside the frame the ISR lands on), not a seed question. Measured,
same hex, 1800 frames, one press, `--watchpc=0x1f06 --watchcap=9000`:
```
press 55 -> 0 NOP visits      press 62 -> 0 NOP visits
press 58 -> 0 NOP visits      press 65 -> 0 NOP visits
press 60 -> 119 visits, first f=1441 (game 4)
press 70 -> 116 visits, first f=1450
```
Moving the single A press by 1-2 frames flips the outcome between "never in 30 s" and "every game
from the 4th on".

**Ruled out (each by the command that shows it).**
- `% 0` in `rand_lcg() % hand_size` (the obvious `?` theory): watch the Level_1 modulo call site,
  byte 0x1F7A = word 0x0FBD, `--watchpc=0x0fbd --watchcap=60000` over 1800 frames → 36 visits,
  divisors 8,7,6,5,4,3,2,1 — never 0.
- the 3-byte interrupt push frame: `GBUC_IRQ_PC3` is a measuring stick; the writes above are the
  *app's* pushes, not our PC frame.
- wild computed jumps: `IJMP=0 ICALL=1994`, `Y-out-of-SRAM transitions: 0`, `reset-area landings=0`.

**Instruments added (probe only, never linked in).** `tests/probe_restart` now takes
`--watchcap=N` (the per-PC print cap, default 300), `--rwcap=N` (the `--ramwatch` print cap, default
150) and `--peek=LO,HI[,EVERY]` (read an SRAM window out at the frame boundary — the *value a frame
sees*, where `--ramwatch` names only the writer of a change), and the watch line prints `f=`.
`--peek` is what made "which round byte is bad, at which frame" a one-command question.

**Open.**
1. The device shows the '?' at the **1st** game (owner's report); the host shows it at the 4th. No
   timing knob has been A/B'ed here: the §6.10 step batch, the F12 tick gate, the audio pace knobs.
2. Our Timer1 COMPA *phase* vs hardware is unmeasured; only its firing is checked (982-984 IRQ/frame).
   The overlap is legal code, so the axis is "at which instruction index does the vector fire", which
   is a cycles-per-frame question.
3. Golden-side A/B needs the C# engine (which has interrupts) on the same hex and seed; JS is blind
   here by construction (§F8).
4. Whether we should keep reproducing this at all: the app is broken by its own design (a 147-byte
   live temp at the top of SRAM under an ISR). The ledger question is fidelity, not a fix.

**CLOSED in the model, 2026-11-28 (§12 OD-16).** The cause is **ours**, and it is a missing datasheet
rule, not the app and not the sound generator: DS40011 §12.6.1 *"if the I-bit in SREG is set, the next
instruction is executed before the interrupt is served"*. Our dispatcher samples the sources between
every instruction, so it took the vector in the one-instruction gap that avr-libc's
`__pro_saves`/`__pro_restores` leave open. The window, from the frame-1381 log (`--watchframe=1381`,
`sp-write` lines) and the disassembly of `_Z13resolve_roundP9GameState4CardS1_.constprop.96`:

```
byte 0x0942  cli                 ; in r0,0x3f / cli  — the SREG snapshot is taken with I clear
byte 0x0944  out 0x3e, r29       ; SPH first (avr-libc's order), SPL is still 0xCC -> SP = 0x08CC
byte 0x0946  out 0x3f, r0        ; SREG restored: I = 1. THE GAP: SP is half-updated
byte 0x0948  out 0x3d, r28       ; SPL -> SP = 0x085F
```
Hardware cannot take the vector in that gap (the rule above: the SPL write is the "next instruction").
Our core did, once in the measured window, and the ISR's 10-byte frame (2-byte PC + `push r1/r0` +
`push SREG` + `push r18/r22..r25`) landed at 0x08C2..0x08C9 = offsets 93..99 of main's 147-byte temp =
`_rounds[2]/_rounds[3]`; the 147-iteration `ld r0,Z+ / st X+,r0` copy (word 0x1ACE, X = 0x041B,
Z = 0x0866) then handed them to `gameState` as `102 / 161 / 164` → `hasInvalidCard` → the '?' and the
seed print. The fix (`GBUC_IRQ_EARLY_ENABLE = 1`, `src/ctx.h`; armed in `gbuc_sreg_set()`, spent in
`gbuc_cpu_check_interrupts()`) makes the app's idiom safe the way hardware makes it safe.

Measured on the shipped build, after `rm -rf build/obj` (and again after every knob build, per the
AGENTS.md knob rule):
```
rules OFF  --watchpc=0x1f06  1800 f, one press at 60 -> 119 NOP visits, first f=1441 (game 4)
rules ON   same command                            -> 0 visits
rules OFF  --watchpc=0x167c --watchcap=40000 --watchfrom=1375 -> 1 ISR entry with SP >= 0x0866 (f=1381 SP=0x08CA)
rules ON   same command                            -> 0
sound off  --ioforce=0x6F=0  (TIMSK1 cleared at every frame boundary) -> 0 visits with the rules OFF
tests/cpu_test 316 checks / 0 failures at BOTH knob values (new stage 12 replays the window instruction by
             instruction: SP 0x08CC in the gap, 0x085F after the SPL write, vector taken below it)
```
The sound-off line is the answer to "can the sound interrupts mess with memory?": **yes — they are the
bytes**, and with TIMSK1 held at 0 every frame the '?' never appears in 1800 frames; the *window* they
fill is created by our own dispatcher, which is why holding TIMSK1 low and shipping the early-enable
rule are two independent A/Bs of the same event.

**Gate consequence (owner's call, not taken here).** `tests/run-tests.sh` is **rc=1**: board_test stage 21
fails on (a) the pre-existing pinned page-site word for braverats (`want=0x185E got=0x171D`, identical at
knob 0 on the pinned corpus — the owner's rebuilt hex), and (b) its shipped-vs-erased census
`same_panel == 4 && moved_audio == 4`, which the rules move to **panel 4/5 identical, audio moved on 3 of 5**
(blocks and moumou audio become insensitive to the settings page). No corpus run halted and none lost a
frame (stage 5 `halts=0`, all five titles, ~160 M cycles, both corpora); `tests/golden/hashes.txt` is
untouched, because re-freezing §10.1 is the owner's call per §10.1.

**Addendum (host 2026-11-28, §12 OD-16a): the rule was not batch-safe, and the current hex reaches the
marker with the rule ON.** Two measurements, both on `tests/probe_restart` / `tests/cpu_test`.
1. *The rule x the step batch.* The shipped defer counted **checks**, and a batch boundary is not an
   instruction: a boundary that finds `I` clear returns at the global gate above the defer block and spends
   nothing, so the boundary that lands inside `cli; out SPH; out SREG; out SPL` arrives undefended.
   Repro: `./tests/cpu_test` **stage 16** — the idiom publishes its position to SRAM `0x0200` and pre-loads
   `SPL = 0xAB`, so the gap entry pushes its PC frame at SP = **0x08A9** (the value F18 named, 0x08CA, is
   the same shape with `SPL = 0xCC`) and a legal entry at **0x085D**. Count-based form: n = 1..4 clean,
   **n = 5..64 → 240 of 240 vectors in the gap**. Instruction-anchored form (`ctx->instr_seq` bumped once
   per `gbuc_cpu_exec()`, `irq_arm_seq` recorded by `gbuc_sreg_set()`, dispatcher blocks while
   `instr_seq <= irq_arm_seq`): **0 gap entries at every n = 1..64**. Shipped n = 1 machine identical
   (`--panelhash` 600 frames byte-identical on blocks/a2k/moumou/sndfx), so this closes a *latent* defect
   in our own fix, not a new device symptom.
2. *The marker word, so the next reader does not repeat my error.* The owner's five `nop`s are at words
   **0x1F06..0x1F0A**; word **0x1F04** is the `hasInvalidCard` **test** (`and r5,r5` + `breq .+76`), which
   runs on every frame of the game-over screen. A watch on 0x1F04 shows hits with the rule ON and with
   knob 0 (identical lines from f=333) and proves only that `drawGameOver` ran. On the correct word 0x1F06
   the F18 split reproduces on this hex: **0 visits with the rule ON**, **119 visits (first f=1441) with
   `-DGBUC_IRQ_EARLY_ENABLE=0`**. Ruled out on this hex: a card word ≥ 8 in `--peek=0x469,0x4a0,1` (400
   frames, none), and `_round_count` at 0x04A2 running past 8 (first write `sts` PC 0x1B1B at f=306, value
   1). Symbol map from `braverats.ino.elf`: `gameState` 0x041B (147 B, `_rounds` at +78 = 0x0469, Round 7 B:
   `_cards[0]` +0, `_cards[1]` +2, `_result` +4, `_points` +6, `_round_count` +134 = 0x04A2,
   `_last_result` +141, `_pending_cmd` +144), `lcg_state` 0x0101.

**Open.**
1. The device showed the '?' at the **1st** game, the host showed it at the 4th with the rule off. The
   rule moves the onset later on the host (no visits in 1800 frames at press 60); the **device A/B of this
   fix has not been run** — that is the measurement that decides whether F18 is fully closed.
2. The stage-21 census constants (`moved_audio == 4`, and braverats' pinned page-site word) and the §10.1
   frame hashes now describe the pre-OD-16 machine; re-freezing them is the owner's call.
3. Golden-side A/B needs the C# engine (which has interrupts) on the same hex and seed; JS is blind here
   by construction (§F8). **Source read 2026-11-28 (`vendor/simbuino/src/Simbuino.Emulator/`): golden has
   no early-enable rule** — `CheckInterrupts()` gates only on `SREG.I` (AtmelProcessor.cs:1473-1476),
   `Step()` checks before the instruction (124-135), `OpCode_RETI` sets `I = 1` with no defer (1067-1074),
   and the SPI/UDRE latch is raised only at `SREG.I == 0` (AtmelContext.cs:125/129). Predicted: golden
   vectors in the gap and shows the '?' on this hex; if confirmed, golden is not the reference for ISR-entry
   timing at the `__pro` window and the datasheet binds (the 11-bit SP mask, plan2-port D3, is the precedent).
   Toolchain is present (`/usr/bin/dotnet`, `/usr/bin/mono`); the leg is a build + a run, not a read.

## F19. **CLOSED 2026-11-28 by OD-16b (addendum 8)** — was: OPEN (device 2026-11-28, `gbuc_step_batch = 64`): braverats on tg5040 starves **while the core runs at 117 % of 16 MHz** — the panel trickles, the sound is slow, the presses appear to do nothing; the host machine is byte-identical at every batch. *(Read the addendum below first: the pad/keys evidence in this section is withdrawn by the same-build batch-1 control, and C-B's ADC support fell.)*

**Owner's observation, same build, one session:** batch 1 = three runs, "deterministic, slow as expected";
batch 64 = "the sound is slow, the title's A-arrow animation is about ×5 slower than batch 1, pressing A
does nothing". Log: `doc/device-logs/GBUC-2026-11-28-braverats-batch64.txt.xz` (14 794 lines, 3590 frames,
logging on, `batch=64` printed in every perf line).

**What the log measures.**

| quantity | batch 64 (this log) | batch 1 baselines in `doc/device-logs/` |
|---|---|---|
| `M AVR cycles/s` | **18.8–19.02 median 18.79 = 117 %** (118 perf lines) | 6.00 / 5.81 / 5.68 = 37/36/35 % (moumou 2026-11-23, 2026-11-27) |
| panel data bytes per core frame | **8.40** (sent 1512 → 30744 over 3480 frames) | **164.27** (braverats 2026-11-24 buzz), 88.15 / 79.50 (the two freeze logs) |
| LCD cursor (`x`,`y`) changes in the run | **0 in 3590 frames** | 10 / 6 / 2 (in 405 / 336 / 263 frames) |
| `pad=` in perf lines | **0x0000 in all 118** | moumou 2026-11-27 at batch 64: `D=40` ×18, `D=10` ×17 → presses DO arrive |
| `keys:` lines with any button pressed | **0 of 3589** (PINB=D7 PINC=FB PIND=F7 the whole run) | presses locatable at batch 1 |
| ADC census | `adc w=4 r=4 conv=0 adcsra w=4 held=0 mux=0x00` at frame 3480 — **4 reads in 3540 frames** | (no batch-1 braverats perf log exists yet — see the asks) |
| `halted=`, `stalls=` | 0 and 0, no HALT, no illegal opcode | 0 / 0 |
| audio | `chg` 129 → 103 → **0**, `tone` 3870 → 3090 → **0.00 Hz**, rms 7664 → 12300 → 1174, `gaps` mean 780 662 → 541 245 | — |
| perf `PC=` | pinned in **0x1635..0x163B** and **0x1680..0x1683** = inside `Display::write` (0x161E..0x1683, `avr-nm` on the owner's `.elf`) | — |

**Ruled out by measurement, with the command that shows it.**
1. *Our step-batch semantics.* The host machine is **byte-identical at n = 1, 8, 32, 64**:
   `./tests/probe_restart <braverats.hex> 1800 60=256 62=0 --runframe --batch=$n --settings=defaults`
   → `cycles=479999704`, `panel_bytes=295848`, panel `frames=704`, `lit=729` for all four n; with
   `-DGBUC_EXEC_CENSUS=1` the interrupt-service census is the same number at every n (`rearm=682398` at
   n = 1 and at n = 64 over 1200 frames). The host twin of the device symptom does not exist.
2. *A frame slice losing its budget.* `gbuc_board_run_frame` (src/board.c) is driven by `ctx->cycles`, not
   by what `gbuc_cpu_run` returns, and a slice ending on a vector is explicitly continued (the
   `used == 0` branch + the 4096-slice spin guard); the log's `cycles/s` × `dt` = 266 441 cycles per core
   frame = the full 266 666 budget.
3. *A deferred SPI completion* (which would strand the app in its `while(!(SPSR & SPIF))` busy-wait —
   the perf PC is inside `Display::write`): `src/spi.c` raises `SPSR.SPIF` **synchronously on the SPDR
   write** (`spif_raise`, line 232, the golden SPI.cs:57 translation), and the census shows
   `spi w == bytes == r` growing 8.6/frame with the panel's 8.40 B/frame — transfers complete.
4. *Our own new interrupt rule* (OD-16/OD-16a): this side is `gbuc-ruleON.pakz`, and the host streams are
   identical with the rule on and off (F18's addendum).

**Candidate mechanisms, named so the next run can split them.**
- **C-A frontend starvation.** The core consumes 117 % of a 16 MHz budget on the device; the frontend's
  input poll, audio consumption and video flush all run in the same thread. That predicts exactly the
  three symptoms at once (audio `chg → 0`/`tone → 0`, panel flush 5× rarer, presses not doing what the player
  asked) and it predicts moumou's batch-64 log to be the *milder* case (109 %, presses arrived, panel moving)
  — which it is. The `pad`/`keys` rows above no longer support it: that census is blind (see the addendum).
- **C-B the app's own gating.** braverats polls its buttons through the ADC (the Classic's resistor-ladder
  channel) and gates its title animation on the library's ISR-driven frame counter; the ADC census here is
  4 reads in 3540 frames, i.e. the app almost never reaches its poll. C-A and C-B are not exclusive.

**Asks that decide it (all on the same `gbuc-ruleON.pakz`, `md5 1ade33919469aa893499914fab35d407`):**
1. The **batch = 1 logs of the three runs** you already did — the comparison above uses 2026-11-24/27 logs
   from a *different build*; same-build, same-session is the baseline F12's rules demand.
2. A **ladder** in one session: 60 s at `1`, 60 s at `8`, 60 s at `32`, 60 s at `64`, logging on, braverats
   title, no presses — the collapse threshold against the `cycles/s` column is the number C-A needs (the
   host says there is no threshold at all, so if the device shows one near 100 %, C-A wins).
3. In the same session, at batch 64, do a **press sequence** (press, hold ~1 s, release, wait ~2 s, order
   START, A, B, C, UP, DOWN, LEFT, RIGHT) — **judged by the screen**, not by `pad`/`keys`: that census is
   blind on this title in both runs (addendum).

### F19 addendum (2026-11-28): the same-build batch = 1 baseline arrived — the pad/keys evidence is withdrawn, and the quantity that survives is **19.2× more charged cycles per LCD byte**

`doc/device-logs/GBUC-2026-11-28-braverats-batch1.txt.xz` (1166 frames, **3 games played, deterministic, no
'?'**). Both 2026-11-28 logs are the **same build**: they print `5 options`, which is exactly the
`set_opt(` count `src/options.c` had at that build (gray, contrast, rng, logging, step_batch; audio/vol are
code defaults; the count is **3** since plan.md §12 **OD-17**),
and both print `loader=shim`, so both are the **ruleON** side. The 2026-11-27 moumou log's `7 options` is the
previous menu, so that log is *not* the same build.

| measured per core frame | batch 1 (new) | batch 64 | ratio |
|---|---|---|---|
| panel data bytes | **164.25** | **8.57** | 19.2× |
| **charged cycles per LCD byte** (= cycles/s × dt ÷ bytes/frame) | 266 020 / 164.25 = **1620** | 266 441 / 8.57 = **31 090** | **19.2×** |
| `lit` changes / cursor `x,y` changes in the run | **82 / 32** | 1 / 0 | — |
| perf `PC=` clusters | 0x11DB..0x125B = `UI::updatePosition` (0x11BE) + `Display::drawPixel` (0x1216) — the normal title-animation path | 0x1635..0x163B, 0x1680..0x1683 = inside **`Display::write`** (0x161E..0x1683) | — |
| `M AVR cycles/s`, `dt` | 5.52 = 35 %, dt 48.18 ms = **20.8 fps** (CPU-limited) | 18.79 = 117 %, dt 14.18 ms = **71 fps** (frontend unthrottled) | 3.4× |
| panel bytes per **wall second** | 3417 | 608 | **5.6× less = the owner's "×5 slower"** |

**Withdrawn evidence (it was mine, and it fails the same-build control):** "pad=0x0000 in all perf lines and
0 of the `keys:` lines show a press ⇒ the core never saw the press". The batch = 1 log of a run in which the
owner *played three games* shows the identical signature — `pad=0x0000` in all 38 perf lines, 0 of 1166
`keys:` lines with a pressed button. The pad/keys census is **blind on this title**, so it is not evidence
about input delivery (AGENTS.md: "Silent input is not proof"). The ADC census is flat in both runs
(`adc w=4 r=4` in 1166 and in 3540 frames), so **C-B's ADC support falls**: the axis cannot discriminate.

**Host exonerated at device length.** `./tests/probe_restart <hex> 3600 60=256 62=0 --runframe
--batch=1|64 --settings=defaults` → `cycles=959999401`, `panel_bytes=591192`, panel `frames=1407`,
`lit=729` at both n (and `reset-area landings=0` at both, so no restarts: the batch-64 PC cluster is
`Display::write`, not a reset loop). The device's 8.57 B/frame has **no host twin at device length**.

**What is left standing.** The app spends its frame inside `Display::write`, paying 19.2× more charged cycles
per LCD byte, while its charged-cycle supply per frame is the full 266 666. The host's charged cycles per byte
is identical at every n, so the inflation is produced by something the host run does not do.

**F18 device data point (from the same log):** at batch = 1, ruleON, three games, the outcomes are
deterministic and **'?' never appears** — consistent with F18 being closed by OD-16 on device. The ruleOFF
side has not been run.

**Revised asks (same build, same session):**
1. The ladder 1 → 8 → 32 → 64, 60 s each, logging on, no presses: with `bytes/frame` in hand the test is
   whether it goes ∝ 1/n (a batch-proportional charge) or collapses at a threshold near 100 % `cycles/s`
   (the frontend's headroom).
2. **Switch back to batch = 1 inside the same game session** (no reload) after a batch-64 stretch: if the
   animation and the sound recover, the machine's *state* is fine and only its *rate* was hit.
3. The press sequence at batch 64, knowing the census is blind: judge "pressing A does nothing" by the
   **screen** (does the title's card open?), not by `pad`/`keys`.

### F19 addendum 2 (2026-11-28): **the same session, batch 64 → batch 1 with no restart — the collapse is RATE, not state, and it is fully reversible at runtime**

`doc/device-logs/GBUC-2026-11-28-braverats-batch61_1.txt` (3.8 MB → `.xz`; 232 perf samples, census to frame
6973). The owner started at `batch = 64`, pressed A repeatedly until the game accepted it, played to game
over (**no '?'**, outcome deterministic), then switched the option to `batch = 1` **without restarting the
core**. The log's `batch=` column changes exactly once, at frame 6600.

| segment | frames | panel data bytes/frame | `M AVR cycles/s` | `dt` (fps) | charged cycles per LCD byte |
|---|---|---|---|---|---|
| `batch=64` | 60 … 6540 | **9.41** | 18.51 (113 %) | 14.37 ms (69.6 fps) | **28 270** |
| `batch=1` (after the switch, same machine) | 6600 … 6960 | **163.80** | 5.33 (33 %) | 48.71 ms (20.5 fps) | **1585** |

**Ratios: 17.4× in bytes/frame, 17.8× in cycles/LCD-byte, with the machine's state continuous across the
switch** (`lit 329 → 332`, mid-game, no reload, no reset). The batch-64-only run's 19.2× is confirmed by an
independent, in-session control. The audio census is continuous too (`audio w 344 → 863 → 1023`), and the ADC
census stays flat in the whole 6973-frame run (`adc w=4`), so the ADC axis is inert (as the addendum said).

**What this settles.**
- **State is fine; only the rate was hit.** Nothing accumulated: no corruption, no drift, no restart loop.
  Ask #2 of the first addendum is answered.
- **Input is not dead at batch 64** — the press was accepted after several tries, and the game played to game
  over. So C-A must be stated as: the app's poll/animation advances ~17× slower per second, so a normal human
  press window is usually missed. The `pad`/`keys` census stays blind here too (it is not evidence either way).
- **F18 on device, ruleON side, now covers both batch settings:** 3 games at batch 1 and a full game at batch
  64 in this session — **no '?' in any of them**. The ruleOFF side is still unrun.

**What is still unnamed.** The per-frame cycle supply is identical (266 666) and the host pays the *same*
cycles per LCD byte at every n (`tests/probe_restart … --runframe --batch=1|64`: `cycles=319999813`,
`panel_bytes=197568` for 1200 frames, identical at both n). On device, batch 64 pays 17.8× more charged cycles
per LCD byte, inside `Display::write` (perf PC clusters 0x1635..0x163B, 0x1680..0x1683). Two device-only
couplings are left:
- **C-A frontend/CPU headroom** (the core takes 113 % of a 16 MHz budget with logging on, the frame period runs
  14.37 ms = 69.6 fps, and every frame the core also writes the census lines).
- **C-C a completion delivered only at a batch boundary** (the app's SPIF poll inside `Display::write`
  spinning ~28 270 cycles per byte instead of ~1585). Ruled out *on host*: `src/spi.c` raises `SPSR.SPIF`
  synchronously on the SPDR write and the host's per-byte cost does not move with n.

**New decisive ask (cheap):** the same 60 s at `batch = 64` with **`gbuc_logging = 0`**. On device the census
lines are per-frame work (this session wrote 3.8 MB in ~100 s of gameplay). If bytes/frame returns to ≈164 with
logging off, the collapse is the frontend's per-frame cost (C-A) and not the emulated machine; if it stays
≈9, C-C is the only candidate left and the next step is a host instrument that counts cycles per SPI write.

### F19 addendum 3 (2026-11-28): the owner's hypothesis — "OD-16 fixed the corruption but brought bad performance, or missing interrupts" — is **inert on host**; the logging-cost variant of C-A is dead

**Logging-off A/B (owner, device, batch 64):** with `gbuc_logging = 0` the run is **not** faster. So the
per-frame census writing is not what the frontend spends its headroom on, and C-A has to be stated as CPU
headroom in general, not as log cost. (Observation only: no log file for this run.)

**The rule A/B on host** — both sides built on a wiped object tree, per the AGENTS.md knob rule (`rm -rf
build/obj` before each side and after the last, probe binaries deleted by name):

```
EXTRA_CFLAGS="-DGBUC_EXEC_CENSUS=1"                                    # rule ON (GBUC_IRQ_EARLY_ENABLE=1)
EXTRA_CFLAGS="-DGBUC_EXEC_CENSUS=1 -DGBUC_IRQ_EARLY_ENABLE=0"          # rule OFF
./tests/probe_restart <braverats.hex> 1200 60=256 62=0 --runframe --batch=1|8|32|64 --settings=defaults
```

| | rule ON | rule OFF |
|---|---|---|
| `cycles` for 1200 core frames | 319 999 813 | 319 999 813 |
| `panel_bytes` | 197 568 | 197 568 |
| vectors taken (`fires total`) | **1 161 737** (968 per core frame) | **1 161 737** |
| `rearm` (UpdateInterruptFlags calls) | 1 364 406 | 1 364 406 |
| `gated`, `pending`, `udre`, `spi` | 0, 0, 0, 0 | 0, 0, 0, 0 |
| host wall time for the run, n = 1/8/32/64 | 6.59 / 5.99 / 5.88 / 5.82 s | 6.12 / 6.04 / 5.87 / 5.77 s |

**Reads.** No missing interrupts on host: the vector count is *the same number* with the rule on and off, at
every batch size, and nothing is gated or left pending. No performance cost: the wall times interleave within
noise (the rule is a counter compare per dispatch). The two sides differ only where F18 says they must — this
1200-frame window stops before the divergence frame (the marker at word 0x1F06 is first visited at frame 1441
with the rule off), so identical streams here are the expected result, not a contradiction.

**So the owner's hypothesis is testable only on device**, and the artifact pair for it already exists:
`out/gbuc-ruleOFF.pakz` = `cdcf2274aa85f2f5f82b49237b1e2d90` vs `out/gbuc-ruleON.pakz` =
`1ade33919469aa893499914fab35d407`. **The single decisive run: the ruleOFF build at `batch = 64`, 60 s,
braverats title, then the same title at `batch = 1` in the same session.** If the collapse disappears with the
rule off at batch 64, OD-16 is implicated in F19 (the hypothesis holds, and the fix has a rate cost to
account for); if it persists, OD-16 is exonerated for F19 and the field narrows to the batch/frontend coupling
(C-C is the only mechanism left standing in the addendum above).

### F19 addendum 4 (2026-11-28): the owner's "ruleOFF behaves equal to ruleON, this is strange" is **explained — the ruleOFF `.pakz` I shipped contained the same `.so` as ruleON**

Both `.pakz` of the 2026-11-28 pair carried the **identical** `gbuc_libretro.so`:
`md5 412f51a566a027480836489aa603be6e` (verified by unpacking each `.pakz` and hashing
`Emus/tg5040/GBUC.pak/gbuc_libretro.so`). The `.pakz` md5s differed (`1ade3391…` vs `cdcf2274…`) only
because of zip metadata, which is what let the pair pass as two sides.

Cause, and it is the AGENTS.md knob rule with its cross-build half missing: `./build-tg5040.sh` compiles
into **`build/cross/tg5040/obj`**, while my documented protocol wiped `build/obj` (the host tree). `make`
has no flag dependency in the `.d` files, so `GBUC_EXTRA_CFLAGS=-DGBUC_IRQ_EARLY_ENABLE=0` recompiled
nothing. **The device A/B the owner ran compared one machine against itself** — so it is evidence for
nothing, and F19's rule question (addendum 3's decisive run) has still not been answered.

**Fixed at the source:** `build-tg5040.sh` now wipes `build/cross/tg5040/obj` (and the `.so`) when
`GBUC_EXTRA_CFLAGS` is set **or** `GBUC_WIPE=1`; AGENTS.md gained the cross-tree half of the knob rule,
including the verification command (hash the inner `.so`, never the `.pakz`).

**The rebuilt, genuinely different pair** (`.text` sizes differ by 64 bytes = the `#if GBUC_IRQ_EARLY_ENABLE`
block):

| side | `.pakz` md5 | inner `.so` md5 | `.text` |
|---|---|---|---|
| rule ON (shipped) | `81346fa8531e0388499c360914fd7222` | `412f51a566a027480836489aa603be6e` | 0xe204 |
| rule OFF (`-DGBUC_IRQ_EARLY_ENABLE=0`) | `dcf737aa84193054b2fc7498217ea394` | `3f213b2715284ab724db384fab18316e` | 0xe1c4 |

**About the owner's other expectation** ("ruleOFF should behave like the commit before `b418b77`"): on this
title that is only true in a narrow window. Host, per-instruction path: rule OFF visits the invalid-card NOP
marker (words 0x1F06..0x1F0A) 119 times, first at frame 1441, rule ON visits it 0 times — that is F18's
split. At the **step-batch path** (`--runframe`) and on the current hex, both sides reach the marker at
frame 333 (turn 6's measurement), i.e. the marker is *not* a rule discriminator there; and the shipped n=1
machine was measured byte-identical on the four gate titles (panelhash), so for the gate corpus rule ON and
rule OFF are the same machine. So on device, "ruleOFF behaves equal to ruleON" is *also* the expected result
on the gate titles — the visible split is braverats' '?' path only.

**Open, unchanged:** the real ruleOFF (`3f213b27…` / `dcf737aa…`) at `batch = 64` for 60 s, then `batch = 1`
in the same session. That run is the one addendum 3 asked for, and it has never been run against a genuine
ruleOFF machine.

### F19 addendum 5 (2026-11-28): **the split is confirmed — the collapse needs OD-16.** ruleOFF at batch 64 is fast and shows '?'

`doc/device-logs/GBUC-2026-11-28-ruleOFF-batch64_1_64.txt.xz` (genuine ruleOFF, inner `.so`
`3f213b271528…`), the option moved 64 → 1 → 64 inside one session (frames 120 and 840):

| segment | frames | panel bytes/frame | `M AVR cycles/s` | `dt` | **charged cycles per LCD byte** |
|---|---|---|---|---|---|
| ruleOFF `batch=64` | 60 … 1500 | **163.80** | 17.56 (111 %) | 15.17 ms (65.9 fps) | **1645** |
| ruleOFF `batch=1` | 120 … 780 | 164.18 | 5.33 (34 %) | 50.02 ms (20.0 fps) | 1642 |
| ruleON `batch=64` (addenda 1–2) | 60 … 6540 | 8.57 … 9.41 | 18.51 … 18.79 (113–117 %) | 14.18 … 14.37 ms | **28 270 … 31 090** |

**So the owner's hypothesis is right, as a measured fact:** at batch 64 the ruleOFF machine costs the same per
LCD byte as at batch 1 (1645 vs 1642, 0.2 %), while the ruleON machine costs 17–19× more. The collapse needs
**OD-16 (rule ON) ∧ step_batch > 1**. It is not the batching alone, not the frontend's log cost, not the
frame budget, not the SPI model, not a restart loop, and not the frontend's Rewind (all three 2026-11-28 logs
show exactly one `Rewind: state changed, buffer re-seeded`, four `retro_serialize_size` calls and zero
`retro_unserialize` — all at startup).

**The '?' appears with the rule OFF**, as F18 predicts, and the timing is consistent: the ruleOFF run reached
game over with the '?' during the batch-64 stretch, while its batch-1 stretch ended at frame 780 — before the
host's onset frame 1441. That is why "batch=1 works good" in the same session is not a contradiction.

**Host, and why the host cannot decide this.** Both rule sides, 3600 core frames, `--runframe`:
`panel_bytes=591192` (164.22 B/frame), `cycles/frame 266 666.5`, cycles/LCD-byte **1624** at n = 1, 2, 4, 8,
16, 32, 64 — every run identical on both sides, and the new ISR counter says **3 486 513 vectors in 3600
frames = 968 per core frame, identical on both sides at every n**. The host has no twin of the collapse at any
batch size, in either rule build. That is what makes the next instrument a device instrument.

**New device instrument (built, audit-passed):** `out/gbuc-isrprobe.pakz` = `2fd4a2974753612d3b4fdc2016155543`
(inner `.so` `6ff4535eb09cf22d6006823bf5269239`) — the perf line now carries **`isr=`**, the cumulative count of
vectors taken since reset (`ctx.irq_taken`, incremented at the same spot that charges the 4-cycle latency,
plan.md §8.4). It is deliberately **not** in the save state (`src/state.c` serializes field by field; this one
is not in the list), so `retro_serialize_size` stays 7890 and the machine is unchanged (the probe reports the
same `cycles`, `panel_bytes` and `lit` as before the counter). Host baseline for the column: **968 per core
frame**.

**The run that names the mechanism:** with `gbuc-isrprobe.pakz` (rule ON, shipped default), braverats, 60 s at
`batch = 1`, then `batch = 64` in the same session, logging on. Compare `isr=` growth per frame against panel
`sent` growth per frame:
- `isr/frame` collapses with `sent/frame` (≈17×) ⇒ **the app's interrupts are starved at batch>1 with the rule
  on** — the OD-16 defer is implicated in the delivery path and the fix must be made batch-safe (or batch>1
  must be refused while the rule is on, which is the owner's call);
- `isr/frame` stays ≈968 while `sent/frame` collapses ⇒ the ISR cadence is intact and the app is burning its
  budget inside `Display::write` on something else, and the next probe is a cycle counter per SPI write.

### F19 addendum 6 (2026-11-28): the collapse is tied to `batch = 64` **from core start**; a mid-game switch to 64 is fine — and this log has no `isr=` column, so the device did not run the isrprobe core

`doc/device-logs/GBUC-2026-11-28-isrprobe-batch_1_64.txt`: the file contains **no `isr=` anywhere**
(`grep -ci isr` = 0), i.e. the installed core is the previous one — the run to measure the ISR cadence has
still to be made (verify the installed `gbuc_libretro.so` md5 is `6ff4535eb09cf22d6006823bf5269239`).

| segment (rule ON, 5-option core) | frames | panel bytes/frame | `M AVR cycles/s` | `dt` | screen |
|---|---|---|---|---|---|
| `batch=1` | 60 … 1140 | **163.80** | 5.35 (33 %) | 49.77 ms (20.1 fps) | title → game (`lit 729 → 214`) |
| **`batch=64`, switched mid-game at frame 1200** | 1200 … 2160 | **164.15** | 17.70 (109 %) | 15.10 ms (66.2 fps) | mid-game (`lit 331 → 341`), hot PCs 0x16B3/0x16BC (draw path) |

**Read together with the three earlier sessions:**

| session | batch at core start | screen when at 64 | bytes/frame at 64 |
|---|---|---|---|
| 09:54 `braverats-batch64` | 64 | **title, stuck** (`lit=729` for 3540 frames, cursor never moves, presses never accepted) | **8.57** |
| 10:40 `batch61_1` | 64 | title → game (press accepted after many tries) | **9.41** |
| 11:20 `ruleOFF-batch64_1_64` | 64 (rule OFF) | title → game, '?' at game over | 163.80 |
| 12:26 `isrprobe-batch_1_64` (rule ON) | **1** | mid-game when switched to 64 | **164.15** |

So the shape is narrower than addendum 5 stated: with the rule ON, the starvation shows up when
**`step_batch = 64` is the value the core boots with** (the option read at load), and the starved screen is
the **title** (animation crawling, presses unaccepted). A mid-game switch to 64 costs nothing measurable
(164.15 vs 163.80 B/frame, 109 % cycles/s), and a mid-game switch back to 1 recovers (addendum 2). Rule OFF
boots fine at 64. That points the mechanism at the **boot/init window** — the app's `__pro_*`/`lib_cinit`
interrupt windows and the library's `begin()` run under batching from the very first instruction — and not at
the steady-state dispatch loop, which the mid-game switch measures as clean.

**Open, sharpened:** the isrprobe core (inner `.so` `6ff4535e…`) in two cold sessions of 60 s each:
(a) `batch = 64` from start (the collapsing configuration), (b) `batch = 1` from start, switched to 64
mid-game (the clean configuration). `isr=` per frame in (a) versus (b) is the number that separates
"interrupts starved" from "cadence intact, the app burns its budget inside `Display::write`".

### F19 addendum 6 (2026-11-28): the ISR cadence **collapses with the panel** — `isr/frame 968.7 → 78.8` at batch 64, and the bytes-per-vector stay the same order, so the panel loss is downstream of the missing interrupts

`doc/device-logs/GBUC-2026-11-28-isrprobe-batch_1_64.txt.xz` (the `isr=` build, rule ON, option 1 → 64 at
frame 1140, one session). Instrument validated against the host: **device batch = 1 gives 968.7 vectors per
core frame, the host baseline is 968** (3 486 513 vectors in 3600 frames, identical for both rule sides at
n = 1…64), so the column is trustworthy.

| segment | frames | **`isr`/frame** | `sent`/frame | `spi w`/frame | audio `w`/frame | **panel bytes per vector** |
|---|---|---|---|---|---|---|
| `batch = 1` | 60 … 1080 | **968.7** | 164.05 | 168.28 | 0.537 | **0.1694** |
| `batch = 64` | 1140 … 7260 | **78.8** | 9.47 | 9.71 | 0.036 | **0.1202** |

**What the numbers say.**
1. **The interrupts are the primary loss:** 968.7 → 78.8 is **12.3×**, and the supply per frame is unchanged
   (18.64 M cycles/s × 14.28 ms = 266 300 cycles per frame). The app burns a full frame's cycles and takes 12×
   fewer vectors — i.e. it spends that time in regions where no vector is taken.
2. **The panel loss is downstream, not independent:** the app delivers 0.1694 panel bytes per vector at
   batch 1 and 0.1202 at batch 64 — the same order — and the SPI transfer count follows the panel byte-for-byte
   (168.28 → 9.71 per frame). The audio write count falls 0.537 → 0.036 per frame, 15×, like the ISR count.
   So everything the app gates on its ISR-driven counters (screen, sound) falls together with `isr/frame`,
   exactly the C-A/missing-interrupts shape the owner predicted.
3. **With the rule OFF the same batch 64 keeps 1645 cycles/LCD-byte (addendum 5) — so the starvation is a
   rule × batch interaction, not a property of batching.**

**Host tooling gap this exposes (named, not fixed).** The host probe's `--runframe` path calls
`gbuc_board_run_frame()`; the device runs `retro_run()`, which per frame also polls input, consumes the audio
(735 stereo frames = 1470 int16) and refreshes the video. Every host measurement in this file — including the
968-vectors baseline and the "identical at every n" result — is from the board path, so it cannot see anything
that the frame's audio/video consumption couples to. F19 is precisely such an effect, which is why the device
is the only place it shows. **Next host step: a probe mode that mirrors `retro_run` per frame** (board frame +
audio consumption + video refresh) so the ISR cadence and panel rate become host-measurable; then the fix can
be gated on host again.

**Decisive device run with this build:** braverats at `batch = 64` on the **ruleOFF** side, 60 s, logging on
(then `batch = 1` in the same session for the control): it must show `isr/frame` ≈ 968 with the fast panel. If
it does, the starved-cadence statement is complete and the fix is to make OD-16's defer batch-safe (or refuse
`batch > 1` while the rule is on — owner's call). If it shows ≈78 with a fast panel, the cadence column is
measuring something other than what the app needs and the next probe is cycles per SPI write.

### F19 addendum 7 (2026-11-28): OD-16b shipped — the batch runs ONE instruction while the early-enable defer is armed; host shows prompt delivery at every n, the device is the gate

Mechanism, named from addendum 6's numbers: the defer is only ever honoured at a batch boundary, and in
epilogue-dense code the arming `out SREG` lands on the **last** instruction of the batch, so *every* boundary
answers `instr_seq <= irq_arm_seq` and returns 0 — the vector is deferred for as long as the loop keeps
re-arming (braverats' title/game loop is exactly that shape: 968.7 → 78.8 vectors per core frame).

**Fix (plan.md §12 OD-16b):** in `gbuc_cpu_run()` (`src/cpu.c`), after the `room/4` clamp,
`if (ctx->irq_arm_defer) lim = 1u;`. The deferred vector is then taken after the **next instruction** — the
n = 1 semantics exactly — and amortization is lost only inside the windows that arm the defer. The shipped
`GBUC_STEP_BATCH = 1` path (`gbuc_cpu_step`) is untouched, so the default machine and the §10.1 hashes cannot
move.

Host evidence after the change (`make -j8` warning-free, `tests/cpu_test` **418/0**):
- stage 13 (early enable × step batch): `vectors=300`, **gap entries 0**, `4196 cycles`, `71.497 vectors per
  1000 cycles` — identical at n = 1, 2, 3, 4, 5, 6, 8, 16, 32, 64;
- stage 14 (interrupt latency × step batch): **the vector is taken after 0 counting passes at every
  n = 1…64** (≈1 cycle of latency, 5 cycles charged) — i.e. no batch-sized delay anywhere;
- stage 15 (source pending through the `__pro` window): gap 0 at every n, `after the SPL write 0x085D = 496`
  at n = 1 and 497 at n ≥ 2 (the 3-vs-4 "before the idiom" split is OD-9 (b) coarseness, not a gap entry);
- braverats 3600 frames `--runframe`: `cycles=959999401`, `panel_bytes=591192`, `isr=3486513` identical at
  n = 1, 2, 8, 16, 32, 64 — F19's collapse remains invisible on host (the probe's `--runframe` is the board
  path, addendum 6).

**Device gate for OD-16b** (`out/gbuc-od16b.pakz` = `aace00fce94b2e20517206217f6e702f`, inner `.so`
`efc1979b4a559967f2e6d3cb9c4626e8`, §8 audit PASS; verify the inner `.so` md5 after unpacking): braverats,
logging on, `batch = 1` for 60 s, then `batch = 64` in the same session. Accept: `isr/frame` ≈ 968 and
`sent/frame` ≈ 164 at batch 64, cycles/s ≈ 110-117 %, **no '?'**. If `isr/frame` still falls, the cadence
column is measuring something the app does not need and the next probe is cycles per SPI write.

### F19 addendum 8 (2026-11-28): **CLOSED on device** — OD-16b restores the ISR cadence at batch 64 and with it the panel, the SPI and the sound; the game is fast and shows no '?'

`doc/device-logs/GBUC-2026-11-28-od16b.txt.xz` (`out/gbuc-od16b.pakz`, inner `.so`
`efc1979b4a559967f2e6d3cb9c4626e8`), braverats, logging on, 58 perf lines, frames 60 → 3480, `batch = 1` for
frames 60–1140 and `batch = 64` from frame 1200 in the **same session**. Owner's verdict: *"works good with
batch=64, no '?'".*

| quantity | batch 1 leg (60–1140) | **batch 64 leg (1200–3480)** | starved batch 64, pre-OD-16b (addendum 6) |
|---|---|---|---|
| `M AVR cycles/s` | 4.94 = 30.9 % | **17.11 = 106.9 %** | 18.79 = 117 % |
| `isr` per core frame | 968.7 | **967.0** (99.8 % of batch 1) | 78.8 |
| panel data bytes per core frame | 163.80 | **164.02** | 9.47 |
| SPI writes per core frame | 168.03 | **168.25** | 9.71 |
| audio writes per core frame | 0.508 | **0.420** | 0.036 |
| `dt` per frontend frame | 49.32 ms (20 fps) | **15.50 ms (64.5 fps)** | 14.28 ms |
| panel bytes per vector | 0.1691 | **0.1696** | 0.1202 |
| LCD lit pixels | 729 → 214 | 331 → 333 | (cursor never moved, 3590 frames) |

So the whole of F19 is the missing interrupts: with the cadence restored the panel, the SPI transfers and the
audio writes come back to the batch-1 values **exactly** (164.02 vs 163.80 B/frame, 168.25 vs 168.03
SPI/frame), the game plays fast, and the '?' does not appear (the rule-ON side, now measured at both batch
settings).

**C-A (frontend starvation) is ruled out by this run**: the 117 % figure belonged to the starved machine; the
fixed one runs at 106.9 % (dt 15.50 ms) with a full panel and live audio, i.e. the frontend is *not* starved
once the core services its interrupts — `python3` census over
`doc/device-logs/GBUC-2026-11-28-od16b.txt.xz` as tabulated above.

**C-B (braverats' ADC-button poll) is dead**: `adc w/frame = 0.000` and `adc r/frame = 0.000` in **both**
legs — the app issued its 4 ADC reads during boot and never again in 3480 frames.

The `pad=0x0000` in all 58 perf lines is the census's known blindness on this title (addendum to F19,
2026-11-28), not evidence about input; the presses were accepted (lit 331 → 333, game playing).

**Gate added so this class cannot regress (plan2-port P0 tooling):** `tests/run-tests.sh` **stage 5** asserts
that the board-path counters a frame is made of — `cycles`, `panel_bytes` and the interrupt-service count
`isr=` (`ctx->irq_taken`) — are **identical** at `step_batch` 1 and 64 for every gate title:
`blocks 159999920/99288/580537`, `a2k …542`, `braverats …544`, `moumou …531`, `sndfx 159999806/98784/581068`
(all at 600 frames, batch 1 = batch 64). That is exactly the invariant the device violated
(`isr/frame 968.7 → 78.8`) — invisible to the audio/video panel hash, since the panel *stream* is driven by
the bytes that do get sent.

### F18 evidence artifact (2026-11-28): the instrumented `braverats` build is archived, because the gate's corpus copy *is* that build and the source is being reverted

Measured today: `tests/games/braverats.ino.hex`, `~/Arduino/Simbuino4Web-patched/hex/braverats.ino.hex` and
`dist/Roms/Gamebuino Classic (GBUC)/braverats.ino.hex` are **all md5 `c973ca9dd20a09312ea44482e6263cd6`** =
the instrumented build (`~/prj/braverats/gamebuino/build/braverats.ino.hex`, 48 127 B text, 17 102 image
bytes, top `0x42CD`). The marker is in it: bytes `0x3E08..0x3E11` are `00 00 00 00 00 00 00 00 00 00` =
**5 NOP words at 0x1F04..0x1F08**, immediately after the `55 20 31 F1` (`breq`) test of `hasInvalidCard` in
`UI::drawGameOver` — that is what every `--watchpc=0x1f06` repro above reads.

`doc/source_comparison.md` §7 fingerprints the *pre-instrumentation* corpus image as md5
`e984eacd501bb037863d5f0381146aa4` (17 270 B, top `0x4356`); **no copy of that image exists on disk any more**
(all three copies above are `c973ca9d…`), so it cannot be restored, only re-frozen.

**Archive (committed 2026-11-28, owner: "commit it"): `doc/artifacts/braverats-instrumented-c973ca9d.hex.xz`**
— 15.0 KiB of xz -9 (`.xz` md5 `094219934f7f0ca2fd845a7ff502686c`) over the 47.0 KiB Intel HEX text whose
flash image md5 is `c973ca9dd20a09312ea44482e6263cd6`. Reproduce it with
`xz -dc doc/artifacts/braverats-instrumented-c973ca9d.hex.xz | md5sum` (must print the `c973ca9d…` digest),
then `cp` it to a scratch path and run the F18 repros on that file: `--watchpc=0x1f06` gives **119 marker
visits with `-DGBUC_IRQ_EARLY_ENABLE=0`, 0 with it**; the ISR entry landing in main's live temp is
`f=1381 SP=0x08CA`. It is the only surviving copy of the instrumented build.

**Reverted 2026-11-28 (owner rebuilt; "proceed the sequence").** The rebuild reproduced the fingerprinted
pre-instrumentation image **bit-exactly**: `~/prj/braverats/gamebuino/build/braverats.ino.hex`,
`~/Arduino/Simbuino4Web-patched/hex/braverats.ino.hex`, `tests/games/braverats.ino.hex` and
`dist/Roms/Gamebuino Classic (GBUC)/braverats.ino.hex` are all **md5 `e984eacd501bb037863d5f0381146aa4`**
(17 270 image bytes, top `0x4375`), and bytes `0x3E04..` are code again (`A3 04 40 92 A2 04 …`) — the NOP
marker is gone from the corpus. Consequences, measured: `tests/board_test` went **519 checks / 2 failures →
519 / 1** (its page-site pin `want=0x185E` passes again), and **no gate constant had to be re-frozen** —
every panel hash (`fnv1a`/`fbhash`) matches on all five titles, both machines. What is left of F18 as a
*live* gate is content-independent: `tests/cpu_test` **stages 13/14/15** (the synthetic `__pro_restores`
idiom that publishes its own SP), which is exactly why the OD-16 family stays gated with the marker gone.
The end-to-end '?' repro now needs `doc/artifacts/braverats-instrumented-c973ca9d.hex.xz`, not the corpus.

## F20. OPEN (device 2026-12-05 + host 2026-12-05): `COMMUNIT.HEX` (gamebuino-community-rpg) freezes on "SD card found." — the ROM calls the **bootloader's `write_flash_page`** at flash word `0x3FFD`, and GBUC ships no bootloader

**Symptom (tg5040, owner's log `/tmp/GBUC.txt`, 2026-12-05 12:51).** The panel shows the setup screen's last
line — `gamebuino-community-rpg.ino:56` prints "SD card found." and calls `loadSong(0)` at `:60` — and the
machine goes dead: every frame from 5 on prints `frame N: 0 AVR cycles (budget 266666), PC=0x3FFD`, the
diag line is `PC=0x3FFD halted=1 … opcode 0xFFFF illegal_count=1 … lit=85`, and the panel stops
streaming (`sent=2016` forever). So it is the **halt path** (handoff §8.6), not a stall and not a menu
waiting for a key.

**Host repro (identical, frame 4, not frame 5):**
```
tools/mksdimg.sh --import ~/Arduino/hex --ls            # the card the game reads (DATA.DAT/SOUND.DAT)
tests/probe_restart ~/Arduino/hex/COMMUNIT.HEX 120 --sdimg=$PWD/Saves/GBUC/SDCARD.IMG --settings=defaults
#   frame   4: PC=3FFD …  frames=120 cycles=0 halted=1 illegal=1 lit=85 panel_bytes=2016
#   watch f=4 PC=0x3FFD FFFF .word SP=08EE X=063D Y=08F0 Z=3FFD prev=21E2 … 21E9 3FFD
```

**The chain, named.** Word `0x21E9` (byte `0x43D2`) is `icall` with `Z = 0x3FFD`; the pointer is built at
bytes `0x43C2..0x43C8` (`ldi r31,0xFD` / `mov r14,r31` / `ldi r31,0x3F` / `mov r15,r31`), and the argument
registers at the call are `r25:r24 = 0x7380`. That is the library macro
`~/Arduino/libraries/Gamebuino/Gamebuino.h:34`
`#define write_flash_page (*((void(*)(const char*,unsigned char*))(0x7ffa/2)))` — `0x7ffa/2 = 0x3FFD` —
called eight times in a row from `src/gamebuino-community-rpg/util.cpp:32-40` (`loadSong(0)`), the first with
`SOUNDBUFFER_OFFSET = 231*128 = 0x7380` (`settings.h:21`). It is the **only** such site in this ROM: a
word-aligned scan of the decoded image finds one `ldi r31,0xFD` (byte `0x43C2`) and zero `ldi r31,0xFE`.

**Why it is erased here.** The image ends at byte `0x52C7` (21 192 B, md5 `4ac686ee671ef231d3c0c350aa3787d8`),
so word `0x3FFD` is erased flash = `0xFFFF` = illegal on the 328p-true side (`halt_tag=328p(0)`). On a real
Gamebuino `0x7FFA` is **code in the bootloader** (the boot section, byte `0x7800..0x7FFF`): the library keeps
the flash-write routine there because the ATmega328P only self-programs from inside the boot section, and the
app reaches it by absolute word address. plan.md §12 **OD-11** ships no bootloader and answers **only**
word `0x3FFE` (`load_game`) with our own `ret`; nothing answers `0x3FFD`. `ihex_load()` with `keep_boot = 0`
(also src/ihex.h:84, the default in every caller including this probe) **drops every byte ≥ 0x7800**, so no
app file can ever fill that word.

**What this ROM's `load_game` call does: nothing, and that is fine.** The device log's
`this ROM calls the LOADER vector (… icall at byte 0x2D7C)` is the library's `changeGame()` path (plan.md
§12 OD-11's table), the shim's `ret` answers it, and the game never depends on it. **The SD model is ruled
out as the cause**: with the card in the slot the census shows the app's own `GB_Fat` driver working —
`sd cs=124 active=yes cmd0=1 cmd8=1 cmd17=48 acmd41=1 bytes=25151` (host, same numbers), i.e. SOUND.DAT and
DATA.DAT opened and `loadTilemap()` ran, which is exactly why the panel reached "SD card found." at all.

**Measured candidate (probe-only instrument, new flag `--pokeflash=WORD=VAL`):**
```
tests/probe_restart ~/Arduino/hex/COMMUNIT.HEX 600 --sdimg=$PWD/Saves/GBUC/SDCARD.IMG \
                    --settings=defaults --pokeflash=0x3FFD=0x9508          # 0x9508 = ret
#   frames=600 cycles=0 halted=0 illegal=0 lit=523 panel_bytes=101304 isr=589090
#   panel: … frames=241 lit=523 mode=normal vop=60 | sd … cmd17=49 | audio … s=0 rms=0
```
Answering `0x3FFD` with our own `ret` — one word, the same shape as the `0x3FFE` shim — turns the freeze into
a running game (frames 4..600 stream 2520 panel bytes each, `lit` 85 → 523). What it does **not** buy: the
`write_flash_page` call is dropped, so the sound buffer page at `0x7380` stays erased, the app's sound ISR
reads erased flash and `audio … s=0 rms=0` (silent). Fixing the audio is a different, bigger axis: the
routine is bootloader **code** that does SPM page writes, and plan.md §2 keeps self-programming unmodelled.

**Doc correction this measurement forces.** plan.md §12 OD-11's bullet "`write_flash_page` (word `0x3FFD`)
is never called: zero call sites in all six corpus ROMs … We do not need it" is true for those six ROMs and
**false as a general statement** — this ROM has a call site. Measured with two scans (word-aligned, the
flattened images): the byte window `FD EF FE FF 09 95` has **0 hits in all seven** files including this one,
so the census as written cannot see this shape at all; the looser word-aligned scan for `ldi r31,0xFD`
(`FD EF`) gives **0 hits in blocks / a2k / braverats / moumou / sndfx / 101STARS** and **1 hit here, byte
`0x43C2`** — GCC splits the pointer into `r15:r14` (`FD EF EF 2E FF E3 FF 2E … F7 01 09 95`), which is why
the six-byte window misses it. That looser scan is the census to re-run over the catalogue.

**Open (owner's call, plan.md §12 needs the entry):** (a) extend `gbuc_board_loader_shim()` to answer
`0x3FFD` with a `ret` under the same `GBUC_LOADER_SHIM` knob — measured above, ships a playable game with
silent music; (b) re-open the boot-file input (`bios`, removed by OD-11) and model SPM, which is the only
path to the music and reopens plan.md §2 and OD-11; (c) ship nothing and make the freeze **named** in the
log (today the halt line says only `opcode 0xFFFF … PC=0x3FFD`, which reads as a random crash, not as "this
ROM needs the Gamebuino bootloader's flash-write routine at `0x7ffa`").

### F20 addendum (2026-12-05, host): the probe-side `write_flash_page` leg ran — the page write IS the missing input, and the honest page time is not affordable at the observed entry rate

New instruments, all in `tests/probe_restart.c` (dev-only, nothing in `src/` reads them):
`--pokeflash=WORD=VAL`, `--wfp=on|off` (+ `--wfpms=MS` charge scale, `--wfpmax=N` calls to service).
Gate re-run after them: `./tests/run-tests.sh` **rc=0, 60 `ok`, all golden hashes match**.

COMMUNIT.HEX, 120 frames, `--sdimg=Saves/GBUC/SDCARD.IMG --settings=defaults`:

| leg | halted | lit | panel_bytes | `audio w=` | `rms`/`peak` |
|---|---|---|---|---|---|
| shipped machine (word `0x3FFD` erased) | **1** at frame 4 | 85 | 2016 | 7 | 0 / 0 |
| `--pokeflash=0x3FFD=0x9508` (a `ret` answers it) | 0 | 523 | 21336 | 7 | 0 / 0 |
| `ret` + `--wfp=on --wfpms=0` (page written, no time) | 0 | 523 | 21168 | **1080** | 0 / 0 |
| `ret` + `--wfp=on` (page written **+ 147200 cycles** = 9.2 ms) | 0 | 523 | 20664 | 1045 | 0 / 0 |

**What the page write buys, measured.** The audio-register writes jump **7 → 1080** the moment the
`0x7380` page has the file's bytes in it: the app's sound ISR engages its real path, which is exactly the
axis the feature exists to open. It does **not** yet produce samples in this machine (`s=0 rms=0`,
`range=0..2`), so the sound-buffer semantics (what the ISR expects at `0x7380`: the pattern/VM format our
own `src/pattern.c` models) is the next thing to measure — with the page written, the ISR **executes the
written song data as code**: the `--watchpc=0x3FFD` chains show the 8 legit `loadSong` icall sites
(words `0x21E9, 0x21F3, 0x21F6, 0x2206, 0x2218, 0x2222, 0x222B, 0x2235`) **and** repeated landings on
`0x3FFD` coming through data-as-pointer chains.

**The call-rate fact, which decides the timing model.** On the healthy machine (shim `ret`, nothing
written) word `0x3FFD` is entered **exactly 8 times, all in frame 4** — `setup()`'s `loadSong(0)`,
`util.cpp:32-40`. With the page written it is entered **231 times in 120 frames**; charging the datasheet's
4.6 ms erase + 4.6 ms write per call (`--wfpms=9.2`) charges **34 003 200 cycles = 106 % of the 120-frame
budget (32 000 000)**. So a faithful page-write time cannot ship before the *legitimate* entry rate is
named; at the observed rate the console spends its whole budget inside flash programming.

**Probe-instrument honesty note earned here.** The watch line's `ret2=`/`ret3=` (bytes read **above** SP,
the F14-era decoding) do **not** name a caller on today's machine: on the `0x3FFD` landing `ret2=0xEA00`
while the core's `ret` pops the word after the `icall` at `0x21E9`. Name callers with `prev=` on
`--watchpc=`, which is derived from executed PCs.

### F20 addendum 2 (2026-12-05, host): the **full path is built** — our own boot-section routine + a modelled SPM, and COMMUNIT writes 8 pages on the host

Owner ruling 2026-12-05: no bootloader image is distributed or read ("full path"), so the erased slot at
word `0x3FFD` is answered by code we write. What ships:

| piece | file | what it is |
|---|---|---|
| the routine | `bios/gbuc_boot_shim.S` -> `bios/gen-boot-shim.sh` -> `src/boot_shim_bytes.h` | 48 words, MIT, our own: save SREG, `cli`, RAMPZ = 0, EEPROM-busy poll, erase, poll, 64 page-buffer loads, poll, write commit, poll, RAMPZ = 1 + `SPMCSR = SPMEN\|CT` (the lock byte), RAMPZ = 0, restore SREG, `ret` |
| install | `gbuc_board_loader_shim()` in `src/board.c`, behind `GBUC_BOOT_SHIM = 1` | writes **erased cells only** (an image with its own boot section keeps its own code); entry = `rjmp` at word `0x3FFD`; `GBUC_BOOT_SHIM = 0` is the OD-10 measuring stick (the `ret`) |
| the machine | `src/cpu.c`, `GBUC_SPM_MODEL = 1` | SPMCSR 0x01 load / 0x03 erase / 0x05 write / 0x11 CT; erase + 64-word load + commit into a now-**mutable** `flash[]`; 4-cycle self-timeout window armed by the SPMCSR write and spent by the cycles the instruction charged; 4.6 ms internal write time (`GBUC_SPM_PAGE_CYCLES = 73600`) as CPU **standby** in `GBUC_SPM_SLICE = 4` slices — timers live, no instruction executed, no vector taken; privilege = boot-section PC (`SELFPRMEN` recorded **unenforced**, measured: the corpus routine erases with 0x03 and commits with 0x05); SPMEE/EEPROM-busy refusal; lock byte recorded, fuse writes counted and not applied |
| the gate | `tests/spm_test.c`, stage 3f of `tests/run-tests.sh` | pair/pointer shapes (`movw`, `ld X+`, `adiw`) → the installed section word for word → the whole call → the standby → the lock leg → the refusals |
| the device row | `src/diag.c` census row `\| spm e= l= w= f= priv= ee= noen= win= stall=` | in the perf line's summary, so a page written on tg5040 is visible without a rebuild |

**Measured** (`tests/probe_restart ~/Arduino/hex/COMMUNIT.HEX 120 60=256 62=0
--sdimg=$PWD/Saves/GBUC/SDCARD.IMG`): `spm exec=536 load=512 erase=8 page=8 fuse=8 stall=1 766 400 cy`,
`priv=0 ee=0 noen=0 win=512`, `halted=0`, `lit=523`, panel `frames=48`, `audio w=1017`, `s=0 rms=0`.

**This kills the addendum's timing objection.** The 8 pages are the legitimate rate — the 8 `loadSong`
calls, all in frame 4 — so the honest cost is 8 × 3 × 4.6 ms = **1 766 400 cycles = 8.3 %** of the
120-frame budget (32 000 000), not the 106 % above: that figure counted **page-buffer loads** (231 ≈ 8 ×
64 − 1) as if they were calls. The `231 entries` line in the addendum above is a per-word count; the entry
rate is 8.

**Card first, flash second.** With no card in the slot the routine is never reached (`exec=0` on both
`GBUC_BOOT_SHIM` sides, byte-identical perf lines): that freeze is the card wait, and the `0x3FFD` story
only starts once the card answers. F1/F16's census and this axis are ordered, not interchangeable.

**Two silent toolchain traps measured here** (both are comments in `bios/gbuc_boot_shim.S` and in
`src/cpu.c`): binutils 2.45.50 emits `push`/`pop`/`bst`/`bld` as the **AVRdx 1-word short forms** — avr5
needs two words, so the missing address word ate the next instruction (the installed body began
`B60F 920F 94F8` and the engine ran PUSH's address word as a `cli`); and the **CT (fuse/lock) operation is
not a page operation** — routing it through the page-index math gave `addr = (RAMPZ<<16)|Z = 0x17FE0` →
page word `0xBFC0`, outside `flash[]`, swallowed by the silent range guard: `fuses = 0`, no write time
charged, `SPMEN` cleared, nothing logged.

**The "ISR executes the song data as code" reading was the fake write's artifact.** With the real path
installed, the 8 entries at word `0x3FFD` all arrive through real code chains —
`--watchpc=0x3FFD` gives `prev=` chains ending at the eight `loadSong` sites (`0x21E9, 0x21F3, 0x21F6,
0x2206, 0x2218, 0x2222, 0x222B, 0x2235`), one per frame over frames 4..10, each landing on our installed
`rjmp` (`CE82`) with `Z = 0x3FFD`, `r25:r24` = the destination byte address and `r23:r22` = the SRAM
buffer. No data-as-pointer chains, no repeated landings. Repro:
`tests/probe_restart ~/Arduino/hex/COMMUNIT.HEX 120 60=256 62=0 --sdimg=$PWD/Saves/GBUC/SDCARD.IMG
--watchpc=0x3FFD`.

**Still open (not closed by this addendum).** Samples stay 0 with the page written (`d=0`, duty 0): the
song-page semantics the ISR expects at `0x7380` is the next measurement. `GBUC_STATE_FLASH` stays 0, so a
save state does not carry `flash[]` and a restore loses the written song page — owner ruling (plan2-port
§4 P5). Gate: `./tests/run-tests.sh` rc=0, 63 `ok` (was 62), all golden hashes match.

## F21. **CLOSED 2026-12-06 (host + device): `COMMUNIT.HEX` plays, draws, responds — and is **inaudible** on tg5040. The cause is our settings page's volume pair, which is a bit SHIFT in the 2016 library, not a percentage**

**Repro (host, one command, the axis is the whole story):**
`tests/probe_audio ~/Arduino/hex/COMMUNIT.HEX 120 60=256 --sdimg=<card with SOUND.DAT+DATA.DAT> --sd=on --setvol=N`
with `N = 1 2 3 7` (`--setvol=` is the probe's A/B leg, `tests/probe_audio.c`; `60=256` = A, the mask rule).

| page volume pair | OCR2B duty axis | loudness |
|---|---|---|
| 1/1 (what GBUC shipped until now) | **0..2** | **−48 dBFS** |
| 2/2 | 0..6 | −42 dBFS |
| 3/3 | 0..14 | −42 dBFS |
| **7/7 (shipped now)** | **0..252** | **−12 dBFS** |
| erased page (no page at all) | 0..252 | −12 dBFS |

**The device side.** `doc/device-logs/GBUC-2026-12-06-communit-2.txt`, frame 120:
`key: f=120 … vals=0..2 … db=-48`, and its boot line names the writer:
`settings: defaults page at 0x7780 … volume=1/1`. The run is a real COMMUNIT game (`lit=523`,
267 panel frames, player moving), the SPM census matches the host byte-for-byte
(`e=536 ld=512 er=8 pg=8 win=512 boot=5408`), so the song page **is** written and the ISR **is**
running: the guest is writing duty values 0..2 into OCR2B, i.e. ~1 % of full scale, through the
tg5040 amp. Silent is what the machine computes, not what the mixer drops.

**Mechanism, in the library the title is built against** (`~/Arduino/Gamebuino-Classic/utility/`,
the 2016 board-manager generation, read-only reference, plan.md §4):

- `Sound.cpp:437` — `_chanOutput[i] = (int(outputVolume[i] * chanVolumes[i] * stepVolume[i]) << (globalVolume)) / 128;`
  — `globalVolume` is a **shift index**. With it at 1 the maximum is `252 << 1 / 128 = 3`.
- `utility/settings.c:78` — `#define VOLUME_GLOBAL_MAX 7`, and the settings page carries it at
  offsets 29/30 (`OFFSET_VOLUME_MAX 29`, `OFFSET_VOLUME_DEFAULT 30`, `:58-59`).
- The 2015 corpus generation (`~/Arduino/libraries/Gamebuino`, plan.md §6) scales **linearly**
  (`Sound.cpp:437`: `outputVolume * globalVolume * chanVolumes * stepVolume`) with
  `VOLUME_GLOBAL_MAX 1` (`settings.c:78`) — so the value that means "full" is 1 there, 7 here.
- The clamp makes **7 the value that is full scale in both generations**' *formula* — `setVolume()` ends in
  `globalVolume = volume % (volumeMax + 1)` (`libraries/Gamebuino/Sound.cpp:595`), so a 2015-era title
  maps `7 % 2 = 1`. **It does not make the loudness equal, measured.** The census below (§F21a) is the
  number that matters: the 2015-era titles land on duty ceiling 252 with page volume 1 and on 228 with 7,
  i.e. ~1.3 dB down. Do not quote this bullet as "the change is free".

**The fix** is one value in the authored defaults page: `src/settings.c` `GBUC_SET_OFF_VOL_MAX` /
`GBUC_SET_OFF_VOL_DEF` 1 → **7**, with `src/settings.h` and the OD-12 block in `src/libretro.c`
naming the reason. The page is written unconditionally (plan.md §12 OD-12) so this ships as a code
default with no menu row (plan.md §12 OD-14), and the new `key:` field `song@0x7380` plus
`vals=` make the axis device-visible.

**Gate state, owner's call.** With 7/7 `./tests/run-tests.sh` is **red on 2 `tests/board_test`
assertions** (519 checks, 2 failures), and both assert the *old* value:
`tests/board_test.c:3786` ("volume max/default 1/1 = VOLUME_GLOBAL_MAX … the defaults page does not
change the game's volume") and `:3972` ("the defaults page does not move the machine's PWM stream at
all: the same OCR2B range as the erased page"). F21's measurement is the evidence that the second
claim holds only for the 2015-era scaling; changing what those two rows accept is the owner's call,
not mine.

### F21a. MEASURED 2026-12-06 (host): the volume pair is **not** a free axis — 79-ROM census of page volume 1 vs 7

Repro: `tests/probe_audio <ROM> 600 --setvol=1` and `--setvol=7`, all 79 `.hex` in `~/Arduino/hex`
(LOADER excluded). Full table: `doc/artifacts/volab-page-volume-census-2026-12-06.txt.xz`.

| group | count | what 7/7 does to them |
|---|---|---|
| 2015-era scaling, linear (`out * globalVolume * chanVol * stepVol`) | **52** | duty ceiling 252 → 228, **rms ×0.86 = −1.3 dB** |
| same, further down | **7** | ×0.74…0.85 = **−1.4…−2.5 dB** (S‑COPTER, 101STARS, MOTOCROS, WHG, PUNKT, SMSHCRSH, FUTUROMO) |
| unchanged | **2** | within 2 % |
| 2016-era scaling (`(out*chanVol*stepVol) << globalVolume) / 128`) | **16** | from inaudible to full: **×1.8…×4.5 = +6…+23 dB** (ELVENTUR −66→−42, MAKERBU4, GEMGEM, CHUCKIEG, SIENATOW, POKER, HIRAGANA, MAZE, MYRPG …) |
| COMMUNIT with a blank card | 1 | ×1.000 (no song data on the card = no song, volume cannot help) |

**median over the 79 runs: ×0.862 (−1.27 dB).** The 120-frame window understates this (it hides the
ceiling move); 600 frames is the number to quote. `tests/run-tests.sh`'s corpus rows stay green
because the gate compares panel streams and PC, and its audio rows are the erased-page machine.

**Consequence, and this is the owner's call, not a bug report:** one constant in the authored page
cannot be the maximum of both library generations *and* leave the 2015-era titles at their measured
252 ceiling. The shapes on the table are:
(a) ship **1/1** (the 2015 loader's own value, the corpus ceiling stays 252) and make the volume pair
a **menu row** — the axis the measurements have *not* settled for 2016-era titles, which is exactly
plan.md §12 OD-14's "unsettled axis is a switch, not a code default" (the menu count goes 2 → 3);
(b) ship **7/7** (what the tree does now): the 16 2016-era titles become audible, 59 titles lose
0.2…2.5 dB, and `tests/board_test:3786/:3972` stay red by assertion;
(c) per-ROM: the glue picks 1 or 7 per title. The page layout is identical in both generations
(`OFFSET_VOLUME_MAX 29` in both `settings.c`), so the discriminator has to come from the code, not
the page — the shift-vs-multiply in the ISR's amplitude stage. Not built; the fingerprint is the work.

### F21b. **RULIFIED 2026-12-06 (owner): the volume pair stays 1/1; COMMUNIT support is dropped**

Owner's words: *"let's ditch COMMUNIT support, it's unfinished and laggy, sound is monotonic with the
latest changes. Revert changes in volume."* So:

- `src/settings.c` goes back to `GBUC_SET_OFF_VOL_MAX = 1` / `GBUC_SET_OFF_VOL_DEF = 1`, which is the
  corpus library's own compiled fallback, and the two `tests/board_test` rows (`:3786`, `:3972`) that
  §F21 left red are **green again** — the gate's assertion ("the defaults page does not change the
  game's volume") is true for the machine GBUC ships, because the shipped machine targets the corpus
  (2015-era) generation.
- The 2016-era consequence stays **named, not fixed**: a title built against
  `Gamebuino-Classic/utility/Sound.cpp:437` plays at 1/64 scale with our page (COMMUNIT's measured
  0..2 / −48 dBFS), and 7/7 is the measured cure at −1.3 dB machine-wide (§F21a). No knob was added for
  it: the menu stays at the two rows plan.md §12 OD-17/OD-18 counted, because the axis has no consumer
  in the shipped title set.
- "Monotonic" is the accurate description of what COMMUNIT's BGM is in this model and is *not* a GBUC
  defect: the title has exactly one sound feature (`loadSong(0)` once in `setup()`, then
  `playTrack(0)`/`playTrack(1)` looping the same 1024-byte self-programmed page, no per-event sounds —
  §F21), so with a real `SOUND.DAT` it is one continuous track by design.
- **Support boundary for COMMUNIT.HEX**: not a gate title, not in the pak payload (`make-pakz.sh:41`
  ships `BRAVERAT.HEX`/`MOUMOU.HEX` only), and its `write_flash_page`/song-page line (§F20) is left as
  measured fact. Nothing further is spent on it. Kept, because they measure and cost nothing: the
  `key:` line's `song@0x7380` digest, the SPM census, and the probe legs `--sdimg=`/`--setpage=`/
  `--setvol=` that produced §F21a.

## F22. **CLOSED 2026-12-06 (host, plan.md §12 OD-28): `B-RALLY.HEX` pins in the Wire library's bus-wait loop — the core had no TWI model at all**

**Repro (host, both sides):**
```
./tests/probe_restart tests/games/B-RALLY.HEX 240 60=256 62=0 --sdimg=Saves/GBUC \
    --watchpc=0x0A53,0x1A68,0x2A07
```
Device evidence: `doc/device-logs/GBUC-2026-12-06-brally-1.txt` (the title screen draws, the A press
freezes the picture; the host repro is identical, so this is not a device divergence).

**What was measured.** The machine ran at full speed with the PC on word `0x0A53` (byte `0x14A6`,
`lds r24,0x0544` — the Wire library's status byte) and the panel frozen. The loop's escape is byte
`0x34D0` (`sts 0x0544,r1` = the status byte going Idle), reachable only after byte `0x34C8`'s poll sees
**TWCR bit 4 (TWSTA) clear**; byte `0x1490` polls **bit 3 (TWSTO) clear** the same way. The timeout
dword at `0x0546..0x0549` has **no writer** (8 reads, 0 stores), so it is 0 = "no timeout": the loop
waits for a state only a TWI interrupt advances. `--poke=0x544=0` re-pinned at `0x0AAE`, i.e. the pin is
the loop, not the value.

**Why.** `src/ctx.h` named `TWBR`/`TWSR`/`TWAR`/`TWDR`/`TWAMR` and **no `TWCR`**, and the dispatcher had
no TWI row: `TWINT` was never raised, `TWSTA`/`TWSTO` never cleared, and the ISR at vector word `0x30`
(word `0x60` holds `jmp 0x540E`) never ran. The game's ISR switches on `lds r24,0x00B9; andi 0xF8`
(`TW_STATUS`) over the master statuses, so every one of those three was missing.

**The cure (OD-28, ruling T1).** `src/twi.h`/`src/twi.c`: the master state machine with **no
subscribers** — Table 20-7 answers `0x08`/`0x10`/`0x20`/`0x30`/`0x48`/`0x58`/`0xA0`, `TWSTA`/`TWSTO`
self-clear, `TWINT` is raised by the model and cleared by the dispatcher's service, `TWSR` bits 7..3 are
the hardware's and bits 2..0 the guest's prescaler. A `TWINT` strobe with no action bit on an idle bus
has no row in Table 20-7: acknowledged, no invented status (counted `idle`). `GBUC_TWI = 0` is the
2026-12-06 machine — no model **and no dispatcher row** (with the row unconditional the guest's own
`sts TWCR, 0xD1` arms the vector and the pin disappears, so the knob would stop reproducing the machine
it measures).

**Measured A/B** (the command above, 240 frames, A press at frame 60):

| side | `0x0A53` | `0x1A68` (escape) | `0x2A07` (ISR) | card | EEPROM | panel |
|---|---|---|---|---|---|---|
| `GBUC_TWI=0` | hits from frame 61 | 0 | 0 | `cmd0=0`, CS never active | `w=0` | 10 584 B |
| `GBUC_TWI=1` | **0 hits** | hits | hits | `cmd0/8/16/55/ACMD41` + 34×`CMD17`, 22 304 B | `w=9210`, `ok=1024` | 10 584 B |

Both `halted=0`, no illegal opcode, the same picture. Gate: `./tests/run-tests.sh` rc=0, twi_test 53/0
(knob 1) and 12/0 (knob 0), all ten golden frame-hash rows unchanged (the corpus never writes
`0xB8..0xBC`).

**Named, not fixed.** (1) With no ACK ever the Wire library's error path **retries forever**: 158 260
repeated starts / 316 523 ops in 240 frames, 556 412 IRQs (~2 318/frame ≈ 35 % of the 266 666-cycle
frame budget in the ISR chain), and the panel stops advancing after frame ~120. Real hardware pays
~400 cycles/byte for the same livelock (bus time, CPU mostly waiting); our zero-time rule charges ~0, so
it shows as ISR traffic. (2) Slave mode, arbitration, clock stretching, SCL/SDA line state and the
bus-busy status `0x68` are not modelled (`src/twi.h` names them). (3) The TWI block is **not** in the
save state (`GBUC_STATE_VERSION` stays 3): a restore re-seeds `phase = IDLE`. (4) The card leg's
`CMD17` data phase answers **zeros** (`sd_reads=0`, `sd_zeros=17408`) — a P4b/P5 matter, not this axis.
(5) B-Rally is not a gate title and not in the pak payload; whether it enters the corpus is the owner's
call.

## F23. RESOLVED 2026-12-18 (host): the core corrupted the guest's `millis()` counter — `ADIW`'s carry flag was transposed with `SBIW`'s borrow

`src/cpu.c` `GBUC_OP_ADIW` passed `gbuc_flags(ctx, (rdh7 ^ 1) & r15, ...)` — SBIW's
borrow `not(Rdh7) & R15` — where ADIW's C is the carry OUT of bit 15, `Rdh7 & not(R15)`
(the pair wraps iff the old bit 15 was 1 and the result's is 0, K ≤ 63). SBIW's own C
was correct; the comment above the case quoted the correct pair, the code transposed it.
Hardware and golden agree with the fixed side (AtmelProcessor.js ADIW `C = not_R15 &
Rdh7`, SBIW `C = R15 & not_Rdh7`) — the port was the deviation.

**The measured corruption** (handoff `doc/HANDOFF-millis-corruption.md`, bare
millisprobe sketch, 4096-frame `tests/hostview` runs): the Arduino core's millis() ISR
does the 32-bit increment `adiw r24, 2; adc r26, r1; adc r27, r1` on its `m += 2`
path, so an inverted C puts byte 2 of the guest's `timer0_millis` one high/low:
32766 → 98304 (+65538, true carry 0 read as 1) and 131070 → 65536 (−65534, true
carry 1 read as 0), one sample each, deterministic on the counter value, cli-confirmed
real writes. On device this is MJP's "AI turn looks stuck for ~10 s" (its `aiStepDue()`
compares against `millis()`); the handoff's re-entrance hypothesis was measured NOT to
be the mechanism (one clean `vecin` per ISR, I=0 through the RMW).

```
# repro (host): the bare probe, 4096 frames, monotonic-counter parse
arduino-cli compile --fqbn arduino:avr:uno --build-path /tmp/mb \
    /home/willow/prj/mr_jack_pocket/src/gamebuino/millisprobe-bare
tests/hostview build/gbuc_libretro.so /tmp/mb/millisprobe-bare.ino.hex 4096 /tmp/out 1 \
    2>/tmp/hv.log
sed -n 's/.*usart tx: //p' /tmp/hv.log   # flag T= steps < 0 or |Δ| > 100
```

Pre-fix: 95,023 samples, both appendix windows. Post-fix: 99,968 samples, 0 jumps,
final T=68264 ms (rate still correct); the sample count moved because the guest's own
32-bit arithmetic (`Serial.print` long formatting) was perturbed by the same carry.
Gamebuino millisprobe: 59,228 samples, 0 jumps. MJP `AIBATTLE=1 SP=1 SERIAL=1 LEVEL=2
SEED=1`: `tools/mjp_serial_analyze.py` rc=0 — impossible frame deltas 0, replay
mismatches 0, late steps 0, T= monotonic.

**The cure.** One line (`rdh7 & (r15 ^ 1)` for ADIW's C) + the measurement comment;
`tests/cpu_test` **stage 17** pins it — the flag table (5 ADIW + 3 SBIW cases,
C/N/V/Z/S, H/T untouched) and the ISR idiom end to end over both measured starting
values (published cells read back: 0x00007FFE+2 → 0x00008000, 0x0001FFFE+2 →
0x00020000). Stage 17 fails 5 checks on the old formula, passes on the fixed one
(cpu_test 475/0). Gate: `./tests/run-tests.sh` rc=0, golden frame hashes unmoved
("all golden hashes match" — the corpus never hits the divergent ADIW case),
step-batch invariance green. The handoff §5.3 `t0_ocf` collapse was audited in the
same pass: unreachable at the current batch sizes (≤ 1024 cycles per batch vs
timer0's 16384-cycle overflow period), left as-is.
