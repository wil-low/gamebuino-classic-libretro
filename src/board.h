/* GBUC — board: pin map, ioport model, frame/step budget (plan.md §6.3, §5, §2)
 *
 * MIT — Gamebuino Classic (GBUC) libretro core, Copyright (c) 2026 Andrii Ivushkin.
 * See LICENSE (MIT), NOTICE and THIRD-PARTY.md.
 *
 * Derived work (plan.md §4, OD-1 Option A). The keypad -> (port, pin) map is
 * Myndale/Simbuino's (Simbuino.Emulator/Buttons.cs, MIT, Copyright (c)
 * 2014-2015 Mark Feldman), matching the Gamebuino R2 schematics
 * (vendor/simbuino/reference/, plan.md §2). The ioport *model* here is ours:
 * plan.md §6.3's open-collector + pull-up rule, re-derived from the ATmega328P
 * datasheet's port section, replacing upstream's direct pin-level drive
 * (Buttons.cs "ReadRegister[bit] = value ? 0 : 1", which ignores DDR and the
 * pull-up). See THIRD-PARTY.md "C# source -> C module".
 *
 * plan.md §6.2 puts the pin map, the LCD/SPI/audio/EEPROM wiring and the
 * frame/step budget HERE, so that the CPU modules stay engine-agnostic and a
 * future engine swap (turn #51 contingency) is a board.c-sized change.
 *
 * What is wired at this unit (plan.md §9 M1):
 *   - PINB/PINC/PIND computed from DDRx/PORTx + the key switch masks (§6.3,
 *     risk R5);
 *   - the frame budget: 266 666 AVR cycles per libretro frame, stepped in
 *     4096-cycle slices (§5);
 *   - the timer scheduler attached (src/timer.c);
 *   - the PCD8544 panel: SPI MOSI bytes + the PC0/PC1/PC2 control lines (§6.4).
 *     src/bus.c is a CHAIN per address+direction (plan2-port P0.2), so the ioport
 *     model, the panel, the SPI model and diag's counters each subscribe to the
 *     port bytes they need; board.c attaches its own mirror first and is no longer
 *     a fan-out dispatcher. See THIRD-PARTY.md.
 * What is NOT in board.c: the §6.11 state body (plan2-port P5). The EEPROM **file** (§6.6, plan2-port §4 P2 unit 2)
 * lives in src/eeprom.c + src/libretro.c, not here. What IS attached here: the ADC stub
 * (§6.8), the USART0/Serial model (§6.8, plan2-port P1), the EEPROM model (§6.6, P2),
 * the audio model (§6.5, plan2-port §4 P3 unit 1: it subscribes to OCR2B and drains in
 * the host's frame loop) and the PCD8544 panel + SPI model (plan2-port P0.1). The
 * read-only SD card (plan.md §6.7 + plan2-port §4 P4b) is HERE as a second SPI
 * subscriber with its own PB2/DDRB hooks: upstream's SdDevice subscribes to the same
 * event list (SdDevice.cs:34) and reads its own CS bit (SdDevice.cs:57).
 */
#ifndef GBUC_BOARD_H
#define GBUC_BOARD_H

#include <stdint.h>

#include "ctx.h"    /* struct gbuc_ctx, the GBUC_IO_* data addresses */
#include "diag.h"   /* struct gbuc_diag, the stub-touch counters (see diag.h) */
#include "input.h"  /* struct gbuc_keys, GBUC_PORT_B/C/D */
#include "lcd.h"    /* struct gbuc_lcd, the PCD8544 model (plan.md §6.4) */
#include "spi.h"    /* struct gbuc_spi, the SPI model (plan2-port P0.1) */
#include "usart.h"  /* struct gbuc_usart, the USART0/Serial model (plan2-port §4 P1) */
#include "eeprom.h" /* struct gbuc_eeprom, the EEPROM model (plan.md §6.6, plan2-port §4 P2) */
#include "sd.h"     /* struct gbuc_sd, the READ-ONLY card (plan.md §6.7, plan2-port §4 P4b) */
#include "twi.h"    /* struct gbuc_twi, the TWI/I2C master with no subscribers (plan.md §12 OD-28) */
#include "audio.h"  /* struct gbuc_audio, the OCR2B sound model (plan.md §6.5, plan2-port §4 P3) */
#include "settings.h" /* the SETTINGS_PAGE 0x7780..0x77FF (plan.md §12 OD-12, plan2-port §2 D32) */

/* plan.md §5 frame budget: 16 MHz AVR / 60 fps = 266 666 cycles per frame,
 * stepped in 4096-cycle slices so the LCD/audio side effects drain as they
 * occur. No turbo multiplier: turn #51 authorises gbuc_cpu_speed/gbuc_turbo
 * only after a measured tg5040 number below 16 M cycles/s (plan.md §10.2,
 * risk R1) and none is recorded. */
#define GBUC_CYCLES_PER_FRAME 266666u
#define GBUC_SLICE_CYCLES        4096u

/* GBUC_PIN_IDLE_LOW — plan2-port §2 D4 + §3 P0.4: the level of an INPUT bit that no
 * keypad key occupies (an "idle" bit: PB2..PB5, PC0..PC2, PC4..PC7, PD0/PD1/PD3/PD5).
 *
 * 0 (default, hardware-faithful, plan.md §6.3 + risk R5): the Gamebuino keypad is wired
 *   for internal pull-ups and plan.md §6.3 models a released input as high, so an idle
 *   input reads 1. Real Gamebuino input lines that are not keys are either outputs
 *   (PB2 CS, PB4 MOSI, PB5 SCK, PC0/1/2 panel lines, PD5 speaker) or externally pulled
 *   (PC4/PC5 SDA/SCL, PD0/PD1 RX/TX) — nothing on this console floats low.
 * 1 (golden parity): upstream's PINx bytes live in a zeroed register file, and the ONLY
 *   writer of an input bit is Buttons: Reset() writes 1 to exactly the seven key bits and
 *   nothing else (Buttons.cs:33-42), AtmelRegisters.cs:41-42 mirrors only the OUTPUT bits
 *   on a PORT write. So a released board reads PINB=0x03 PINC=0x08 PIND=0xD4 and every
 *   other input bit is 0, i.e. a floating line in golden reads 0 == "pressed". That is
 *   the axis doc/simulation-flaws.md §F3 ("a direction line that reads as pressed
 *   suppresses the auto-drop") lives on, so the level is a knob, measured on both sides.
 *
 * Measured 2026-11-24 (plan.md §13, progress.txt): tests/board_test stage 12 sweeps every
 * (DDRx, PORTx, keys) combination on all three ports and asserts the exact XOR against
 * the upstream formula for both knob values; the corpus census is diag's `pin` column.
 * Key bits behave identically under both values (released 1 / pressed 0): the knob moves
 * only the idle bits. */
#ifndef GBUC_PIN_IDLE_LOW
#define GBUC_PIN_IDLE_LOW 0
#endif

struct gbuc_board {
	struct gbuc_ctx ctx;      /* the machine: flash/SRAM/EEPROM/io/PC/SP/cycles */
	struct gbuc_keys keys;    /* closed-switch masks per port (§6.3) */
	struct gbuc_lcd lcd;      /* the PCD8544 panel (plan.md §6.4) */
	struct gbuc_spi spi;      /* SPI: SPDR/SPSR/SPCR + the MOSI fan-out (spi.h) */
	struct gbuc_usart usart;  /* USART0: UCSR0A/UCSR0B/UDR0 + the TX log (usart.h) */
	struct gbuc_eeprom eeprom; /* EEPROM: EECR handshake + the 1 KB array (eeprom.h) */
	struct gbuc_audio audio;  /* audio: the OCR2B write stream -> 735 samples/frame */
	struct gbuc_sd sd;      /* the read-only SD card: PB2 CS + the image blocks
	                     * (plan.md §6.7, plan2-port §4 P4b, doc/sdcard.md) */
	struct gbuc_twi twi;    /* TWI/I2C master, no subscribers: TWCR/TWSR/TWDR/TWAR + the TWI
	                     * vector (plan.md §12 OD-28 — the axis that pinned B-Rally in twi.c) */
	struct gbuc_diag diag;    /* counters only: EEPROM/ADC/SD CS/USART touches */

	/* Frame/clock counters. cycles_ran is the plan.md §10.2 perf numerator:
	 * speed = cycles_ran / (wall_seconds * 16 000 000). */
	uint64_t cycles_ran;
	uint64_t frames_ran;
	uint64_t slices_ran;
	uint64_t stalls;          /* frames that ended on a halt (ctx->halted) */

	uint8_t pin_level[3];     /* last computed PINB/PINC/PIND (§6.3) */
	int stall_logged;         /* log the halt once, not every frame */
	int loader_shim;          /* plan.md §12 OD-10: answer the LOADER vector with our ret */

	/* plan.md §12 OD-12: the SETTINGS_PAGE policy, the same shape as loader_shim - a
	 * 128-byte page is applied by gbuc_board_load_flash() to EVERY image, so the dev
	 * probes and the device run the same machine. settings_valid = 0 (the memset default,
	 * and gbuc_board_init()'s state) is the erased page: token 0xFFFF != 0xC001, so the
	 * library's settingsAvailable() is false and every title runs on its compiled
	 * defaults - the shape the golden engine is in, and the gate baseline (§10.1). */
	int settings_valid;
	uint8_t settings_page[GBUC_SETTINGS_SIZE];
	struct gbuc_settings_census settings_census;   /* the last apply's counts */
};

/* Build one Gamebuino Classic board: ctx_init -> timer hooks -> ioport hooks
 * -> the LCD/SPI hooks -> the initial pin levels. gbuc_ctx_init zeroes the hook
 * tables, so the
 * models MUST attach after it (src/ctx.c's reset note); gbuc_board_reset()
 * keeps them. */
void gbuc_board_init(struct gbuc_board *b);

/* plan.md §6.1: pack the 32 KB image into the machine and reset (reset keeps
 * the hooks attached here). */
void gbuc_board_load_flash(struct gbuc_board *b, const uint8_t *image,
	uint32_t count);

/* PC = 0, SP = RAMEND, keys released, counters and pin levels re-seeded. */
void gbuc_board_reset(struct gbuc_board *b);

/* plan.md §12 OD-10 — the Gamebuino LOADER vector (flaws §F12/§F14).
 *
 * The Gamebuino library reaches the loader through a function pointer FIXED at flash
 * WORD 0x3FFE (byte 0x7FFC, in the ATmega328P boot section): the code shape is
 * `ldi r30,0xFE / ldi r31,0x3F / icall` = words EFEE E3FF 9509 (icall is 0x9509, the
 * corpus bytes are 09 95; avr-objdump decodes them as icall). With bootlen=2048
 * that word IS the chip's reset vector, and on a real console it is `1A CD` =
 * `rjmp .-1484` -> byte 0x7A0A, i.e. the loader code (measured 2026-11-28 in
 * ~/Arduino/hardware/gamebuino/bootloaders/gamebuino_boot/gamebuino_boot.hex, byte-
 * identical over 0x7800..0x7FFF - 2048/2048 - to the golden reference's Bootloader.js).
 * A plain game .hex leaves the vector erased (0xFFFF), so the icall lands on an
 * illegal word and the app dies inside Gamebuino::changeGame() - measured: the idiom
 * is in blocks at byte 0x1CD0, in a2k at 0x1774 and in 101STARS at 0x471A; braverats
 * and sndfx have none and run app-only, so this is decided PER ROM, never per pak.
 *
 * gbuc_board_loader_shim() writes OUR OWN `ret` (word 0x9508) into the vector when it
 * is erased: "no LOADER present", the case the library itself handles (its own string
 * "No SD card or no LOADER.HEX"). Measured 2026-11-28 at 600 frames
 * (tests/hostview build/gbuc_libretro.so tests/games/<rom> 600 /tmp/hvout 8
 * --opts gbuc_loader=shim|bios|off, the menu-era build; the axis is now the GBUC_LOADER_SHIM
 * build knob): shim lifts blocks and a2k from a halt (lit 223)
 * to 600 live frames (lit 439), moumou/braverats/sndfx run in every mode, 101STARS
 * stays lit=0 in all three (its path never reaches the vector in 600 frames).
 * The real bootloader image is GPL-2.0+ (Optiboot derived): GBUC embeds and ships none
 * of its bytes - the user's file in Bios/GBUC/ (plan.md §7) is the only loader path. */
#define GBUC_LOADER_VECTOR 0x3FFEu     /* word address; byte address 0x7FFC */

/* The shim default (plan.md §12 OD-10): 1 = a board answers the vector with our own ret
 * whenever a loaded image leaves it erased; 0 = the pre-OD-10 behaviour (erased vector,
 * the app that calls it lands on 0xFFFF). It is a BUILD knob, not a menu option since
 * plan.md §12 **OD-14** (2026-11-30): the measuring stick is
 * `make EXTRA_CFLAGS=-DGBUC_LOADER_SHIM=0` (wipe build/obj first). */
#ifndef GBUC_LOADER_SHIM
#define GBUC_LOADER_SHIM 1
#endif

/* 1 = this image contains the loader-call idiom; *at_byte = its byte address. */
int gbuc_board_find_loader_call(const struct gbuc_board *b, uint16_t *at_byte);

/* plan.md §12 OD-26 (owner ruling 2026-12-05, "full path", no bootloader image): the boot-section
 * write routine. gbuc_board_loader_shim() installs our own routine (bios/gbuc_boot_shim.S, generated
 * into bios/boot_shim_bytes.h) into ERASED flash words, together with the rjmp entry at the erased
 * slot 0x3FFD and the `ret` at 0x3FFE that OD-10 already answered. It is the same install rule as the
 * vector shim: an image that carries its own boot section keeps it, word by word.
 *   1  shipped: slot + body installed where erased (the §F20 path: COMMUNIT's song reaches flash)
 *   0  measuring stick: the OD-10 shape only — slot 0x3FFD left erased, the answer is the 0x3FFE `ret`
 * Build knob, not a menu option (plan.md §12 OD-14): `make EXTRA_CFLAGS=-DGBUC_BOOT_SHIM=0`, with the
 * object trees wiped. */
#ifndef GBUC_BOOT_SHIM
#define GBUC_BOOT_SHIM 1
#endif

/* plan.md §12 OD-12 — the SETTINGS_PAGE (app-space flash 0x7780..0x77FF, the last 128 bytes
 * of the app region; the library's SETTINGS_PAGE = 0x7800-128, settings.c:48).
 *
 * Every corpus ROM reads it at gb.begin(): the library's readSettings() checks the token word
 * at 0x7780 against 0xC001 and, when it matches, loads contrast / backlight / ambient light /
 * volume / start-menu timer / battery thresholds out of the page (Gamebuino.cpp:533-565);
 * otherwise it uses the constants compiled into that game. Measured 2026-11-26: **13 sites per ROM**
 * — the token test at 0x7780 plus the twelve field reads at 0x7796..0x77A6 (word addresses of the
 * first: blocks 0x1300, a2k 0x0DD6, braverats 0x185E, moumou 0x1633, sndfx 0x06F9, 101STARS 0x24F5) —
 * and no getDefaultName() site (K = 0x8B) in any of them, so none reads the player name at offset 11.
 *
 * The page is written by SETTINGS.HEX, an APP, and a plain game .hex leaves it erased. OD-12 shipped
 * the defaults page (the owner's "just put defaults into RAM"), so retro_load_game() calls this with
 * gbuc_settings_defaults; page == NULL is the erased page, which is what the dev probes and the
 * frame-hash harness run. Call it BEFORE gbuc_board_load_flash() (the flash load is what rebuilds
 * the window, the same rule the shim follows). The apply rule is per byte (an app big enough to reach 0x7780 owns those
 * bytes: settings.h). The page SURVIVES gbuc_board_reset() because it is flash
 * (gbuc_ctx_reset() does not touch flash[]) - a reset on real hardware keeps it too, which is
 * why a title's settings survive a reboot. */
void gbuc_board_set_settings_page(struct gbuc_board *b, const uint8_t *page);

/* The last apply's counts (placed / kept_app / token); zeroed before any apply. */
const struct gbuc_settings_census *gbuc_board_settings_census(const struct gbuc_board *b);

/* Reporting only (the gbuc_board_find_loader_call precedent): how many sites in this image
 * load 0x77xx into Z, and the first site's WORD address. Never changes the machine. */
int gbuc_board_find_settings_read(const struct gbuc_board *b, uint16_t *first_word);

/* 1 = the vector was erased and now holds our `ret`; 0 = a loader image owns it. */
int gbuc_board_loader_shim(struct gbuc_board *b);

/* Publish this frame's key state (plan.md §6.9, one poll per frame) and
 * recompute every PIN byte. */
void gbuc_board_set_keys(struct gbuc_board *b, const struct gbuc_keys *keys);

/* Run the CPU for exactly one libretro frame's budget (§5 loop:
 * while (budget) { n = min(budget, 4096); cpu_run(n); }).
 *
 * Returns the cycles actually emulated. A slice can return 0 with a healthy
 * machine, because src/cpu.c keeps Simbuino's Step() convention: servicing an
 * interrupt charges the latency inside step() and returns 0, and gbuc_cpu_run
 * breaks its loop there. Only ctx->halted means halted (plan.md §9 M4), and a
 * halted core keeps producing frames. See stalls.
 */
uint64_t gbuc_board_run_frame(struct gbuc_board *b);

/* Accessors: the frame loop and the M2/M3 device models take the machine here. */
struct gbuc_ctx *gbuc_board_ctx(struct gbuc_board *b);
uint8_t gbuc_board_pin_level(struct gbuc_board *b, int port);
uint64_t gbuc_board_cycles_ran(const struct gbuc_board *b);

/* plan.md §6.4: the panel model, and the per-frame paint of the 1-bit stream
 * into an 84x48 0RGB1555 buffer (`white` = gbuc_options_white_level()). */
struct gbuc_lcd *gbuc_board_lcd(struct gbuc_board *b);
void gbuc_board_compose(struct gbuc_board *b, uint16_t *fb, int white);

/* The panel's control lines are PC0/PC1/PC2 (plan.md §2) and board.c's PORTC hook
 * is what feeds them (gbuc_lcd_port_write). There is exactly one map: see the
 * note in lcd.h on why (measured 2026-11-21). */
/* The stub-touch counters (diag.h). Counters only - they never change what the
 * guest sees, so adding them cannot mask or cause a game bug. */
struct gbuc_diag *gbuc_board_diag(struct gbuc_board *b);

/* The USART0/Serial model (plan.md §6.8, plan2-port §4 P1): the TX character
 * count and the collected TransmitLog. */
struct gbuc_usart *gbuc_board_usart(struct gbuc_board *b);

/* The EEPROM model (plan.md §6.6, plan2-port §4 P2): the read strobes, the writes
 * that landed, the EEMPE-guard rejections, the busy polls and the EERDY raises. */
struct gbuc_eeprom *gbuc_board_eeprom(struct gbuc_board *b);

/* The read-only card model (plan2-port §4 P4b). src/libretro.c points it at
 * <save dir>/SDCARD.IMG (plan.md §6.6's directory, doc/sdcard.md's shared-image
 * shape) and pushes the gbuc_sd_enabled switch onto it; tests/probe_* use
 * --sdimg= for the same thing through gbuc_sd_set_path(). */
struct gbuc_sd *gbuc_board_sd(struct gbuc_board *b);

/* plan2-port §4 P5 (plan.md §6.11): re-attach every model's bus hooks WITHOUT resetting
 * a model. A save-state restore needs exactly this: the payload carries no pointers
 * (ctx.h's save-state note), so the chains are rebuilt the way board.c builds them at
 * init/reset. Idempotent on a live machine (plan2-port P0.2: a (hook, user) pair
 * already in the chain is a no-op, only a FULL chain refuses). */
void gbuc_board_hooks_attach(struct gbuc_board *b);

/* The audio model (plan.md §6.5, plan2-port §4 P3): the OCR2B write stream, the
 * per-frame sample fill and its census. The host calls gbuc_audio_frame() with it
 * after gbuc_board_run_frame(), on the frame's own cycle window. */
struct gbuc_audio *gbuc_board_audio(struct gbuc_board *b);

#endif /* GBUC_BOARD_H */
