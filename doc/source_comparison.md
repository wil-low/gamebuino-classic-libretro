# Gamebuino sources on this host — folder comparison + keep-as-is decision (2026-11-22)

`plan.md` cites "both Gamebuino libraries"; the host actually holds **three** library trees plus
the board package, and a large scatter of Gamebuino app `.hex` of unknown build origin. This file
is the measured comparison: which tree is which, what really differs, which files exist nowhere
else, which library family each corpus binary came from, and **the decision (§8) to leave every
tree where it is.** Every row below is a command output, not a recollection.

Scope: `/home/willow/Arduino/libraries/Gamebuino`, `/home/willow/Arduino/Gamebuino-Classic`,
`/home/willow/Arduino/Gamebuino-master`, `/home/willow/Arduino/hardware/gamebuino`,
`/home/willow/Arduino/hex`, `/home/willow/Arduino/gb`,
`/home/willow/Arduino/Simbuino4Web-patched/hex`. Reference trees are **read-only**
(plan.md §4 — facts only, no code copied) and, per §8, **not to be pruned**.

---

## 1. The three trees, identified

| id | path | identity (measured) |
|---|---|---|
| **A** | `/home/willow/Arduino/libraries/Gamebuino/` | Flat layout (`Display.cpp` at top level, no `library.properties`). = `Rodot/Gamebuino` **commit `599123a` (2015-07-29)** = the **0.5.1 generation, pre-split**, with 2 local `settings.c` flag edits. **This is what `arduino-cli --libraries "$HOME/Arduino/libraries"` compiles the corpus with** (progress.txt, `braverats` + rebuilt `a2k`). **2026-11-25: this tree is now a local git snapshot** — one commit `7a22249142504eca27b439a3e64c9e72ea1a8a48` ("Initial commit", 2026-11-24), branch `main`, **no remote**; use `git -C ~/Arduino/libraries/Gamebuino log --stat` as the integrity check (it is still read-only, plan §4). |
| **B** | `/home/willow/Arduino/Gamebuino-Classic/` | `utility/` layout. git clone of `https://github.com/Gamebuino/Gamebuino-Classic.git`, HEAD `ab82e57` (2018-03-03), tags `0.1 0.2 0.4 0.5.0 0.5.1 0.5.2 v0.1 v0.2 v0.3`; `library.properties` = **version 0.5.2**. LGPL-3.0 (`lgpl-3.0.txt`). 15 M. |
| **C** | `/home/willow/Arduino/Gamebuino-master/` | git clone of `https://github.com/Rodot/Gamebuino.git`, HEAD `599123a` (2015-07-29) = **A's upstream**. Adds `hardware/` (Arduino board package + bootloader) and `hex/` (`LOADER.HEX`, `SETTINGS.HEX`) and the 2015 SD libraries. tags `0.1 0.2 v0.1 v0.2 v0.3`. 29 M. |

Provenance commands:

```sh
git -C ~/Arduino/Gamebuino-Classic remote -v; git -C ~/Arduino/Gamebuino-Classic log -1 --format='%H %ad %s'; git -C ~/Arduino/Gamebuino-Classic tag
git -C ~/Arduino/Gamebuino-master  remote -v; git -C ~/Arduino/Gamebuino-master  log -1 --format='%H %ad %s'; git -C ~/Arduino/Gamebuino-master  tag
```

## 2. A is 0.5.1-generation, **not** 0.5.2

Per-file comparison of A against upstream tree `599123a`:

```sh
for f in Display.cpp Display.h Gamebuino.cpp Gamebuino.h Sound.cpp Sound.h Buttons.cpp Buttons.h \
         Battery.cpp Battery.h Backlight.cpp Backlight.h settings.c font3x3.c font3x5.c font5x7.c; do
  up=$(git -C ~/Arduino/Gamebuino-master show 599123a:libraries/Gamebuino/$f | md5sum | cut -d' ' -f1)
  lc=$(md5sum ~/Arduino/libraries/Gamebuino/$f | cut -d' ' -f1)
  [ "$up" = "$lc" ] && echo "$f EXACT" || echo "$f DIFFERS"
done
```

| result | files |
|---|---|
| **byte-identical to upstream (13)** | `Display.h` `Gamebuino.cpp` `Gamebuino.h` `Sound.cpp` `Sound.h` `Buttons.cpp` `Buttons.h` `Battery.cpp` `Battery.h` `Backlight.cpp` `Backlight.h` `font3x3.c` `font3x5.c` `font5x7.c` |
| **content diff (1)** | `settings.c` — 13-line diff, exactly two local flags: `ENABLE_BATTERY 1→0`, `ENABLE_BACKLIGHT 1→0` |
| **layout diff only (1)** | `Display.cpp` — token stream (all whitespace removed) is identical: `tr -d ' \t\n\r' < file \| md5sum` = `6152c2dedc15639dc3b4bbd15636a2f7` for upstream, A **and** B's `utility/Display.cpp` (A 838 lines, upstream 750 — braces moved onto the previous line). `diff -w` is non-zero only for that reason. |

Era of A's core: `git -C ~/Arduino/Gamebuino-master rev-list --all` → the blob
`f48f704e` (`libraries/Gamebuino/Gamebuino.cpp`, = A's, md5 `0e9efbee`) occurs in 28 commits
spanning **2015-03-29 … 2015-07-29**.

0.5.2-only signatures, grep over the three trees (A / upstream-`599123a` / B):

| 0.5.2 signature | A | `599123a` | B |
|---|---|---|---|
| `battery.level == 0` startup mute (`Gamebuino.cpp`) | – | – | **1** |
| volume shortcut `repeat(BTN_C, 1) && buttons.pressed(BTN_B)` | – | – | **1** |
| `<< (globalVolume)` volume scaling (`Sound.cpp`) | – | – | **1** |
| `VOLUME_GLOBAL_MAX` | **1** | **1** | **7** |
| `library.properties` (Library-Manager compliance) | – | – | version=0.5.2 |

Tag caveat: B's tags `0.5.0`, `0.5.1`, `0.5.2` point at **byte-identical content**
(`utility/settings.c 60d25ff3`, `utility/Display.cpp 7a67e6a8`, `Gamebuino.cpp fcc0f2d8`,
`Gamebuino.h 8808ed79`, `utility/Sound.cpp 4db5b607` for all three tags —
`git -C ~/Arduino/Gamebuino-Classic cat-file blob <tag>:<path> | md5sum`), i.e. they are
retro-tags after the repo split. "0.5.2" in B is a label; it is not a content delta inside B.

## 3. What actually differs across A/B/C (the whole functional delta)

Measured over all 16 library files × 3 trees (`md5sum`, then `diff -u`):

| area | A | C | B | matters to us? |
|---|---|---|---|---|
| **Pin map `settings.c`** `SCR_DC A2` `SCR_CS A1` `SCR_RST A0` `BAT_PIN A6` `BACKLIGHT_PIN 5` `AMBIENTLIGHT_PIN A7` `BTN_UP 9 RIGHT 7 DOWN 6 LEFT 8 A 4 B 2 C A3` | ✔ | ✔ | ✔ | **identical in all three** → plan.md §2 one-map decision holds, no second map exists |
| `SETTINGS_PAGE (0x7800-128)` + every `OFFSET_*` (CONTRAST 22, BACKLIGHT_MIN 23/MAX 24, VOLUME_MAX 29, VOLUME_DEFAULT 30, BATTERY_* 32/34/36/38) | ✔ | ✔ | ✔ | identical → settings-page reads are unambiguous |
| `Display.h` (LCDWIDTH 84 / LCDHEIGHT 48 / PCD8544 constants / `ENABLE_GRAYSCALE`), `font3x3/3x5/5x7.c`, `Buttons.*`, `Battery.*`, `Backlight.*`, `Sound.h` | ✔ | ✔ | ✔ | identical (md5-equal) |
| `Sound.cpp:61-62` (`analogWrite(3,1)`, `TCCR2B … 1; // 30 kHz PWM on pin 3`), `OCR1A = 280` | ✔ | ✔ | ✔ | identical lines in all three → §6.5 audio facts are version-free |
| `Gamebuino::update()` frame-pacing body | ✔ | ✔ | ✔ (B adds 2 shortcut blocks behind `buttons.repeat(BTN_C,1)`) | pacing text identical → §6.6 pacing fact is version-free |
| `settings.c` flags | `ENABLE_BACKLIGHT 0`, `ENABLE_BATTERY 0`, `EXTENDED_NOTE_RANGE 1`, `VOLUME_GLOBAL_MAX 1` | `ENABLE_BACKLIGHT 1`, `ENABLE_BATTERY 0`, `EXTENDED_NOTE_RANGE 1`, `VOLUME_GLOBAL_MAX 1` | `ENABLE_BACKLIGHT 1`, `ENABLE_BATTERY 1`, `EXTENDED_NOTE_RANGE 0`, `VOLUME_GLOBAL_MAX 7` | **the only settings-level delta** (4 flags) |
| `Sound.cpp` volume scaling | `outputVolume*globalVolume*chanVolumes*stepVolume` | same as A | `(int(outputVolume*chanVolumes*stepVolume) << globalVolume) / 128`, `globalVolume = (volume < 0) ? volumeMax : …` | compiled **into the game binary**; the core models PWM output, not the library's volume formula → no fork risk. `gbuc_audio_volume` is a host gain, not this formula |
| `Display.cpp` layout | reformatted | upstream | upstream | zero effect (token stream equal) |

## 4. Which library family the corpus binaries came from (fingerprint — no sources needed)

The 0.5.2 shortcuts live **inside `Gamebuino::update()`** as `F()` strings, and every game calls
`update()`, so the linker keeps them. Their bytes, plus 0.5.2's battery string:

```sh
for f in tests/games/*.hex; do avr-objcopy -I ihex -O binary "$f" /tmp/x.bin; done
# then search /tmp/x.bin for:
#   17 2B 15 20 10 4C 4F 41 44 45 52   ("\027+\025 \020 LOADER", 0.5.2 C+A loader shortcut)
#   17 2B 16 20 13 14                  ("\027+\026 \23\24",      0.5.2 C+B volume shortcut)
#   "LOW BATTERY!"                     (needs ENABLE_BATTERY=1)
#   "Flashing"                         (Gamebuino.cpp changeGame(), present in all ages)
```

| title | `17 2B 15 20 10 "LOADER"` | `17 2B 16 20 13 14` | `LOW BATTERY!` | `Flashing` @ |
|---|---|---|---|---|
| `a2k.hex` | – | – | – | 0x057F |
| `blocks.hex` | – | – | – | 0x043D |
| `braverats.ino.hex` | – | – | – | 0x05AD |
| `moumou.ino.hex` | – | – | – | 0x02A0 |
| `sndfx.ino.hex` | – | – | – | – (no menu code linked) |

Reading: **no corpus title carries a 0.5.2-only string** → all five are pre-0.5.2, i.e. the
A/C family; `braverats` and the rebuilt `a2k` match by build recipe, and `blocks.hex` /
`sndfx.ino.hex` / `moumou.ino.hex` are classified **by binary fingerprint only** — we do not
have their sources and do not claim a build recipe for them.

Side effect worth remembering: A's `ENABLE_BATTERY 0` compiles `battery.update()` out of games
built with A, so the battery strings vanish (row 3 above) and **our battery model is never
exercised by `braverats`/`a2k`** — battery-sensitive bugs are invisible in those two gates.

## 5. Duplication map — what exists nowhere else (the keep list)

Method: md5 every file under `/home/willow/Arduino` (git object dirs excluded) and report the
files whose md5 has no twin outside their own tree.

| keep (byte-unique) | from | size |
|---|---|---|
| `Gamebuino.cpp`, `Gamebuino.h` | B (0.5.2) | 19 801 / 2 777 |
| `utility/settings.c` (0.5.2 flags) | B | 4 113 |
| `utility/Sound.cpp` (shifted-volume formula) | B | 15 693 |
| `changelog.md` (2014 → 2016-11-14 history) | B | 7 493 |
| `library.properties`, `library.json` | B | 334 / — |
| `examples/4.Utilities/Settings/Settings.ino`, `examples/2.Intermediate/Pong/Pong.ino` | B | 4 237 / — |
| `changelog.md` (0.5.1-era history: `SETTINGS_PAGE 0x7000→0x7800`, `gb.sound.prescaler`) | C | 7 328 |
| `libraries/Gamebuino/settings.c` (0.5.1: `ENABLE_BACKLIGHT 1`) | C | 4 131 |
| `hardware/gamebuino/boards.txt`, `hardware/gamebuino/avr/boards.txt` (2015 board defs; **not** equal to the installed `~/Arduino/hardware/gamebuino/boards.txt` `c910840c`) | C | 1 034 / 853 |
| `hardware/gamebuino/bootloaders/gamebuino_boot/gamebuino_boot.hex` (2015-09-13 build; installed copy is 56 784 B from 2015-01-11 — **different file**, both decode to 32 768 bytes, top word 0x4000) | C | 59 536 |

Dupes that are safe to lose: `C/hex/LOADER.HEX`, `C/hex/SETTINGS.HEX` (md5-equal to
`libraries/LOADER.HEX` `09cfd2fb`, `libraries/SETTINGS.HEX` `b89260bb`); `C/libraries/Gamebuino/
{Display.cpp,Gamebuino.cpp,Gamebuino.h,Sound.cpp,…}` (equal to A/B); `C/hardware/**/{*.c,*.h,
gamebuino_boot_only.hex,README.TXT}` (equal to `~/Arduino/hardware/gamebuino/**`);
all of `C/libraries/{SdFat,tinyFAT,petit_fatfs}` (copies live in `libraries/`); `C/graft/**/*.md`
(auto-generated docs); `readme.md`, `keywords.txt` (dup).

Recoverability: `timeout 10 git ls-remote --heads https://github.com/Gamebuino/Gamebuino-Classic.git`
answers (network available), B's tag `0.5.2` = commit `4565377` is pinned in the local clone, and
`~/Arduino/Gamebuino-master.zip` (180 entries, 2015-01-11) covers `hardware/` — but **not** the
2015-09-13 `gamebuino_boot.hex`.

~~Open item~~ **declined 2026-11-22** (see §8): we do not vendor, move, prune or delete any of
these trees. The keep list above stays as a *record of what is irreplaceable*, not as a task.

## 6. Documentation consequences

**Not applied as of 2026-11-22** — these five are findings; the `plan.md`/`THIRD-PARTY.md` edits
are pending the user's go-ahead.

1. `A` should be labelled **`Rodot/Gamebuino @ 599123a` (2015-07-29), 0.5.1 generation, pre-split,
   plus local `settings.c` flags `ENABLE_BATTERY=0` `ENABLE_BACKLIGHT=0`** — not "pre-R2, 2014"
   (the wording in `THIRD-PARTY.md` §5 and, by proximity, `plan.md` §2).
2. `THIRD-PARTY.md` §5 lists `/home/willow/Arduino/Gamebuino-Classic/` (library 0.5.2) as **MIT**;
   the tree ships `lgpl-3.0.txt` and its headers say LGPL-3.0 → fix to **LGPL-3.0**, same as A.
3. `plan.md` §2's "both Gamebuino libraries' `settings.c`" is now **three** trees agreeing on one
   pin map; that strengthens the no-pin-map-option decision (§6.10).
4. Facts cited from B by file:line (`utility/Display.cpp:176`, `utility/Sound.cpp:62`,
   `Gamebuino.cpp:160`) are byte-equal in A's upstream generation; the line numbers are B-specific
   (A's `update()` is at line 181), so cite A for corpus-build facts and B only as the 0.5.2 label.
5. `blocks.hex` provenance stays **unknown-as-to-build**; §4 classifies it as pre-0.5.2 from its
   binary only, and §7 locates its oldest copy on this host.

## 7. The app `.hex` scatter in `~/Arduino` (census, 2026-11-22)

This is the reason the trees stay where they are. The host holds a large pile of Gamebuino app
binaries, most with **no source anywhere**:

```sh
cd ~/Arduino
find . -iname '*.hex' -not -path '*/.git/*' -not -path './hardware/*' | wc -l   # 95
find ./hex -iname '*.HEX' | wc -l                                                # 49  (binary-only export dir)
ls -d ./gb/*/ | wc -l                                                            # 52  (game subprojects)
# "source alongside" test: any .ino/.pde/.c/.cpp/.h in the .hex's own dir tree
```

| collection | `.hex` | what it is |
|---|---|---|
| `~/Arduino/hex/` | 49 | Gamebuino game exports, **binaries only, no sources** (`BLOCKS.HEX A2K.HEX PHYSICS.HEX UFORACE.HEX 101STARS.HEX …` + `LOADER.HEX`/`SETTINGS.HEX` in an older revision) |
| `~/Arduino/gb/` | 29 | 52 game subprojects; `…/bin/NAME.HEX` shipped in-repo, 15 of them with no source in their own tree (`gb/Tron/bin/TRON.HEX`, `gb/StickFighter/Bin/SFIGHTER.HEX`, `gb/DescentIntoHell/bin/DIH.HEX`, …) |
| `~/Arduino/Simbuino4Web-patched/hex/` | 6 | **the corpus input** (plan.md §10) |
| `~/Arduino/libraries/`, `~/Arduino/Gamebuino-master/hex/` | 4 + 6 | `LOADER.HEX` `SETTINGS.HEX` `A2K.HEX` `PHYSICS.HEX` |
| `~/Arduino/A2K/Release/` | 1 | 2015 Atmel Studio release dir |

**75 of the 95** have no source file in their own directory tree. The corpus twin map:

```sh
for f in tests/games/*.hex; do m=$(md5sum "$f" | cut -d' ' -f1)
  echo "$(basename $f) -> $(find ~/Arduino -iname '*.hex' -not -path '*/.git/*' -exec md5sum {} + | grep "^$m" | awk '{print $2}' | tr '\n' ' ')"; done
```

| corpus title | byte-identical copies on this host |
|---|---|
| `blocks.hex` | `~/Arduino/hex/BLOCKS.HEX` + `~/Arduino/Simbuino4Web-patched/hex/blocks.hex` (md5 `c6aa52ab…`, both 56 497 B, mtime 2023-03-06) |
| `a2k.hex` (rebuild) | none (it is our 2026-11-21 build output); its 2015 ancestor `a2k.hex.legacy-2015-pre-r2` = `~/Arduino/hex/A2K.HEX` = `~/Arduino/libraries/A2K.HEX` (md5 `267759f2…`) |
| `braverats.ino.hex`, `moumou.ino.hex`, `sndfx.ino.hex` | only `~/Arduino/Simbuino4Web-patched/hex/` (the other 2015 exports do not contain them) |

So `blocks.hex`'s oldest local ancestor is the **binary-only export `~/Arduino/hex/BLOCKS.HEX`**.

**Update 2026-11-22 (measured): `blocks.hex` is NOT source-less, and its recipe is known.**
`~/Arduino/gb/BlocksBuino` (git `436ae7e`, 2014-09-11) builds **byte-for-byte identical** to it:

```sh
mkdir -p /tmp/gb/src/BlocksBuino && cp ~/Arduino/gb/BlocksBuino/*.ino /tmp/gb/src/BlocksBuino/
arduino-cli compile --fqbn arduino:avr:uno --libraries "$HOME/Arduino/libraries" \
  --build-path /tmp/gb/build --output-dir /tmp/gb/out /tmp/gb/src/BlocksBuino
# "Sketch uses 20078 bytes"; avr-objcopy -I ihex -O binary on both -> cmp clean (20 078 B); md5 of the .hex files is identical:
# c6aa52ab479191dceff3d841831d65f8  /tmp/gb/out/BlocksBuino.ino.hex  == tests/games/blocks.hex
```

The build used the arduino AVR core 1.8.7 (`arduino:avr:uno` = atmega328p / 16 MHz / arduino core /
standard variant, which is exactly what `~/Arduino/hardware/gamebuino/boards.txt` declares) and the
corpus build root `~/Arduino/libraries` (Gamebuino 0.5.1 @ `599123a`). The same tree also ships a
**newer, different** build — `gb/BlocksBuino/bin/BLOCKSBUINO.HEX` (md5 `035f2a07887178eb4dab0a5b0e0c4537`,
28 192 decoded bytes) — which is *not* the corpus binary, and it carries its own `.elf`
(`bin/blocksBuino.cpp.elf`, `.text 0x6D64`). The §7 census counts (75 of 95 source-less) are
unchanged: they count sources *in each `.hex`'s own directory tree*, and `~/Arduino/hex/BLOCKS.HEX`
sits in a binary-only export dir. This closes the "unknowable recipe" note in plan.md §13.

Corpus `.hex` identities (the files the gates run, md5 of the `.hex` text file, decoded size from
`avr-objcopy -I ihex -O binary`, last decoded byte address):

| file | md5 | decoded | top addr | twin copies |
|---|---|---|---|---|
| `tests/games/blocks.hex` | `c6aa52ab479191dceff3d841831d65f8` | 20 078 B (words 0x2737) | `0x4E6D` | `~/Arduino/hex/BLOCKS.HEX`, `~/Arduino/Simbuino4Web-patched/hex/blocks.hex`, rebuild of `~/Arduino/gb/BlocksBuino @ 436ae7e` |
| `tests/games/a2k.hex` | `b341a3e245fae4eb81f7e2024da1e98a` | 11 266 B (words 0x1601) | `0x2BA5` | `~/Arduino/Simbuino4Web-patched/hex/a2k.hex` only (2015 twin = md5 `267759f2…`) |
| `tests/games/braverats.ino.hex` | `e984eacd501bb037863d5f0381146aa4` | 17 270 B (words 0x21BB) | `0x4356` | `~/Arduino/Simbuino4Web-patched/hex/braverats.ino.hex` |
| `tests/games/moumou.ino.hex` | `5754c87c2ab9aa0ef75c94f76ee1f890` | 17 960 B (words 0x2314) | `0x4628` | `~/Arduino/Simbuino4Web-patched/hex/moumou.ino.hex` |
| `tests/games/sndfx.ino.hex` | `120116e6dad33fa5b32fa42b2c355085` | 6 872 B (words 0x0D6C) | `0x1ACB` | `~/Arduino/Simbuino4Web-patched/hex/sndfx.ino.hex` |
| `LOADER.HEX` | `09cfd2fbb4c12dafe0f9fc3ef43c5b90` | 32 768 B | — | `~/Arduino/libraries/LOADER.HEX` == `~/Arduino/Gamebuino-master/hex/LOADER.HEX` |
| `SETTINGS.HEX` | `b89260bbb563e348511ee08af8e803f2` | — | — | `~/Arduino/libraries/SETTINGS.HEX` == `~/Arduino/Gamebuino-master/hex/SETTINGS.HEX` |

Source trees that exist for corpus titles (provenance *unverified* except blocks): `~/Arduino/A2K`
(2015 Atmel Studio project, `Release/A2K.elf`), `~/Arduino/moumou/moumou.ino`, `~/Arduino/gb/*`.

## 8. Decision 2026-11-22: keep every tree exactly as it is

**Decision: do not delete, move, prune, rename, vendor or "clean up" any of `~/Arduino/libraries/Gamebuino`,
`~/Arduino/Gamebuino-Classic`, `~/Arduino/Gamebuino-master`, `~/Arduino/hardware`, `~/Arduino/hex`,
`~/Arduino/gb`, `~/Arduino/Simbuino4Web-patched`.**

Why:

1. **The cost is not the disk space (44 M), it is the provenance bookkeeping.** §5 shows the
   duplication is not regular — 10 files in B/C are byte-unique, the installed board package is
   *not* equal to C's, and the two `gamebuino_boot.hex` builds differ by date and bytes. Auditing
   that before every deletion is more work than keeping the trees.
2. **75 app binaries have no source** (§7). Any deletion in `~/Arduino` risks destroying the only
   copy of an unknown-origin `.hex`, and corpus titles come out of exactly that scatter
   (`blocks.hex` = `~/Arduino/hex/BLOCKS.HEX`). We cannot prove which files are load-bearing.
3. **Single source of truth is enforced by the build recipe, not by deleting references.** The gate
   builds with `--libraries "$HOME/Arduino/libraries"` (A). Facts are cited by path+line. Extra
   read-only trees cannot fork the emulator, because the library is compiled into each `.hex` and
   the core models the CPU, not the library (§3).

Standing rules that follow from this decision:

- **Build root: A only** (`~/Arduino/libraries/Gamebuino`, = `Rodot/Gamebuino @ 599123a` + 2 local
  flags). Never point a build at B or C; never put B's `utility/` layout on the library path.
- **Cite by path, name the tree.** A fact from B is cited as `Gamebuino-Classic/utility/…`
  (0.5.2 label), a build fact as `libraries/Gamebuino/…`; do not mix line numbers between layouts.
- **New corpus titles get classified, not assumed:** run the §4 fingerprint (0.5.2-only strings,
  `LOW BATTERY!`, `Flashing`) and record the md5 + the byte-identical twins on the host (§7 command).
- The corpus is read-only (`tests/games/*.hex`); `~/Arduino` is read-only reference material.

**2026-11-28 addendum (the instrumented `braverats`, and its revert).** The §7 fingerprint above (`e984eacd…`) is the
pre-instrumentation image and now exists on no disk: `tests/games/braverats.ino.hex`,
`~/Arduino/Simbuino4Web-patched/hex/braverats.ino.hex` and `dist/Roms/Gamebuino Classic (GBUC)/braverats.ino.hex`
are all md5 `c973ca9dd20a09312ea44482e6263cd6` — the owner's instrumented build
(`~/prj/braverats/gamebuino/build/braverats.ino.hex`, 17 102 image bytes, top `0x42CD`, 5 NOP words
0x1F04..0x1F08 on the `hasInvalidCard` branch, LCG re-seeded in `new_game()`). Consequence, measured:
plan.md §10.1's braverats rows and `tests/board_test.c`'s page-site pin (`want=0x185E`) describe the old image,
so they read DIFF/FAIL against that corpus copy (`fnv1a=38B22DEF fbhash=1B36E3D2 audio_rms=2633`;
`sites=13 word=0x171D`). The instrumented image survives only as `doc/artifacts/braverats-instrumented-c973ca9d.hex.xz` (committed, 15.0 KiB, `.xz` md5 `094219934f7f0ca2fd845a7ff502686c`).
**Later the same day the owner reverted and rebuilt, and the fingerprint above came back bit-exactly:** all four
copies (`~/prj/braverats/gamebuino/build/`, `~/Arduino/Simbuino4Web-patched/hex/`, `tests/games/`, `dist/Roms/…/`)
are md5 `e984eacd501bb037863d5f0381146aa4` again, 17 270 image bytes, top `0x4375` — so §7's row is live, the
page-site pin passes, and no gate constant needed re-freezing.
