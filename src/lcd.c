/* GBUC — PCD8544 / Nokia 5110 display implementation (plan.md §6.4)
 *
 * MIT — Gamebuino Classic (GBUC) libretro core contributors, 2026.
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
 * Wiring (plan.md §6.2 puts device wiring in board.c, not in the CPU):
 *   - MOSI bytes: src/board.c attaches the SPDR write hook (see gbuc_lcd_attach)
 *     because plan.md §2 puts SPI on PB3/MOSI with the LCD and the SD sharing it.
 *   - RST/CE/DC: PORTC bit0/bit1/bit2 (plan.md §2). src/bus.c keeps ONE hook slot
 *     per address, and board.c owns the PORTC slot, so board.c fans the write out
 *     to the ioport model (plan.md §6.3) and to gbuc_lcd_port_write() here.
 */
#include "lcd.h"

#include "ctx.h"
#include "bus.h"
#include "log.h"

#include <stddef.h>
#include <stdio.h>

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

void gbuc_lcd_init(struct gbuc_lcd *l)
{
	if (l == NULL) {
		return;
	}
	l->rst = 0;
	l->ce = 0;
	l->dc = 0;
	l->in_reset = 1;          /* the panel is in reset until RST goes high */
	gbuc_lcd_reset(l);
	l->bytes_data = 0u;
	l->bytes_cmd = 0u;
	l->bytes_ignored = 0u;
	l->bytes_ce_high = 0u;
	l->frames_sent = 0u;
	l->data_since_frame = 0u;
}

/* A PORTC write (plan.md §2: PC0 RST, PC1 CE, PC2 DC).
 *
 * Upstream reacts to the RST *rising* edge only (LcdDevice_OnResetChanged
 * returns early while the line is low). The Gamebuino library's begin() pulses
 * RST low for 10 ms and then high, so both edges are resets here: low starts the
 * reset (plan.md §6.4 "RST(PC0) low = reset") and the rising edge ends it,
 * which is the edge upstream acts on. Bytes arriving while RST is low are
 * ignored, as on the real chip.
 *
 * The byte is PORTC, the only control-line port in this core (plan.md §2). */
void gbuc_lcd_port_write(struct gbuc_lcd *l, uint8_t port)
{
	int rst = (port & GBUC_LCD_BIT_RST) != 0;
	int rising = rst && !l->rst;

	l->ce = (port & GBUC_LCD_BIT_CE) != 0;
	l->dc = (port & GBUC_LCD_BIT_DC) != 0;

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

	if ((b & 0xF8u) == GBUC_LCD_CMD_FUNCTIONSET) {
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
				l->y = GBUC_LCD_PAGES - 1u;   /* upstream clamps the page too */
			}
			return;
		}
		if ((b & 0x80u) == GBUC_LCD_CMD_SETXADDR) {
			l->x = (uint8_t)(b & 0x7Fu);
			if (l->x >= GBUC_LCD_W) {
				l->x = GBUC_LCD_W - 1u;
			}
			return;
		}
	if ((b & 0xF0u) == 0x00u) {
		/* Display Control group = the 0x0X/0x0X range, plan.md §6.4's "0x0x".
		 * The library's DISPLAYCONTROL base is 0x08, so the base bit must be
		 * accepted: begin() sends 0x0C and setContrast/clear send 0x08..0x0D. */
		display_control(l, b);
		return;
	}
		LOGD("lcd: H==0 command 0x%02X unmodelled", (unsigned)b);
		return;
	}

	/* Extended instruction set (H==1), plan.md §6.4. */
	if ((b & 0x80u) == GBUC_LCD_CMD_SETVOP) {
		l->vop = (uint8_t)(b & 0x7Fu);
		LOGD("lcd: Set VOP = %u (contrast)", (unsigned)l->vop);
		return;
	}
	if ((b & 0xF0u) == 0x10u) {
		l->bias = (uint8_t)(b & 0x0Fu);      /* Set bias, 0x1x (0x14 = the library's) */
		return;
	}
	if ((b & 0xF8u) == 0x00u) {
		l->temp = (uint8_t)(b & 0x07u);      /* temp control + OCP1/OTC, 0x04/0x06 */
		return;
	}
	LOGD("lcd: H==1 command 0x%02X unmodelled", (unsigned)b);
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
	if (l->in_reset) {
		l->bytes_ignored++;
		return;
	}
	if (l->ce) {
		l->bytes_ce_high++;   /* the discrete-module gate would have dropped this */
	}
	if (l->dc) {
		gbuc_lcd_data(l, data);
	} else {
		gbuc_lcd_command(l, data);
	}
}

/* SPI glue: the MOSI bytes reach the model on SPDR writes while SPI is enabled
 * (plan.md §6.4 "SPDR writes while SPE=1"). This is Simbuino's SPI rule
 * (SPI.cs SPDR_OnRegisterChanged: "broadcast the byte immediately" when SPE=1)
 * plus the transfer-complete flag the driver polls: avr-libc's SPI_transfer()
 * spins on SPSR.SPIF and then reads SPDR, so a write must complete, and a read
 * must return something — no device drives MISO on this board, so 0xFF
 * (plan.md §6.7's rule for the absent SD card). */
static void lcd_spdr_write(void *user, struct gbuc_ctx *ctx, unsigned addr,
	uint8_t oldv, uint8_t newv)
{
	struct gbuc_lcd *l = (struct gbuc_lcd *)user;

	(void)addr;
	(void)oldv;

	if ((ctx->io[GBUC_IO_SPCR] & 0x40u) == 0u) {
		return;   /* SPI disabled (SPCR.SPE = 0): SPDR is a plain register */
	}
	gbuc_lcd_mosi(l, newv);

	/* Transfer complete. Written through gbuc_io_write so the store path stays
	 * uniform; SPSR carries no hook, so the fan-out stays at depth 1. */
	ctx->io[GBUC_IO_SPSR] |= 0x80u;
	gbuc_io_write(ctx, GBUC_IO_SPSR, ctx->io[GBUC_IO_SPSR]);
}

static uint8_t lcd_spdr_read(void *user, struct gbuc_ctx *ctx, unsigned addr,
	uint8_t cur)
{
	(void)user;
	(void)ctx;
	(void)addr;
	(void)cur;
	return 0xFFu;   /* MISO idles high: the LCD is write-only, the SD is absent */
}

void gbuc_lcd_attach(struct gbuc_lcd *l, struct gbuc_ctx *ctx)
{
	if (l == NULL || ctx == NULL) {
		return;
	}
	gbuc_bus_attach_write(ctx, GBUC_IO_SPDR, lcd_spdr_write, l);
	gbuc_bus_attach_read(ctx, GBUC_IO_SPDR, lcd_spdr_read, l);
}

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
