/* GBUC — PCD8544 / Nokia 5110 display implementation (plan.md §6.4)
 *
 * MIT — Gamebuino Classic (GBUC) libretro core, Copyright (c) 2026 Andrii Ivushkin.
 * See LICENSE (MIT), NOTICE and THIRD-PARTY.md.
 *
 * Derived work (plan.md §4, OD-1 Option A) of Myndale/Simbuino's
 * Simbuino.Emulator/LcdDevice.cs (MIT, Copyright (c) 2014-2015 Mark Feldman).
 * The command decode order, the CE gate, the RST-edge reset and the horizontal
 * auto-increment rule are upstream's; the page RAM, the display-control modes,
 * the TD/PD bits, the extended instruction set and the RGB1555 composition are
 * plan.md §6.4's additions, re-derived from the PCD8544 command table
 * (vendor/simbuino/reference/Nokia5110.pdf) and the PCD8544_* constants of the
 * Gamebuino library's utility/Display.h. No GPL emulator source is included,
 * translated or copied (plan.md §4).
 *
 * plan2-port P0.6 (measured 2026-11-24) compared those upstream rules against a
 * transcription of LcdDevice.cs in tests/lcd_test stage 6:
 *   - decode order: parity on every byte the guest can send, on the axis the panel
 *     addressing has (x, y, extended) - 512 cases (2 modes x 256 bytes). Upstream
 *     decodes NOP / Function Set / (H==0 only) Set Y / Set X and its H==1 branch
 *     is empty (LcdDevice.cs:262-280), so every plan.md §6.4 addition (display
 *     control, TD, PD, Set VOP, bias, temp) is a field upstream has no counterpart
 *     for; gbuc_lcd::cmd_grp is the census of which of them a real title reaches.
 *   - horizontal auto-increment: parity - x wraps at 84 and advances the page, the
 *     page wraps at 6 (LcdDevice.cs:247-257). Upstream also forces a Refresh()
 *     there, which is its frame clock; ours is the trailing SETYADDR (§6.4).
 *   - the RST edge: divergence D12, shipped behind GBUC_LCD_RST_GATE. Upstream
 *     acts on the rising edge only (LcdDevice.cs:132-143 returns while the bit is
 *     low) and gates a MOSI byte on CE alone (:238); the chip and plan.md §6.4
 *     reset when RST goes low and ignore bytes while it is low.
 *
 * Wiring (plan.md §6.2 puts device wiring in board.c, not in the CPU):
 *   - MOSI bytes: src/spi.c is the SPI.cs port (plan2-port P0.1) and owns the SPDR
 *     hooks; board.c registers gbuc_lcd_mosi() on its subscriber list, which is
 *     upstream's shape (SPI.cs:68-69 broadcasts to every OnReceivedByte listener,
 *     LcdDevice is one of them). plan.md §2 puts SPI on PB3/MOSI with the LCD and
 *     the SD sharing it, so the fan-out is a list, not a slot.
 *   - RST/CE/DC: PORTC bit0/bit1/bit2 (plan.md §2). Since plan2-port P0.2 the bus
 *     is a CHAIN (src/bus.h), so this module subscribes to the PORTC write
 *     address itself (gbuc_lcd_attach) next to the ioport model's mirror hook,
 *     which is upstream's topology (LcdDevice.cs:110-113 subscribes to its reset
 *     port). board.c no longer fans PORTC out.
 */
#include "lcd.h"

#include "ctx.h"
#include "bus.h"
#include "log.h"

#include <stddef.h>
#include <stdio.h>
#include <string.h>

/* plan2-port P0.6 divergence knob (measured on 101STARS, 2026-11-30): what the panel
 * makes of a command byte 0x00.
 *   0 (shipped default, unchanged): the byte goes through display_control(), so 0x00 =
 *     display-control mode 0 = blank ("display off").
 *   1 (upstream + chip): 0x00 is a NOP - upstream LcdDevice.cs:262-264 skips it, and the
 *     PCD8544 Display Instruction carries its base bit 0x08, so 0x00 is not an instruction
 *     the chip acts on (Nokia5110.pdf, plan.md §6.4).
 * The group census (NOP00) counts the byte either way, so the census of a run is unchanged
 * by the knob; only the mode is. Measured 2026-11-30: 101STARS streams 546 0x00 bytes per
 * frame with DC low (tests/probe_panelstream), which is what holds its panel blank.
 * Changing the shipped default is the owner's call (plan.md §10 gates). */
#ifndef GBUC_LCD_NOP00_NOP
#define GBUC_LCD_NOP00_NOP 0
#endif

/* §F17: which Display-Control reading the decoder uses (compiled-in default; runtime twin
 * gbuc_lcd_set_dc_rule(), because gbuc_lcd_init() re-seeds it at every restart).
 *   0 = the historical loose decode: `(b & 0xF0) == 0`, i.e. the whole 0x00..0x0F range is Display
 *       Control, so 101STARS' 0x00 blanks its panel. Kept for the probes (--strict=0).
 *   1 = reference driver only (Adafruit_PCD8544.cpp): `b & 0x20 == 0x20` is Display Control, so
 *       Adafruit's 0x20/0x24/0x25/0x21 and the library's 0x2C decode, and bytes with no bit 5
 *       (101STARS' 0x00/0x02/0x03/0x06/0x07) are not instructions -> ignored. Device-measured:
 *       the panel goes WHITE (LCD on, nothing drawn) instead of blank.
 *   2 = group OR library base, `(b & 0x28) != 0`
 *   3 = SHIPPED (plan.md §12 OD-13 as ratified, PCD8544-faithful): rule 2 PLUS Function Set first, so
 *       0x21 (H=1, the byte begin() uses to enter the extended set, and the byte a real 328P acts on)
 *       is never swallowed as display control. Measured: rules 1 and 2 break `tests/lcd_test`
 *       ("Function Set 0x21 enters the extended set" + the addressing-axis census) exactly because of
 *       that swallowing; rule 3 passes the whole suite and behaves like 2 on the titles.
 *       (bit 5 = Adafruit's group, bit 3 = the library's DISPLAYCONTROL base 0x08). Keeps blocks/a2k
 *       working AND ignores 101STARS' census, i.e. the reading that satisfies both drivers:
 *       0x00/0x02/0x03/0x06/0x07 carry neither bit -> ignored -> the app stops blanking its own panel.
 * Measured (tests/probe_panelstream): 101STARS 40 f blank=38 (0) / 3 (1) / **1** (2); blocks 12 f
 * 12/12 normal (0, 2) vs 12/12 blank (1); a2k 20 f 20/20 normal (0, 2) vs blank (1). Device evidence:
 * emu5 (rule 0) `blank ... byte=0x00` = LCD off; emu6 (rule 1) `normal ... byte=0x0C` = white. */
#ifndef GBUC_LCD_STRICT
#define GBUC_LCD_STRICT 3
#endif


static uint16_t pack5(int v)
{
	uint32_t c = (uint32_t)(v & 31);
	return (uint16_t)(c | (c << 5) | (c << 10));
}

void gbuc_lcd_reset(struct gbuc_lcd *l)
{
	unsigned p, x;

	/* The byte/frame census is deliberately NOT cleared here: it is the
	 * diagnostic the tests and the log line read (plan.md §6.11 does not list
	 * it as state), and a panel reset during a run must not erase the evidence
	 * of what the program wrote. gbuc_lcd_init() zeroes it. */
	for (p = 0u; p < GBUC_LCD_PAGES; p++) {
		for (x = 0u; x < GBUC_LCD_W; x++) {
			l->ram[p][x] = 0u;
		}
	}
	l->x = 0u;
	l->y = 0u;
	l->extended = 0;
	l->powerdown = 0;
	l->allon = 0;
	l->blank = 0;
	l->invert = 0;
	l->vertical = 0;
	l->vop = 0u;
	l->temp = 0u;
	l->bias = 0u;
}

void gbuc_lcd_set_dc_rule(struct gbuc_lcd *l, unsigned rule)
{
	if (l == NULL) {
		return;
	}
	l->dc_rule = (uint8_t)rule;   /* §F17: per-instance, so one probe run cannot leak the reading into the next */
}

void gbuc_lcd_init(struct gbuc_lcd *l)
{
	if (l == NULL) {
		return;
	}
	l->rst = 0;
	l->ce = 0;
	l->dc = 0;
	l->mode_byte = 0xFFu;   /* §F17: no display-control byte seen yet */
	l->nop00_nop = (uint8_t)GBUC_LCD_NOP00_NOP;
	l->dc_rule = (uint8_t)GBUC_LCD_STRICT;   /* §12 OD-13: shipped 2; probes set it after every restart */
	l->dc_source = GBUC_LCD_DC_PORTC;
	l->in_reset = 1;          /* the panel is in reset until RST goes high */
	gbuc_lcd_reset(l);
	l->bytes_data = 0u;
	l->bytes_cmd = 0u;
	l->bytes_ignored = 0u;
	l->bytes_ce_high = 0u;
	l->bytes_rst_low = 0u;
	l->sety_oob = 0u;
	memset(l->cmd_grp, 0, sizeof(l->cmd_grp));
	l->frames_sent = 0u;
	l->data_since_frame = 0u;
}

/* A PORTC write (plan.md §2: PC0 RST, PC1 CE, PC2 DC).
 *
 * Upstream reacts to the RST *rising* edge only (LcdDevice_OnResetChanged
 * returns early while the line is low). The Gamebuino library's begin() pulses
 * RST low for 10 ms and then high, so with GBUC_LCD_RST_GATE = 1 (the default,
 * plan.md §6.4 + the chip) both edges are resets here: low starts the reset and
 * the rising edge ends it, which is the edge upstream acts on. Bytes arriving
 * while RST is low are ignored, as on the real chip.
 *
 * With GBUC_LCD_RST_GATE = 0 the panel takes upstream's shape verbatim
 * (LcdDevice.cs:132-143 + 235-241): only the rising edge resets, the MOSI byte is
 * gated on CE alone, so RST drops nothing.
 *
 * The byte is PORTC, the only control-line port in this core (plan.md §2). */
void gbuc_lcd_port_write(struct gbuc_lcd *l, uint8_t port)
{
	int rst = (port & GBUC_LCD_BIT_RST) != 0;
	int rising = rst && !l->rst;

	l->ce = (port & GBUC_LCD_BIT_CE) != 0;
	l->dc = (port & GBUC_LCD_BIT_DC) != 0;
	if (l->dc_source != GBUC_LCD_DC_PORTC)
		l->dc = l->dc_portd;   /* §F17: D/C comes from the PORTD observation below */

#if GBUC_LCD_RST_GATE
	if (!rst) {
		if (!l->in_reset) {
			gbuc_lcd_reset(l);
			l->in_reset = 1;
			l->rst = rst;
			LOGD("lcd: RST low -> reset");
		}
		l->rst = rst;
		return;
	}
	if (rising) {
		gbuc_lcd_reset(l);
		l->in_reset = 0;
		LOGD("lcd: RST high -> out of reset");
	}
	l->rst = rst;
#else
	if (rising) {
		gbuc_lcd_reset(l);
		l->in_reset = 0;
		LOGD("lcd: RST rising -> reset (upstream edge, LcdDevice.cs:132-143)");
	}
	l->rst = rst;
#endif
}

/* The panel's own PORTC chain entry (plan2-port P0.2): upstream's LcdDevice
 * subscribes to the reset port's write register (LcdDevice.cs:110), it is not
 * fanned out by a central dispatcher. The byte the guest wrote is already stored
 * when this runs (src/ctx.c's store-then-raise order). */
static void lcd_portc_write(void *user, struct gbuc_ctx *ctx, unsigned addr,
	uint8_t oldv, uint8_t newv)
{
	(void)ctx;
	(void)addr;
	(void)oldv;
	gbuc_lcd_port_write((struct gbuc_lcd *)user, newv);
}


/* §F17: the PORTD side. Stored so gbuc_lcd_port_write() can re-apply it on every PORTC edge
 * (the app of 101STARS writes no PORTC from frame 2 on, so the DC level must be re-derived
 * from the last PORTD value it wrote). */
static void lcd_portd_write(void *user, struct gbuc_ctx *ctx, unsigned addr,
	uint8_t oldv, uint8_t newv)
{
	(void)ctx;
	(void)addr;
	(void)oldv;
	gbuc_lcd_portd_write((struct gbuc_lcd *)user, newv);
}

void gbuc_lcd_portd_write(struct gbuc_lcd *l, uint8_t portd);

void gbuc_lcd_portd_write(struct gbuc_lcd *l, uint8_t portd)
{
	if (l == NULL)
		return;
	unsigned mask = (l->dc_source == GBUC_LCD_DC_PORTD5) ? 0x20u
		: ((l->dc_source == GBUC_LCD_DC_PORTD6) ? 0x40u : 0x01u);

	l->dc_portd = (portd & mask) != 0;
	if (l->dc_source != GBUC_LCD_DC_PORTC)
		l->dc = l->dc_portd;
}

void gbuc_lcd_attach(struct gbuc_lcd *l, struct gbuc_ctx *ctx)
{
	if (l == NULL || ctx == NULL) {
		return;
	}
	gbuc_bus_attach_write(ctx, GBUC_IO_PORTC, lcd_portc_write, l);
	if (l->dc_source != GBUC_LCD_DC_PORTC)   /* §F17 experiment only (default: no extra hook) */
		gbuc_bus_attach_write(ctx, GBUC_IO_PORTD, lcd_portd_write, l);
}

void gbuc_lcd_data(struct gbuc_lcd *l, uint8_t b)
{
	l->bytes_data++;
	l->data_since_frame++;

	if (l->y < GBUC_LCD_PAGES && l->x < GBUC_LCD_W) {
		l->ram[l->y][l->x] = b;
	}

	if (l->vertical) {
		/* vertical addressing: the page counter runs first, then the column */
		l->y++;
		if (l->y >= GBUC_LCD_PAGES) {
			l->y = 0u;
			l->x = (uint8_t)((l->x + 1u) % GBUC_LCD_W);
		}
		return;
	}

	/* Horizontal mode (what the Gamebuino library uses): plan.md §6.4. The column
	 * advances and wraps at 84; upstream's spi_OnReceivedByte then advances the
	 * page, and wraps the page to 0 at 6 with a forced Refresh(). We compose the
	 * panel every libretro frame (the §6.4 wall-clock fallback), so the wrap only
	 * recycles the page pointer. */
	l->x++;
	if (l->x >= GBUC_LCD_W) {
		l->x = 0u;
		l->y = (uint8_t)((l->y + 1u) % GBUC_LCD_PAGES);
	}
}

/* Display control, plan.md §6.4's table == the PCD8544_DISPLAY* constants in
 * the Gamebuino library's Display.h (0x04 normal, 0x05 inverted, 0x01 all on,
 * 0x00 blank; the library sends them OR'd with its 0x08 DISPLAYCONTROL base). */
static void display_control(struct gbuc_lcd *l, uint8_t b)
{
	uint8_t m = (uint8_t)(b & 0x07u);

	l->mode_byte = b;   /* §F17 census: the LAST byte that set the panel's mode */
	l->blank = 0;
	l->allon = 0;
	l->invert = 0;

	if (m == GBUC_LCD_MODE_BLANK) {
		l->blank = 1;
	} else if (m == GBUC_LCD_MODE_ALLON) {
		l->allon = 1;
	} else if (m == GBUC_LCD_MODE_INVERTED) {
		l->invert = 1;
	} else if (m != GBUC_LCD_MODE_NORMAL) {
		/* Not one of the four values plan.md §6.4 tabulates. Normal is the
		 * safe reading: the library only ever sends the four, and a game that
		 * sends anything else is recorded rather than silently blanking. */
		LOGD("lcd: display control 0x%02X (mode 0x%02X) outside the plan.md "
			"§6.4 table -> normal", (unsigned)b, (unsigned)m);
	}
}

void gbuc_lcd_command(struct gbuc_lcd *l, uint8_t b)
{
	l->bytes_cmd++;

	/* plan2-port P0.6: the branch census. Every branch below is one of the ten
	 * groups of enum gbuc_lcd_cmd_group, so a divergence from upstream can be
	 * called exercised or inert on a real title (tests/lcd_test stage 5 prints
	 * the census, stage 6 asserts the branch set against the transcribed model). */
#define LCD_GRP(g) (l->cmd_grp[(g)]++)

	/* §F17 strict Display Control: the group filter is bit 5 ALONE (`001x xxxx` = b & 0x20 == 0x20):
	 * bit 2 is the chip's "display on" bit, bit 0 is "all segments on", bits 4/3/1 are don't-care.
	 * which is exactly the union of the two drivers we are measured against —
	 *   Adafruit_PCD8544.cpp: DISPLAY_BLANK 0x20, DISPLAY_ALL_ON 0x21, DISPLAY_INVERSE 0x25,
	 *                            DISPLAY_NORMAL 0x24  (all four match the mask)
	 *   Gamebuino Display.h:  DISPLAYCONTROL base 0x08, begin() ends with 0x20|0x0C = 0x2C
	 *                            (matches: 0x2C has bit 5)
	 * and it EXCLUDES 101STARS' whole census (0x00, 0x02, 0x03, 0x06, 0x07 — no bit 5), which the
	 * loose decode turns into blank/inverted and which the chip does not act on. Bit 2 is the chip's
	 * "display on" bit; the library's base 0x08 puts that flag on bit 2 of the value we hand to
	 * display_control(), so translate bit 2 -> bit 3 (0x24 -> 0x0C normal, 0x20 -> 0x08 blank). */
	if (l->dc_rule && !l->extended && ((b & 0x20u) == 0x20u || (l->dc_rule >= 2u && (b & 0x08u) != 0u))
	    && !(l->dc_rule >= 3u && (b & 0xF8u) == GBUC_LCD_CMD_FUNCTIONSET)) {   /* rule 3: Function Set wins */
		uint8_t xlate = (uint8_t)(0x08u | (b & 0x05u));   /* bit2 -> our D flag, bit0 = "all segments on" */
		LCD_GRP(GBUC_LCD_GRP_DISPLAY);
		display_control(l, xlate);
		return;
	}

	if ((b & 0xF8u) == GBUC_LCD_CMD_FUNCTIONSET) {
		LCD_GRP(GBUC_LCD_GRP_FUNCSET);
		/* Function Set (H is bit0, PD bit1, TD bit2 — plan.md §6.4). Handled
		 * before the extended branch because it is the command that LEAVES
		 * extended mode (the library's setContrast ends with it). */
		l->extended = (b & 0x01u) != 0;
		l->powerdown = (b & 0x02u) != 0;
		l->allon = (b & 0x04u) != 0;   /* TD: all pixels on */
		return;
	}

	if (!l->extended) {
		if ((b & 0xF8u) == GBUC_LCD_CMD_SETYADDR) {
			LCD_GRP(GBUC_LCD_GRP_SETY);
			/* plan.md §6.4 frame signature: the library's Display::update() ends
			 * with a trailing SETYADDR after the 6 pages. A SETYADDR that arrives
			 * after at least 5 pages of data closes a frame. Video itself is
			 * composed every libretro frame, so a game that streams custom data
			 * is still displayed; this counter is the frame clock the §6.4
			 * temporal blend (M2) keys on. */
			if (l->data_since_frame >= (uint64_t)(GBUC_LCD_W * (GBUC_LCD_PAGES - 1))) {
				l->frames_sent++;
				l->data_since_frame = 0u;
			}
			l->y = (uint8_t)(b & 0x07u);
			if (l->y >= GBUC_LCD_PAGES) {
				l->sety_oob++;
				l->y = GBUC_LCD_PAGES - 1u;   /* upstream clamps to row 47, not to
				                             * the 6 pages: P0.6 divergence D13 */
			}
			return;
		}
		if ((b & 0x80u) == GBUC_LCD_CMD_SETXADDR) {
			LCD_GRP(GBUC_LCD_GRP_SETX);
			l->x = (uint8_t)(b & 0x7Fu);
			if (l->x >= GBUC_LCD_W) {
				l->x = GBUC_LCD_W - 1u;
			}
			return;
		}
		if ((b & 0xF0u) == 0x00u) {
			/* Display Control group = the 0x0X/0x0X range, plan.md §6.4's "0x0x".
			 * The library's DISPLAYCONTROL base is 0x08, so the base bit must be
			 * accepted: begin() sends 0x0C and setContrast/clear send 0x08..0x0D.
			 *
			 * plan2-port P0.6 divergence, named + counted (group NOP00): upstream
			 * treats 0x00 as a NOP (LcdDevice.cs:262-264), and the PCD8544 display
			 * control instruction needs its base bit (0x08), so 0x00 is not a command
			 * the chip acts on; ours decodes it as display-control 0 = blank.
			 * The census row NOP00 + the ending mode name measure how often it is
			 * sent and whether the blank survives (tests/lcd_test stage 5). */
			/* §F17 strict reading: the PCD8544 Display Control instruction is
			 * `0010 1H1D 1000` = 0x28 (blank) / 0x2C (normal), i.e. bits 5,3 + the H
			 * bit are REQUIRED. A byte that only has bits 3/4/5 set (0x00, 0x02, 0x03,
			 * 0x06, 0x07 — the 101STARS census) is not an instruction at all, and the
			 * chip IGNORES it. 101STARS' device log ends with the panel in mode
			 * "blank" and dc_hi=504: the page WAS delivered, then 0x00 blanked it. */
			if (l->dc_rule && (l->dc_rule == 1u ? (b & 0x20u) != 0x20u
			              : (l->dc_rule == 2u ? (b & 0x28u) == 0u : (b & 0x08u) == 0u))) {
				LCD_GRP(GBUC_LCD_GRP_NOP00);   /* the census row that already means "not an instruction" */
				l->bytes_ignored++;
				return;
			}
			LCD_GRP(b == 0x00u ? GBUC_LCD_GRP_NOP00 : GBUC_LCD_GRP_DISPLAY);
			if (b == 0x00u && (l->nop00_nop || GBUC_LCD_NOP00_NOP)) {
				return;   /* upstream + chip: 0x00 is a NOP, not display-control 0 */
			}
			display_control(l, b);   /* §F17 pass-through: the group marker is bit 5, the mode
			                              * bits are the low 3 — the same decode the library's
			                              * 0x0C and Adafruit's 0x24/0x20/0x25/0x21 both satisfy. */
			return;
		}
		LCD_GRP(GBUC_LCD_GRP_H0_UNMODELLED);
		LOGD("lcd: H==0 command 0x%02X unmodelled", (unsigned)b);
		return;
	}

	/* Extended instruction set (H==1), plan.md §6.4. Upstream has no H==1 branch
	 * at all (LcdDevice.cs:277-280, `else { // H == 1 }`), so every byte here is a
	 * plan.md §6.4 addition, and the census row says how often each is sent. */
	if ((b & 0x80u) == GBUC_LCD_CMD_SETVOP) {
		LCD_GRP(GBUC_LCD_GRP_VOP);
		l->vop = (uint8_t)(b & 0x7Fu);
		LOGD("lcd: Set VOP = %u (contrast)", (unsigned)l->vop);
		return;
	}
	if ((b & 0xF0u) == 0x10u) {
		LCD_GRP(GBUC_LCD_GRP_BIAS);
		l->bias = (uint8_t)(b & 0x0Fu);      /* Set bias, 0x1x (0x14 = the library's) */
		return;
	}
	if ((b & 0xF8u) == 0x00u) {
		LCD_GRP(GBUC_LCD_GRP_TEMP);
		l->temp = (uint8_t)(b & 0x07u);      /* temp control + OCP1/OTC, 0x04/0x06 */
		return;
	}
	LCD_GRP(GBUC_LCD_GRP_H1_UNMODELLED);
	LOGD("lcd: H==1 command 0x%02X unmodelled", (unsigned)b);
#undef LCD_GRP
}

/* plan.md §6.4: "D/C(PC2) level, RST(PC0) low = reset, bytes from SPI MOSI".
 * The line states come from the last PORTC write.
 *
 * CE IS NOT A GATE ON A GAMEBUINO (divergence D8, measured 2026-11-21).
 * Upstream gates here (LcdDevice.cs:238 / Lcd.js:115 "SCE high -> return"), which
 * is right for a bare PCD8544 module on a breadboard and wrong for this console:
 * the Nokia 5110 module the Gamebuino uses has its SCE pin tied low, and the
 * library treats the MCU's CS pin (A1/PC1) as a formality - Display::command()
 * does digitalWrite(cs, LOW); SPI.transfer(); digitalWrite(cs, HIGH), so the line
 * is high between transfers, which is exactly when a CS-ignoring transfer begins.
 * Measured on the corpus (tests/probe_lcdpins, 60 frames/title): the four titles
 * that render assert CE low around every transfer and have ignored == 0, so this
 * gate drops NOTHING for them; a2k.hex asserts CE low exactly once (in begin()),
 * raises it and never lowers it again - 522 MOSI bytes/frame, every one dropped,
 * lit == 0, an empty screen on device (doc/device-logs, progress.txt 2026-11-21).
 * So the byte is taken whatever CE says, and CE is kept as a record (for the log,
 * the §6.11 payload and this census counter). */
void gbuc_lcd_mosi(struct gbuc_lcd *l, uint8_t data)
{
	if (!l->rst) {
		l->bytes_rst_low++;   /* plan2-port P0.6 census: what the chip's reset gate
		                       * would drop. At GBUC_LCD_RST_GATE = 1 these are the
		                       * ignored bytes; at 0 (upstream shape) they are taken. */
	}
	if (GBUC_LCD_RST_GATE && l->in_reset) {
		l->bytes_ignored++;
		return;
	}
	if (l->ce) {
		l->bytes_ce_high++;   /* the CE axis of the byte (plan2-port D5, lcd.h) */
#if GBUC_LCD_CE_GATE
		/* The PCD8544's own gate, and the reason the read-only card (plan2-port §4 P4b)
		 * can coexist with the panel on the same SPI bus: a card session runs with CE
		 * high, and the chip drops those bytes. Inert on the corpus (ce_high = 0 ×5). */
		l->bytes_ignored++;
		return;
#endif
	}
	if (l->dc) {
		l->bytes_dc_high++;   /* §F17 device census: how many MOSI bytes were taken as DISPLAY DATA
		                       * (D/C high). 101STARS' log shows its page arriving with D/C low, so
		                       * this counter is the one number that says whether the panel ever
		                       * receives pixels on a device run. */
		gbuc_lcd_data(l, data);
	} else {
		gbuc_lcd_command(l, data);
	}
}

/* SPI glue, plan2-port P0.1: the MOSI bytes no longer arrive through a hook of
 * this module. src/spi.c is the SPI.cs port and owns the SPDR write + read hooks;
 * the panel is one of its subscribers (board.c registers gbuc_lcd_mosi on the
 * subscriber list), which is upstream's shape — SPI.cs:68-69 broadcasts to every
 * `OnReceivedByte` listener, and LcdDevice is one of them, not the owner of the
 * register. The SPE gate, SPSR.SPIF and the MISO answer live in src/spi.c. */

unsigned gbuc_lcd_lit_pixels(const struct gbuc_lcd *l)
{
	unsigned lit = 0u;
	unsigned p, x, bit;

	for (p = 0u; p < GBUC_LCD_PAGES; p++) {
		for (x = 0u; x < GBUC_LCD_W; x++) {
			for (bit = 0u; bit < 8u; bit++) {
				if ((l->ram[p][x] >> bit) & 1u) {
					lit++;
				}
			}
		}
	}
	return lit;
}

const char *gbuc_lcd_mode_name(const struct gbuc_lcd *l)
{
	if (l->blank) {
		return "blank";
	}
	if (l->allon) {
		return "all-on";
	}
	if (l->invert) {
		return "inverted";
	}
	return "normal";
}

void gbuc_lcd_compose(const struct gbuc_lcd *l, uint16_t *fb, int white)
{
	const uint16_t ink = 0x0000u;              /* plan.md §6.4: black 0x0000 */
	const uint16_t bg = pack5(white);          /* white from the contrast ramp */
	uint16_t lit = l->invert ? bg : ink;
	uint16_t off = l->invert ? ink : bg;
	unsigned x, y;

	if (fb == NULL) {
		return;
	}

	if (l->blank) {
		/* Display off: the panel shows nothing, i.e. the background. Inverted
		 * flips that, matching the way the two modes are applied to pixels. */
		for (y = 0u; y < GBUC_LCD_H; y++) {
			for (x = 0u; x < GBUC_LCD_W; x++) {
				fb[y * GBUC_LCD_W + x] = off;
			}
		}
		return;
	}

	if (l->allon) {
		/* TD / display-control all-on: every segment lit. */
		for (y = 0u; y < GBUC_LCD_H; y++) {
			for (x = 0u; x < GBUC_LCD_W; x++) {
				fb[y * GBUC_LCD_W + x] = lit;
			}
		}
		return;
	}

	/* 1-bit stream, rendered exactly (plan.md §6.4). Bit set in page RAM = a black
	 * segment: the Gamebuino library's drawPixel() sets the buffer bit for BLACK. */
	for (y = 0u; y < GBUC_LCD_H; y++) {
		unsigned page = y / 8u;
		unsigned bit = y % 8u;
		for (x = 0u; x < GBUC_LCD_W; x++) {
			int on = (l->ram[page][x] >> bit) & 1u;
			fb[y * GBUC_LCD_W + x] = on ? lit : off;
		}
	}
}
