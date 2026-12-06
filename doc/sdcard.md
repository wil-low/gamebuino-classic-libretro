# SD card emulation — design study + **CLOSED / out of scope** (2026-11-26)

**2026-12-05 status: P4b (read-only card) is BUILT and measured — the owner's "I want to add readonly SD
card support into this project".** Read the **Addendum at the end of this file** first: the image geometry
that SdFat v1 accepts, the byte protocol (`receive()` = `SPDR=0xFF` + wait SPIF, i.e. every poll is one more
clock), the two command rows the port had wrong (CMD55 `0x77`, CMD58 `0x7A`), the CMD17 stream
(token + 512 + 2 CRC = 516 bytes), the end-to-end numbers, and §4's **CE-axis ruling, ratified the same day as
plan.md §12 OD-25** (each device gates itself on its own chip select; D5's record shape is `-DGBUC_LCD_CE_GATE=0`).
What stays closed: **P4c (writes)** and **P5 (the LOADER's `.SAV` path)** — no shipped title drives CS active, we
ship no LOADER.HEX, and persistence remains plan.md §6.6's per-ROM `.SAV`. Everything below this paragraph is
the paper design that P4b started from; it is unchanged.

**2026-11-26 addendum (ratified, `plan.md §12` **OD-11**): the card is no longer a deferred feature — it has no
consumer.** The owner's ruling is that GBUC does not support `change_game()` (game switching is the frontend's job,
persistence is `plan.md §6.6`'s per-ROM `.SAV` (the name is the loader's own convention, see below; it was
`.eeprom` until 2026-11-29), measured in the gate as moumou `eeprom w=123 r=41 ok=13`). With
that out of scope, nothing in a game touches the card: the 2015 library tree has **no SD code at all** —
`grep -n "sd\." ~/Arduino/libraries/Gamebuino/Gamebuino.cpp` returns only two printed strings, `:136` the title
screen's `"\27SD"` glyph (no card detection) and `:516` "No SD card or no LOADER.HEX" — and `write_flash_page`
(the other bootloader export) has **zero call sites in all six corpus ROMs**. The only writer of `.SAV` was
`LOADER.HEX`, which we do not ship and do not run. So P4 (P4a/b/c) is closed, not deferred; `plan.md §6.7`'s
`sd_freeze` stays the shipped answer for a title outside the corpus that enables CS, and everything below stays as
the reopen design. The trigger list below therefore has no live entry today.

**Decision (owner, 2026-11-26): SD emulation is postponed; the freeze of plan.md §6.7 stays the planned
answer to a game that enables the card. Recorded as `plan.md §12` OD-8, `plan2-port §2` D8 (deferred),
`port-simbuino-gaps §2` SdDevice.cs row (deferred).** Nothing in `src/` changed and nothing is built by
this file: it is the paper design P4 starts from, so the question is not re-opened from scratch.

Why deferred (every row has its command in the §Repro block at the end):

1. The `.SAV` is **the LOADER's product, not the games'** — `saveeeprom.ino` dumps the 1 KB EEPROM to
   `<8.3 game name>.SAV` in the card's root; the games write EEPROM (moumou `ui.cpp:925-949`, braverats
   `ui.cpp:731`). See the first table below.
2. **We do not ship LOADER.HEX** (the app that owns the card: 62 CS writes/120 frames, and it does not run
   on our core today — `in_reset=1`, `lit=0`, see "blocker" below), so the writer of `.SAV` is out of the
   product.
3. **No shipped title enables CS**: `sd cs=170..183 active=no` on all five corpus titles at 120 frames, and
   the three OS apps are `active=no` too. plan2 §2 D8's condition ("card only if a title needs it") is not
   met, and it has now been measured on the OS apps as well as the corpus.
4. **The persistence need is already met**: `<save dir>/<rom basename>.SAV` (plan.md §6.6, `GBUC_EE_FILE`,
   P2 unit 2 — `/mnt/SDCARD/Saves/GBUC/<rom>.SAV` on tg5040; the file name is the loader's own
   convention, adopted 2026-11-29) is the same 1024 bytes
   the `.SAV` holds, and the save-state slots (plan.md §6.11, P5, 7 890 B, version 2) carry the array +
   model and re-sync that file on restore. A card would add a second representation of the same bytes.

What this file settles in advance (so reopening P4 is a build decision, not a design question): the shape
is a **shared image `Saves/GBUC/sdcard.img`, one card per machine — not a folder** (the guest owns the
FAT16: `SdFat`/`petit_fatfs`/`tinyFAT` are guest libraries; a folder-as-card means writing a FAT16 in the
core, which is invention with nothing to copy from golden); the unit split is P4a freeze / P4b read-only
golden port / P4c writes + CSD, and the writes are beyond upstream (both Simbuino engines are read-only).

What reopens it (the trigger list):

- a title in the acceptance corpus that drives CS **active** (`sd cs=… active=yes` in the diag line) and
  saves by itself — the owner's note: *some old games use SD functions to save their state without the
  loader's help*; the cheap screen for any candidate is
  `tests/probe_restart <hex> 120 8=256 20=0` and the `sd:` column;
- a decision to ship `LOADER.HEX`/`SETTINGS.HEX` (their CS census is 62/316 writes per 120 frames);
- the LOADER LCD finding below (`DDRC=00`, panel held in reset) being fixed — until it runs, no SD
  acceptance run exists for the only app that needs the card.

---

## the **.SAV** is the LOADER's product, not the games'

Measured (not recalled):

```sh
sed -n '1,60p' ~/Arduino/Gamebuino-master/libraries/Gamebuino/examples/4.Utilities/Loader/saveeeprom.ino
sed -n '1,60p' ~/Arduino/Gamebuino-master/libraries/Gamebuino/examples/4.Utilities/Loader/loadeeprom.ino
sed -n '40,70p' ~/Arduino/Gamebuino-master/libraries/Gamebuino/examples/4.Utilities/Loader/list.ino
```

| fact | evidence |
|---|---|
| A `.SAV` = **the game's 1024-byte EEPROM image** | `saveeeprom.ino:15` `strcat(completeName,".SAV")`, `:46-56` `file.open(completeName, O_RDWR\|O_CREAT)` then `file.write(buffer, BUFFER_SIZE)` over `1024/BUFFER_SIZE` of `EEPROM.read(i)` |
| Named after the **game's 8.3 name**, in the card **root** | `list.ino:61-63` `strcpy(completeName, thisPageFiles[cursorPos]); strcat(completeName,".SAV")` → the loader writes/reads the save of **another** title; the floppy icon on a tile = "a .SAV exists" |
| Restore = SD → EEPROM, then tail-clean | `loadeeprom.ino:13-15,20-40` (`file.open(...,O_READ)` → `EEPROM.write` → `cleaneeprom(i)`) |
| The games write **EEPROM**, never SD | moumou `ui.cpp:925-949` `UI::writeEeprom(bool saveGame)`/`savePile`, braverats `ui.cpp:731`; the "Save for later" menu entry (`ui.cpp:198/182`) goes to EEPROM |
| Other card files in the real workflow | `Loader.ino:308` `<NAME>.INF`; `Battery_logger.ino:33` `BATTERY.TXT` (an app **write**); games themselves live on the card as `.HEX` (`A2K.HEX PHYSICS.HEX LOADER.HEX SETTINGS.HEX` in `~/Arduino/libraries`) |

So a `.SAV` and our §6.6 file are the **same 1 KB in two representations**: `<save dir>/<rom basename>.SAV` (ours, raw, in the frontend's save directory) vs `/<8.3 ROM NAME>.SAV` inside the card's FAT16 — the same name since 2026-11-29; only the container differs (a plain file in `Saves/GBUC/` vs a FAT16 directory entry the loader created).

Corpus/OS census (this turn, `./tests/probe_restart <hex> 120 8=256 20=0`):

```
blocks 183  a2k 170  braverats 170  moumou 170  sndfx 170   sd: all active=no
LOADER.HEX 62 | SETTINGS.HEX 316 | PHYSICS.HEX 36            sd: all active=no
```

And a blocker for any SD acceptance run: LOADER.HEX is **blind on our core** (`tests/probe_lcdpins /tmp/LOADER.hex 20` → `DDRC=00 PORTC=08` forever, `in_reset=1`, `ignored=4141`, `lit=0`). Its image fits (`avr-objcopy -I ihex -O binary` = 26 398 B, reset `jmp 0x5EA`). So plan2 D8 ("freeze first; card only if a title needs it") is confirmed, and the title that needs it is the **loader/settings apps**, which are not in `tests/games` (adding corpus titles is your call) and which need the RST/input-level axis (D12/D4 family) resolved first.

## Simbuino: both engines are the same thing — one raw, block-addressed, read-only image

| | C# `SdDevice.cs` (230 L) | JS `SdDevice.js` (212 L) |
|---|---|---|
| storage | `public string ImgFile` ; **inside** CMD17: `File.Open(ImgFile)` → `Seek(offset)` → `Read(buf,0,512)` (`:141-149`); `catch` → 512 **zero** bytes | `SdDevice.ReadBuffer` = the whole file as `Uint8Array` in RAM (`Simulation.js:157-163`, `#imgInput` FileReader); read = `ReadBuffer[offset+i]` |
| CS gate | `if ((CS_PORT.WriteRegister[CS_BIT]) != 0) return;` PB2 (`:52-54`) | same (`:60-62`) |
| commands | 0, 8→`0x04` "invalid", 16, 17, 23, 55, 58, ACMD41; `default` → `Status=0x04` | same, **CMD8 answered valid** (`0x00` + `aa aa aa aa`), **CMD58 answers 6 bytes** with the comment `// todo: what should i actually be sending here?` |
| response shape | `Buffer[550]`: R1 · `0xFE` · 512 data · `00 00` (the two CRC bytes) | same |
| writes | **none** (no CMD24/25, no ACMD23, no CMD12/13) | **none** |
| CSD/CID | **absent** (no CMD9/CMD10) | absent |
| `Reset()` | zeroes `Status/Index/BytesToSend/SendIndex` | same |

Neither engine has a folder, a filesystem, or a write path. The guest owns the filesystem: the 2015 tree ships `SdFat` (FatLib), `petit_fatfs`, `tinyFAT` as *guest* libraries, and `SdFat`'s card driver needs more than golden answers — `SdSpiCard::begin` = CMD0 → CMD8(0x1AA) → **ACMD41** → CMD58 (`SdSpiCard.cpp:138-195`), and every write/erase path calls **`readCSD()`** (`:251, :301, :336`), `writeBlock` = **CMD24** (`:513`), `writeStart` = **ACMD23** (`:600`), CMD12 (`:480`), CMD17 (`:360`).

## Recommendation: the shared image `Saves/GBUC/sdcard.img` (not a folder)

1. **The contract is 512-byte blocks, and golden's shape is exactly "a file you seek into".** Fidelity order (hardware > golden > invent) is on the image's side for the read path: C# is literally `File.Open(path)+Seek`, JS is its RAM copy.
2. **A folder-as-card means implementing FAT16 in the core** (BPB, FAT chains, cluster allocation, 8.3 names, directory slots, stamps) to expose what the guest's own three FAT drivers already write. That is pure invention — golden has nothing to copy, and the core would duplicate the guest.
3. **The card is inherently shared and multi-title.** The LOADER lists `.HEX`, reads `.INF`, and writes/reads the `.SAV` **of other games** (`list.ino:61-63`). A per-ROM image (and a per-ROM folder) makes the loader's own job impossible: the writer and the file belong to different titles. One machine = one card.
4. **Path discipline is already earned:** §6.6 + the 2026-11-25 pak finding ("no extra save subdirectory", the `Saves/GBUC/GBUC` mkdir removed). `Saves/GBUC/sdcard.img` reuses the measured `save dir: /mnt/SDCARD/Saves/GBUC` with no new directory and no new frontend API; `Saves/GBUC/SDCARD/` adds a subdirectory for a benefit you can also get from a tool.
5. **The folder's real selling point (browsable `.SAV`) is recoverable from an image** with a host tool (`tools/sd-ls.sh` / `tools/sd-export.sh`, Python FAT16 reader, or `mtools -i sdcard.img`), which is also your seed/inspection path. The reverse (rebuilding a FAT16 image from an arbitrary folder) is more work than generating one template.
6. **State (P5 v2) fits the image**: card identity = size + `fnv1a32` in the header, flush on `retro_serialize`, re-read on restore — the same rule P5 already proved for the EEPROM file ("state after file = array wins; file after state = newer wins").

## What the image option forces you to decide (name them before coding)

- **Image format is not optional**: a zero-filled image dies in `sd.begin()`/`sd.chdir()` (block 0 must be a valid FAT16 DBR). Ship `tools/mkfat16.py` (host-side seed: 8 MB FAT16, 16 384 blocks, empty root) and freeze the size as `GBUC_SD_BLOCKS`.
- **We must answer CMD9/CMD10 (CSD/CID)** — golden does not, SdFat v2 requires it for write/erase geometry. That is "we do more than golden" (an EEPROM-`D19`-style row in `THIRD-PARTY.md §6`), with a synthesized CSD derived from `GBUC_SD_BLOCKS`.
- **Writes are beyond upstream** (plan.md §2 currently says "no SD writes"): CMD24 (+ACMD23, CMD12, data token `0xFE`, data response `0x05`, then busy `0xFF`). Needs a `plan.md §12` OD row, not just code.
- **Flush policy differs from §6.6 on purpose**: per completed sector `pwrite()` at byte offset + the §6.6 flush points (unload/serialize/reset/game switch) + a ~10 s tick (`GBUC_SD_FLUSH_CYCLES` mirroring `GBUC_EE_FLUSH_CYCLES`). **Not** temp+rename: copying an 8 MB file per 512-byte sector is 16 000× write amplification on a real tg5040 card. Record the power-loss hazard (torn FAT, no journal) as a risk row — real cards have the same.
- **One cached fd, not per-command open**: C# opens the file inside every CMD17, i.e. 512 opens per block-read on a real card. Cheap fix, name it as a divergence.
- **MISO provider**: §6.7's "MISO reads return `0xFF` so Fat16 probe loops terminate" becomes the no-card branch of the SPI slave; with a card loaded, `gbuc_spi_receive_byte()` (P0.1's API) delivers the device's bytes.
- **Device-visible switch**: `gbuc_sd_enabled` core option + the existing `sd cs=… active=` diag column, per the "new features get a device-visible switch" rule.

### Suggested P4 split (keeps plan2 §5's "freeze first" promise)

| unit | content | acceptance |
|---|---|---|
| **P4a** | §6.7 freeze on CS-active (`sd_freeze`, notice, silent audio, MISO `0xFF`) | `tests/board_test` stage; census = existing `sd cs/active`; corpus gate unchanged (all five `active=no`, measured above) |
| **P4b** | read-only card as a `src/spi.c` subscriber: CMD0/8/16/17/23/55/58/ACMD41 verbatim, `GBUC_SD_GOLDEN` maps the two JS-vs-C# axes (CMD8 answer, CMD58 length), image path `--sdimg=` on probes / save dir in the core, `GBUC_SD_FILE` both values measured | unit stage + command census (`cmd0=… read=…`); blocks.hex read-parity against `node tests/golden/golden_trace.js` per frame |
| **P4c** | writes + CSD/CID + flush policy (our semantics, OD-ratified) | LOADER `saveeeprom` → `.SAV` in the image → `loadeeprom` → score on screen, exported by `tools/sd-export.sh`; **needs the LOADER LCD finding first** (`DDRC=00`, `in_reset=1`) |

One more measured hint for P4c's device leg: on a real card the `.SAV`↔EEPROM pair gives you a *second* path to §9 M2 ("high score survives reboot") that does **not** need play-to-score — export the `.SAV` once, then load it on any run.

## Repro block (run 2026-11-26; every number quoted above)

```sh
# the .SAV is written by the loader app, from the EEPROM array
 sed -n '1,60p' ~/Arduino/Gamebuino-master/libraries/Gamebuino/examples/4.Utilities/Loader/saveeeprom.ino
 sed -n '1,60p' ~/Arduino/Gamebuino-master/libraries/Gamebuino/examples/4.Utilities/Loader/loadeeprom.ino
 sed -n '40,70p' ~/Arduino/Gamebuino-master/libraries/Gamebuino/examples/4.Utilities/Loader/list.ino
grep -n "writeEeprom\|savePile" ~/prj/moumou/gamebuino/moumou/ui.cpp ~/prj/braverats/gamebuino/braverats/ui.cpp
grep -n "BATTERY.TXT" ~/Arduino/Gamebuino-master/libraries/Gamebuino/examples/4.Utilities/Battery_logger/Battery_logger.ino

# the guest's own card driver, i.e. what the emulator must answer (read-only in golden, more in the guest)
grep -n "CMD0\|CMD8\|ACMD41\|CMD58\|readCSD\|CMD24\|ACMD23\|CMD12\|CMD17" ~/Arduino/Gamebuino-master/libraries/SdFat/SdSpiCard.cpp

# CS census: five corpus titles + the three OS apps (the `sd:` column of the diag summary line)
cp ~/Arduino/libraries/{LOADER,SETTINGS,PHYSICS}.HEX /tmp/            # corpus stays read-only
for t in blocks a2k braverats.ino moumou.ino sndfx.ino; do ./tests/probe_restart tests/games/$t.hex 120 8=256 20=0 \
  | grep -oE "sd cs=[^|]*"; done                                      # 183/170/170/170/170, all active=no
for f in /tmp/LOADER.hex /tmp/SETTINGS.hex /tmp/PHYSICS.hex; do ./tests/probe_restart $f 120 8=256 20=0 \
  | grep -oE "sd cs=[^|]*"; done                                      # 62 / 316 / 36, all active=no

# the blocker for a LOADER acceptance run: it never sets DDRC, so the panel sits in reset
 make tests/probe_lcdpins && ./tests/probe_lcdpins /tmp/LOADER.hex 20   # DDRC=00 PORTC=08, in_reset=1,
                                                                        # ignored=4141, lit=0
avr-objcopy -I ihex -O binary /tmp/LOADER.hex /tmp/LOADER.bin && stat -c%s /tmp/LOADER.bin  # 26 398 B, fits
avr-objdump -b binary -m avr5 -D --start-address=0 --stop-address=16 /tmp/LOADER.bin         # jmp 0x5EA

# golden's shape, both engines
 cat vendor/simbuino/src/Simbuino.Emulator/SdDevice.cs
 sed -n '1,212p' ~/Arduino/Simbuino4Web-patched/Index_files/SdDevice.js
 sed -n '150,170p' ~/Arduino/Simbuino4Web-patched/Index_files/Simulation.js
```

No gate, no corpus number and no `src/` file moved in this study: the five 600-frame numbers and the
two by-design `PC=0x3FFE` stalls are the P5 record, untouched.
---

# Addendum, 2026-12-05 — P4b built and measured: what a real SdFat v1 session needs

The study above is the design; this is the part only a running driver teaches. Repro:

```
tools/mksdimg.sh                                                   # Saves/GBUC/SDCARD.IMG
cd ~/prj/nextui/sd_read_test && make                               # SdFat v1 app, CS = pin 10 = PB2
tests/probe_sdcensus ~/prj/nextui/sd_read_test/bin/sd_read_test.hex 120 8=256 20=0 \
    --sdimg=Saves/GBUC/SDCARD.IMG --settings=defaults --sess=5 --fbhash   # per-CS-session census
tests/sd_test Saves/GBUC/SDCARD.IMG                                # 48 assertions, the byte protocol
```

## 1. Image geometry (mtools), measured

`mformat -T 16384 -h 2 -s 32 -c 2 -r 32` = 8 MiB, 16 heads × 32 sectors × 16384 cylinders,
2 reserved sectors, 32 root entries, **cluster size 2 sectors → 8143 clusters = FAT16**.
`-c 1` (4 sec/cluster) yields 3961 clusters = **FAT12**, which SdFat v1 refuses
(`FAT12_SUPPORT = 0` in its `SdFatConfig.h`): the card is present and the driver says no.
`mtools` addresses the image with `-i Saves/GBUC/SDCARD.IMG`, no device node, no partition table.

## 2. The byte protocol (SdFat v1 = the driver the 2015 LOADER used)

`send(b)` is `SPDR=b; wait SPIF`. **`receive()` is `SPDR=0xFF; wait SPIF; return SPDR`** — a poll
is a clocked byte, so the driver never reads MISO "for free". `cardCommand()` =
`0x40|cmd`, arg MSB..LSB, CRC (`0x95` for CMD0, `0x87` otherwise), then polls until bit7 clears.
So a command is 6 transfers + one per poll, and CMD17 costs 6 + 1 + 516 transfers.

Golden's decoder rows are `case 0x40 + N` (`SdDevice.js:53-191`): CMD55 = **0x77**, CMD58 = **0x7A**.
Our port had `0x59` and `0x5A` (the decimal digits read as hex). That is not cosmetic: with the
0x59 row `app_command` never latches, ACMD41 falls to the default row (`0x04` ILLEGAL_COMMAND) and
`while (cardAcmd(ACMD41, arg) != R1_READY_STATE)` never exits — measured `other=515498`, panel
`data=504` of one frame, `lit=0`. `tests/sd_test.c` legs 6 and 8 pin both rows.

## 3. CMD17's stream, byte for byte

The frame publishes `Status 0x01` on its own CRC byte; the queue is `0x00`, `0xFE` (the data token
`readData()` polls for), 512 image bytes, `0x00 0x00` (the two CRC bytes) = **516 bytes**. Reads
are at a **byte offset** (`SdDevice.cs:129`), and everything the image cannot serve answers 512
zeros, counted (`zero=`, `oob=`).

## 4. CE and the shared bus — **ratified 2026-12-05 (plan.md §12 OD-25)**

One SPI bus, two subscribers (`src/spi.c`'s list: panel + card, `src/board.c` registers both).
The ruling the owner gave — "One SPI bus, now two subscribers — make changes to support both lcd
and sd card" — is the datasheet answer: **every device gates itself on its own chip select**. The
panel gates on CE/PC1 (`GBUC_LCD_CE_GATE = 1`, the PCD8544's behaviour), the card gates on CS/PB2
(`sd.c:cs_active`, `GBUC_SD_CS_DDR = 1`). plan2-port **D5**'s "CE is a record, not a gate" survives
as `-DGBUC_LCD_CE_GATE=0`, the measuring stick, and both knobs are asserted inside the gate
(`tests/lcd_test`'s five sites, `tests/sd_test` leg 14).

What the axis changes, measured on the P4b app with a healthy decoder (`sd_read_test.hex`,
120 frames, card in slot): gate 1 → panel `cmd=772`, `ignored=2156` (every card clock),
`fbhash A3CDC0C97AB0235F`; gate 0 → `cmd=2928`, `ignored=32`, `fbhash 7A60BBC3FED2DD8B`. The card
answers `cmd0=1 cmd8=1 cmd55=1 acmd41=1 cmd17=4` on **both** knobs, so the gate decides **what the
panel decodes**, not whether the card works. The corpus is inert on both: `ce_high = 0` ×5 and all
10 §10.1 rows MATCH.

Correction to the first version of this addendum, kept on the record: its "the screen dies,
`lit=0`, `data=504` of one frame, `cmd=527 580`" sentence was **not** the CE axis — it was the
CMD55/CMD58 decoder bug of §2 (the driver spinning in its retry loop). With the decoder fixed the
CE axis moves the panel's decode state and its final frame hash, not the light.

## 5. What the switch is worth, measured

| leg | CS sessions | cmd0/8/55/acmd41/58 | CMD17 | panel `lit` | fbhash (frame 120) |
|---|---|---|---|---|---|
| card in the slot (`gbuc_sd_enabled=On`) | 5 | 1 / 1 / 1 / 1 / 1 | 4 | 500 | `A3CDC0C97AB0235F` |
| `--sd=off` (plan.md §6.7's shipped answer) | 1 | 0 / 0 / 0 / 0 / 0 | 0 | 0 | `ED4C0F5237630C47` |

`--sd=off` is also what `-DGBUC_SD_ENABLED=0` builds (measured: `off=1044015` — the driver's
retry loop consumes every SPDR write of every frame). The app prints its own OK/FAIL line, so the
panel hash is the device-visible half of the A/B (AGENTS.md's switch rule).

### 5a. Device leg landed — tg5040, 2026-12-05 (owner-run, **no raw log attached**)

Payload: `out/nextui.gbuc.tg5040.pakz` (inner `.so` md5 `66d0ef230644f431de28f3c94687a7ca`),
`Roms/Gamebuino Classic (GBUC)/SDTEST.HEX` (= `~/prj/nextui/sd_read_test/bin/sd_read_test.hex`, the
8+3 name the device needs), `Saves/GBUC/SDCARD.IMG` (= `tools/mksdimg.sh`'s 8 MiB FAT16 image).
Owner's report, steps 1-3: **"all work"**. What those three steps are, and what each one therefore
confirms on hardware for the first time:

| # | step | what it confirms |
|---|---|---|
| 1 | `Emulator → Options` shows **3** rows, `SD Card (Read-Only)` preselected **On** | the v2 option wire (the `minarch.cfg` round-trip) survives the third row, i.e. `GBUC_NOPTS = 3` on the device, matching `tests/run-tests.sh` stage 2b's constant |
| 2 | game starts, logging on: the app prints its SD **OK** line and the text read from `HELLO.TXT` | the whole read-only path on hardware: `sd image: … blocks=16384` (the `/mnt/SDCARD/Saves/GBUC/SDCARD.IMG` path the core derives from `GET_SAVEGAME_DIRECTORY`), CS seen active on PB2, CMD0/CMD8/CMD55/ACMD41/CMD58 answered, CMD17 blocks served, and **a real SdFat v1 driver on a real ATmega328 image accepting our answer bytes** — the claim the host could only prove through the panel hash `A3CDC0C97AB0235F` |
| 3 | row flipped to **Off** in the same session (no rebuild, game restarted): the app's **FAIL** line | the menu row is a live switch (the OD-14 rule's device-visible A/B), and `enabled=0` gives plan.md §6.7's shipped answer: no command answered, `off=` climbing, MISO idle 0xFF so the driver's loop terminates |

Kept as **not** closed by this run: the raw `.txt` is not in `doc/device-logs/` (evidence by
report, not by log), so no `perf:`/`cs_sessions=` device number exists for these legs; device leg 2
(shipped titles stay inert with the card in the slot: `sd cs=… active=no`, `stalls=0`, ≥ 16 M
cycles/s at `batch=16`) is **not run** and is the leg that puts the card's presence into the
shipped-title numbers. `Saves/GBUC/SDTEST`-style per-ROM card files are not a thing (OD-8: one
shared card per machine).

## 6. `tools/mksdimg.sh` — flag-only CLI, `--output`, `--import` (2026-12-05)

Owner's shape rules: *"add --output param with resulting image filename"* and *"don't use free
param IMAGE or IMG"*. So the tool takes **no bare positional path**: the image is always
`--output PATH`, and the modes are flags (`--files`, `--add`, `--import`, `--ls`, `--cat`,
`--fill`, `--new`, `--overwrite`). A stray positional is refused (`no bare positional
arguments`), which is also what catches an old-style call.

| form | what it does |
|---|---|
| `--output P` | create `P` if it does not exist, then report it |
| `--output P --new` | **rebuild** an existing image (wipe + `mformat` + seed) |
| `--output P --files A B` | create-if-missing, copy `A`, `B` in (8+3 names) |
| `--output P --add --files A` | copy into an **existing** image; refuses if `P` is missing |
| `--output P --import DIR` | every regular file of `DIR` into the image (created first if missing) |
| `--output P --import DIR --overwrite` | same, replacing card files that already exist |
| `--output P --ls` / `--cat NAME` / `--fill NAME=TEXT` | inspect / print / seed lines |

**Name mapping** (`card_name`): upper case, the extension is what follows the **last** dot, the stem
is cut to 8 and the extension to 3, and **`-`, `_` and `!` are kept** — every other character outside
`[A-Z0-9]` folds to `_`. Characters are never *dropped*: a dropped character renames the game, and the
LOADER opens cards by name (plan.md §12 **OD-19**). Measured on `~/Arduino/hex`, which is where the
names come from:

| host file | card name |
|---|---|
| `B-RALLY.DAT` | `B-RALLY.DAT` (dash kept; the old fold gave `BRALLY.DAT`, which matches nothing on the host) |
| `B-Rally_SimbuinoVersion.hex` | `B-RALLY_.HEX` (stem cut to 8, `_` kept) |
| `AttoTracker-binary.zip` | `ATTOTRAC.ZIP` |
| `my game (v2).hex` | `MY_GAME_.HEX` |
| `LONG-NAME-ONE.TXT` + `LONG-NAME-TWO.TXT` | both `LONG-NAM.TXT` → **import refused**, naming the pair |
| `!!!.hex` | `!!!.HEX` — no 8+3 name (a stem must start with `[A-Z0-9]`) → **import refused** |

The protective rule, learned by breaking it: **an image is created only when it does not exist,
and only `--new` rebuilds one that does.** The first version of `--import` inherited the create
mode and reformatted the card on every import — the `skip (exists)` leg silently reported nothing
because the card had just been wiped. `--add` never creates.

`--import` measures its three failure modes **before writing anything** (plan.md §9's "report,
never crash" shape), each with a name and a number:

| check | refusal message, measured |
|---|---|
| 8+3 name collision (two host files → one card name) | `--import REFUSED: these card names are claimed by more than one host file` + the pair (`LONG-NAME-ONE.TXT` and `LONG-NAME-TWO.TXT` are both `LONG-NAM.TXT`), rc=1 |
| a host file with no 8+3 name on the card | `--import REFUSED: these host files have no FAT16 8+3 name on the card` + `path -> name` (`!!!.hex -> !!!.HEX`, the stem must start with a letter or digit), rc=1 |
| root-directory slots (512, from `minfo`) | `--import REFUSED: $USED card entries + $COUNT to import > $SLOTS root slots` |
| space (mdir's own `bytes free`, each file rounded **up to a cluster** = 1024 B) | `--import REFUSED: 1 files need 9437184 bytes (cluster-rounded), the card has 8337408 free` |

A card file that exists is **skipped**, never clobbered (`--overwrite` replaces it): the core
never writes the card, and neither does the tool by default.

Measured on 2026-12-05 (the proof chain, host to guest):
1. `--import` 3 files → `mdir` shows `LONGNAME TXT`, `SETTINGS PAG`, `NOTES TXT` (8+3, upper case).
1a. `--import ~/Arduino/hex` (132 files, the corpus folder itself) → **refused**, naming the four
    `*-binary.zip` files that all map to `GAMEBUIN.ZIP`; a 5-file subset of the same folder imports
    and lists `B-RALLY  DAT`, `B-RALLY  HEX`, `B-RALLY_ HEX` — the dashes survive into the FAT.
    `--cat B-RALLY.DAT` returns the host bytes byte-exact (`head -c 32` = `1388 03e8 0000 0100 …`).
2. `--cat NOTES.TXT` = the host file, md5-equal (`3654eeb6…`) — the FAT16 write is byte-exact.
3. `./tests/sd_test /tmp/imp.img` → **72/0**: **the model serves the imported image**, block 0
   byte-for-byte (leg 13 compares against the host file at the same offset).
4. Content reaches the guest's screen, and only the content decides it: `--import` of a `HELLO.TXT`
   containing `IMPORTED123` and `--fill HELLO.TXT=IMPORTED123`, on two independent images, give the
   **same** panel hash `16DE55952D8A2219` at frame 120 (`sd_read_test` reads the file and prints it);
   a `CHANGED456` image gives `2877337125E10F60`, the date-stamped seed of the default image gives
   `154AFDA7D776D760`.

## 7. The TWI leg that gates a Wire title (2026-12-06, plan.md §12 **OD-28**, flaws §F22)

`B-RALLY.HEX` is the first corpus title whose `setup()` touches the **accelerometer** before the card,
and that leg is a `Wire` (TWI) transaction: `Wire.begin()` → `testACC()` → `beginTransmission(0x53)` →
`twi_writeTo()`. With no TWI model the core had no `TWCR`, no TWI vector row, no self-clearing
`TWSTA`/`TWSTO` and no `TWINT`, so the title pinned in the Wire library's bus-wait loop (word `0x0A53`,
byte `0x14A6`) and **never reached `PFFS.begin()`** — measured: `DDRB` bit 2 clear, `sd cmd0=0`,
`eeprom w=0` at the freeze. The card model was never the problem; the card was simply never asked for.

The cure is the TWI master with **no subscribers** (OD-28, ruling T1): every address phase NACKs
(`0x20`/`0x48`), which is what a real ATmega328P does with nothing on SDA/SCL, and the game's own
`adxl345.ino:4-7` ("use the accelerometer *if available*") is designed for exactly that answer.
Measured A/B (`./tests/probe_restart tests/games/B-RALLY.HEX 240 60=256 62=0 --sdimg=Saves/GBUC`):

| side | pin word `0x0A53` | card | EEPROM |
|---|---|---|---|
| `GBUC_TWI=0` (the 2026-12-06 machine) | hits from frame 61 | `cmd0=0`, CS never active | `w=0` |
| `GBUC_TWI=1` (shipped) | **0 hits** | `cmd0/8/16/55/ACMD41` + 34×`CMD17`, 22 304 B published | `w=9210`, `ok=1024` |

Two facts this leaves open, both named in §F22: the `CMD17` **data phase answers zeros**
(`sd_reads=0`, `sd_zeros=17408` — a P4b/P5 matter, not this axis), and the Wire library's error path
**retries forever** with no ACK (158 260 repeated starts in 240 frames, ~35 % of the frame budget in the
ISR chain), so the panel stops advancing after frame ~120. Whether B-Rally enters the gate/pak set is
the owner's call; it is not a gate title today.
