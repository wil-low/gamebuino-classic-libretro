/*
 * This file is part of the NextUI Gamebuino Classic libretro core.
 * SPDX-FileCopyrightText: Copyright 2026 the NextUI emulator authors
 * SPDX-License-Identifier: MIT
 * See LICENSE at the root of this repository for the full licence text.
 *
 * M1-c unit gate for the PCD8544 panel (plan.md §6.4, acceptance §9 M1 "1-bit
 * picture on NextUI", verification §10.2). Compiled directly against the engine
 * sources (no libretro symbol needed).
 *
 * Stages:
 *   1 panel state machine: reset, Function Set, the Display Control group,
 *     extended-set VOP/bias/temp, page/column addressing, DC/CE/RST gating,
 *     the Display::update() frame signature
 *   2 composition: 1-bit page RAM -> 84x48 0RGB1555, the four display-control
 *     modes, the contrast-ramp white level (plan.md §6.4/§6.10)
 *   3 the SPI link through a real board: SPDR write -> MOSI byte, PORTC ->
 *     RST/CE/DC, SPDR read, SPSR.SPIF
 *   3b the SPI module itself (plan2-port P0.1, src/spi.c): the MISO byte a slave
 *     published, the SPIF-clears-on-read rule behind its knob, SPDR as a plain
 *     register while SPE = 0, the fan-out to two subscribers, and the software-
 *     SPI bit-bang on PB5/PB3 behind GBUC_SPI_BITBANG (guard ported as upstream
 *     wrote it: it rejects every edge while SPE = 1, which is how the console
 *     drives the bus)
 *   4 the library's real byte stream, transcribed from the pinned reference
 *     vendor/simbuino/Gamebuino/Gamebuino.cpp (Display::begin) and
 *     Gamebuino_Display.cpp (writeMemory/flush) - MIT, upstream Simbuino
 *   5 corpus: the pinned tests/games hex files through the board, census printed
 *     and asserted (plan.md §9 M1's "1-bit picture" bar on all five titles;
 *     a2k.hex is the 2026-11-21 arduino-cli rebuild, plan.md §10.4)
 *   6 upstream panel parity (plan2-port P0.6): a transcription of LcdDevice.cs
 *     (the golden panel's own rules, the same ones Simbuino4Web's Lcd.js runs)
 *     driven byte-for-byte beside our model — the decode order over all 512
 *     mode x command cases, one 504-byte frame compared pixel by pixel, the
 *     horizontal wrap and the page wrap, and the RST edge trio. Divergences are
 *     asserted as an exact set, never absorbed.
 *
 * A failing check exits non-zero and names itself.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../src/board.h"
#include "../src/bus.h"
#include "../src/ctx.h"
#include "../src/ihex.h"
#include "../src/input.h"
#include "../src/lcd.h"
#include "../src/spi.h"

static int g_fails;

#define CHECK(cond, name)                                                    \
	do {                                                                   \
		if (!(cond)) {                                                     \
			printf("  FAIL: %s (%s:%d)\n", (name), __FILE__, __LINE__);   \
			g_fails++;                                                   \
		}                                                                  \
	} while (0)

#define CHECK_EQ(actual, want, name)                                         \
	do {                                                                   \
		if ((long long)(actual) != (long long)(want)) {                      \
			printf("  FAIL: %s: got %lld want %lld (%s:%d)\n", (name),   \
			       (long long)(actual), (long long)(want), __FILE__,     \
			       __LINE__);                                            \
			g_fails++;                                                   \
		}                                                                  \
	} while (0)

/* ------------------------------------------------------------------ */
/* 1: panel state machine (plan.md §6.4)                                  */
/* ------------------------------------------------------------------ */
static void stage_panel_state(void)
{
	struct gbuc_lcd l;
	int i;

	gbuc_lcd_init(&l);
	gbuc_lcd_set_dc_rule(&l, 0u);   /* this suite is written against the loose decode; the shipped default is 2 (§12 OD-13) */
	CHECK_EQ(l.in_reset, 1u, "panel starts in reset (RST line low)");
	for (i = 0; i < 8; i++)
		gbuc_lcd_mosi(&l, (uint8_t)i);
#if GBUC_LCD_RST_GATE
	CHECK_EQ(l.bytes_ignored, 8u, "reset: MOSI is ignored and counted");
#else
	CHECK_EQ(l.bytes_ignored, 0u,
	       "RST_GATE=0: upstream never drops a byte on RST (LcdDevice.cs:235-241)");
	CHECK_EQ(l.bytes_rst_low, 8u, "RST_GATE=0: the census counts all 8 RST-low bytes");
#endif
	CHECK_EQ(gbuc_lcd_lit_pixels(&l), 0u, "reset: the page RAM is clear");

	/* The control lines come from PORTC (plan.md §2: PC0 RST, PC1 CE, PC2 DC). */
	gbuc_lcd_port_write(&l, GBUC_LCD_BIT_RST);            /* RST high, CE low, DC low */
	CHECK_EQ(l.in_reset, 0u, "RST(PC0) high leaves reset");
	gbuc_lcd_port_write(&l, 0u);                          /* RST low */
#if GBUC_LCD_RST_GATE
	CHECK_EQ(l.in_reset, 1u, "RST(PC0) low = reset (plan.md §6.4)");
#else
	CHECK_EQ(l.in_reset, 0u,
	       "RST_GATE=0: a low RST line is not a reset (LcdDevice.cs:132-137)");
#endif
	gbuc_lcd_port_write(&l, GBUC_LCD_BIT_RST);            /* rising edge ends it */
	CHECK_EQ(l.in_reset, 0u, "the RST rising edge ends the reset");

	/* The CE axis of a bus that now carries TWO devices (plan.md §12 **OD-25**, ratified
	 * 2026-12-05, owner: "One SPI bus, now two subscribers - make changes to support both lcd
	 * and sd card"; the axis plan2-port D5/D8 pinned). Upstream LcdDevice.cs drops MOSI while
	 * CE is high. In a one-device machine that read as a divergence, because SCE is tied low
	 * and CS is a formality the library pulses. With the read-only card on the same wire
	 * (plan2-port §4 P4b; src/board.c subscribes gbuc_sd_mosi next to the panel, the
	 * SdDevice.cs:34 shape), each device gates itself on its OWN chip select: the panel on
	 * CE/PC1, the card on CS/PB2 (src/sd.c:cs_active). GBUC_LCD_CE_GATE = 1 is the PCD8544's
	 * gate and the shipped machine: a byte with CE high is recorded in bytes_ce_high AND
	 * dropped into bytes_ignored, which is what lets a card session coexist with the panel.
	 * = 0 keeps D5's record-only shape as the measuring stick (-DGBUC_LCD_CE_GATE=0); on that
	 * knob a card session is decoded by the panel, i.e. the drowning the P4b census measured
	 * (plan.md §13 2026-12-05: ce_high=2156, cmd 772 -> 2928, panel hash moves). */
	{
		uint64_t ce0 = l.bytes_ce_high, ig0 = l.bytes_ignored;

		gbuc_lcd_port_write(&l, GBUC_LCD_BIT_RST | GBUC_LCD_BIT_CE);
		gbuc_lcd_mosi(&l, 0x21u);
		CHECK_EQ(l.extended, GBUC_LCD_CE_GATE ? 0u : 1u,
			 GBUC_LCD_CE_GATE ? "CE high: the gate keeps the byte off the decoder (OD-25)"
					    : "CE high: the record knob still decodes it (D8)");
		CHECK_EQ(l.bytes_ce_high - ce0, 1u,
		       "CE high: the byte is counted on BOTH knobs (the census keeps the shape)");
		CHECK_EQ(l.bytes_ignored - ig0, GBUC_LCD_CE_GATE ? 1u : 0u,
			 GBUC_LCD_CE_GATE ? "CE high: dropped and counted in bytes_ignored (OD-25)"
					    : "CE high is not an ignore reason on the record knob (D8)");
		ce0 = l.bytes_ce_high;
		gbuc_lcd_port_write(&l, GBUC_LCD_BIT_RST);
		gbuc_lcd_mosi(&l, 0x21u);
		CHECK_EQ(l.bytes_ce_high - ce0, 0u, "CE low window: no new CE-high byte");
		CHECK_EQ(l.extended, 1u,
		       "the same 0x21 is a command the moment CE is low: the gate is the line, not the byte");
	}

	/* Function Set (plan.md §6.4): bit0 V/V, bit1 PD, bit2 TD. */
	gbuc_lcd_command(&l, 0x20u);
	CHECK_EQ(l.extended, 0u, "Function Set 0x20 leaves the extended set");
	CHECK_EQ(l.powerdown, 0u, "Function Set 0x20: PD = 0");
	CHECK_EQ(l.allon, 0u, "Function Set 0x20: TD = 0");
	gbuc_lcd_command(&l, 0x21u);
	CHECK_EQ(l.extended, 1u, "Function Set 0x21 enters the extended set");
	gbuc_lcd_command(&l, 0x22u);
	CHECK_EQ(l.powerdown, 1u, "Function Set PD bit is recorded");
	gbuc_lcd_command(&l, 0x24u);
	CHECK_EQ(l.allon, 1u, "Function Set TD bit = all pixels on");
	gbuc_lcd_command(&l, 0x20u);

	/* Display Control group, the 0x0X range with the library's 0x08 base bit
	 * (the library sends DISPLAYCONTROL|DISPLAYCONTROL_POWERON = 0x0C). */
	gbuc_lcd_command(&l, 0x0Cu);
	CHECK_EQ(l.blank, 0u, "0x0C: display on");
	CHECK_EQ(l.invert, 0u, "0x0C: not inverted");
	gbuc_lcd_command(&l, 0x0Du);
	CHECK_EQ(l.invert, 1u, "0x0D: the low 3 bits decode as inverted");
	gbuc_lcd_command(&l, 0x08u);
	CHECK_EQ(l.blank, 1u, "0x08: display blank");
	gbuc_lcd_command(&l, 0x05u);
	CHECK_EQ(l.invert, 1u, "0x05: inverted");
	gbuc_lcd_command(&l, 0x01u);
	CHECK_EQ(l.allon, 1u, "0x01: all segments on");
	gbuc_lcd_command(&l, 0x04u);
	CHECK_EQ(l.blank, 0u, "0x04: normal");
	CHECK_EQ(l.invert, 0u, "0x04: normal is not inverted");
	CHECK_EQ(l.allon, 0u, "0x04: normal is not all-on");

	/* Extended instruction set: Set VOP, Set bias, temp control. */
	gbuc_lcd_command(&l, 0x21u);
	gbuc_lcd_command(&l, (uint8_t)(0x80u | 60u));
	CHECK_EQ(l.vop, 60u, "Set VOP 0x80|60 carries the contrast in the command");
	gbuc_lcd_command(&l, 0xE0u);
	CHECK_EQ(l.vop, 96u, "0xE0 is in plan.md §6.4's 0x81-0xFF Set VOP range");
	gbuc_lcd_command(&l, 7u);
	CHECK_EQ(l.vop, 96u, "the library's trailing operand byte changes nothing");
	gbuc_lcd_command(&l, 0x14u);
	CHECK_EQ(l.bias, 4u, "Set bias 0x14 (the library's value) is recorded");
	gbuc_lcd_command(&l, 0x04u);
	CHECK_EQ(l.temp, 4u, "temp control 0x04 is recorded as sent");
	gbuc_lcd_command(&l, 0x06u);
	CHECK_EQ(l.temp, 6u, "temp control 0x06 is recorded as sent");
	gbuc_lcd_command(&l, 0x20u);
	CHECK_EQ(l.extended, 0u, "Function Set 0x20 leaves the extended set");
	/* The library's frame-counter command (Display.h DISPLAYCONTROL_
	 * FRAMECOUNTERCLOCK 0x13) is outside plan.md §6.4's list: it is counted as a
	 * command and recorded in the bias field of the extended set. */

	/* DC(PC2) separates display data from commands. */
	gbuc_lcd_data(&l, 0xFFu);
	CHECK_EQ(l.ram[0][0], 0xFFu, "data byte writes the page RAM at x,y");
	gbuc_lcd_command(&l, 0x40u);
	CHECK_EQ(l.ram[0][0], 0xFFu, "a command byte never writes the page RAM");

	/* Horizontal addressing: x advances, wraps at 84 and advances the page
	 * (plan.md §6.4, upstream's rule). */
	gbuc_lcd_command(&l, 0x40u | 2u);
	gbuc_lcd_command(&l, 0x80u | 83u);
	CHECK_EQ(l.y, 2u, "SETYADDR 0x40|2 sets the page");
	CHECK_EQ(l.x, 83u, "SETXADDR 0x80|83 sets the column");
	gbuc_lcd_data(&l, 0x01u);
	CHECK_EQ(l.ram[2][83], 0x01u, "the byte at the last column lands in its page");
	CHECK_EQ(l.x, 0u, "the column wraps at 84");
	CHECK_EQ(l.y, 3u, "a wrapped column advances the page");
	gbuc_lcd_data(&l, 0x02u);
	CHECK_EQ(l.ram[3][0], 0x02u, "the next byte lands in the next page");

	/* Vertical addressing mode (plan.md §6.4): a state the model carries. No
	 * command in plan.md §6.4 enters it (the Gamebuino library drives the panel
	 * in horizontal mode), so the model keeps the field and the page/column
	 * counters usable. */
	CHECK_EQ(l.vertical, 0u, "reset state is horizontal addressing");
	l.vertical = 1;
	gbuc_lcd_command(&l, 0x40u | 5u);
	gbuc_lcd_command(&l, 0x80u | 3u);
	for (i = 0; i < 7; i++)
		gbuc_lcd_data(&l, 0x55u);
	CHECK_EQ(l.ram[0][4], 0x55u,
	       "vertical mode advances the page counter, then the column");
	l.vertical = 0;

	/* Display::update() frame signature: a trailing SETYADDR after at least
	 * five pages of data closes a frame (plan.md §6.4). */
	for (i = 0; i < 5; i++) {
		int c;

		for (c = 0; c < GBUC_LCD_W; c++)
			gbuc_lcd_data(&l, 0x01u);
	}
	gbuc_lcd_command(&l, 0x40u);
	CHECK_EQ(l.frames_sent, 1u, "trailing SETYADDR after 5 pages = one frame");
	CHECK_EQ(l.data_since_frame, 0u, "the frame signature resets its counter");
	gbuc_lcd_command(&l, 0x40u);
	CHECK_EQ(l.frames_sent, 1u, "a SETYADDR with no data behind it is not a frame");
}

/* ------------------------------------------------------------------ */
/* 2: composition (plan.md §6.4 colour contract, §6.10 white level)      */
/* ------------------------------------------------------------------ */
static uint16_t fb[GBUC_LCD_W * GBUC_LCD_H];

static int count_pixels(uint16_t black, uint16_t white_level)
{
	uint32_t want = (uint32_t)(white_level & 31);
	uint16_t w = (uint16_t)(want | (want << 5) | (want << 10));
	int n = 0, i;

	for (i = 0; i < GBUC_LCD_W * GBUC_LCD_H; i++)
		n += fb[i] == (uint16_t)(black ? 0u : w) ? 1 : 0;
	return n;
}

static void stage_compose(void)
{
	struct gbuc_lcd l;
	int i;

	gbuc_lcd_init(&l);
	gbuc_lcd_set_dc_rule(&l, 0u);   /* this suite is written against the loose decode; the shipped default is 2 (§12 OD-13) */
	gbuc_lcd_port_write(&l, GBUC_LCD_BIT_RST);
	gbuc_lcd_command(&l, 0x0Cu);
	memset(l.ram, 0, sizeof(l.ram));
	l.ram[0][0] = 0x01u;                 /* pixel (0,0) is a black segment */
	l.ram[1][40] = 0x80u;                /* pixel (40,15) */
	gbuc_lcd_compose(&l, fb, 31);
	CHECK_EQ(fb[0], 0x0000u, "a set bit composes as black 0x0000 (plan.md §6.4)");
	CHECK_EQ(fb[15 * GBUC_LCD_W + 40], 0x0000u,
	       "the page/column mapping lands the bit on the right pixel");
	CHECK_EQ(fb[1], 0x7FFFu, "an unset bit composes as the white level (5-6-5)");
	CHECK_EQ(count_pixels(1, 31), 2, "the census of composed black pixels");

	gbuc_lcd_command(&l, 0x05u);         /* inverted */
	gbuc_lcd_compose(&l, fb, 31);
	CHECK_EQ(fb[0], 0x7FFFu, "inverted mode: a set bit is white");
	CHECK_EQ(fb[1], 0x0000u, "inverted mode: an unset bit is black");
	gbuc_lcd_command(&l, 0x00u);         /* blank */
	gbuc_lcd_compose(&l, fb, 31);
	CHECK_EQ(count_pixels(1, 31), 0, "blank: no black pixel on the panel");
	gbuc_lcd_command(&l, 0x01u);         /* all-on */
	gbuc_lcd_compose(&l, fb, 31);
	CHECK_EQ(count_pixels(1, 31), GBUC_LCD_W * GBUC_LCD_H,
	       "all-on: every segment is drawn");
	gbuc_lcd_command(&l, 0x0Cu);
	gbuc_lcd_compose(&l, fb, 4);         /* plan.md §6.10 white level = 4 */
	CHECK_EQ(count_pixels(1, 4) + count_pixels(0, 4), GBUC_LCD_W * GBUC_LCD_H,
	       "white level 4 fills the frame with the ramp colour");

	(void)i;
}

/* ------------------------------------------------------------------ */
/* 3: the SPI link through a real board (plan.md §6.2, §6.4, §6.7)        */
/* ------------------------------------------------------------------ */
static void stage_spi(void)
{
	struct gbuc_board b;
	struct gbuc_ctx *ctx;
	struct gbuc_lcd *l;

	gbuc_board_init(&b);
	ctx = gbuc_board_ctx(&b);
	l = gbuc_board_lcd(&b);

	/* PORTC: the panel follows the line levels through board.c's fan-out. */
	gbuc_io_write(ctx, GBUC_IO_PORTC, 0x00u);
	CHECK_EQ(l->in_reset, 1u, "PORTC PC0 low resets the panel");
	gbuc_io_write(ctx, GBUC_IO_PORTC, GBUC_LCD_BIT_RST);
	CHECK_EQ(l->in_reset, 0u, "PORTC PC0 high leaves reset");

	/* SPDR is a plain register while SPI is disabled (SPCR.SPE = 0). */
	gbuc_io_write(ctx, GBUC_IO_SPCR, 0x00u);
	gbuc_io_write(ctx, GBUC_IO_SPDR, 0x21u);
	CHECK_EQ(l->extended, 0u, "SPDR write with SPE = 0 is not a panel byte");

	/* SPI enabled: a SPDR write is a MOSI byte, DC from PC2, and the transfer
	 * completes so avr-libc's SPI_transfer() poll terminates (plan.md §6.7). */
	gbuc_io_write(ctx, GBUC_IO_SPCR, 0x40u);
	ctx->io[GBUC_IO_SPSR] = 0x00u;
	/* D/C is the 5110's convention: PC2 high = display data, low = command. */
	gbuc_io_write(ctx, GBUC_IO_PORTC, GBUC_LCD_BIT_RST);
	gbuc_io_write(ctx, GBUC_IO_SPDR, 0x21u);
	CHECK_EQ(l->extended, 1u, "SPDR write with D/C low is a panel command");
	gbuc_io_write(ctx, GBUC_IO_PORTC, GBUC_LCD_BIT_RST | GBUC_LCD_BIT_DC);
	gbuc_io_write(ctx, GBUC_IO_SPDR, 0xA5u);
	CHECK_EQ(l->ram[0][0], 0xA5u, "SPDR write with D/C high is panel data");
	CHECK_EQ(ctx->io[GBUC_IO_SPSR] & 0x80u, 0x80u,
	       "a SPDR write sets SPSR.SPIF (the driver's transfer poll)");
	CHECK_EQ(gbuc_io_read(ctx, GBUC_IO_SPDR), 0xFFu,
	       "SPDR reads 0xFF: no device drives MISO (plan.md §6.7)");
	{
		uint64_t ce0 = l->bytes_ce_high, ig0 = l->bytes_ignored;

		gbuc_io_write(ctx, GBUC_IO_PORTC, GBUC_LCD_BIT_RST | GBUC_LCD_BIT_CE);
		gbuc_io_write(ctx, GBUC_IO_SPDR, 0x5Au);
		CHECK_EQ(l->bytes_ce_high - ce0, 1u,
		       "CE high: the SPDR write reaches the panel's gate and is counted (OD-25)");
		CHECK_EQ(l->bytes_ignored - ig0, GBUC_LCD_CE_GATE ? 1u : 0u,
		       GBUC_LCD_CE_GATE ? "CE high: an SPDR write IS ignored - the card's bytes ride that same wire (OD-25)"
					  : "CE high: an SPDR write is never ignored on the record knob (D8)");
	}
}

/* ------------------------------------------------------------------ */
/* 3b: the SPI module (plan2-port P0.1, src/spi.c == SPI.cs translation)      */
/* ------------------------------------------------------------------ */

/* A second MOSI subscriber (the SD device is the real one, plan2-port P4). */
static uint8_t g_sink2[64];
static unsigned g_sink2_n;

static void sink_second(void *user, uint8_t byte)
{
	(void)user;
	if (g_sink2_n < sizeof(g_sink2)) {
		g_sink2[g_sink2_n] = byte;
	}
	g_sink2_n++;
}

static void stage_spi_module(void)
{
	struct gbuc_board b;
	struct gbuc_ctx *ctx;
	struct gbuc_lcd *l;
	struct gbuc_spi *s;
	const uint8_t pattern = 0x5Au;
	unsigned i;
	uint64_t bytes0;

	g_sink2_n = 0u;

	gbuc_board_init(&b);
	ctx = gbuc_board_ctx(&b);
	l = gbuc_board_lcd(&b);
	s = &b.spi;

	/* Two subscribers see the same byte (plan2-port P0.1: upstream's
	 * OnReceivedByte is a LIST, SPI.cs:12-13 + :68-69; the panel is one of
	 * them, not the owner of SPDR). The list now holds THREE: board.c registers
	 * the panel, then the read-only card (plan2-port §4 P4b, SdDevice.cs:34's
	 * `spi.OnReceivedByte +=`), and this test adds the sink. Each device gates
	 * itself on its own chip select (plan.md §12 OD-25). */
	CHECK_EQ(gbuc_spi_subscribe(s, sink_second, NULL), 0,
	         "a third SPI subscriber is accepted (the list, not a slot)");
	CHECK_EQ(s->sub_n, 3u,
	         "the subscriber list holds the panel, the card and the test sink (P4b)");

	gbuc_io_write(ctx, GBUC_IO_PORTC, GBUC_LCD_BIT_RST);   /* out of reset, DC low */
	gbuc_io_write(ctx, GBUC_IO_SPCR, 0x40u);               /* SPE = 1 */
	ctx->io[GBUC_IO_SPSR] = 0x00u;

	bytes0 = l->bytes_cmd;
	gbuc_io_write(ctx, GBUC_IO_SPDR, 0x21u);
	CHECK_EQ(l->bytes_cmd - bytes0, 1u,
	         "subscriber 1 (the panel) received the SPDR write");
	CHECK_EQ(g_sink2_n, 1u, "subscriber 2 received the same byte");
	CHECK_EQ(g_sink2[0], 0x21u, "subscriber 2 got the same value");
	CHECK_EQ(l->extended, 1u, "the panel decoded the byte it received");
	CHECK_EQ(ctx->io[GBUC_IO_SPSR] & 0x80u, 0x80u,
	         "the transfer completed: SPSR.SPIF is set (SPI.cs:72)");
	CHECK_EQ(s->spif_set, 1u, "one transfer-complete raise counted");

	/* A slave published a MISO byte (upstream SPI.ReceiveByte, SPI.cs:52-59 —
	 * SdDevice.cs:63 calls it for every byte it answers with). It sets SPIF, so
	 * the master's poll exits, and the next SPDR read returns that byte. */
	ctx->io[GBUC_IO_SPSR] = 0x00u;
	gbuc_spi_receive_byte(s, ctx, pattern);
	CHECK_EQ(ctx->io[GBUC_IO_SPSR] & 0x80u, 0x80u,
	         "gbuc_spi_receive_byte() sets SPSR.SPIF (SPI.cs:57)");
	CHECK_EQ(gbuc_io_read(ctx, GBUC_IO_SPDR), pattern,
	         "SPDR read returns the byte the slave published (SPI.cs:43)");
#if GBUC_SPIF_CLEAR_ON_READ
	CHECK_EQ(ctx->io[GBUC_IO_SPSR] & 0x80u, 0u,
	         "SPDR read clears SPSR.SPIF (SPI.cs:45-49, P0.1's bar)");
	CHECK(s->spif_clear >= 1u, "the SPIF clear is counted");
#else
	CHECK_EQ(ctx->io[GBUC_IO_SPSR] & 0x80u, 0x80u,
	         "datasheet knob: the SPDR read alone leaves SPSR.SPIF set");
	CHECK_EQ(s->spif_clear, 0u, "datasheet knob: nothing cleared yet");
	/* DS40011 §17.4: the clear completes on the write of SPSR that follows. */
	gbuc_io_write(ctx, GBUC_IO_SPSR, 0x80u);
	CHECK_EQ(ctx->io[GBUC_IO_SPSR] & 0x80u, 0u,
	         "datasheet knob: read SPDR then write SPSR clears SPIF");
#endif

	/* SPE = 0: SPDR is a plain register (DS40011 §17.4). No broadcast, no SPIF,
	 * and the read answers the stored byte, not the MISO buffer. Upstream has
	 * no gate on the read path at all — recorded in THIRD-PARTY.md. */
	gbuc_io_write(ctx, GBUC_IO_SPCR, 0x00u);
	g_sink2_n = 0u;
	bytes0 = l->bytes_cmd;
	ctx->io[GBUC_IO_SPSR] = 0x00u;
	gbuc_io_write(ctx, GBUC_IO_SPDR, 0xA7u);
	CHECK_EQ(gbuc_io_read(ctx, GBUC_IO_SPDR), 0xA7u,
	         "SPE = 0: SPDR reads back the byte that was stored");
	CHECK_EQ(g_sink2_n, 0u, "SPE = 0: no subscriber sees the write");
	CHECK_EQ(l->bytes_cmd - bytes0, 0u, "SPE = 0: the panel sees nothing");
	CHECK_EQ(ctx->io[GBUC_IO_SPSR] & 0x80u, 0u, "SPE = 0: no transfer, so no SPIF");

	/* The census the log line prints ("spi w=.. active=.. r=.. bytes=.."). */
	CHECK_EQ(s->writes, 2u, "census: two SPDR writes (one SPE=1, one SPE=0)");
	CHECK_EQ(s->writes_active, 1u, "census: one of them was a transfer");
	CHECK_EQ(s->delivered, 1u, "census: one byte broadcast");
	CHECK_EQ(s->fanout, 3u, "census: three deliveries for that byte (panel + card + sink, P4b)");
	CHECK_EQ(b.diag.spi_delivered, 1u, "diag carries the broadcast byte count");
	CHECK_EQ(b.diag.spi_sub_last, 3u, "diag carries the fan-out width: three devices, one wire");
	CHECK_EQ(s->bb_bytes, 0u, "no bit-bang byte without a clock");

	/* The software-SPI bit-bang (SPI.cs:76-106), ported with its guard verbatim.
	 * The guard is `if (SPCR.SPE == 1) return;` — upstream's own comment asks
	 * "what's going on here? this should be 0?" — so with the console's own
	 * setting (SPE = 1) NOT ONE edge is accepted, which is the hardware-faithful
	 * answer: the Gamebuino drives the SPI in hardware (plan.md §6.4). The knob
	 * ON build exercises the assembler with SPE = 0, MSB first. */
	gbuc_io_write(ctx, GBUC_IO_SPCR, 0x40u);          /* SPE = 1, as the console */
	gbuc_io_write(ctx, GBUC_IO_PORTB, 0x00u);
	for (i = 0u; i < 8u; i++) {
		uint8_t v = (uint8_t)((pattern & (1u << (7u - i))) ? GBUC_SPI_BB_SDIN : 0u);
		gbuc_io_write(ctx, GBUC_IO_PORTB, v);                      /* clock low */
		gbuc_io_write(ctx, GBUC_IO_PORTB, (uint8_t)(v | GBUC_SPI_BB_SCLK));
	}
	CHECK_EQ(s->bb_bytes, 0u,
	         "SPE = 1: upstream's guard rejects every SCLK edge (SPI.cs:79)");

#if GBUC_SPI_BITBANG
	{
		uint64_t sink0 = g_sink2_n;

		gbuc_io_write(ctx, GBUC_IO_SPCR, 0x00u);      /* the guard needs SPE = 0 */
		gbuc_io_write(ctx, GBUC_IO_PORTB, 0x00u);
		for (i = 0u; i < 8u; i++) {
			uint8_t v = (uint8_t)((pattern & (1u << (7u - i))) ? GBUC_SPI_BB_SDIN : 0u);
			gbuc_io_write(ctx, GBUC_IO_PORTB, v);   /* SCLK low, data set up */
			gbuc_io_write(ctx, GBUC_IO_PORTB, (uint8_t)(v | GBUC_SPI_BB_SCLK));
		}
		CHECK_EQ(s->bb_edges, 8u, "knob ON: eight rising SCLK edges accepted");
		CHECK_EQ(s->bb_bytes, 1u, "knob ON: eight edges assemble one byte");
		CHECK_EQ(g_sink2_n - sink0, 1u, "knob ON: the assembled byte fans out");
		CHECK_EQ(g_sink2[g_sink2_n - 1u], pattern, "knob ON: MSB first, 0x5A");
	}
#else
	CHECK_EQ(s->bb_edges, 0u, "knob OFF (default): no SCLK edge is sampled");
#endif
}

/* ------------------------------------------------------------------ */
/* 4: the library's own byte stream (pinned reference, MIT, Simbuino)     */
/* ------------------------------------------------------------------ */
static void stage_library(void)
{
	struct gbuc_lcd l;
	/* Display::begin()'s command stream, transcribed from
	 * vendor/simbuino/Gamebuino/Gamebuino.cpp (Power Control pair, then
	 * DISPLAYCONTROL|BIASMODEON 0x06, temp 0x12, frame-counter clock 0x13,
	 * ExtentFunctionSet 0x21, ContrastSet 0x81 + 0x50, 0x13, power on 0x0C). */
	static const uint8_t begin_seq[] = {
		0x00u, 0x00u, 0x08u, 0x06u, 0x12u, 0x13u, 0x21u, 0x81u, 0x50u, 0x13u,
		0x0Cu
	};
	unsigned i;
	uint64_t cmd0, data0;

	gbuc_lcd_init(&l);
	gbuc_lcd_set_dc_rule(&l, 0u);   /* this suite is written against the loose decode; the shipped default is 2 (§12 OD-13) */
	gbuc_lcd_port_write(&l, GBUC_LCD_BIT_RST);     /* begin() ends its RST pulse */
	cmd0 = l.bytes_cmd;
	data0 = l.bytes_data;
	for (i = 0; i < sizeof(begin_seq); i++)
		gbuc_lcd_mosi(&l, begin_seq[i]);
	(void)cmd0;
	(void)data0;
	CHECK_EQ(l.in_reset, 0u, "6402: begin() leaves the panel out of reset");
	CHECK_EQ(l.extended, 1u, "6402: begin() ends in the extended set (0x21)");
	CHECK_EQ(l.vop, 1u, "6402: the library's 0x81 is the plan.md §6.4 Set VOP form (value in the command byte)");
	CHECK_EQ(l.bias, 0x03u, "6402: begin()'s 0x13 lands in the extended bias group");
	gbuc_lcd_mosi(&l, 0x20u);                      /* setContrast's Function Set */
	gbuc_lcd_mosi(&l, 0x0Cu);                      /* power on */
	CHECK_EQ(l.blank, 0u, "6402: begin() ends with the display on");
	CHECK_EQ(l.extended, 0u, "6402: setContrast leaves the extended set");

	/* §F17 unit witness: the strict Display-Control reading, pinned to the reference
	 * driver Adafruit_PCD8544.cpp (https://github.com/adafruit/Adafruit-PCD8544-Nokia-5110-LCD-library):
	 * DISPLAY_NORMAL 0x24, DISPLAY_ALL_ON 0x21, DISPLAY_INVERSE 0x25, DISPLAY_BLANK 0x20 — the group
	 * marker is bit 5 (0x20) and the mode lives in the low bits. Gamebuino's library sends 0x0C
	 * (base 0x08 + the same low bits) and Adafruit sends 0x24: BOTH are accepted, in strict and
	 * loose mode. What strict mode refuses is a byte WITHOUT bit 5 — exactly 101STARS' census
	 * (0x00, 0x02, 0x03, 0x06, 0x07 = 25 383 "outside the §6.4 table" + 10 996 "H==0 unmodelled"
	 * in the owner's device log), which the shipped loose decode turns into display-control 0/2/3
	 * and which the chip, per the reference driver, does not act on. */
	gbuc_lcd_port_write(&l, GBUC_LCD_BIT_RST);      /* D/C low: these are COMMANDS */
	gbuc_lcd_mosi(&l, 0x20u);                      /* Function Set H==0: leave the extended set */
	gbuc_lcd_mosi(&l, 0x2Cu);                      /* the library's begin() value 0x20|0x0C = display on */
	CHECK_EQ(l.blank, 0u, "F17: 0x2C (library display on) works in loose mode");
	unsigned rule_ = 1; gbuc_lcd_set_dc_rule(&l, rule_);
	gbuc_lcd_mosi(&l, 0x20u);   /* Adafruit DISPLAY_BLANK: bit2=0 -> blank */
	CHECK_EQ(l.blank, 1u, "F17 strict: 0x20 (Adafruit DISPLAY_BLANK) = blank");
	gbuc_lcd_mosi(&l, 0x24u);   /* Adafruit DISPLAY_NORMAL: bit2=1 -> normal */
	CHECK_EQ(l.blank, 0u, "F17 strict: 0x24 (Adafruit DISPLAY_NORMAL) = normal");
	gbuc_lcd_mosi(&l, 0x25u);   /* Adafruit DISPLAY_INVERSE: bit2=1 + bit0 -> inverted */
	CHECK_EQ(l.invert, 1u, "F17 strict: 0x25 (Adafruit DISPLAY_INVERSE) = inverted");
	CHECK_EQ(l.blank, 0u, "F17 strict: 0x25 keeps the display on (bit2=1)");
	gbuc_lcd_mosi(&l, 0x21u);   /* Adafruit DISPLAY_ALL_ON: bit2=0 + bit0 -> the library's 0x09 = all-on */
	CHECK_EQ(l.allon, 1u, "F17 strict: 0x21 (Adafruit DISPLAY_ALL_ON) = all-on (library's 0x09)");
	gbuc_lcd_mosi(&l, 0x2Cu);
	CHECK_EQ(l.blank, 0u, "F17 strict: the library's 0x2C is accepted (group marker = bit 5)");
	gbuc_lcd_mosi(&l, 0x00u);   /* 101STARS' top byte: no bit 5 -> not an instruction */
	gbuc_lcd_mosi(&l, 0x02u);   /* the log's 0x02: no bit 5 -> not an instruction */
	gbuc_lcd_mosi(&l, 0x03u);   /* the log's 0x03: no bit 5 -> not an instruction */
	gbuc_lcd_mosi(&l, 0x06u);
	gbuc_lcd_mosi(&l, 0x07u);
	CHECK_EQ(l.blank, 0u, "F17 strict: 0x00/0x02/0x03/0x06/0x07 are ignored, the panel keeps its mode");
	gbuc_lcd_mosi(&l, 0x0Cu);   /* the library's 0x08-base byte: strict mode has no bit 5 -> ignored */
	CHECK_EQ(l.blank, 0u, "F17 strict: the 0x08 base alone is not an instruction (no bit 5)");
	gbuc_lcd_mosi(&l, 0x20u);
	CHECK_EQ(l.blank, 1u, "F17 strict: blanking works again");
	rule_ = 0; gbuc_lcd_set_dc_rule(&l, rule_);
	rule_ = 2; gbuc_lcd_set_dc_rule(&l, rule_);   /* §F17 reading 2: group OR the library's 0x08 base */
	gbuc_lcd_mosi(&l, 0x0Cu);   /* Gamebuino Display.h DISPLAYCONTROL base 0x08 + D flag */
	CHECK_EQ(l.blank, 0u, "F17 rule2: the library's 0x0C is a Display Control instruction (bit 3)");
	gbuc_lcd_mosi(&l, 0x08u);   /* the library's "display off" value */
	CHECK_EQ(l.blank, 1u, "F17 rule2: the library's 0x08 blanks (bit 3, D flag clear)");
	gbuc_lcd_mosi(&l, 0x24u);   /* Adafruit DISPLAY_NORMAL */
	CHECK_EQ(l.blank, 0u, "F17 rule2: Adafruit's 0x24 lights the panel (bit 5)");
	gbuc_lcd_mosi(&l, 0x00u);   /* 101STARS' top byte: bit 5? no; bit 3? no -> not an instruction */
	gbuc_lcd_mosi(&l, 0x02u);
	gbuc_lcd_mosi(&l, 0x03u);
	gbuc_lcd_mosi(&l, 0x06u);
	gbuc_lcd_mosi(&l, 0x07u);
	CHECK_EQ(l.blank, 0u, "F17 rule2: 101STARS' 0x00/0x02/0x03/0x06/0x07 carry neither bit 5 nor bit 3 -> ignored");
	gbuc_lcd_mosi(&l, 0x20u);
	CHECK_EQ(l.blank, 1u, "F17 rule2: the library's 0x08-group blanking works (0x20 = Adafruit BLANK)");
	rule_ = 1; gbuc_lcd_set_dc_rule(&l, rule_);
	gbuc_lcd_mosi(&l, 0x0Cu);   /* rule 1 knows only the bit-5 group */
	CHECK_EQ(l.blank, 1u, "F17 rule1: the library's 0x0C is ignored, so the panel KEEPS mode (blocks goes blank)");
	rule_ = 3; gbuc_lcd_set_dc_rule(&l, rule_);   /* §12 OD-13: the SHIPPED reading = rule 2 + Function Set first */
	gbuc_lcd_mosi(&l, 0x21u);   /* rules 1/2 swallow this byte; the shipped reading must act on it */
	CHECK_EQ(l.extended, 1u, "OD-13: rule 3 leaves 0x21 as Function Set (begin() must reach the extended set)");
	gbuc_lcd_mosi(&l, 0x20u);                      /* Function Set H==0 */
	gbuc_lcd_mosi(&l, 0x28u);                      /* the library's begin() group value = blank */
	CHECK_EQ(l.blank, 1u, "OD-13: 0x28 (bit5+bit3, D=0) blanks in the shipped reading");
	gbuc_lcd_mosi(&l, 0x2Cu);                      /* the library's begin() display-on value */
	CHECK_EQ(l.blank, 0u, "OD-13: 0x2C lights the panel in the shipped reading");
	gbuc_lcd_mosi(&l, 0x24u);                      /* Adafruit DISPLAY_NORMAL: no bit 3 -> not an instruction here */
	CHECK_EQ(l.blank, 0u, "OD-13: Adafruit's 0x24 is ignored (Function Set H==0 wins on the PCD8544)");
	gbuc_lcd_mosi(&l, 0x00u);
	gbuc_lcd_mosi(&l, 0x03u);
	CHECK_EQ(l.blank, 0u, "OD-13: 101STARS' 0x00/0x03 stay non-instructions in the shipped reading");
	rule_ = 0; gbuc_lcd_set_dc_rule(&l, rule_);
	gbuc_lcd_mosi(&l, 0x00u);
	CHECK_EQ(l.blank, 1u, "F17 loose (reading 0, kept for the probes): 0x00 decodes as display-control 0 = blank");
	/* Restore the state begin() left (display on, extended set H==1) so the stage below is untouched.
	 * Note the loose decode's own shape, measured here: it accepts 0x0C (its Display Control branch is
	 * `(b & 0xF0) == 0x00`) and classifies 0x2C as Function Set H==0, i.e. it reads the library's 0x2C
	 * as Function Set, NOT as display control — §F17's loose/strict difference in one line. */
	gbuc_lcd_mosi(&l, 0x20u);                      /* Function Set H==0 */
	gbuc_lcd_mosi(&l, 0x0Cu);                      /* loose Display Control 0x0C = normal */
	CHECK_EQ(l.blank, 0u, "F17: display on restored (loose 0x0C)");
	gbuc_lcd_mosi(&l, 0x20u);                      /* Function Set H==0: stay in the BASIC set — the frame
	                                              * flush below needs Set Y (0x4x) to decode as SETYADDR,
	                                              * which the extended set reads as Set bias. */
	gbuc_lcd_port_write(&l, GBUC_LCD_BIT_RST | GBUC_LCD_BIT_DC);
	CHECK_EQ(l.blank, 0u, "F17: the F17 witness restores begin()'s end state");

	/* The frame flush: 6 pages of data, then the trailing SETYADDR that ends
	 * Display::update() (Gamebuino_Display.cpp). */
	gbuc_lcd_port_write(&l, GBUC_LCD_BIT_RST | GBUC_LCD_BIT_DC);
	for (i = 0; i < 6u * GBUC_LCD_W; i++)
		gbuc_lcd_mosi(&l, 0x55u);
	gbuc_lcd_port_write(&l, GBUC_LCD_BIT_RST);
	gbuc_lcd_mosi(&l, 0x40u);
	CHECK_EQ(l.frames_sent, 1u, "6402: Display::update() shows as one frame");
	CHECK_EQ(gbuc_lcd_lit_pixels(&l), 84u * 6u * 4u,
	       "6402: the flush paints the whole panel");
}

/* ------------------------------------------------------------------ */
/* 5: corpus (plan.md §9 M1 "1-bit picture on NextUI", §10.4)             */
/* ------------------------------------------------------------------ */
static uint8_t *read_file(const char *path, size_t *len_out)
{
	FILE *f = fopen(path, "rb");
	long n;
	uint8_t *buf;

	if (!f)
		return NULL;
	fseek(f, 0, SEEK_END);
	n = ftell(f);
	fseek(f, 0, SEEK_SET);
	if (n <= 0) {
		fclose(f);
		return NULL;
	}
	buf = malloc((size_t)n + 1u);
	if (!buf) {
		fclose(f);
		return NULL;
	}
	if (fread(buf, 1u, (size_t)n, f) != (size_t)n) {
		free(buf);
		fclose(f);
		return NULL;
	}
	fclose(f);
	buf[n] = 0u;
	*len_out = (size_t)n;
	return buf;
}

/* plan.md §9 M1's bar ("1-bit picture on NextUI") on the pinned corpus, plus
 * plan.md §6.4's boundary claim ("the byte stream reaches the panel from
 * SPI.transfer").
 *
 * ASSERTED, all five titles: run without halting, deliver MOSI bytes, see the
 * Display::update() frame signature and light a picture. The plan2-port P0.6
 * census lines printed here name the decode branch of every command byte, so a
 * panel divergence can be called exercised or inert on a real title.
 *
 * RE-DATED 2026-11-24 (plan2-port P0.6), the a2k paragraph this stage carried
 * from 2026-11-21 is superseded by measurement. The corpus a2k.hex is the
 * arduino-cli rebuild of plan.md §10.4, and it drives the plan.md §2 lines:
 * tests/probe_lcdpins tests/games/a2k.hex 60 shows PORTC 00->08 (CE low),
 * 08->09 (PC0 RST high, DDRC=07 DDRB=2C), then 09->0B / 0B->09 = the CE pulse
 * around each SPDR byte (21, 14, BC = Set VOP 60, 20, ...). So under the frozen
 * pin map the panel is out of reset from frame 0 and renders: lit=686 at 20
 * frames, 597 at 120 frames with the §10.4 key sequence, ignored = 0,
 * ce_high = 0. The pre-R2 PC3/PC4/PC5 wiring is the 2015 binary's, not this
 * image's; the §10.4 substitution mechanism stands, its census numbers are the
 * ones above.
 */
static void stage_corpus(void)
{
	static const char *titles[] = {
		"blocks.hex", "braverats.ino.hex", "moumou.ino.hex",
		"sndfx.ino.hex", "a2k.hex"
	};
	int t;

	for (t = 0; t < (int)(sizeof(titles) / sizeof(titles[0])); t++) {
		struct gbuc_board b;
		struct gbuc_ctx *ctx;
		struct gbuc_lcd *l;
		char path[256];
		uint8_t *text, *image;
		size_t len = 0;
		struct ihex_stats st;
		unsigned f;

		snprintf(path, sizeof(path), "tests/games/%s", titles[t]);
		text = read_file(path, &len);
		if (!text) {
			printf("  SKIP: %s not present\n", titles[t]);
			continue;
		}
		image = malloc(GBUC_FLASH_SIZE);
		if (!image) {
			free(text);
			return;
		}
		gbuc_board_init(&b);
		if (ihex_load((const char *)text, len, image, GBUC_FLASH_SIZE, &st) != 0) {
			printf("  FAIL: %s did not load (%s)\n", titles[t], st.error);
			g_fails++;
			free(text);
			free(image);
			continue;
		}
		gbuc_board_load_flash(&b, image, GBUC_FLASH_SIZE);
		free(text);
		free(image);

		for (f = 0u; f < 20u && !gbuc_board_ctx(&b)->halted; f++)
			gbuc_board_run_frame(&b);

		ctx = gbuc_board_ctx(&b);
		l = gbuc_board_lcd(&b);
		printf("  %-20s halt=%u cycles=%llu pc=0x%04X data=%llu cmd=%llu "
		       "ignored=%llu ce_high=%llu rst_low=%llu frames=%llu lit=%u mode=%s vop=%u "
		       "y=%u x=%u lines rst=%d ce=%d dc=%d in_reset=%d\n",
		       titles[t], (unsigned)ctx->halted,
		       (unsigned long long)b.cycles_ran, (unsigned)ctx->pc,
		       (unsigned long long)l->bytes_data,
		       (unsigned long long)l->bytes_cmd,
		       (unsigned long long)l->bytes_ignored,
		       (unsigned long long)l->bytes_ce_high,
		       (unsigned long long)l->bytes_rst_low,
		       (unsigned long long)l->frames_sent,
		       gbuc_lcd_lit_pixels(l), gbuc_lcd_mode_name(l),
		       (unsigned)l->vop, (unsigned)l->y, (unsigned)l->x,
		       l->rst, l->ce, l->dc, l->in_reset);
		CHECK_EQ(ctx->halted, 0u, "6500: the title runs without halting");
		CHECK(l->bytes_data > 0u,
		      "6500: SPI.transfer bytes reach the panel (plan.md §6.4)");
		CHECK(l->frames_sent > 0u,
		      "6500: Display::update() frame signatures are seen (plan.md §6.4)");
		CHECK(gbuc_lcd_lit_pixels(l) > 0u,
		      "6500: the title paints a 1-bit picture (plan.md §9 M1)");

		/* plan2-port P0.6 census: which decode branch each command byte took. */
		printf("  %-20s cmd groups: nop00=%llu funcset=%llu display=%llu sety=%llu "
		       "setx=%llu vop=%llu bias=%llu temp=%llu unmodelled=%llu+%llu "
		       "sety_oob=%llu (RST_GATE=%d)\n", titles[t],
		       (unsigned long long)l->cmd_grp[GBUC_LCD_GRP_NOP00],
		       (unsigned long long)l->cmd_grp[GBUC_LCD_GRP_FUNCSET],
		       (unsigned long long)l->cmd_grp[GBUC_LCD_GRP_DISPLAY],
		       (unsigned long long)l->cmd_grp[GBUC_LCD_GRP_SETY],
		       (unsigned long long)l->cmd_grp[GBUC_LCD_GRP_SETX],
		       (unsigned long long)l->cmd_grp[GBUC_LCD_GRP_VOP],
		       (unsigned long long)l->cmd_grp[GBUC_LCD_GRP_BIAS],
		       (unsigned long long)l->cmd_grp[GBUC_LCD_GRP_TEMP],
		       (unsigned long long)l->cmd_grp[GBUC_LCD_GRP_H0_UNMODELLED],
		       (unsigned long long)l->cmd_grp[GBUC_LCD_GRP_H1_UNMODELLED],
		       (unsigned long long)l->sety_oob, GBUC_LCD_RST_GATE);
		/* The blank a 0x00 opens must be closed by a later display-control byte, on
		 * every title: upstream treats 0x00 as NOP (LcdDevice.cs:262-264) and the
		 * PCD8544 display-control instruction needs its 0x08 base bit, so a title
		 * that ended blank would be our invention showing on screen. */
		if (l->cmd_grp[GBUC_LCD_GRP_NOP00] > 0u)
			CHECK(strcmp(gbuc_lcd_mode_name(l), "normal") == 0,
			      "6600: a title that sends 0x00 ends in normal mode, not blank");
		CHECK_EQ(l->sety_oob, 0u,
		       "6600: no title sends SETYADDR 0x46/0x47 (the page-out-of-panel form)");
		CHECK_EQ(l->bytes_rst_low, 0u,
		       "6600: no MOSI byte is delivered while RST is low (D12 is inert here)");
	}
}


/* ------------------------------------------------------------------ */
/* 6: upstream panel parity (plan2-port P0.6)                             */
/* ------------------------------------------------------------------ */
/* A transcription of the golden panel's own rules, kept here (never in src/) so
 * the comparison is a gate and not a second model. MIT->MIT translation of
 * Simbuino.Emulator/LcdDevice.cs (plan.md §4, OD-1 Option A): the reset edge is
 * LcdDevice.cs:132-143, the byte decode is :235-283; Simbuino4Web's Lcd.js:51-62
 * and :97-160 run the same rules. Only the state the parity question has:
 * CurrentX / CurrentY / ExtendedMode, the panel pixels, and the two counters that
 * make upstream's side of the divergences visible (the SCE drop, the Refresh()).
 */
struct up_lcd {
	int x, y, ext;                      /* CurrentX, CurrentY, ExtendedMode */
	uint8_t px[GBUC_LCD_W * GBUC_LCD_H];/* Target[] (Pixels[] == Target when Persistence is off) */
	uint64_t drop_ce;                   /* bytes the SCE gate dropped (:238) */
	uint64_t refreshes;                 /* Refresh(true) at the page wrap (:256) */
	uint64_t oob_pixels;                /* SetPixel past the last row (:246 with CurrentY >= 6) */
};

static void up_init(struct up_lcd *u)
{
	memset(u, 0, sizeof(*u));
}

/* LcdDevice.cs:132-143 — the RST bit's rising edge, and nothing else. */
static void up_reset_changed(struct up_lcd *u, uint8_t oldv, uint8_t newv)
{
	int changed = oldv ^ newv;
	int i;

	if ((changed & 0x01) == 0)
		return;
	if ((newv & 0x01) == 0)
		return;
	u->x = 0;
	u->y = 0;
	u->ext = 0;
	for (i = 0; i < (int)sizeof(u->px); i++)
		u->px[i] = 0u;
}

/* LcdDevice.cs:245-246 + 158-166 (Target[] write). The panel is 84x48, so a
 * CurrentY of 6 or 7 indexes past the array: C# throws IndexOutOfRange, the JS
 * build grows its Pixels[] array. Counted here, not simulated. */
static void up_set_pixel(struct up_lcd *u, int x, int y, int color)
{
	if (y < 0 || y >= GBUC_LCD_H || x < 0 || x >= GBUC_LCD_W) {
		u->oob_pixels++;
		return;
	}
	u->px[y * GBUC_LCD_W + x] = color ? 255u : 0u;
}

/* LcdDevice.cs:235-283. ce/dc are the levels of the panel's lines at the moment
 * the byte arrives, which is what upstream reads (SCE_PORT.WriteRegister.Value,
 * DC_PORT.WriteRegister.Value). */
static void up_byte(struct up_lcd *u, int ce_high, int dc_high, uint8_t data)
{
	if (ce_high) {
		u->drop_ce++;
		return;
	}
	if (dc_high) {
		int i;

		for (i = 0; i < 8; i++)
			up_set_pixel(u, u->x, u->y * 8 + i, (data >> i) & 1);
		u->x++;
		if (u->x >= GBUC_LCD_W) {
			u->x = 0;
			u->y++;
			if (u->y >= GBUC_LCD_PAGES) {
				u->y = 0;
				u->refreshes++;
			}
		}
		return;
	}
	if (data == 0x00u)
		return;
	if ((data & 0xf8u) == 0x20u) {
		u->ext = (data & 1) != 0;
		return;
	}
	if (!u->ext) {
		if ((data & 0xf8u) == 0x40u)
			u->y = (data & 7) < (GBUC_LCD_H - 1) ? (data & 7) : (GBUC_LCD_H - 1);
		else if ((data & 0x80u) == 0x80u)
			u->x = (data & 0x7f) < (GBUC_LCD_W - 1) ? (data & 0x7f) : (GBUC_LCD_W - 1);
	}
}

static int up_lit(const struct up_lcd *u)
{
	int n = 0, i;

	for (i = 0; i < (int)sizeof(u->px); i++)
		n += u->px[i] != 0u ? 1 : 0;
	return n;
}

/* Put both engines in the same, explicit state: out of reset, CE low, DC low,
 * column 10, page 2, addressing mode `ext`. */
static void parity_state(struct gbuc_lcd *l, struct up_lcd *u, int ext)
{
	gbuc_lcd_init(l);
	gbuc_lcd_set_dc_rule(l, 0u);   /* the transcribed upstream model IS the loose decode (§12 OD-13) */
	gbuc_lcd_port_write(l, GBUC_LCD_BIT_RST);
	l->x = 10u;
	l->y = 2u;
	l->extended = ext;
	up_init(u);
	u->x = 10;
	u->y = 2;
	u->ext = ext;
}

static void stage_upstream_parity(void)
{
	struct gbuc_lcd l;
	struct up_lcd u;
	int pre, b, i;

	/* Stage 6 compares our decoder with the TRANSCRIBED upstream model, which is the loose
	 * (PCF-style) decode; the shipped reading is 3 (§12 OD-13), so this stage names its own. */
	l.dc_rule = 0u;
	int div = 0, clamp = 0, we_act_upstream_ignores = 0;

	printf("== stage 6: upstream panel parity (plan2-port P0.6, GBUC_LCD_RST_GATE=%d)\n",
	       GBUC_LCD_RST_GATE);

	/* --- 6a: the decode order, all 512 (mode x command byte) cases.
	 * The axis is (x, y, extended): that is the state the golden panel has. Our
	 * plan.md §6.4 additions (display modes, TD, PD, VOP, bias, temp) have no
	 * upstream counterpart, so they are counted, not called a failure. */
	for (pre = 0; pre < 2; pre++) {
		for (b = 0; b < 256; b++) {
			uint64_t cmd0, sety0;
			int touched;

			parity_state(&l, &u, pre);
			cmd0 = l.bytes_cmd;
			sety0 = l.sety_oob;
			gbuc_lcd_mosi(&l, (uint8_t)b);
			up_byte(&u, l.ce, l.dc, (uint8_t)b);
			(void)cmd0;

			if (l.x != u.x || l.y != u.y || l.extended != u.ext) {
				div++;
				printf("   diverge ext=%d cmd=0x%02X: ours x=%u y=%u ext=%d / "
				       "upstream x=%d y=%d ext=%d\n", pre, b,
				       l.x, l.y, l.extended, u.x, u.y, u.ext);
			}
			clamp += l.sety_oob > sety0;
			touched = (l.powerdown != 0) + (l.allon != 0) + (l.blank != 0) +
				(l.invert != 0) + (l.vop != 0) + (l.bias != 0) + (l.temp != 0);
			if (touched && u.x == 10 && u.y == 2 && u.ext == pre)
				we_act_upstream_ignores++;
		}
	}
	printf("   512 (mode x command) cases: (x, y, extended) divergences = %d, "
	       "SETYADDR clamped = %d, bytes we decode into plan.md §6.4 fields "
	       "upstream has no counterpart for = %d\n", div, clamp,
	       we_act_upstream_ignores);
	CHECK_EQ(div, 2, "the addressing axis diverges on exactly 2 of 512 cases");
	CHECK_EQ(clamp, 2, "the clamp fires on exactly the two page-out-of-panel forms");

	/* --- 6b: one full 504-byte frame, compared pixel by pixel (per frame, never
	 * per instruction: plan2-port §6). */
	{
		uint32_t seed = 12345u;
		int diff = 0;

		gbuc_lcd_init(&l);
	gbuc_lcd_set_dc_rule(&l, 0u);   /* this suite is written against the loose decode; the shipped default is 2 (§12 OD-13) */
		gbuc_lcd_port_write(&l, GBUC_LCD_BIT_RST);      /* RST high, CE low, DC low */
		up_init(&u);
		gbuc_lcd_command(&l, 0x40u);                    /* page 0 */
		gbuc_lcd_command(&l, 0x80u);                    /* column 0 */
		gbuc_lcd_port_write(&l, GBUC_LCD_BIT_RST | GBUC_LCD_BIT_DC);
		for (i = 0; i < GBUC_LCD_PAGES * GBUC_LCD_W; i++) {
			uint8_t v;

			seed = seed * 1103515245u + 12345u;
			v = (uint8_t)(seed >> 16);
			gbuc_lcd_mosi(&l, v);
			up_byte(&u, l.ce, l.dc, v);
		}
		for (i = 0; i < GBUC_LCD_W * GBUC_LCD_H; i++) {
			int col = i % GBUC_LCD_W;
			int row = i / GBUC_LCD_W;
			int ours = (l.ram[row / 8][col] >> (row % 8)) & 1;
			int theirs = u.px[i] != 0u;

			diff += ours != theirs;
		}
		CHECK_EQ(diff, 0, "one 504-byte frame paints the identical 4032 pixels");
		CHECK_EQ(gbuc_lcd_lit_pixels(&l), (unsigned)up_lit(&u), "the lit count agrees");
		CHECK_EQ(l.x, u.x, "the frame ends at the same column");
		CHECK_EQ(l.y, u.y, "the frame ends at the same page");
		CHECK_EQ(u.refreshes, 1u, "upstream's frame clock is the page wrap (1 Refresh)");
		CHECK_EQ(l.frames_sent, 0u,
		       "our frame clock is the trailing SETYADDR: 0 frames in a data-only stream");
	}

	/* --- 6c: the horizontal wrap and the page wrap, two full panels in a row. */
	{
		int at_wrap_x = -1, at_wrap_y = -1;

		gbuc_lcd_init(&l);
	gbuc_lcd_set_dc_rule(&l, 0u);   /* this suite is written against the loose decode; the shipped default is 2 (§12 OD-13) */
		gbuc_lcd_port_write(&l, GBUC_LCD_BIT_RST | GBUC_LCD_BIT_DC);
		up_init(&u);
		for (i = 0; i < 2 * GBUC_LCD_PAGES * GBUC_LCD_W; i++) {
			gbuc_lcd_mosi(&l, 0xA5u);
			up_byte(&u, l.ce, l.dc, 0xA5u);
			if (i == GBUC_LCD_PAGES * GBUC_LCD_W - 1) {
				at_wrap_x = l.x;
				at_wrap_y = l.y;
				CHECK_EQ(l.x, u.x, "first page wrap: same column as upstream");
				CHECK_EQ(l.y, u.y, "first page wrap: same page as upstream");
			}
		}
		CHECK_EQ(at_wrap_x, 0, "the column wrap lands on 0 (mid-stream)");
		CHECK_EQ(at_wrap_y, 0, "the page wrap lands on 0 (mid-stream)");
		CHECK_EQ(l.x, u.x, "after 1008 bytes both engines are at the same column");
		CHECK_EQ(l.y, u.y, "after 1008 bytes both engines are at the same page");
		CHECK_EQ(l.x, 0u, "the column wrap lands on 0");
		CHECK_EQ(l.y, 0u, "the page wrap lands on 0");
		CHECK_EQ(u.refreshes, 2u, "upstream refreshed twice, at both page wraps");
	}

	/* --- 6d: the RST edge trio (divergence D12, the knob's axis). */
	{
		uint64_t ig0, rl0;

		/* (i) The library's begin() pulse, with a byte injected while RST is low.
		 * The rising edge is a reset in both models, so it erases the injected
		 * byte's effect: the state at the end of the pulse is parity. */
		gbuc_lcd_init(&l);
	gbuc_lcd_set_dc_rule(&l, 0u);   /* this suite is written against the loose decode; the shipped default is 2 (§12 OD-13) */
		up_init(&u);
		gbuc_lcd_port_write(&l, GBUC_LCD_BIT_RST);
		up_reset_changed(&u, 0x00u, GBUC_LCD_BIT_RST);
		gbuc_lcd_port_write(&l, 0x00u);                 /* begin(): RST low */
		ig0 = l.bytes_ignored;
		rl0 = l.bytes_rst_low;
		gbuc_lcd_mosi(&l, 0x21u);
		up_byte(&u, 0, 0, 0x21u);
		CHECK_EQ(l.in_reset, GBUC_LCD_RST_GATE ? 1u : 0u,
		       "mid-pulse: our model gates on RST, upstream does not");
#if GBUC_LCD_RST_GATE
		CHECK_EQ(l.bytes_ignored - ig0, 1u, "mid-pulse: the byte is ignored (chip)");
#else
		CHECK_EQ(l.bytes_ignored - ig0, 0u, "mid-pulse: RST drops nothing (upstream)");
#endif
		CHECK_EQ(l.bytes_rst_low - rl0, 1u, "mid-pulse: the census counts it on both knobs");
		CHECK_EQ(u.ext, 1, "mid-pulse: upstream decoded the byte it accepted");
		CHECK_EQ(l.extended, GBUC_LCD_RST_GATE ? 0 : 1,
		       "mid-pulse: our model never decoded it (knob 1) / upstream did (knob 0)");
		gbuc_lcd_port_write(&l, GBUC_LCD_BIT_RST);      /* begin(): RST high */
		up_reset_changed(&u, 0x00u, GBUC_LCD_BIT_RST);
		CHECK_EQ(l.x, u.x, "end of the begin() pulse: same column");
		CHECK_EQ(l.y, u.y, "end of the begin() pulse: same page");
		CHECK_EQ(l.extended, u.ext, "end of the begin() pulse: both in basic mode");
		CHECK_EQ(up_lit(&u), 0, "end of the begin() pulse: upstream's panel is clear");
		CHECK_EQ(gbuc_lcd_lit_pixels(&l), 0u, "end of the begin() pulse: ours is clear");

		/* (ii) The falling edge alone: the chip clears the panel and drops bytes,
		 * upstream keeps both. This is the divergence the knob selects. */
		gbuc_lcd_init(&l);
	gbuc_lcd_set_dc_rule(&l, 0u);   /* this suite is written against the loose decode; the shipped default is 2 (§12 OD-13) */
		up_init(&u);
		gbuc_lcd_port_write(&l, GBUC_LCD_BIT_RST);
		up_reset_changed(&u, 0x00u, GBUC_LCD_BIT_RST);
		gbuc_lcd_port_write(&l, GBUC_LCD_BIT_RST | GBUC_LCD_BIT_DC);
		up_byte(&u, 0, 1, 0xFFu);
		gbuc_lcd_mosi(&l, 0xFFu);
		CHECK_EQ(gbuc_lcd_lit_pixels(&l), 8u, "before the falling edge: 8 pixels");
		CHECK_EQ(up_lit(&u), 8, "before the falling edge: upstream has the same 8");
		gbuc_lcd_port_write(&l, 0x00u);                 /* RST low, no rising edge */
		ig0 = l.bytes_ignored;
		rl0 = l.bytes_rst_low;
		gbuc_lcd_mosi(&l, 0x5Au);
		up_byte(&u, l.ce, l.dc, 0x5Au);
		CHECK_EQ(l.bytes_rst_low - rl0, 1u, "the census counts the RST-low byte on both knobs");
		CHECK_EQ(gbuc_lcd_lit_pixels(&l), GBUC_LCD_RST_GATE ? 0u : 8u,
		       GBUC_LCD_RST_GATE ?
		       "falling edge resets the panel and the next byte is dropped (knob 1)" :
		       "falling edge clears nothing here, as upstream (knob 0)");
		CHECK_EQ(up_lit(&u), 8, "upstream: the falling edge changes nothing, and 0x5A "
		       "is a command it does not decode");
		CHECK_EQ(l.bytes_ignored - ig0, GBUC_LCD_RST_GATE ? 1u : 0u,
		       "the drop is the knob's axis (D12)");

		/* (iii) A byte delivered with CE high: upstream drops it. On the shipped CE gate
		 * (GBUC_LCD_CE_GATE = 1) we drop it too, which is upstream parity and the price of
		 * sharing the wire with the card (plan.md §12 **OD-25**); on the record knob
		 * (= 0) we take it, which is the D8 divergence plan2-port pinned. Stage 1 pins the
		 * same axis. */
		gbuc_lcd_init(&l);
	gbuc_lcd_set_dc_rule(&l, 0u);   /* this suite is written against the loose decode; the shipped default is 2 (§12 OD-13) */
		gbuc_lcd_port_write(&l, GBUC_LCD_BIT_RST);
		up_init(&u);
		gbuc_lcd_port_write(&l, GBUC_LCD_BIT_RST | GBUC_LCD_BIT_CE);
		gbuc_lcd_mosi(&l, 0x21u);
		up_byte(&u, 1, 0, 0x21u);
		CHECK_EQ(u.ext, 0, "CE high: upstream dropped the byte");
		CHECK_EQ(l.extended, GBUC_LCD_CE_GATE ? 0u : 1u,
			 GBUC_LCD_CE_GATE ? "CE high: the gate drops it, as upstream does (OD-25 parity)"
					    : "CE high: we took it (D8, the record knob)");
		CHECK_EQ(l.bytes_ce_high, 1u, "CE high: counted, not silently taken");
	}
}

int main(void)
{
	stage_panel_state();
	stage_compose();
	stage_spi();
	stage_spi_module();
	stage_library();
	stage_corpus();
	stage_upstream_parity();

	if (g_fails != 0) {
		printf("lcd_test: %d check(s) failed\n", g_fails);
		return 1;
	}
	printf("lcd_test: all checks passed\n");
	return 0;
}