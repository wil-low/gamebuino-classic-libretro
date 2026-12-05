# Device-run protocol (TrimUI / tg5040) — parked 2026-11-23

> **Status: PARKED by the owner (2026-11-23).** At the measured device speed — moumou at
> 6.00 / 5.81 / 5.68 M AVR cycles/s = **37 / 36 / 35 %** of the 16 MHz the ATmega328P runs at
> (`doc/device-logs/GBUC-2026-11-23-moumou.txt`, perf lines at frames 120/180/240) — 60 s of wall
> time is only ~22 s of gameplay, and **moumou cannot be finished inside that window**, which is
> what the §9 M2 "play to a score, exit, reboot, score survives" leg needs. So the runs below are
> not scheduled: work continues on the host, and the §9 M2 device leg + the per-title device
> numbers stay open. They come back with the plan.md §6.10 speed menu (risk **R1** —
> `gbuc_cpu_speed` 10/25/50/75/100 % + `gbuc_turbo` on L2, plan2-port §7), whose own bar is a
> measured device percentage per setting.
>
> **Superseded reason, recorded 2026-11-29 (owner: "we have step batch = 16 in code, now it keeps up with real
> hardware").** Those 37/36/35 % numbers are the **pre-batch (`n = 1`) machine**. The shipped machine steps the CPU
> in batches of 16 (plan.md §12 **OD-18**), and the device leg of that measurement crossed §10.2's 16 M gate:
> **17.00-18.30 M AVR cycles/s = 106-114 % of real time** at `n = 64` (moumou, 30 `perf:` samples,
> `doc/device-logs/GBUC-2026-11-27-moumou-batch64.txt.xz`), ~103 % interpolated at the shipped `16`. So the
> *reason* this protocol was parked — "60 s of wall is 22 s of gameplay" — no longer measures true, and the speed
> menu of R1 is not the remedy the batch needed. **The parked status itself stays the owner's to lift**; what the
> next run owes is the open leg of §12 **OD-18** (the device `8`/`16`/`32` A/B, min `cycles/s` per 30 `perf:`
> samples, moumou + 101STARS) and the per-title numbers this file keeps asking for.
>
> Evidence the protocol is built on, from the run above: `stalls=0 halted=0` on all 8 perf lines,
> panel moving (lit 319 → 272 → 483 → 611 → 603, data bytes 10 584 → 41 328, 98 page frames sent,
> 0 ignored, 0 with CE high), first key press locatable at frame 36 (C), the §6.6 file live on
> device (`loaded 1024 B … fnv1a 0xEEC126D2` at load, `saved 1024 B … fnv1a 0x3B2BA0A3, 1 write`
> at unload, path `/mnt/SDCARD/Saves/GBUC/MOUMOU.eeprom`), the guest's Serial text arriving
> (`LEDS_applyRules called before PWR_init/InitSettings`), and `no frontend perf interface: the
> speed line uses libc clock()` (the perf denominator is CPU time — true only while nothing sleeps).

Yes — the log format is exactly the artifact I need, and the biggest gaps are the ones a longer run with deliberate presses closes. Here's the protocol, in priority order:

## Must-have run: moumou, persistence + M2 (this is §9 M2, the open device leg)
1. Core options → **logging = on before you start** (last time it went on at line 351, so frames 1-35 had no census lines and the first press was only locatable by luck).
2. Play until you **set a score** (die), then exit with **Menu** (that fires the `retro_unload_game` flush).
3. **Reboot the device**, re-enter moumou, and get to the score screen.
4. Keep the log; also copy `/mnt/SDCARD/Saves/GBUC/MOUMOU.SAV` off the SD (the §6.6 name is `.SAV` since
   2026-11-29; a `MOUMOU.eeprom` from an older pak is a different file and is not read).

That buys: the load/save hash chain (`loaded … fnv1a 0x…` / `saved … fnv1a 0x…`) plus the score on screen = the M2 verdict; the `.SAV` file lets me load **the device's array on the host** and compare the two engines from a byte-identical EEPROM state.

## High-value run: key presses I can reproduce frame-exactly
One key at a time, slow and separated: **press, hold ~1 s, release, wait ~2 s** — order `START, A, B, C, UP, DOWN, LEFT, RIGHT`, ~20 s total. With logging on, the log interleaves `gbuc: frame N: …` census lines with `gbuc: keys: …` lines, so every press lands in a known frame and I can replay the exact sequence on the host (`tests/probe_restart tests/games/<title>.hex <frames> <frame>=<bits>`) and diff **per frame**: `lit`, `data bytes`, `frames sent`, `x`, `y`. Last time only one press (C at frame 36) was locatable.

## High-value run: blocks.hex, ~60 s
blocks is the title that halts on host at `PC=0x3FFE` with `stalls=503`. On device I need to know if the panel keeps moving and `stalls=` stays 0 (the perf line prints both). If it plays, the flaw is a **state divergence in our engine**, and the perf line's `PC=0x…` tells me which region to disassemble. That is F1/F2's missing half.

## High-value run: braverats on the title screen, the audio census (flaws §F11, 2026-11-26)

The report is: braverats on tg5040 emits **repeating short buzzes, faster than 1 per second**, while the
same title in Simbuino4Web is silent. Host measurement says the title is NOT silent on the machine (the
guest drives OC2B in a ~260 Hz square wave at full amplitude from the library's startup jingle) and that
our DC-block adds long ramps on top of it. Two candidate causes, and this run separates them.

1. Install the `.pakz` built **after** the unit-5 commit, start braverats, **touch nothing**, leave it on
   the title for 60 s. Logging **off** is enough: the audio census is on the INFO `perf:` line
   (`audio w=… chg=… ac=… tone=…Hz rms=… peak=… gaps=min/mean/max`), and the WARN for
   `chg > 17` is INFO-level too.
2. Note the buzz rate by eye/ear against the log: if the buzzes align with the frames whose line shows
   `chg` 700+ and `rms` 8 000, the model's ramps are the sound. If the buzzes are steady at ~2-3/s while
   `chg` is small, the audio buffer is starving.
3. Read the `perf:` `M AVR cycles/s` on the same lines: at 35-37 % the core emits ~21 frames/s × 735
   samples = ~15.4 k samples/s against the 44 100/s the device consumes — two thirds of the stream
   missing at ~39 gaps/s, which is itself "buzzes faster than 1 per second".
4. Press **B** on the title (the library's volume toggle) and press nothing else: the buzz should change
   with the guest's amplitude (252 → 224 → …), which is the guest's tone moving, not our ramps.

Send the raw `.txt` (I compress). What this buys: the first device-side audio numbers for any title, the
host/device agreement on `chg`/`ac`/`tone`, and the split between "our filter" (D27) and "the device is
3× too slow" (R1's speed menu).

### Run landed: 2026-11-24, `doc/device-logs/GBUC-2026-11-24-braverats-buzz.txt.xz` (406 frames, logging on, no press until the exit)

The run above, and it splits the two candidates. Measured off the log (flaws **§F11 items 4-5**): the guest stops
writing OCR2B at frame 38 (w = 468 at f=37, 469 at f~78, 0 for the last 368 frames) while our stream keeps
decaying (rms 1841 → 443, `chg` 47 → 1, `ac` ≈ 0..17); the device runs at 5.95-6.05 M cycles/s = 37-38 % for the
whole log, and the transition WARN fired at frame 60. Pitch measured from the dumped samples (host, both DCBLOCK
sides): 130 / 259 / 525 Hz, i.e. the library's startup jingle, present on both sides, ending at frame 38. Owner's
ears on the same build: "sounds resembling actual game tunes in the correct moments, but the repeating buzz is
always present" — the content is right, the buzz is independent of content.

**Next leg (the D27 A/B, one build, no rebuild between the sides):** start braverats, listen to the title, then
under **Emulator → Options** set `gbuc_audio_dcblock = disabled`, and compare. Predicted by the host measurement:
the notes stay at the same pitch, and the buzz should be gone in every moment the game is silent (our frames 38+
are bit-exact constant there, and a piezo plus the device's AC-coupled output play a constant as nothing). In the
log, check the `audio:` line for `dcblock=0` and `chg=0` in the silent frames.

> **Superseded 2026-11-30 (§12 OD-14):** `gbuc_audio_dcblock` is no longer in the menu, so this leg is a
> **pair of builds**, not one: `rm -rf build/obj && make -j8 EXTRA_CFLAGS=-DGBUC_AUDIO_DCBLOCK=0` for the raw side,
> `./build-tg5040.sh && ./make-pakz.sh` to ship it, and the `audio:` line keeps printing `dcblock=` (the machine's
> side) on both. The ladder rows below that say "done" are the menu-era measurements and stand as recorded.

### Run landed: the D27 A/B is a NULL (owner, 2026-11-26)

`gbuc_audio_dcblock` flipped on the device, same title, same build: **the buzz is there on both sides**. So the
shape axis (the running-mean DC-block, D27) is not the buzz. D27 stays open as a fidelity question (host: `= 0` is
the golden engine's own output and is bit-exact silent in the flat frames); it is settled as an explanation of the
buzz. What is left is the delivery axis, and the ladder below walks it by exclusion — one switch at a time, one
number recorded each time.

### Exclusion ladder: turn one thing off at a time (all switches are menu switches; no rebuild between steps)

*(Rows 1's switch is off the menu since 2026-11-30, §12 **OD-14**: the DC-block side is the build knob
`GBUC_AUDIO_DCBLOCK`. Rows 2-4 are menu switches and remain device-visible.)*

Record on every step, in the same place in the game (braverats title screen, no presses): **how many buzzes per 10 s**
(count by ear), the `perf:` `M AVR cycles/s`, and the log file. fps = `cycles/s ÷ 266 666`, so 6.00 M = **22.5 fps**.

| # | Switch (Emulator → Options) | What it turns off | If the cause is the DELIVERY axis | If the cause is our SAMPLES |
|---|---|---|---|---|
| 1 | `gbuc_audio_dcblock = disabled` — **done, NULL** | our running-mean DC-block | buzz unchanged ✓ (measured) | buzz changes ✗ (measured) |
| 2 | `gbuc_audio_volume = 0` — **done, NULL** | every sample the core emits is `0` (`lvl*0/100`; the census still counts `samples`) | buzz unchanged ✓ (measured) | buzz gone ✗ (measured; the game sounds DO change) |
| 3 | `gbuc_audio_enabled = disabled` — **done, NULL** | the other path to all-zero samples (`out[k]=0`, the `muted=` counter climbs) | buzz unchanged ✓ (measured) | buzz gone ✗ (measured; the game sounds DO change) |
| 4 | `gbuc_logging = disabled` — **done, INCONCLUSIVE** | ~2 census lines/frame (double-written) — real CPU time, so fps RISES | buzz rate unchanged ✓ (measured — and the fps did NOT move much, so this step did not sweep its variable: the logging cost is not what sets the frame rate) | — |
| 5 | change title: braverats → `blocks.hex` → `sndfx.ino.hex` | the content entirely | buzz rate tracks each title's `cycles/s` | buzz tracks each title's melody |
| 6 | a native game (Sokoban/2048, not libretro) | our core entirely | silence = the hardware path is quiet | — |
| 7 | other cores + native simulators (owner: PICO-8) — **done** | our core, keeping the frontend+audio path | it buzzes too → frontend/device-wide ✗ | it does not → **ours** ✓ (measured: "other libretro simulators and native PICO-8 are perfectly fine") |

Reading it: steps 2+3 are the fork. If the buzz survives **all-zero samples**, no knob inside `src/audio.c` can be
its cause and the ladder ends at R1 (the core is ~3x too slow, the audio FIFO starves; the fix is CPU speed, and the
temporary mitigation is R1's `gbuc_cpu_speed` menu). If the buzz dies at step 2, it is our stream, and the ladder
continues inside the model (`GBUC_AUDIO_GOLDEN`, `GBUC_AUDIO_RC`, the mapping).

**Re-running this ladder today (2026-11-30):** steps 1-3 are no longer menu entries — plan.md §12 **OD-14**
took `gbuc_audio_dcblock` out and **OD-15** took `gbuc_audio_enabled` / `gbuc_audio_volume` out, with their
defaults in the code (`GBUC_AUDIO_DCBLOCK=1`, `GBUC_AUDIO_ENABLED=1`, `GBUC_AUDIO_VOLUME=100`, `src/audio.h`).
The same three switches are `-DGBUC_AUDIO_DCBLOCK=0`, `-DGBUC_AUDIO_ENABLED=0`, `-DGBUC_AUDIO_VOLUME=0`
on a wiped object tree (AGENTS.md knob rule), and the host twin of 2+3 is `tests/smoke <rom> 600 --vol=0` /
`--audio=0`. The ladder's **measurements** are unchanged — this is a note about where the switches live now.

Step 4 was meant to sweep the frame rate, and it did not: logging off left the buzz rate where it was, and it
barely moved `cycles/s`, so the step is recorded as inconclusive, not as a falsification.

### Cause found (2026-11-26, plan2-port §4 P3 unit 6, flaws §F11 items 9-10)

`retro_audio_sample_batch_t` counts **stereo** frames (2 × `int16_t`, left then right). The core passed its mono
735-sample array with `num_frames = 735`, so every frontend read **367 stereo frames** = half the frame's audio:
the ring underruns twice per frame at any frame rate (the buzz, which is why no audio knob moved it), and a tune
is split odd/even across two channels (an octave low). Fixed in the glue (`L = R =` the sample, 735 stereo
frames); the host census + gate are in `tests/hostview`/`run-tests.sh` stage 2b, and the residual deficit at
22 fps is measured there too: `--dwell 41` reproduces the tg5040 rate (22.1 fps wall), **37 %** of the audio the
frontend consumes, **95 %** with `gbuc_audio_pace = on`. *(The pacing option and its code are removed
2026-11-30, §12 **OD-14** — the owner's device verdict was that the exact frame stream sounds better, so
**37 %** is the shipped delivery and the batch census is `min 735 max 735` on every side.)*

**Device leg on the new `out/nextui.gbuc.tg5040.pakz` (one build, three observations, braverats title, no presses):**

1. **Is the buzz gone?** If it is, F11 closes. If it is quieter but present, count buzzes/10 s and copy the
   `perf:` line's new `av=… dt=…ms` columns — that is the 22 fps residual (R1's speed axis).
2. **Is the startup jingle an octave higher than before?** (The host stream is unchanged; only the framing was
   wrong, so the tune should now play at its measured 130/259/525 Hz.)
3. **`Emulator → Options → Audio pacing` off → on:** the game sounds should get smoother/slower (tempo stretched,
   pitch kept); record `cycles/s` and the buzz count for both sides.

**Run 2026-11-26 (owner, this build): 1 = the buzz is GONE; 3 = `pacing = off` sounds MORE accurate than `on`.**
So the framing was the whole buzz (flaws §F11 items 9-11, decision D28), the shipped default stays `off`, and
`on` remains only as a mitigation for a title whose frame rate makes the gaps audible. Observation 2 (is the
startup jingle an octave higher than on the old build?) is the one still to report: it is the direct check of the
channel-split claim, and the host stream that produced it is `tests/probe_audio --wav=…` at 130/259/525 Hz.

## Nice-to-have: braverats / sndfx, ~30 s each
Pure perf: one number per title (we have a real number for moumou now — 6.00/5.81/5.68 M AVR cycles/s = 37/36/35 % at frames 120/180/240 — and braverats from 2026-11-21; blocks/sndfx have never been measured on device). R1's speed menu needs a per-title baseline.

Two notes: keep the raw `.txt` (I compress it), and say which `.pakz` you installed — `out/nextui.gbuc.tg5040.pakz` from `make-pakz.sh` **after** the P2 unit-2 commit, so the log is attributable to a build.

| Run | Raw log | xz -9 |
|---|---|---|
| 249 frames (last moumou run, logging **on**) | 82 758 B = **332 B/frame** | **7 040 B** (11.7×) |
| 30 s play ≈ 660 frames, logging on | ≈ 220 KB | ≈ 19 KB |
| 60 s play ≈ 1320 frames, logging on | ≈ 440 KB | ≈ 37 KB |
| 60 s play, logging **off** (perf line only, every 60 frames) | ≈ 10 KB | ≈ 2 KB |

So even the longest run I asked for is a ~40 KB artifact. I compress with `xz -9` before committing (the 2026-11-21 logs are `.xz` for exactly this reason); the current `GBUC-2026-11-23-moumou.txt` is the only uncompressed one and I'll fold it.

Where the bytes go (measured from your log): `gbuc:` stderr writes 63 014 B, `[INFO]` frontend writes 14 251 B, minarch chatter the rest. The per-frame cost is dominated by the two census lines + the `keys:` line — and they are written **twice** (our `stderr` copy *and* the frontend log callback: 498 `gbuc: frame` occurrences = 2 per frame).

Two cheap code changes if you plan long runs (both are measured knobs, I'd do them as a small unit — say the word):
1. **Stop the double write** when `GET_LOG_INTERFACE` gives us a callback: one writer, log halves (≈ −50 %), zero fidelity loss.
2. **`GBUC_LOG_CENSUS_EVERY = N`** (default 1 = today): print the per-frame panel/cycle census every N-th frame. With N = 10, a 60 s run costs ~45 KB raw / ~4 KB xz, and a 1 s key press still lands in a known 10-frame window — enough for frame-window replay on the host.

Practical rules for the recording itself:
- Decide logging **before** starting (last run it went on at line 351, so frames 1-35 had no census and the first press was located by luck).
- For pure-perf runs (braverats/sndfx/blocks): logging **off** — the `perf:` line carries cycles/s, PC, stalls, `lit`, sent bytes on its own.
- Name it `GBUC-<date>-<title>-<what>.txt` and I'll compress + index it in `doc/simulation-flaws.md` / plan.md §13.
## High-value run: the step-batch A/B, recording `cycles/s` (plan.md §12 OD-9 (b), 2026-11-27)

The core now has a 7th core option, **`gbuc_step_batch`** (values `1 / 8 / 32 / 64`, menu default `1` =
the per-instruction gate, i.e. the shipped model). It is the batch the owner's ruling of 2026-11-28 asked for,
and it is the lever tried **before** `gbuc_cpu_speed`/`gbuc_turbo`, which sacrifice the clock. The host measured
44 → 151 M AVR cycles/s on blocks (120 frames) and **18 399 155 → 573 089** interrupt services in the same run;
the device is at 35-37 % of real time (`6.00/5.81/5.68` M cycles/s), so this is the number the run has to move.

Protocol, one title, two runs, nothing else changed:
1. **logging = off** (the `perf:` line alone is the instrument: one line per 60 frames, ~10 KB per 60 s).
2. Emulator → Options → **Step batch = 1**. Play **blocks.hex ~60 s**, then exit. Keep the log.
3. Same title, same play, **Step batch = 64**. Keep the log.
4. Repeat 2-3 with **101STARS** — that is the title where the host already sees the timing cost at n = 8
   (43 of 120 frames' picture differs, mean RMS 3743 → 3069 at n = 64), so it is the title on which a visible
   A/V change is expected, not a surprise.

What the log must show, per line: `perf: <M> AVR cycles/s = <%%> of 16 MHz | ... batch=<n> ...`. The pair of
numbers per title is the whole result (`batch=` is printed on the perf line since 2026-11-27).

Interpretation, fixed in advance: cycles/s rises and `batch=64` is what the option is for; the frame contract
does not change (the batch is capped inside the slice, overshoot ≤ 3 cycles at every n —
`tests/cpu_test` stage 11), and an interrupt is taken up to n-1 instructions late, which is what 101STARS'
divergence measures. If the panel or audio visibly changes on a title the host says is panel-identical at that
n, that is a **new finding** and the log is the evidence.

### Run landed: 2026-11-27, moumou, `gbuc_step_batch = 64` — `doc/device-logs/GBUC-2026-11-27-moumou-batch64.txt.xz`

**The OD-9 (b) device leg: the batch triples the device's emulation rate and puts it over plan.md §10.2's
16 M gate for the first time.** 1800 frames, 30 `perf:` samples (frames 60…1800), logging on from the
option change at log line 352 (`options: … contrast=0 rng=1 logging=1 batch=64`, i.e. the menu change
*while running* — the `retro_run` option-change branch is what applied it).

| number | this run | the pre-batch device baseline (this file's §"High-value run: the step-batch A/B") |
|---|---|---|
| `M AVR cycles/s` | **17.00 … 18.30, median 17.47** | 6.00 / 5.81 / 5.68 |
| `% of 16 MHz` | **106 … 114, median 109** | 37 / 36 / 35 % |
| `dt` per frame | median **15.31 ms** (max 15.95) = 65.3 fps | frame periods ran 22 fps wall |
| `halted=`, `stalls=` | **0 and 0 in all 30 samples** | 0 / 0 |

Supporting rows from the same log: `core options registered: SET_CORE_OPTIONS_V2 (version 2), **7 options**`
(the 7-option menu on hardware, first sighting); `eeprom: loaded 1024 B from /mnt/SDCARD/Saves/GBUC/MOUMOU.eeprom
(fnv1a 0x4E1644B3)`; presses recorded `D=40` ×18 frames and `D=10` ×17 (LEFT, UP); panel `lit` 259…988,
`sent` grows 10 584 → 20 160 → …; audio `rms` 508…7565. No `HALT`, no illegal-opcode line, no stall row.

What this **closes**: the "then a device A/B run recording `cycles/s`" leg of plan.md §12 OD-9 (b)'s bar,
and plan2-port §2 **D30**'s open item. What it does **not** decide: the shipped default. `n = 64` is not
gate-clean on host (`tests/board_test` stage 21's page-vs-erased census: the panel stream moves on 5 of 5
titles where the census pins 4 of 5 identical), and the per-frame host cost is measured (101STARS diverges
on 43 of 120 frames already at `n = 8`). Moving the default is the owner's call and it moves a gate.

The clean form of the next leg (cheap, same title, one session): `batch=1` for ~60 s, then `batch=64` for
~60 s, **logging off**, so both sides of the A/B come from one build and one title in one log — this log's
`batch=1` side is only the pre-change frames, and its comparison is against the recorded baseline above.
For the A/V cost the host points at **101STARS** (the title whose panel diverges at `n = 8`), not moumou.

## Run protocol 2026-11-28: the early-enable rule (§12 OD-16 / **OD-16a**) — braverats' '?' on device

**Why this run.** F18's open item 1: the device showed the '?' at the **1st** game, the host shows it only
with the rule **off** (119 visits to the marker, first at frame 1441). §12 OD-16a made the rule
batch-safe, so one session can answer both the rule (builds) and the batch (menu).

**The tell is on screen — no instrumentation needed.** On the '?' path `UI::drawGameOver` prints
`game_lcg_seed` (one number, top-left) **instead of** the two victory counts, and the round cards show
`?`. Normal path = the two victory numbers with the `+`/`++`/`!` marks. Photograph the game-over screen.

**Two builds** (the rule is a **build knob**, not a menu entry — OD-14 keeps the menu at 7):

```
# A = shipped (rule ON)
./build-tg5040.sh && ./make-pakz.sh                       # keep a copy: gbuc-ruleON.pakz
# B = measuring stick
# The cross tree is build/cross/tg5040/obj, NOT build/obj: the knob side must wipe it, and the
# knob-free side must wipe it too, or the second build reuses the first side's objects.
# build-tg5040.sh now wipes it itself (knob set, or GBUC_WIPE=1). Measured 2026-11-28: with the
# old recipe both .pakz held the SAME .so (md5 412f51a566a027480836489aa603be6e).
GBUC_EXTRA_CFLAGS=-DGBUC_IRQ_EARLY_ENABLE=0 ./build-tg5040.sh && ./make-pakz.sh
cp out/nextui.gbuc.tg5040.pakz out/gbuc-ruleOFF.pakz
GBUC_WIPE=1 ./build-tg5040.sh && ./make-pakz.sh            # the shipped side, wiped and rebuilt
cp out/nextui.gbuc.tg5040.pakz out/gbuc-ruleON.pakz
```
The log does **not** print the rule's value, so identify the side by the installed file and note its
`md5sum` in the run notes. **Both sides are built and audit-passed already (2026-11-28, HEAD `eb45853`):**
**Measured 2026-11-28, the first pair was inert:** both `.pakz` contained the *same*
`gbuc_libretro.so` (md5 `412f51a566a027480836489aa603be6e`), because `rm -rf build/obj` wipes the host
tree and the cross build writes `build/cross/tg5040/obj` — so the device A/B the owner ran compared one
machine against itself, which is exactly why "ruleOFF behaves equal to ruleON".
**The rebuilt pair (inner `.so` md5 / `.text` size):** `out/gbuc-ruleON.pakz` =
`81346fa8531e0388499c360914fd7222` (`.so` `412f51a566a0`, `.text` 0xe204) and `out/gbuc-ruleOFF.pakz` =
`dcf737aa84193054b2fc7498217ea394` (`.so` `3f213b271528`, `.text` 0xe1c4 — 64 bytes smaller, the
`GBUC_IRQ_EARLY_ENABLE` block). Verify with: `unzip -o -d /tmp/x out/gbuc-ruleON.pakz && md5sum
/tmp/x/Emus/tg5040/GBUC.pak/gbuc_libretro.so`.

**The repro (the owner's pattern, and it is frame-exact on host).** Start braverats, press **A once ~1 s
after start**, then touch nothing: L2 vs L1 bots play. Logging **on** (the `frame N:` census is what lets
me map device frames onto host frames).

**Time budget — budget wall time, not frames.** At the measured 35-37 % (6.0 M AVR cycles/s =
266 666 cycles/frame → **22.5 frames/s**), the host's onset frame 1441 is ~64 s of gameplay ≈ **175 s of
wall**; a game-1 onset arrives in ~40-60 s. Plan **4 min wall per side**, and keep the log for the whole
run (the log-size note: a 60 s wall run is ~22 s of gameplay).

**Record.** (1) the raw `.txt` (I compress; name `GBUC-<date>-braverats-ruleON.txt` / `-ruleOFF.txt`);
(2) which **game number** first showed the '?', per side; (3) the frame number of each game-over screen
(grep the `frame N:` line nearest the screen — the `lit`/`x`/`y` change is the marker); (4) the `perf:`
lines (they carry `M AVR cycles/s`, `halted=`, `stalls=`).

**Expectations.** A: victory counts, no '?', for 4+ games. B: '?' cards + the seed number, and the host
says the 4th game at press frame 60 — the device's game-1 onset is the gap this run closes.

**Same session, the batch leg** (A installed, `Emulator → Options → gbuc_step_batch`): 60 s at `1`, then
60 s at `64`, **logging off** (the census is the CPU cost), then logging back on. Record `cycles/s`,
`halted=`, `stalls=`, panel `lit`, and whether the '?' appears. Host prediction with OD-16a: **no gap
entry at any batch** (`tests/cpu_test` stage 16: 0 of 240 at every n), `cycles/s` rises (OD-9 (b)), the
panel/A/V stream visibly moves at `n = 64` (the §10.1 rows break at n ≥ 8) — A/V difference yes, '?' no.

**Cheap extra leg (any title, ~20 s, logging on).** Keys one at a time — **press, hold ~1 s, release,
wait ~2 s**, in order `START, A, B, C, UP, DOWN, LEFT, RIGHT`. `keys: B=%02X C=%02X D=%02X -> PINB=…
PINC=… PIND=…` interleaves with `frame N:`, so every press lands on a known frame, and the host replay is
`tests/probe_restart tests/games/<hex> <frames> <frame>=<bits>` (pad masks B=0 A=8 UP=4 DOWN=5 LEFT=6
RIGHT=7 X=9; tg5040 pads are GPIO bits 2,3,4,5,6,7,9,10,11,13 — UP = bit 4, START = bit 13, which has no
joypad bit). This is the leg that makes device and host comparable **per frame**, which is the only
comparison the rules accept.

### Runs landed 2026-11-28: braverats, same build, `batch = 1` and `batch = 64`

`doc/device-logs/GBUC-2026-11-28-braverats-batch1.txt.xz` (1166 frames, **3 games played, deterministic,
no '?'**) and `doc/device-logs/GBUC-2026-11-28-braverats-batch64.txt.xz` (3590 frames). Both print
`5 options`, which was HEAD's `set_opt(` count in `src/options.c` at that build (gray, contrast, rng, logging, step_batch —
audio and volume are code defaults), and both print `loader=shim`, so both are the **ruleON** side of the
protocol above. *(Menu-count history: 7 → 5 on 2026-11-30 (plan.md §12 **OD-15**), → **3** now
(**OD-17**: gray blend and RNG seed left, so the device's Emulator → Options shows contrast / logging /
step batch). The logs above carry the count of the build that made them; `tests/run-tests.sh` stage 2b's
constant follows the code, not this note.)*

Per core frame, batch 1 → batch 64: panel data **164.25 → 8.57 B**, charged cycles per LCD byte
**1620 → 31 090**, `lit` changes 82 → 1, cursor changes 32 → 0, `M AVR cycles/s` 5.52 (35 %, dt 48.18 ms,
CPU-limited) → 18.79 (117 %, dt 14.18 ms = 71 fps, frontend unthrottled). Analysis and the withdrawn
pad/keys evidence: **F19 + addendum** in `doc/simulation-flaws.md`. The ruleOFF side is **not run** yet.

### Run protocol 2026-11-28: the ISR cadence column (`isr=` on the perf line) — F19's rule × step_batch split

Build: `out/gbuc-isrprobe.pakz` = `2fd4a2974753612d3b4fdc2016155543`, inner `.so`
`6ff4535eb09cf22d6006823bf5269239` (§8 audit PASS). Verify the inner `.so` md5 after unpacking, never the
`.pakz` md5 (the 2026-11-28 rule A/B lesson, F19 addendum 4).

Repro: braverats, logging on, 60 s at `batch = 1`, then `batch = 64` in the same session (no restart — the
in-session switch is proven clean, F19 addendum 2).

Read: `isr=` (vectors taken since reset) and `sent=` (panel data bytes) on every perf line, i.e. every 60
frames; the host baseline is **968 vectors per core frame** and **164.22 panel bytes per frame** on braverats
(identical for rule ON and OFF at n = 1…64). Divide each column's delta by the frame delta and compare the two
ratios: if they fall together (≈17×) the app's interrupts are starved; if `isr/frame` stays ≈968 while
`sent/frame` falls, the ISR cadence is intact.

**OD-16b run (2026-11-28):** `out/gbuc-od16b.pakz` = `aace00fce94b2e20517206217f6e702f`, inner `.so`
`efc1979b4a559967f2e6d3cb9c4626e8` (§8 audit PASS, carries the `isr=` column). Repro as in the protocol
above: braverats, logging on, 60 s at `batch = 1`, then `batch = 64` in the same session. Accept:
`isr/frame` ≈ 968, `sent/frame` ≈ 164 at batch 64, and no '?' on braverats.

## Next high-value run 2026-11-28: witnessing the shipped step batch — `16`, with `8` / `32` as the sides (plan.md §12 OD-9 (b) + **OD-18**)

Host side is done and is in plan.md §12 OD-9 (b) + §13 2026-11-28: the speed curve is measured 1…256
(new `tests/probe_batchspeed`, board path), it saturates (8 = ×2.72, 16 = ×1.18 more, 32 = ×1.07, 64 = ×1.05,
128/256 ≈ nothing), and the fidelity cost (per-frame audio RMS, panel FNV) starts at 16-32, not at 64. The
device prediction from the two measured moumou anchors (37 % at n = 1, 109 % at n = 64) is
**8 ≈ 92 %, 16 ≈ 103 %, 32 ≈ 106 %, 64 = 109 % of real time**, so the decision is which of 16/32 to ship —
and the answer is the **smallest value whose worst-case sample clears plan.md §10.2's 16 M cycles/s**, because
above real time tg5040 does not throttle: at 109 % the games run ~9 % fast, which is a cost of the same family
as the 37 % deficit.

Repro — **the ladder is a build ladder now**: `gbuc_step_batch` left the menu on the owner's ruling of
2026-11-28 (plan.md §12 **OD-18**), the machine boots at `GBUC_STEP_BATCH = 16` (`src/ctx.h`) and the only knob
is `-DGBUC_STEP_BATCH=<n>`. One pakz side per value (`GBUC_EXTRA_CFLAGS=-DGBUC_STEP_BATCH=<n> ./build-tg5040.sh`;
it wipes the cross object tree when the knob is set — verify the inner `.so` md5 per the AGENTS.md rule, never the
`.pakz` md5 alone), one 60 s play each, logging on:
1. **16** (the shipped machine — this is the run that witnesses the default), play **moumou** 60 s.
2. **8** side, 60 s. 3. **32** side, 60 s. 4. **1** side (the pre-OD-18 reference, 37 %) if F19/101STARS needs it.
5. Same sides on **101STARS** (the title whose panel diverges at 8/32/64 in the host A/B, 43 of 120 frames).

Read per line: `perf: <M> AVR cycles/s = < %> of 16 MHz | ... batch=<n> ...` — the `batch=` field names the side,
so a mis-wiped object tree shows up as two sides printing the same `batch=`. Report per (title, n):
**min** and median of the 30 `perf:` samples (the gate is a floor; the measured n = 64 spread is 17.00-18.30),
plus `isr/frame`, `sent/frame`, `rms` and any `stalls`/`halted`. Accept: min ≥ 16 M at the shipped `n = 16`;
a median > 18 M (≈ 113 %) counts as **too fast** and is reported as such, not as a win.

## Run protocol 2026-12-05: the read-only card (plan2-port §4 P4b) — **LANDED, owner-reported, no log attached**

Three steps, one pakz, one session each: (1) the 3-row menu with `SD Card (Read-Only)` preselected
On; (2) `SDTEST.HEX` (the SdFat v1 app, `~/prj/nextui/sd_read_test`, shipped under the 8+3 name) with
logging on and `Saves/GBUC/SDCARD.IMG` in place → the app's SD **OK** line + the text from `HELLO.TXT`;
(3) the row flipped Off in the same session, game restarted → the app's **FAIL** line.
Owner: **"all work"**. Recorded in `doc/sdcard.md` §5a. Not closed by it: the raw log (so no device
`perf:`/`cs_sessions=` number exists for these legs) and **device leg 2** — moumou + braverats 30-60 s
with the card in the slot, logging off, expecting `sd cs=… active=no`, `stalls=0 halted=0` and
≥ 16 M cycles/s at `batch=16`: the leg that puts the card's presence into the shipped-title numbers.
Everything above this line stays parked as it was (M2's length, the press-by-press run, the
`8/16/32` ladder, F19's 101STARS A/V).
