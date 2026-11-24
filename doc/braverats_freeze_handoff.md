# Handoff — braverats freeze (the `gb.update()` tick stops). 2026-11-25.

Owner: whoever picks up **F12** (`doc/simulation-flaws.md §F12`). This file is the measurement
state plus the patch plan. Nothing here is implemented. Licence baseline unchanged (plan.md §14).
Cite `plan.md §N` / `handoff §N`; `§N` here means a section of **this** file.

---

## §1. Symptom (device, then host)

On tg5040, braverats: title → menu → board, **A** plays a card, the card animates, then the picture
dies — the grey pixel stops, the board stays on screen, no key is accepted, sound keeps ticking,
no halt line. `doc/device-logs/GBUC-2026-11-24-braverats-freeze.txt` (3965 lines, the tail is a
1200-line `drawPixel:512` cycle). The user's own device sequence, confirmed on screen:

```
1 title → A → 3 menu → A → 5 board → A → 7 card moves, then everything freezes
```

The freeze point in the game sources is the resolved round
(`~/prj/braverats/gamebuino/braverats/core.cpp:221-243` — `CMD_RESOLVE_ROUND`: flip both played
cards, compare, `removeCards()`), and the animation that must finish it
(`ui.cpp:159-188 drawDealing`, gated by `gb.frameCount % 4 == 0` at `ui.cpp:167`).

## §2. Repro (all three, exact)

```sh
# host, our core — freezes
./tests/probe_draw tests/games/braverats.ino.hex 1100 60=256 63=0 360=256 363=0 660=256 663=0 --fbhash
# golden, same schedule, same key frames — animates to the last frame
node tests/golden/golden_trace.js tests/games/braverats.ino.hex -1 -1 1100 --keys=60=256,63=0,360=256,363=0,660=256,663=0 --fbdump=/tmp/g.bins
# device (no stdin, argv only): the same schedule in GPIO bit ids, UP=bit 4, A = UP+START
./build-tg5040.sh && ./out/gbuc_launch tests/games/braverats.ino.hex 1200 \
  60=16384 63=0 360=16384 363=0 660=16384 663=0 > /tmp/dev.txt
```

Key encodings: probe masks are **joypad bits in base 0** (`A = 256`, UP=4, DOWN=5, LEFT=6, RIGHT=7,
B=0, X=9); tg5040 pads are GPIO bits (UP=4, START=13, so **A = UP+START = 16384**). probe_draw
parses base 0 since 2026-11-25 (before that its base-16 parser turned `40` into bit 10 = SELECT —
that is where the old "presses ignored" readings came from, see §6).

## §3. Measured facts (2026-11-25)

| # | fact | how to see it |
|---|---|---|
| 1 | The picture is static from **frame 668**; frames 675-1199 are byte-identical (4032 px, 504 B) | the `--fbdiff` tail of §2: `668->700 frames 700-1100 all identical=True`; golden twin: `frames 675-1199 all identical=False` |
| 2 | The frame counter (`0x3E8`, = `Display::frameCount`, incremented once per `Display::update()`, `Display.cpp:183`) advances **+1 per 3 frames** up to frame 671 and **freezes at `0xDB`** | `--peek=0x3E8 --peek-every=1` (values `0xD8` f660, `0xD9` f663, `0xDA` f666, `0xDB` f669, `0xDB` f1199) |
| 3 | The last write to `0x3E8` is from **PC=0x17F9** | bus hook in the `--deep=0x3E8,0x18A` window of §2 |
| 4 | `System::millis` (`0x18A`) **keeps advancing** to frame 1100; µs counters `0x11E`/`0x120` advance too | same window |
| 5 | In the frozen window 19 SRAM bytes move, 497 are still (of the 512-byte RAM image); nothing moves in the 4-byte windows of `playerScore/computerScore/cardsInRound` (`0x241`..`0x248`) — the round data is quiescent, no byte is written there after the freeze | `--deep=0x100,0x400 --stream=0x100,0x400` |
| 6 | **No SPI byte is emitted after ~frame 700**: `spi w=114779 active=114779 r=114779 bytes=114779` at 700 frames and **the same numbers at 1100 frames** | `./tests/probe_restart tests/games/braverats.ino.hex 700 <presses>` vs `1100 <presses>`, read the `spi …` diag line |
| 7 | No halt, no restart: `halted=0 restarted=0`; PC landings in the frozen window are `0x910` (`drawPixel`), `0x9D2`, `0x9E0`-`0x9E6`, `0x941`, `0x17F9` | §2, `=== frames` lines (`px=5700 line=519 iters=6139` per frame) |
| 8 | µs and millis agree with golden to ~0.26 ms/frame early on: f61 host `0x3F018`/`0x408` vs golden `0x3F11B`/`0x409`; f119 host `0x7A06A`/`0x7CE` vs golden `0x7A16D`/`0x7CF` | §2, `--peek=0x11E,0x120,0x18A` on both engines |
| 9 | `_pauseTimer` (the game's own pause, `core.cpp:254-264`) is **inert** in the frozen window (no byte of its window moves) | §5 item 5 window, `_pauseTimer` addresses |

## §4. Where the kill switch is (corpus library, not the game)

`~/Arduino/libraries/Gamebuino/Gamebuino.cpp:147-190` (the tree is now a local git snapshot:
single commit `7a22249`, no remote — see `doc/source_comparison.md`):

```c
160:  if (((nextFrameMillis - millis()) > timePerFrame) && frameEndMicros) {
161:      nextFrameMillis = millis() + timePerFrame;
162:      timePerFrame    = 50 - (totalDrawTime / 4);
166:      frameStartMicros  = micros();
170:      return true;                       // <-- the tick
174:  } else {
177:      if (!frameEndMicros) {
180:          display.update(); display.clear();
185:          frameEndMicros = micros();     // <-- the store to audit
187:  }
```

`frameEndMicros` is a `uint32_t` µs timestamp (`Gamebuino.h:60`) **used as a truthy flag**
(`&& frameEndMicros`), and the first clause relies on **unsigned wrap** (`nextFrameMillis -
millis()` is "huge" only after `millis()` passes `nextFrameMillis`). `frameEndMicros` is reset to
0 only by `buttons.update()`'s A-press block, which sits **inside the tick branch**
(`Gamebuino.cpp:170-172`): if the tick never fires again, nothing reopens the gate. braverats is a
victim of that shape — its whole game is behind `if (gb.update())` (`braverats.ino:20`) and
`process_command()` is skipped in `MODE_ANIMATE`/`MODE_PAUSE` (`braverats.ino:21-24`), so a dead
tick looks exactly like "the game froze on the resolved round".

## §5. Ruled out (with the command that shows it)

* **Not speed.** Our core is cycle-exact, so the AVR timeline per `retro_run` is wall-clock
  independent: the host runs at 4.3× real time (`perf: … 430.7% of 16 MHz`) and the device at
  ~0.35× (`doc/device_runs.md §3`) — same freeze step. Golden runs ~1× and does not freeze.
* **Not a clock hack.** `millis` advances through the frozen window (§3 item 4).
* **Not a halt/restart** (§3 item 7), not the `PC=0x3FFE` erased-flash tail of §F1.
* **Not a spinning SPI transfer loop** — no SPI activity after the freeze (§3 item 6), so
  `Display::update()` / `SPI.transfer()` is *not* the loop we are in.
* **Not the game's pause** (§3 item 9).
* **Not the card rules**: golden runs the same binary through `CMD_RESOLVE_ROUND` and animates to
  frame 1199 (§2). The rules are evaluated identically; the tick is what differs.

## §6. What the earlier "input is ignored" readings were

Two of them were probe artifacts, one is real:

1. The pre-2026-11-25 probe_draw parsed masks in **base 16** (mirroring probe_restart's old
   convention). `40` → bit 10 (SELECT), `100` → bit 16 (nothing), `400` → bit 16: that is where
   "A ignored from frame 18" came from. probe_draw now parses base 0 like probe_restart
   (`tests/probe_draw.c` "Masks parse in base 0 … base 16 is the trap").
2. With correct masks, probe_restart/probe_draw accept the presses and animate 1000 frames on the
   title screen; the *real* host failure appears at the third press region (frames 660-671) as the
   tick stop of §3.
3. On the device only the first press produces a state transition (§F5), the host takes press 1
   (title→menu) and dies at press 3. Both engines stop accepting input at the same place:
   the tick.

## §7. The two open candidate mechanisms (decide before writing code)

Both are clauses of `Gamebuino.cpp:160`; the gate variables have **not been located in SRAM yet**,
which is the first thing to do.

* **C-A — `frameEndMicros` stores 0.** The store at `Gamebuino.cpp:185` writes `micros()`;
  if our µs value is 0 at that instant, `frameEndMicros` stays 0 and the `if` can never be taken
  again → the program lives in the `else` branch forever. This matches §3 items 2+4+7 (display
  routines running, millis advancing, tick frozen).
* **C-B — the wrap clause never becomes true.** `nextFrameMillis` stops being a "recent"
  timestamp, so `(nextFrameMillis - millis()) > timePerFrame` (uint8 50) never reaches true;
  this is a `millis()`/`nextFrameMillis` relationship question, not a µs question.

Deciding measurement (the first job of the pickup):

1. Find the gate variables. `frameCount` sits at `0x3E8`; the `Gamebuino` object's members
   (`frameEndMicros` `Gamebuino.h:60`, `frameStartMicros`/`nextFrameMillis` `Gamebuino.h:77,78`,
   `timePerFrame`) are contiguous with it, so the layout is derivable from the object order
   (`Gamebuino.h:19-90`) plus the write-PCs. `frameCount` is reached indirectly (no `STS 0x03E8`
   in the disassembly), so use bus hooks, not pattern grep:
   `avr-objcopy -I ihex -O binary tests/games/braverats.ino.hex /tmp/b.bin` then
   `avr-objdump -b binary -m avr5 -D --start-address=0x17C0 --stop-address=0x1830 /tmp/b.bin`
   (word-addressed output; `0x16` = Timer1 COMPA, `0x20` = Timer0 OVF, `0x2A` = ADC).
2. Read them across the freeze: `tests/probe_draw … --peek=<addrs> --peek-every=1` over
   frames 650→720, and dump their writers with `tests/probe_restart … --deep=<addr>`.
3. Record the answer as a §F12 update with the PC of the store that closes the gate.

## §8. Proposed patch (shape, in dependency order — no code before §7)

The patch belongs to **our core**, because real hardware runs this gate all day without freezing
(plan §4 fidelity order: real hardware > golden > invent).

0. **P-0 — the C-A experiment patch already exists (unapplied).**
   `patches/gamebuino-tickgate-frameEndFlag.patch`: it adds `bool frameEndFlag` to `Gamebuino.h`
   and makes the gate at `Gamebuino.cpp:160` read the flag instead of the timestamp, so a 0 stamp
   cannot close the gate. It changes no timing, pin, audio or display behaviour. It is a **diagnostic
   on a library copy** (apply to `/tmp`, never in place — the corpus is read-only, §10), and its
   result is evidence about C-A, not a fix we ship: our core links no GPL/Arduino library, the
   `.hex` corpus is fixed (plan §4, §5).
   ```sh
   cp -a ~/Arduino/libraries/Gamebuino /tmp/Gamebuino-tickgate && cd /tmp && \
     patch -p1 --dry-run < /home/willow/prj/nextui/gamebuino-classic-libretro/patches/gamebuino-tickgate-frameEndFlag.patch
   ```

1. **P-1 — a tick probe (no engine change).** New dev probe `tests/probe_tick.c` (linked into
   `tests/run-tests.sh` as a probe, never into the library) printing, per frame:
   `frame, PC-landing, millis(0x18A), micros(0x11E), frameCount(0x3E8), nextFrameMillis,
   frameEndMicros`. That is the instrument for C-A/C-B and the regression guard for this class.
   Its output must be usable on device (argv-only, no stdin — tg5040 rule).
2. **P-2 — fix the named model defect** (file depends on §7's answer):
   * C-A → the µs source: our Timer0 model (`src/timer.c`, `src/timer.h` — `TCNT0` is advanced at
     `src/timer.c:157-165`, and the register bytes live in `ctx->io[]`, `src/ctx.c`; there is no
     `src/io.c`). Accept: `micros()` is never 0 outside t=0, and the
     per-frame µs delta stays 16666 at 60 fps with golden agreement ≤ 1 ms (§3 item 8).
   * C-B → the `millis` source / Timer0 overflow cadence (same files) with the same gate.
3. **P-3 — device-visible switch** (project rule): the fix must show on tg5040, so ship it with
   the §2 device run recorded to `doc/device-logs/` per `doc/device_runs.md` (the same key
   schedule must reach round 2 and the panel must keep changing).
4. **Acceptance bar (never weaken it):** `make -j8` warning-free → `tests/run-tests.sh` (the only
   expected failures remain the three `PC=0x3FFE` halts of §F1) → the §2 host repro must show a
   `--fbhash` that keeps changing after frame 671 → the golden twin stays the behaviour reference.

**Explicitly not proposed:** patching the corpus library (`Gamebuino.cpp:160`) — it is a read-only
reference (§4, `doc/source_comparison.md`); and "fixing" braverats — see §9.

## §9. braverats-side notes (for the record, not to patch)

* The game's animation convergence is fragile: `UI::updatePosition` (`ui.cpp:621-628`) does
  `byte delta = (destination - current) / 3` with byte wraparound and a nudge gated on
  `gb.frameCount % 3 == 0`; `drawDealing` only advances `_cardAnimationCount` when
  `posX == destX && posY == destY` (`ui.cpp:176`) and only leaves `MODE_ANIMATE` when
  `_cardAnimationCount == _dealingCount` (`ui.cpp:186`). If the tick cadence changes, the
  animation can stall in `MODE_ANIMATE`, and in that mode `process_command()` is never called
  (`braverats.ino:22`).
* `Display::frameCount` (the counter at `0x3E8`) is the library's own counter
  (`Display.cpp:183`) and is *not* the same object as `Gamebuino::frameCount`; `gb.frameCount`
  (used by `ui.cpp:167,627`) is the tick counter incremented at `Gamebuino.cpp:171`. Locate both
  in §7 — conflating them is how "the tick counter froze" readings get misattributed.

## §10. Corpus tree note (from the user, 2026-11-25)

`~/Arduino/libraries/Gamebuino` is now a **git repo**: one commit `7a22249142504eca27b439a3e64c9e72ea1a8a48`
("Initial commit", 2026-11-24), branch `main`, **no remote**. It is the Rodot/Gamebuino 2015 tree
(`599123a`) we already fingerprinted; it stays **read-only, never copied** (plan §4). Use
`git -C ~/Arduino/libraries/Gamebuino log --stat` as the integrity check for the corpus library.
