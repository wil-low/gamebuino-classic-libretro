# SD card emulation — design study + **CLOSED / out of scope** (2026-11-26)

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