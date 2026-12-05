/* GBUC — PCD8544 / Nokia 5110 display (plan.md §6.4)
 *
 * MIT — Gamebuino Classic (GBUC) libretro core, Copyright (c) 2026 Andrii Ivushkin.
 * See LICENSE (MIT), NOTICE and THIRD-PARTY.md.
 *
 * Derived work (plan.md §4, OD-1 Option A) of Myndale/Simbuino's
 * Simbuino.Emulator/LcdDevice.cs (MIT, Copyright (c) 2014-2015 Mark Feldman)
 * — see THIRD-PARTY.md "C# source -> C module". What is taken from upstream:
 * the 84x48 panel size, the PC0/PC1/PC2 (RST/CE/DC) control lines, the byte
 * decode order (data, function set, then the H==0 page/column commands), the
 * horizontal auto-increment rule (x wraps at 84 and advances the page), the
 * RST-edge reset rule. What is NOT taken from upstream is its "CE high -> ignore
 * the byte" gate: the Gamebuino's panel ties SCE low, so CE is a record here, not
 * a gate (divergence D8 = plan2-port decision D5, ratified 2026-11-24 as
 * plan.md OD-6, see src/lcd.c:gbuc_lcd_mosi).
 *
 * P0.6 (plan2-port §3, measured 2026-11-24) pinned the three parity axes named
 * above against a transcribed reference model of LcdDevice.cs:132-143 + 235-283
 * (tests/lcd_test stage 6): the decode order is exact parity on the
 * (x, y, extended) axis for all 512 mode x command cases, the horizontal wrap is
 * exact parity including the page wrap at 504 bytes, and the RST edge is a
 * divergence carried behind the knob GBUC_LCD_RST_GATE (divergence D12 in
 * THIRD-PARTY.md §6): upstream acts on the RST rising edge only and never gates
 * a MOSI byte on RST, the chip and plan.md §6.4 reset when RST goes low.
 * What plan.md §6.4 adds on top of upstream (which decodes commands only and
 * keeps no shift RAM): the 84x6 page RAM itself, the display-control modes
 * (normal / inverted / all-on / blank), the TD and PD bits of Function Set, the
 * extended instruction set (Set VOP / temp / bias) and the RGB1555 composition.
 * Those are re-derived from the PCD8544 command table in
 * vendor/simbuino/reference/Nokia5110.pdf and the PCD8544_* constants of the
 * Gamebuino library's utility/Display.h (plan.md §6.4 cites both); no GPL
 * library code is included, translated or copied (plan.md §4).
 */
#ifndef GBUC_LCD_INCLUDED
#define GBUC_LCD_INCLUDED

#include <stdint.h>

/* Forward declaration only: ctx.h includes bus.h, which forward-declares the
 * same tag (same pattern as bus.h). src/lcd.c includes ctx.h for the real
 * definition. */
struct gbuc_ctx;

#define GBUC_LCD_W     84
#define GBUC_LCD_H     48
#define GBUC_LCD_PAGES 6            /* 84 x 6 bytes of shift RAM = 84 x 48 pixels */

/* Control lines, plan.md §2 pin map (the library's Display::begin pins). */
#define GBUC_LCD_BIT_RST 0x01u      /* PC0 (A0) */
#define GBUC_LCD_BIT_CE  0x02u      /* PC1 (A1) */
#define GBUC_LCD_BIT_DC  0x04u      /* PC2 (A2) */

/* §F17 experiment: D/C taken from PORTD instead of PORTC. Measured on 101STARS: from frame 2
 * the app writes NO PORTC at all, yet keeps transferring (its own SPI spin at word 0x1C00:
 * `out SPDR,r24`, poll SPSR.7, `in SPDR`), and its control writes are `st X,r24` with X loaded
 * from a PROGMEM table (word 0x5770 `lpm r26,Z+ / lpm r27,Z`) — i.e. the app points a pointer at
 * a port register and the observed port is PORTD (bits 5 and 0 toggle, word 0x2BC3).
 *   GBUC_LCD_DC_PORTC  (default, shipped, plan.md §2): D/C = PC2.
 *   GBUC_LCD_DC_PORTD5 / _PORTD0 / _PORTD6: D/C = PD5 / PD0 / PD6 (the app's own wiring, under test;
 *   PD6 is the third bit the frame-2+ census shows toggling, `PORTD 60`, so it is the last candidate). */
#define GBUC_LCD_DC_PORTC  0u
#define GBUC_LCD_DC_PORTD5 1u
#define GBUC_LCD_DC_PORTD0 2u
#define GBUC_LCD_DC_PORTD6 3u

/* PCD8544 command groups, plan.md §6.4. */
#define GBUC_LCD_CMD_FUNCTIONSET  0x20u   /* bit2 TD, bit1 PD, bit0 V/V (extended) */
#define GBUC_LCD_CMD_SETYADDR     0x40u   /* page address, H==0 */
#define GBUC_LCD_CMD_SETXADDR     0x80u   /* column address, H==0 */
#define GBUC_LCD_CMD_SETVOP       0x80u   /* contrast, H==1 (7 bits) */

/* RST edge direction + MOSI gating (plan2-port P0.6, divergence D12).
 *   1 (default, plan.md §6.4 "RST(PC0) low = reset" + the chip): the low level
 *     resets and the rising edge ends the reset; MOSI bytes that arrive while
 *     RST is low are ignored.
 *   0 (upstream, LcdDevice.cs:132-143 + 235-241): ONLY the rising edge resets
 *     (CurrentX/CurrentY/ExtendedMode, and the panel is cleared) and a MOSI byte
 *     is gated on CE alone, so RST never drops a byte.
 * Both values are measured (plan.md §13, 2026-11-24): the corpus never delivers
 * a MOSI byte while RST is low, so the axis is inert on all five titles. */
#ifndef GBUC_LCD_RST_GATE
#define GBUC_LCD_RST_GATE 1
#endif

/* --- Knob: does SCE high mask a MOSI byte? (the CE half of plan2-port D5/D12, the
 * axis plan.md §12 OD-25 ratified on 2026-12-05: "One SPI bus, now two subscribers -
 * make changes to support both lcd and sd card").
 * 1 (default, the PCD8544's own gate): the panel ignores SPI bytes while CE is high, and
 *   counts them in bytes_ce_high + bytes_ignored. The LCD and the read-only card share ONE
 *   SPI bus (plan.md §2 pin map, §6.4; src/board.c subscribes both to the same SPDR list),
 *   so a card session runs with the panel's CE high and the card's bytes ride the panel's
 *   wire. Measured on tests/probe_sdcensus sd_read_test.hex 120 8=256 20=0
 *   --sdimg=Saves/GBUC/SDCARD.IMG --settings=defaults: gate 1 → panel cmd=772, ignored=2156
 *   (every card clock), fbhash A3CDC0C97AB0235F; gate 0 → cmd=2928, ignored=32, the same 2156
 *   clocks are fed to the panel's command decoder and the final panel frame moves
 *   (fbhash 7A60BBC3FED2DD8B). The corpus is INERT on both: `ce_high = 0` on all five titles
 *   (plan2-port D5), and all 10 §10.1 rows match on both knobs.
 * 0 (plan2-port D5's ratified 2026-11-24 shape): CE is a record, not a gate, every MOSI
 *   byte is decoded — the measuring stick, and the shape a card session shares the panel with.
 * The same axis on the card side is src/sd.h's GBUC_SD_CS_DDR: each device gates itself on
 * its own chip select, which is the whole coexistence story (tests/sd_test leg 14). */
#ifndef GBUC_LCD_CE_GATE
#define GBUC_LCD_CE_GATE 1
#endif

/* Command-group census (plan2-port P0.6): which decode branch each command byte
 * took. Upstream decodes four groups out of 256 (NOP, Function Set, and in H==0
 * only: Set Y and Set X) and ignores the rest, its H==1 branch is empty
 * (LcdDevice.cs:262-280), so this census is what separates a parity divergence
 * from a branch no title ever reaches. */
enum gbuc_lcd_cmd_group {
	GBUC_LCD_GRP_NOP00 = 0,       /* 0x00: upstream's NOP, our display-control blank */
	GBUC_LCD_GRP_FUNCSET,         /* 0x2x Function Set (V/V, PD, TD) */
	GBUC_LCD_GRP_DISPLAY,         /* 0x0x display control, the library's 0x08 base */
	GBUC_LCD_GRP_SETY,            /* 0x4x Set Y, accepted in H==0 only */
	GBUC_LCD_GRP_SETX,            /* 0x8x Set X, accepted in H==0 only */
	GBUC_LCD_GRP_VOP,             /* 0x80-0xFF in the extended set: Set VOP */
	GBUC_LCD_GRP_BIAS,            /* 0x1x extended: Set bias */
	GBUC_LCD_GRP_TEMP,            /* 0x0x extended: temp control */
	GBUC_LCD_GRP_H0_UNMODELLED,
	GBUC_LCD_GRP_H1_UNMODELLED,   /* upstream's empty `else // H == 1` */
	GBUC_LCD_GRP_N
};

/* Display-control modes (the low 3 bits), plan.md §6.4's table, == the
 * PCD8544_DISPLAY* constants of the Gamebuino library's Display.h. */
#define GBUC_LCD_MODE_NORMAL   0x04u
#define GBUC_LCD_MODE_INVERTED 0x05u
#define GBUC_LCD_MODE_ALLON    0x01u
#define GBUC_LCD_MODE_BLANK    0x00u

struct gbuc_lcd {
	/* plan.md §6.11 "lcd" block: page RAM, x, y, extended, powerdown,
	 * invert/blank mode, vop, dc, ce, rst — all of it lives here. */
	uint8_t ram[GBUC_LCD_PAGES][GBUC_LCD_W];
	uint8_t x;                  /* column address 0..83 */
	uint8_t y;                  /* page address 0..5    */
	int extended;               /* V/V: H==1 instruction set */
	int powerdown;              /* PD: accepted, panel content kept (§6.4 note) */
	int allon;                 /* TD / display-control all-on */
	int blank;                  /* display off */
	int invert;                 /* inverted display */
	int vertical;               /* vertical addressing mode */
	uint8_t vop;                /* contrast, 7 bits, extended set */
	uint8_t temp;               /* extended set: temperature/OCP record */
	uint8_t bias;               /* extended set: bias record */

	int rst, ce, dc;            /* last observed control-line levels */
	int dc_portd;               /* §F17: the D/C level observed on PORTD */
	uint8_t dc_source;            /* §F17: GBUC_LCD_DC_* — which line this panel reads D/C from
	                               * (default GBUC_LCD_DC_PORTC = the shipped reading) */
	uint8_t dc_rule;            /* §12 OD-13: SHIPPED 2 = group OR library base; 0 = the historical loose decode; 1 = reference-driver group only (bit 5);
	                               * 2 = group OR library base (bit 5 | bit 3), the reading that satisfies both
	                               * drivers (0x00/0x02/0x03/0x06/0x07 ignored, 0x0C and 0x2C accepted).
	                               * Measured: 101STARS 40 frames blank=38 (0) vs 1 (2); blocks 12/12
	                               * normal (0, 2) vs 12/12 blank (1). plan.md §12 OD-13. */
	uint8_t nop00_nop;            /* GBUC_LCD_NOP00_NOP's runtime twin (0 = the shipped reading,
	                               * 1 = treat 0x00 as a NOP); default from the macro, settable by
	                               * a probe so the two readings run in ONE binary (§F17) */
	uint8_t mode_byte;          /* §F17: the last byte that went through display_control()
	                             * (0xFF = none yet) — the census answer to "which byte holds
	                             * this panel blank", which §F14 needed on 101STARS */
	int in_reset;               /* RST line is low now: MOSI is ignored
	                             * (GBUC_LCD_RST_GATE = 1, plan2-port P0.6) */

	uint64_t bytes_dc_high;       /* §F17: MOSI bytes taken while D/C was high (display data).
	                               * 0 for a whole run = the panel never saw a pixel. */
	uint64_t bytes_data;        /* MOSI bytes taken as display data */
	uint64_t bytes_cmd;         /* MOSI bytes taken as commands */
	uint64_t bytes_ignored;     /* MOSI bytes dropped: the panel is in reset */
	uint64_t bytes_ce_high;     /* MOSI bytes seen with CE high. At GBUC_LCD_CE_GATE = 1
	                             * (default, the chip's gate) they are DROPPED here; at 0
	                             * (plan2-port D5's record-only shape) they are taken.
	                             * The census is the same number on both sides of the knob
	                             * for the corpus: 0 on all five titles. */
	uint64_t bytes_rst_low;     /* MOSI bytes delivered while RST was low
	                             * (plan2-port P0.6): at GBUC_LCD_RST_GATE = 1 they
	                             * are the ignored ones, at 0 they are accepted and
	                             * this is the census of what the chip would drop. */
	uint64_t cmd_grp[GBUC_LCD_GRP_N]; /* command-group census, P0.6 */
	uint64_t sety_oob;      /* SETYADDR with page >= 6, clamped to the last page.
	                         * Upstream clamps to Height-1 = 47 ROWS, not to the 6
	                         * pages (LcdDevice.cs:273), so 0x46/0x47 give it a page
	                         * outside the panel and its SetPixel then writes past
	                         * Target[]/Pixels[] (plan2-port P0.6, stage 6). */
	uint64_t frames_sent;       /* Display::update() signatures seen (§6.4) */
	uint64_t data_since_frame;  /* data bytes since the last frame signature */
};

/* Clear the shift RAM and the addressing state. plan.md §6.4: "RST(PC0) low =
 * reset"; src/lcd.c also resets on the RST rising edge, which is the edge
 * Simbuino's LcdDevice_OnResetChanged acts on and the edge the Gamebuino
 * library's begin() pulse ends with. */
void gbuc_lcd_reset(struct gbuc_lcd *l);

/* Zero everything, then gbuc_lcd_reset(). The panel takes its MOSI bytes from
 * src/spi.c's subscriber list, which src/board.c registers (plan2-port P0.1),
 * and its control lines from its own PORTC bus hook (gbuc_lcd_attach,
 * plan2-port P0.2): the panel owns no register slot of its own. */
void gbuc_lcd_init(struct gbuc_lcd *l);

/* A PORTC write happened (PC0 RST, PC1 CE, PC2 DC, plan.md §2). Called from
 * this module's own PORTC bus hook (gbuc_lcd_attach, plan2-port P0.2) and
 * directly by tests. Upstream's shape is the same: LcdDevice subscribes to its
 * reset port's write register (LcdDevice.cs:110-113), it is not fed by a
 * central dispatcher. There is one control line map in this core (plan.md §2):
 * measured 2026-11-21, no second wiring is evidenced anywhere in the corpus, in
 * Simbuino's model (whose LCD bits are hardcoded PC0/PC1/PC2 consts, with no
 * fallback) or in the Gamebuino libraries (old and current: SCR_RST = A0,
 * SCR_CS = A1, SCR_DC = A2). */
void gbuc_lcd_port_write(struct gbuc_lcd *l, uint8_t portc);

/* §F17: the PORTD observation entry (only D/C is taken from here, and only when
 * l->dc_source selects a PORTD bit; RST/CE keep their PORTC meaning). */
void gbuc_lcd_portd_write(struct gbuc_lcd *l, uint8_t portd);

/* §F17: select the Display-Control decode (see struct gbuc_lcd.dc_rule). */
void gbuc_lcd_set_dc_rule(struct gbuc_lcd *l, unsigned rule);
struct gbuc_ctx;
struct gbuc_lcd;

/* Subscribe the panel to one machine: the PORTC write chain entry for the
 * RST/CE/DC lines. Call after gbuc_ctx_init() (which clears the hook tables) —
 * and after board.c's ioport model, so the ioport mirror fires first, as in
 * upstream (the PortRegister objects are built in AtmelContext's constructor,
 * which runs before any device constructor). */
void gbuc_lcd_attach(struct gbuc_lcd *l, struct gbuc_ctx *ctx);

/* Deliver one MOSI byte, gated on the current CE/DC/RST lines. Used by the SPI
 * subscriber in board.c (src/spi.c broadcasts it), by the library-sequence test
 * and directly by tests. */
void gbuc_lcd_mosi(struct gbuc_lcd *l, uint8_t data);

/* One command byte (D/C low) and one data byte (D/C high), no line gating —
 * the two halves of gbuc_lcd_mosi(). */
void gbuc_lcd_command(struct gbuc_lcd *l, uint8_t b);
void gbuc_lcd_data(struct gbuc_lcd *l, uint8_t b);

/* Paint the panel into an 84x48 0RGB1555 buffer (plan.md §6.4: black 0x0000 for
 * a lit segment, white = the contrast-ramp level for the background), honouring
 * the inverted / all-on / blank modes. `white` is 0..31 per channel from
 * gbuc_options_white_level(). The 1-bit stream is rendered exactly: the 4-level
 * appearance of §6.4 is the M2 temporal blend, so the blend depth stays at "off"
 * semantics until then — and since plan.md §12 OD-17 (2026-11-28) it is a code default
 * (gbuc_opt.gray_blend) with no consumer, not a menu option: the library already makes
 * its 4 shades by fast black/white switching, so a player-facing blend knob was measuring
 * nothing. */
void gbuc_lcd_compose(const struct gbuc_lcd *l, uint16_t *fb, int white);

/* Lit-segment count of the current page RAM + current display mode as a short
 * string: used by tests and by the log line that reports a frame as rendered. */
unsigned gbuc_lcd_lit_pixels(const struct gbuc_lcd *l);
const char *gbuc_lcd_mode_name(const struct gbuc_lcd *l);

#endif /* GBUC_LCD_H */
