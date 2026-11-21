# Grill Me Results

Generated: 2026-11-20T05:49:30.688Z

## Plan

implement nextui emulator pak for Gamebuino Classic using libretro API https://nextui.loveretro.games/paks/making-paks/. Notable simulators: https://github.com/33d/gbsim, /Arduino/Simbuino4Web-patched. Console identifier: GBUC, game extension: hex

## Shared Understanding

Design interview complete: 51 recorded turns. Gamebuino Classic (GBUC) libretro core + NextUI pak for tg5040. OD-1 resolved (turn #50) = Option A: port Myndale/Simbuino's C# Simbuino.Emulator to C11, core ships MIT with attribution, no simavr/gbsim in the tree. Speed-knob conflict (#17 vs #38) resolved (turn #51) = contingency only. Full implementation plan lives in doc/plan.md; no code written yet.

## Questions and Answers

### 1. What is the Gamebuino Classic hardware target (MCU, clock, display, audio, inputs)?

**Recommended answer:** ATmega328 @16MHz, 84x48 PCD8544 SPI LCD, timer2 PWM audio, dpad+A/B/C, SPI SD (FAT16), 1KB EEPROM.

**User answer:** ATmega328 @ 16 MHz; 84x48 monochrome PCD8544 LCD over SPI (4-shade GRAY mode in the library); audio = timer2 fast-PWM (~30 kHz) on Arduino pin 3 (PD3) through an RC filter to the magnetic speaker; 7 inputs (dpad + A + B + C); SPI SD card with Fat16; 1 KB EEPROM; I2C; auto backlight.

**Status:** resolved

**Notes:** Evidence: legacy.gamebuino.com/Hardware ('CPU: atmega328 @ 16Mhz, Display 84*48, 4 channels, arrows + A B C, micro SD, I2C'); /home/willow/Arduino/Gamebuino-Classic/utility/Display.h (LCDWIDTH 84, LCDHEIGHT 48, PCD8544 defines); utility/Sound.cpp:62 'set timer 2 prescaler to 1 -> 30kHz PWM on pin 3'; Simbuino4Web-patched Index_files/AtmelProcessor.js ClockSpeed 16000000. Note this is the 2014 original (84x48), NOT the 2016 'Classic' 128x64 ST7565 board — both simulators named here are 84x48.

### 2. Is tag GBUC free in the current NextUI bundle?

**Recommended answer:** Yes, GBUC is unused by NextUI.

**User answer:** Free. NextUI 20261013-0-all ships tags 32X A2600 A5200 A7800 C128 C64 COLECO CPC FBN FDS GG LYNX MGBA MSX NGP NGPC P8 PCE PET PKM PLUS4 PRBOOM PUAE SEGACD SG1000 SGB SMS SUPA VB VIC on tg5040/tg5050/h700; no GBUC. (SPRUCEOS uses GBUC for Gamebuino per its tag list conventions, so the name is idiomatic.)

**Status:** resolved

**Notes:** Checked Emus/{tg5040,tg5050,h700} in /home/willow/prj/nextui/NextUI-20261013-0-all.

### 3. What pak layout and packaging conventions should this project follow?

**Recommended answer:** Mirror the existing zxspectrum pak: core bundled inside the pak, .pakz distribution.

**User answer:** Follow the zxspectrum precedent in /home/willow/prj/nextui/zxspectrum: Emus/<platform>/GBUC.pak/{launch.sh,gbsim_libretro.so} with CORES_PATH=$(dirname "$0") (cores in .system are wiped on update); Roms/Gamebuino Classic (GBUC)/ for games; Roms/.media/<folder>.png console icon; Overlays/GBUC/; Bios/GBUC/; .userdata/<platform>/GBUC-gbsim/minarch.cfg presets; default.cfg binds; ship as nextui.gbuc.<platform>.pakz (zip rooted at SD root, installed by .tmp_update/<platform>.sh, runs post_install.sh); build via docker image ghcr.io/loveretro/<platform>-toolchain:latest (aarch64-nextui-linux-gnu-gcc, must stay at max GLIBC_2.17, link libc+libm only).

**Status:** resolved

**Notes:** Docker 29.1.3 is installed on this machine, so the same build path used by build-fuse-tg5040.sh works.

### 4. What prior-art simulators are available and what do they provide?

**Recommended answer:** gbsim (simavr, GPL, partial) and Simbuino4Web (JS, complete, unlicensed) as references, not drop-in cores.

**User answer:** gbsim (github.com/33d/gbsim, cloned to /tmp/pi-github-repos/runtime-Oo8BnT/240f0644...): GPLv3, simavr-based, only ~716 lines in gbsim/ (main.c, pcd8544.c/.h, gb_keypad.c/.h, sdl_display.c), inputs ELF via libelf; README states sound, I2C, SD, EEPROM, gdb, brightness, battery, backlight do NOT work; last commit 2017. Simbuino4Web-patched (/home/willow/Arduino/Simbuino4Web-patched): JS, 6748 lines across AtmelProcessor.js (full AVR CPU, 1934), Loader.js (1551, FAT16 game loader), Bootloader.js (1362), Lcd.js (233, 84x48), SdDevice.js (212, read-only SPI: CMD0/8/16/17/23/55/58, no CMD24 writes), AudioPlayer, EEPROM, ADC, USART, SPI, HexDecoder (Intel HEX, loads bootloader at word 15360 = byte 0x7800); no LICENSE file and upstream Myndale/Simbuino shows no license evidence. No existing libretro core for Gamebuino found.

**Status:** resolved

**Notes:** License risk applies only to the Simbuino code path, not to simavr (BSD-3) / gbsim (GPLv3).

### 5. How does the libretro frontend side of a NextUI emulator pak get wired (launch.sh, logs, options, input)?

**Recommended answer:** minarch.elf + core .so in the pak, logs to $LOGS_PATH/$EMU_TAG.txt, options in .userdata/<platform>/<TAG>-<core>/minarch.cfg, binds in default.cfg.

**User answer:** launch.sh runs: HOME="$USERDATA_PATH"; cd "$HOME"; minarch.elf "$CORES_PATH/${EMU_EXE}_libretro.so" "$ROM" > "$LOGS_PATH/$EMU_TAG.txt" 2>&1 with CORES_PATH pointed at the pak folder. Core options land in .userdata/<platform>/GBUC-gbsim/minarch.cfg (per-game override: same folder, <game name>.cfg); bind lines in default.cfg (default-brick.cfg for Trimui Brick) drive the pad; minarch reads system/BIOS dir as $BIOS_PATH/$EMU_TAG, saves as $SAVES_PATH/$EMU_TAG, and builds the in-game Options menu from the core's own core-option list, so the core must expose its options via RETRO_ENVIRONMENT_SET_CORE_OPTIONS.

**Status:** resolved

**Notes:** Reference preset format taken from zxspectrum/presets/minarch.joystick.cfg.

### 6. What AVR/EEPROM details must the core model, and which are settled by the reference material?

**Recommended answer:** ATmega328 (non-P) 32KB flash / 2KB SRAM / 1KB EEPROM, 16MHz, game .hex loaded as a flash image.

**User answer:** Target ATmega328 (board is atmega328 @16MHz; simavr has cores/sim_mega328.c and gbsim ships include/avr/iom328.h + iom328p.h; use the 328 map, 32768-byte flash in 16-bit words, 2048-byte SRAM, 1024-byte EEPROM, fuse/boot section top 512B ignored). Games are Arduino builds, so the .hex is a full flash image loaded at 0x0000 (Intel HEX parsing replaces simavr's libelf ELF path, keeping the core libc/libm-only).

**Status:** resolved

**Notes:** Keeping libelf out of the link is required for the tg5040 GLIBC_2.17 constraint.

### 7. Which NextUI platforms does the first release target?

**Recommended answer:** tg5040 only first — matches the working zxspectrum toolchain path.

**User answer:** tg5040 only (Smart Pro / Brick)

**Status:** resolved

**Notes:** tg5050/h700 deferred; ghcr.io/loveretro/tg5040-toolchain:latest is the build image.

### 8. What should the libretro core be built on?

**Recommended answer:** simavr CPU + gbsim PCD8544/keypad glue with a new libretro front.

**User answer:** simavr CPU + behaviour ported from Simbuino4Web (LCD/audio/SD semantics)

**Status:** resolved

**Notes:** User chose the hybrid over the recommended pure-gbsim glue: simavr supplies ATmega328 CPU/timers/SPI/ioport/EEPROM, Gamebuino-specific LCD/audio/EEPROM behaviour is re-derived from Simbuino4Web. Consequence: code-provenance/licence question is now open (see round 2).

### 9. How should a selected .hex be booted?

**Recommended answer:** Direct load at 0x0000, no bootloader.

**User answer:** Direct load at 0x0000, no bootloader (Recommended)

**Status:** resolved

**Notes:** Bootloader/SD game browser is out of scope; NextUI's ROM list is the browser.

### 10. Which features are in scope for v1?

**Recommended answer:** LCD + grayscale + audio + EEPROM + SD read/write.

**User answer:** PCD8544 LCD (1-bit); 4-shade GRAY subframe blending; 4-channel timer2 PWM audio; 1KB EEPROM persistence

**Status:** resolved

**Notes:** Explicitly OUT of v1: SD card (read and write), battery/ADC, I2C/TWI, USART serial log, backlight/brightness. Unselected peripherals get stubs; core must not crash games that touch them.

### 11. How is the Gamebuino's micro SD card emulated?

**Recommended answer:** One shared FAT16 image next to the ROMs.

**User answer:** No SD card — report card-absent to games

**Status:** resolved

**Notes:** spi/SdDevice access returns card-absent (no card detect, reads fail cleanly). Dependent decision: how games must behave when they find no card (round 2).

### 12. What geometry should the core report to minarch?

**Recommended answer:** Native 84x48, let minarch scale.

**User answer:** Native 84x48, minarch scales it (Recommended)

**Status:** resolved

### 13. How should the library's 4-shade GRAY mode be handled?

**Recommended answer:** Blend LCD subframes into 4-level grayscale at 60 fps.

**User answer:** Blend LCD subframes into 4-level grayscale, 60 fps (Recommended)

**Status:** resolved

**Notes:** Exact subframe/timing model (per display.update vs wall-clock decoupling) is a round-2 question.

### 14. How faithful should audio be?

**Recommended answer:** Sample timer2 PWM pin events + resample.

**User answer:** Sample timer2 PWM pin events + resample (Recommended)

**Status:** resolved

**Notes:** PD3/timer2 PWM events from simavr's avr_timer -> sample stream -> resample to frontend rate.

### 15. Map the 7 Gamebuino inputs (dpad, A, B, C) how onto the pad?

**Recommended answer:** GB A=East, GB B=South, GB C=X, dpad+left stick.

**User answer:** GB A=East, GB B=South, GB C=X, dpad+left stick (Recommended)

**Status:** resolved

**Notes:** No Start/Select on Gamebuino; default.cfg needs no exotic binds.

### 16. What save/state model?

**Recommended answer:** State serialize + EEPROM/SD image persistence.

**User answer:** State serialize + EEPROM/SD image persistence (Recommended)

**Status:** resolved

**Notes:** CONFLICT to reconcile: SD is out of v1 scope, so persistence applies to EEPROM only. Details (path, naming, flush points) asked in round 2.

### 17. Timing/performance options?

**Recommended answer:** Full speed + core options (CPU%, turbo).

**User answer:** Full speed + core options (CPU%, turbo) (Recommended)

**Status:** resolved

**Notes:** Exact option list asked in round 2.

### 18. Which file types should the core accept?

**Recommended answer:** .hex only.

**User answer:** .hex only (Recommended)

**Status:** resolved

**Notes:** Own Intel HEX parser; keeps core libc/libm-only (no libelf).

### 19. What is the v1 acceptance corpus?

**Recommended answer:** The 6 local .hex in Simbuino4Web-patched/hex.

**User answer:** The 6 local .hex files in Simbuino4Web-patched/hex (Recommended)

**Status:** resolved

**Notes:** blocks.hex, a2k.hex, braverats.ino.hex, moumou.ino.hex, sndfx.ino.hex. (2026-11-21: one turn #14 title left the corpus — not a working app.)

### 20. Can you test on a NextUI device while I build?

**Recommended answer:** Yes, tg5040.

**User answer:** Yes — tg5040 (Smart Pro / Brick) (Recommended)

**Status:** resolved

### 21. Do you have a real Gamebuino Classic (84x48) to compare against?

**Recommended answer:** Browser calibration via Simbuino4Web if no hardware.

**User answer:** Yes, a real Gamebuino Classic available

**Status:** resolved

**Notes:** Use it for grey-level ramp, audio timbre, and speed calibration.

### 22. What should the repo ship?

**Recommended answer:** Core source + docker build script + make-pakz.sh + README (baseline) plus presets/media/overlays/host test harness.

**User answer:** Core source + docker build script + make-pakz.sh + README (Recommended)

**Status:** resolved

**Notes:** Explicitly excluded for now: minarch.cfg presets, Roms/.media art, Overlays/GBUC, host (x86_64) build + smoke-test script, multi-platform dist dirs, post.md-style user doc. Verification loop question follows in round 2.

### 23. Core and pak naming?

**Recommended answer:** GBUC.pak + gbsim_libretro.so + core name 'Gamebuino Classic'.

**User answer:** GBUC.pak, gbuc_libretro.so, core name 'Gamebuino Classic'

**Status:** resolved

**Notes:** launch.sh uses EMU_EXE=gbuc -> gbuc_libretro.so; minarch options dir becomes .userdata/tg5040/GBUC-gbuc/. Supersedes the gbsim-libretro.so naming assumed in discovery turn #5.

### 24. How should 'return to menu' work?

**Recommended answer:** Rely on NextUI's Menu button handled by minarch.

**User answer:** Let NextUI's Menu button exit the game (Recommended)

**Status:** resolved

### 25. What is the first deliverable to build?

**Recommended answer:** MVP core: HEX + CPU + LCD + input, cross-built .so.

**User answer:** MVP core: HEX + CPU + LCD + input, cross-built .so (Recommended)

**Status:** resolved

**Notes:** MVP acceptance bar asked in round 2.

### 26. How do we take Simbuino4Web behaviour, and under what licence does the core ship?

**Recommended answer:** Clean-room C re-derivation, MIT core.

**User answer:** Clean-room C re-derivation; MIT core (Recommended)

**Status:** resolved

**Notes:** Core code is original C; simavr stays unmodified BSD-3; no gbsim GPL code, no Simbuino JS translation. Strictness of 'clean-room' (how much Simbuino source may be read) asked in round 3.

### 27. What is a libretro frame when 4-shade GRAY blends LCD subframes?

**Recommended answer:** One libretro frame per game frame / display.update() sequence.

**User answer:** Blend subframes of one game frame into one 60fps output frame (Recommended)

**Status:** resolved

**Notes:** Gray visible rate drops to ~frame/4, matching hardware; frame pacing comes from the AVR's own timer0 millis()/timePerFrame logic.

### 28. Which core options should v1 expose in NextUI's in-game Options menu?

**Recommended answer:** CPU%, turbo, gray blend off, frameskip, audio enable+volume, LCD gray ramp, RNG seed, EEPROM reset, logging.

**User answer:** Audio enable + volume; LCD gray ramp / contrast calibration; RNG seed; Debug/trace logging to $LOGS_PATH/GBUC.txt

**Status:** resolved

**Notes:** CONFLICT with turn #17 (round 1 chose 'Full speed + core options (CPU%, turbo)') — CPU%, turbo, gray-off and frameskip were NOT selected here. Reconciled in round 3 (speed escape hatches).

### 29. Where does the 1KB EEPROM live and when is it flushed?

**Recommended answer:** $SAVES_PATH/GBUC/<rom>.eeprom with periodic flush.

**User answer:** $SAVES_PATH/GBUC/<rom>.eeprom + periodic flush (Recommended)

**Status:** resolved

**Notes:** Flush on state-save, on unload, and every ~10s of gameplay.

### 30. What goes into retro_serialize?

**Recommended answer:** Peripherals + LCD, no ROM bytes, version + ROM CRC header.

**User answer:** Peripherals + LCD, no ROM bytes, version+ROM CRC header (Recommended)

**Status:** resolved

**Notes:** State = AVR regs/SRAM/flash/EEPROM/ioport/timer/SPI/LCD/audio; header carries version + ROM CRC32+size; states from a different ROM are refused.

### 31. v1 has no SD. What must happen when a game touches SD?

**Recommended answer:** Graceful card-absent: reads fail, no crash, documented.

**User answer:** Pause the core and show 'SD not emulated' on screen

**Status:** resolved

**Notes:** CONFLICT: round 1 chose 'no SD, report card-absent', and the v1 acceptance bar requires all 6 test games to run full speed. A freeze breaks any acceptance game that touches SD. Reconciled in round 3.

### 32. What is the v1 acceptance bar on tg5040?

**Recommended answer:** All 6 test games at full speed: picture, gray, input, audio, EEPROM.

**User answer:** All 6 games full-speed: picture + gray + input + audio + EEPROM (Recommended)

**Status:** resolved

**Notes:** blocks, a2k, braverats, moumou, sndfx. SD-dependent features may report no card.

### 33. Add a host-side harness for iteration?

**Recommended answer:** Host x86_64 build + headless frame-hash smoke test.

**User answer:** Host build + headless frame-hash smoke test (Recommended)

**Status:** resolved

**Notes:** Supersedes the round-1 deliverables choice that excluded a host build; golden-reference policy asked in round 3.

### 34. How should 84x48 be presented?

**Recommended answer:** 84x48, 7:4, square pixels, no border.

**User answer:** 84x48, 7:4, square pixels, no border (Recommended)

**Status:** resolved

**Notes:** Scaling/shaders are left to NextUI settings.

### 35. Audio output parameters?

**Recommended answer:** 44.1 kHz mono, duty reconstruction + light low-pass.

**User answer:** 44.1 kHz mono, duty reconstruction + light low-pass (Recommended)

**Status:** resolved

**Notes:** Duty reconstructed from simavr timer2/PD3 PWM events (equivalent of Simbuino's OCR2B hook), mild RC+speaker low-pass, normalize to full scale.

### 36. Repo layout and how simavr is obtained?

**Recommended answer:** git submodule simavr + patches/ dir.

**User answer:** Vendored simavr source copy in-tree (self-contained, no submodules)

**Status:** resolved

**Notes:** Keep simavr's BSD-3 LICENSE/NOTICE in the vendored copy; core code MIT. Flat src/ layout, Makefile + build-tg5040.sh (docker) + make-pakz.sh + README.

### 37. Acceptance bar for the first milestone (MVP core)?

**Recommended answer:** blocks.hex + sndfx.ino.hex correct on tg5040, 1-bit, input, full speed.

**User answer:** blocks + sndfx correct on device, 1-bit, input, full speed (Recommended)

**Status:** resolved

**Notes:** CONFLICT: sndfx.ino.hex is a sound test, so 'sndfx correct' implies audio in MVP, which the MVP description defers. Reconciled in round 3.

### 38. CONFLICT: which speed escape hatches ship in v1 (round 1 wanted CPU%/turbo, round 2 dropped them)?

**Recommended answer:** CPU% + turbo + frameskip ladder, defaults 100%/off.

**User answer:** Keep round-2 list as-is: no speed knobs, accept the perf risk

**Status:** resolved

**Notes:** Supersedes round-1 turn #17. v1 core options = audio enable+volume, LCD gray ramp, RNG seed, debug logging only. No CPU%, no turbo, no frameskip. RISK: if tg5040 cannot sustain a 16 MHz ATmega328 the game will run slow with no user knob; revisit if device testing shows a shortfall.

### 39. CONFLICT: SD-freeze policy vs 'all 6 games run' acceptance bar.

**Recommended answer:** Keep freeze; replace any SD-dependent acceptance game.

**User answer:** Keep freeze; replace any SD-dependent acceptance game (Recommended)

**Status:** resolved

**Notes:** Policy: first SD access pauses the core and draws 'SD not emulated' on the LCD + logs it. Early in the build, check SD usage of blocks/a2k/braverats/moumou/sndfx and substitute any SD-dependent title so the playable corpus stays full.

### 40. CONFLICT: MVP defers audio but MVP acceptance games included the sndfx sound test.

**Recommended answer:** MVP = blocks + a2k (no audio); sndfx validates audio later.

**User answer:** MVP = blocks + a2k (no audio); sndfx validates audio later (Recommended). 2026-11-21: the second audio-validated title was dropped from the corpus — not a working app.

**Status:** resolved

**Notes:** Milestone 1 = 1-bit picture + input + full speed on device. Milestone 2 = gray + audio (sndfx) + EEPROM persistence.

### 41. How strict is 'clean-room'?

**Recommended answer:** Pragmatic: may read reference source for behaviour; original C only.

**User answer:** Pragmatic: may read Simbuino/gbsim source for behaviour; original C only (Recommended)

**Status:** resolved

**Notes:** Datasheets (PCD8544, ATmega328) + reading gbsim/Simbuino4Web for behaviour is allowed; no copied code, no translated JS, no GPLv3-derived code in the MIT core.

### 42. Golden reference for the host frame-hash smoke test?

**Recommended answer:** Self-generated snapshots after eyeball approval.

**User answer:** Self-generated snapshots after eyeball approval (Recommended)

**Status:** resolved

**Notes:** Approve frames once (device + real Gamebuino + Simbuino4Web in browser), commit hashes, later diffs = regressions.

### 43. How far does packaging go?

**Recommended answer:** Local nextui.gbuc.tg5040.pakz + README only.

**User answer:** Local .pakz + README only (Recommended)

**Status:** resolved

**Notes:** No Pak Store metadata, no NextUI docs/wiki PR in this scope.

### 44. After saving the design, what should happen next?

**Recommended answer:** Start implementing the MVP core now.

**User answer:** Start coding the MVP core now (Recommended)

**Status:** resolved

**Notes:** MVP scope: repo skeleton, vendored simavr, Intel HEX loader, libretro glue, PCD8544 1-bit LCD, input, Makefile + docker tg5040 build + make-pakz.sh + README + host smoke test.

### 45. What licence does simavr carry (assumed BSD-3 in earlier discovery)?

**Recommended answer:** Verify before choosing the engine/licence path.

**User answer:** simavr is GPLv3 (COPYING = GNU GPL v3; per-file headers in the vendored copy say GPLv3; Debian packaging for simavr confirms GPL). My earlier 'BSD-3' assumption was wrong, so linking vendored simavr into gbuc_libretro.so makes the whole core GPLv3 - this conflicts with decision #26 (MIT core).

**Status:** resolved

**Notes:** Evidence: gbsim clone simavr/sim/sim_avr.h header text; buserror/simavr COPYING = GPLv3; Debian copyright file. Drives open decision OD-1.

### 46. What does Myndale/Simbuino (the MIT simulator the user pointed at) provide?

**Recommended answer:** Assess it as the MIT-licensed engine source.

**User answer:** Myndale/Simbuino is MIT-licensed (LICENSE.TXT = MIT, Mark Feldman 2014-2015) and is the most complete Gamebuino emulator available: C#/WPF .NET 4.5 with Simbuino.Emulator = 4134 lines covering a full ATmega328 opcode set (118 opcode-decorated handlers: adc...xch, incl. spm/wdr/sleep/des/fmul), cycle-accurate Timer0/Timer1 via NextTimerEvent, single-pending-flag interrupts, observable IO-register bus (MemoryMappedRegister/ObservableRegister), EEPROM 1024, SPI master (SPDR/SPCR/SPSR), PCD8544 LcdDevice with RST/CE/DC hooks, read-only SD (CMD0/8/16/17/23/55/58), ADC (battery ch6 = 0x308, ambient ch7 = 0), USART, HexDecoder, FlagsRegister, and Simbuino4Web is its HTML5 port shipped inside the same MIT repo. Limits from its own TODO.TXT: no Timer2 PWM modes (audio is taken from OCR2B register writes), no SD writes, no watchdog/sleep/power management, no external interrupts, no i2C, ADC hard-coded, no bootloader. It is C#/.NET, so it cannot run on tg5040 - it must be ported to C. Its reference/ folder also ships the primary sources we need: ATmega328P datasheet, AVR instruction set, Nokia5110 datasheet, Gamebuino R2 schematics, SD card spec.

**Status:** resolved

**Notes:** Resolves the earlier 'Simbuino unlicensed' risk: Simbuino (C#) and Simbuino4Web (JS) are MIT, so a Simbuino-derived core can ship MIT. Vendored clone: /tmp/pi-github-repos/runtime-Oo8BnT/221a79b21900a293b3cebb19b08d2e33908a5275cdbf19d212d35bc3a74ce08f

### 47. What is the authoritative Gamebuino Classic pin map the core must emulate?

**Recommended answer:** Derive it from the Gamebuino R2 schematic, cross-checked with Simbuino and gbsim.

**User answer:** From reference/Gamebuino_r2_schematics.pdf (text-extracted), cross-checked with Simbuino Buttons.cs/LcdDevice.cs/SdDevice.cs and gbsim main.c:226-245: LCD SCR RST = PC0, SCR CE/CS = PC1, SCR DC = PC2, MOSI = PB3, MISO = PB4, SCK = PB5; SD card ENABLE (CS) = PB2 (SS); SOUND PWM = PD3 (OC2B); BACKLIGHT = PD5 (OC0B); buttons: LEFT = PB0, UP = PB1, B = PD2, A = PD4, DOWN = PD6, RIGHT = PD7, C = PC3 (all active-low to GND with pull-ups); battery on ADC ch6, ambient light ch7; I2C on PC4/PC5. No Start/Select buttons exist.

**Status:** resolved

**Notes:** gbsim keydefs match Simbuino exactly, so the map is triple-confirmed. Written into doc/plan.md section 2.

### 48. How does the Gamebuino-Classic library actually produce its 4-shade GRAY?

**Recommended answer:** Determine the real mechanism before designing the LCD blend.

**User answer:** It is dithering, not VOP-modulated subframes: utility/Display.cpp ENABLE_GRAYSCALE uses g = y ^ frameCount with (sx ^ g) & 1 checkerboard placement, and the bitmap encoder encodes the 4 shades as 1-of-4 / 2-of-4 / 3-of-4 pixel density. Simbuino/Simbuino4Web have no gray support at all (they render 1-bit). So the core renders the 1-bit stream exactly and gets the 4-level appearance from a temporal blend of the last N frames (N from the gray-ramp core option) emulating panel persistence + eye integration, plus VOP/contrast mapping for per-frame brightness changes.

**Status:** resolved

**Notes:** Mechanism correction to decision #27 (visual goal unchanged). Documented in doc/plan.md section 6.4.

### 49. Where is the implementation plan written?

**Recommended answer:** doc/plan.md in the project.

**User answer:** Written to /home/willow/prj/nextui/gamebuino-classic-libretro/doc/plan.md - scope, hardware/pin map, interview decisions, licence/provenance matrix with engine options A-E, architecture and repo layout, 12 module specs (ihex, cpu, board/keys, lcd, audio, eeprom, sd stub, stubs, input, core options, state format, libretro API), pak packaging + launch.sh, build with GLIBC_2.17/NEEDED audits, milestones M0-M5, verification (host frame-hash harness, perf gate, device checklist, SD audit, real-hardware calibration), 12-item risk register, open decision OD-1, evidence appendix.

**Status:** resolved

**Notes:** Plan is engine-agnostic behind board.h so OD-1 only touches src/cpu/ and the board adapter.

### 50. OD-1: which engine + licence path for gbuc_libretro.so — A port Simbuino C#→C11, B port Simbuino4Web JS→C11, C simavr + clean-room glue, D hybrid simavr + Simbuino behaviour, E clean-room CPU from scratch?

**Recommended answer:** Option A: port Myndale/Simbuino's C# Simbuino.Emulator to C11; core ships MIT with attribution; no simavr/gbsim code in the tree.

**User answer:** Yes — Option A (MIT): port Myndale/Simbuino's C# Simbuino.Emulator to C11; core ships MIT with Simbuino LICENSE.TXT + NOTICE attribution; no simavr/gbsim code in the tree.

**Status:** resolved

**Notes:** Supersedes turns #8/#25 (simavr hybrid/vendored) and closes risk R3. Consequences: MIT→MIT translation is allowed (turn #39's clean-room strictness now applies only to GPL sources, which are read-only references, never linked/copied); vendor/simbuino/ is reference-only, never compiled and not shipped in the .pakz; core ships LICENSE (ours) + LICENSE.TXT (Simbuino verbatim) + NOTICE + THIRD-PARTY.md provenance table. Written into doc/plan.md §4, §5, §6.2, §12.

### 51. CONFLICT #17 vs #38 reconciled how: which speed escape hatches ship in v1 core options?

**Recommended answer:** Ship the four round-2 options only (audio enable+volume, gray ramp, RNG seed, logging); add gbuc_cpu_speed + gbuc_turbo only if the M1 aarch64 perf spike shows tg5040 cannot sustain 16 MHz; frameskip stays out.

**User answer:** Yes — contingency only: ship the four core options now; add gbuc_cpu_speed (10/25/50/75/100 %) + gbuc_turbo (bound to L2) only if the M1 aarch64 perf spike shows tg5040 cannot sustain 16 MHz; frameskip stays out.

**Status:** resolved

**Notes:** Resolves the #17/#38 conflict without pre-emptively overriding the round-2 option list. M1 gains a perf-spike acceptance gate (AVR cycles/s on host + device, blocks.hex/a2k.hex) that decides whether the contingency fires. Risks R1/R4 carry it; §10.2 is the measurement, README records the numbers.

## Agreed Decisions

- Target hardware fixed: ATmega328(P) @16 MHz, 84x48 PCD8544 SPI LCD, Timer2/OC2B PWM audio on PD3, 1 KB EEPROM, 7 inputs (dpad+A/B/C, no Start/Select); authoritative pin map from Gamebuino R2 schematic (PC0 RST, PC1 CE, PC2 DC, PB2 SD CS, PB3/4/5 SPI, PB0/PB1/PD2/PD4/PD6/PD7/PC3 buttons active-low).
- Tag GBUC is free in NextUI 20261013-0-all; pak mirrors the zxspectrum precedent: Emus/tg5040/GBUC.pak/{launch.sh,gbuc_libretro.so,default.cfg} with CORES_PATH=$(dirname "$0"), Roms/Gamebuino Classic (GBUC)/, Bios/GBUC/, minarch options in .userdata/tg5040/GBUC-gbuc/minarch.cfg, shipped as nextui.gbuc.tg5040.pakz; tg5040 only.
- Engine + licence (OD-1, turn #50): Option A — port Simbuino C# (AtmelProcessor/AtmelContext/FlagsRegister/MemoryMappedRegister/timers/LCD/SPI/EEPROM/ADC/HexDecoder) to flat C11 behind board.h. Core ships MIT with Simbuino LICENSE.TXT + NOTICE + THIRD-PARTY.md. No simavr (GPLv3) and no gbsim (GPLv3) code: read-only behaviour references, never linked, copied, translated, compiled or shipped.
- Translation from MIT Simbuino is allowed; the strict clean-room rule (#26/#39) now applies only to GPL sources, which stay outside the tree. vendor/simbuino/ is a reference copy only.
- v1 scope: Intel HEX .hex loaded at 0x0000 (no bootloader), 1-bit PCD8544 84x48 native geometry (7:4, square pixels, no border), 4-level gray via temporal blend of dithered frames + VOP contrast mapping, 44.1 kHz mono audio from OCR2B duty reconstruction + low-pass, 1 KB EEPROM at $SAVES_PATH/GBUC/<rom>.eeprom with periodic flush, savestates with version + ROM CRC32 header (states from another ROM refused), .hex only (own parser, no libelf).
- Out of v1: SD card (read and write), battery/ADC, I2C, USART, backlight/brightness, tg5050/h700 builds, .media art, overlays, presets, Pak Store submission.
- SD policy: first active CS on PB2 pauses the core, draws 'SD not emulated / press Menu to return', logs one line; M1 audits the corpus for SD usage and substitutes SD-dependent titles so 6 playable acceptance games remain.
- Core options: gbuc_audio_enabled/volume, gbuc_lcd_gray_blend/contrast_ramp, gbuc_rng_seed, gbuc_logging. No frameskip. CPU % + turbo only via the turn #51 contingency (added only if the M1 aarch64 perf spike shows tg5040 cannot sustain 16 MHz).
- Input: GB A=JOYPAD_A(East), B=JOYPAD_B(South), C=JOYPAD_X(North), dpad+left stick; explicit default.cfg binds; Menu button (front overlay) exits via minarch.
- Milestones M0-M5 with acceptance bars: M0 packaging/GLIBC_2.17/NEEDED audits + GBUC-gbuc options dir proof; M1 MVP = blocks.hex + a2k.hex at full speed on device (1-bit + input) plus a perf spike; M2 gray + audio (sndfx) + EEPROM; M3 SD policy + full corpus; M4 options/robustness; M5 release .pakz + README. Verification: host x86_64 build + headless frame-hash smoke test with self-generated golden snapshots, perf gate (AVR cycles/s >= 16 M on tg5040), device checklist, SD audit, real-Gamebuino calibration.
- Build: host make + docker ghcr.io/loveretro/tg5040-toolchain:latest, libc+libm only, max GLIBC_2.17, no libelf/SDL/pthreads; repo ships core source + build-tg5040.sh + make-pakz.sh + README.

## Open Risks

- R1: tg5040 may not sustain 16 MHz AVR emulation with the ported interpreter, and v1 ships no speed knobs by default — mitigated by the M1 perf-spike gate (AVR cycles/s on host + device, blocks.hex/a2k.hex) and the turn #51 authorisation to add gbuc_cpu_speed + gbuc_turbo if the measurement falls short.
- R4: C#-to-C port could stay too slow on cortex-a53 if object-style indirection survives the port; requires the flat C design (no virtual dispatch/boxing in the inner loop) and early profiling.
- R2 provenance hygiene: MIT attribution obligations (LICENSE.TXT verbatim, NOTICE, THIRD-PARTY.md per-file mapping) must be shipped; any accidental simavr/gbsim code in the tree would make the core a GPL combined work.
- R5 pull-up/input semantics (PIN = DDR ? OUT : (PORT ? (pull && !key) : !key)) must be verified with blocks.hex on device.
- R6/R7 gray appearance and audio timbre are calibrations against a real Gamebuino, not derivable from the simulators (Simbuino renders 1-bit only).
- R8 SD-dependent games become unplayable in v1 (freeze + notice only); SD read-only is the natural follow-up milestone.
- R11 minarch core-options directory naming (GBUC-gbuc) must be confirmed on device at M0.
- R12 Simbuino's own gaps (Timer2 PWM modes, SD writes, watchdog/sleep, external interrupts, I2C, spm semantics, bootloader) must be stubbed deterministically and listed in the README compatibility table.

## Next Decision Needed

None blocking — OD-1 is resolved and all interview decisions are recorded. Next action is execution: git init + LICENSE/LICENSE.TXT/NOTICE/THIRD-PARTY.md + vendor/simbuino reference copy, then M0 packaging spike, then the M1 CPU port with its perf-spike measurement (which is the only thing that can trigger the turn #51 contingency).
