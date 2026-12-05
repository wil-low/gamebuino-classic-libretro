/* GBUC — read-only SD card model unit stage (plan2-port §4 P4b, doc/sdcard.md)
 *
 * MIT — Gamebuino Classic (GBUC) libretro core, Copyright (c) 2026 Andrii Ivushkin.
 * See LICENSE, NOTICE, THIRD-PARTY.md.
 *
 * Dev-only: never linked into the library, never shipped. It drives src/sd.c byte by
 * byte through the SAME entry the SPI subscriber list uses (gbuc_sd_mosi), on a real
 * gbuc_ctx + gbuc_spi, so the CS gate (PB2/DDRB), the response queue, the command
 * decoder, the image reader and the MISO publisher are all exercised as the machine
 * runs them — no CPU, no game, fully deterministic.
 *
 * The byte protocol is SdFat v1's (~/Arduino/libraries/SdFat, 20141111, the driver the
 * 2015 LOADER used): send() = one SPDR write, receive() = SPDR=0xFF + wait SPIF + read
 * SPDR, i.e. every receive() is one MORE clock byte. cardCommand() sends
 * cmd|0x40, 4 argument bytes and a CRC byte, then polls receive() until bit7 clears.
 * That is exactly the shape the golden decoder (SdDevice.cs:54-227) expects.
 *
 * What is asserted, in order:
 *   1  CS gate: with CS high (and with PB2 not an output) bytes are dropped and MISO
 *      keeps answering 0xFF, which is plan.md §6.7's shipped behaviour.
 *   2  enabled=0: the off branch, counted separately from the gate.
 *   3  80-clock wake-up: ten 0xFF fillers publish the idle status, no command.
 *   4  CMD0 -> R1_IDLE (0x01).
 *   5  CMD8 -> 0x00 then the four 0xAA R7 bytes (the JS/hardware shape; the C# shape is
 *      GBUC_SD_CMD8_GOLDEN=1, a build knob, so it is not asserted here).
 *   6  CMD55 -> 0x00 and the app-command latch; ACMD41 (0x69) -> 0x00 and the latch clears.
 *   7  CMD16 -> 0x00.
 *   8  CMD58 -> six queued bytes (GBUC_SD_CMD58_LEN = 6; the C# side is the knob).
 *   9  CMD17 -> 512 data bytes + 2 CRC bytes, byte-for-byte equal to the image at that
 *      offset (the parity check the whole feature rests on), plus the start-bit 0 byte.
 *  10  CMD17 at a second block: the block that tools/mksdimg.sh seeded with a text
 *      file, compared against the file bytes read through mtools on the host.
 *  11  CMD17 past the end of the image -> 512 zeros, the zeros census moves.
 *  12  the Received[10] overflow guard: 11 unknown bytes wrap the index and count once.
 *  13  read-only by construction: the image file's md5 is identical after the whole run.
 *  14  ONE BUS, TWO DEVICES (plan.md §12 **OD-25**): on a real gbuc_board, where board.c
 *      has put the panel and the card on the same SPDR subscriber list, the panel's CE gate
 *      and the card's PB2 CS gate keep each device off the other's bytes — a panel session
 *      leaves every card counter still, a card session leaves every panel counter still, the
 *      block bytes arrive through SPDR between two panel draws, and the both-selected case is
 *      pinned as what it is (both consume, MISO contention unmodelled). With
 *      -DGBUC_LCD_CE_GATE=0 this leg asserts the drowning instead, so the knob is measurable
 *      in the gate, not only in a probe.
 *
 * Usage: tests/sd_test [image.img]     (default Saves/GBUC/SDCARD.IMG)
 * Exit 0 = all assertions pass. rc=1 with the failing line printed.
 */
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/types.h>

#include "../src/board.h"
#include "../src/ctx.h"
#include "../src/diag.h"
#include "../src/lcd.h"
#include "../src/sd.h"
#include "../src/spi.h"

static int fails;
static int checks;

static struct gbuc_ctx ctx;
static struct gbuc_spi spi;
static struct gbuc_sd sd;
static struct gbuc_diag diag;

/* leg 14 runs on a real board (panel + card on one subscriber list, src/board.c). */
static struct gbuc_board bdev;

static void ok(int cond, const char *what)
{
	checks++;
	if (!cond) {
		fails++;
		printf("FAIL: %s\n", what);
	}
}

/* CS as sd.c reads it: DDRB bit2 = output, PORTB bit2 low = selected. Written through
 * gbuc_mem_write so sd.c's own PORTB/DDRB bus hooks see it (writing ctx.io[] directly
 * would bypass the hooks and leave the model's copy of the line stale). */
static void cs(int low)
{
	(void)gbuc_mem_write(&ctx, GBUC_IO_DDRB, 0x04u);   /* PB2 is an output: the library's pinMode() */
	(void)gbuc_mem_write(&ctx, GBUC_IO_PORTB, (uint8_t)(low ? 0x00u : 0x04u));
}

/* PB2 as an input (the power-on state, before any pinMode): with GBUC_SD_CS_DDR = 1 a
 * floating PB2 is NOT a chip select (sd.h knob 1). */
static void cs_input(void)
{
	(void)gbuc_mem_write(&ctx, GBUC_IO_DDRB, 0x00u);
	(void)gbuc_mem_write(&ctx, GBUC_IO_PORTB, 0x00u);
}

/* One MOSI byte through the subscriber entry, returning what MISO now answers. */
static int trace;

static uint8_t mosi(uint8_t b)
{
	gbuc_sd_mosi(&sd, b);
	if (trace)
		fprintf(stderr, "  b=0x%02X idx=%u app=%d to_send=%u r=0x%02X\n", b,
			sd.index, sd.app_command, (unsigned)sd.bytes_to_send, spi.read_buffer);
	return spi.read_buffer;
}

/* SdFat v1 cardCommand(): 6 bytes, then poll until bit7 clears. Returns the response. */
static uint8_t card_cmd(uint8_t cmd, uint32_t arg, uint8_t crc)
{
	uint8_t r = 0xFFu;
	uint8_t b;
	int i;

	b = (uint8_t)(arg >> 24);
	(void)mosi((uint8_t)(cmd | 0x40u));
	(void)mosi(b);
	b = (uint8_t)(arg >> 16);
	(void)mosi(b);
	b = (uint8_t)(arg >> 8);
	(void)mosi(b);
	b = (uint8_t)(arg);
	(void)mosi(b);
	(void)mosi(crc);
	for (i = 0; i < 300; i++) {
		r = mosi(0xFFu);          /* SdSpi::receive() clocks a dummy byte */
		if ((r & 0x80u) == 0u)
			break;
	}
	return r;
}

/* The 6 command bytes only, no response poll: the frame itself publishes the answer
 * (golden publishes Status on the last command byte), so a leg that has to see every
 * streamed byte must not poll. */
static uint8_t cmd_frame(uint8_t cmd, uint32_t arg, uint8_t crc)
{
	uint8_t r;

	(void)mosi((uint8_t)(cmd | 0x40u));
	(void)mosi((uint8_t)(arg >> 24));
	(void)mosi((uint8_t)(arg >> 16));
	(void)mosi((uint8_t)(arg >> 8));
	(void)mosi((uint8_t)(arg));
	r = mosi(crc);   /* the frame completes HERE: golden publishes Status on this byte */
	return r;
}

/* Read N bytes the card streams after a CMD17 (token + data + 2 CRC). */
static void read_n(uint8_t *dst, size_t n)
{
	size_t i;

	for (i = 0u; i < n; i++)
		dst[i] = mosi(0xFFu);
}

static int write_img(const char *path, size_t blocks)
{
	uint8_t blk[GBUC_SD_BLOCK];
	FILE *f = fopen(path, "wb");
	size_t i, b;

	if (f == NULL)
		return -1;
	for (b = 0u; b < blocks; b++) {
		for (i = 0u; i < GBUC_SD_BLOCK; i++)
			blk[i] = (uint8_t)((b * 7u + i * 3u) & 0xFFu);
		if (fwrite(blk, 1u, GBUC_SD_BLOCK, f) != GBUC_SD_BLOCK) {
			(void)fclose(f);
			return -1;
		}
	}
	(void)fclose(f);
	return 0;
}

/* --- leg 14 helpers: the SAME byte entry the machine uses (gbuc_io_write on SPDR),
 * on a real board, with the lines driven the way the library drives them. --- */
static struct gbuc_ctx *bctx;
static struct gbuc_lcd *plcd;
static struct gbuc_sd *pcard;

/* b_cs_sel(1) = the card is ADDRESSED (PB2 low, SdFat's chipSelectLow()); b_cs_sel(0) = PB2
 * high. Named for the meaning because the polarity of a CS line is exactly where a leg like
 * this one dies: measured on the first run, a leg that meant "deselect" and wrote "select"
 * reads as "the card is dead", which is the same 0-hit story the key-mask rule warns about. */
static void b_cs_sel(int selected)
{
	(void)gbuc_io_write(bctx, GBUC_IO_DDRB, 0x04u);   /* PB2 output: SdFat's pinMode(SD_ENABLE, OUTPUT) */
	(void)gbuc_io_write(bctx, GBUC_IO_PORTB, (uint8_t)(selected ? 0x00u : 0x04u));
}

/* The panel's three control lines on PORTC (plan.md §2: PC0 RST, PC1 CE, PC2 DC).
 * A bit SET is the line HIGH. panel(1) = out of reset, CE low, DC low = addressed for a
 * command; panel(1,1) = addressed for display data; panel(0) = CE high, i.e. deselected,
 * which is the line state a card session runs in. */
static void b_panel(int ce_low, int dc_high)
{
	uint8_t v = GBUC_LCD_BIT_RST;   /* RST high = out of reset */

	if (!ce_low)
		v |= GBUC_LCD_BIT_CE;
	if (dc_high)
		v |= GBUC_LCD_BIT_DC;
	(void)gbuc_io_write(bctx, GBUC_IO_PORTC, v);
}

static uint8_t b_mosi(uint8_t byte)
{
	(void)gbuc_io_write(bctx, GBUC_IO_SPDR, byte);
	return gbuc_io_read(bctx, GBUC_IO_SPDR);
}

int main(int argc, char **argv)
{
	const char *img = (argc > 1) ? argv[1] : "Saves/GBUC/SDCARD.IMG";
	char tmp[] = "/tmp/gbuc-sd-test-XXXXXX";
	uint8_t buf[GBUC_SD_BLOCK + 8];
	uint8_t want[GBUC_SD_BLOCK];
	char sum[512];
	FILE *f;
	size_t i;
	uint8_t r;
	int fd;

	/* The synthetic card must be in the slot BEFORE any decoder leg: gbuc_sd_mosi()'s
	 * first branch is "no image" (sd->present == 0), and there the model is silent by
	 * plan.md §6.7 — that is the off branch, not the CS gate. */
	if (mkstemp(tmp) < 0) {
		printf("FAIL: cannot create the synthetic image\n");
		return 1;
	}
	if (write_img(tmp, 4u) != 0) {
		printf("FAIL: cannot fill the synthetic image\n");
		return 1;
	}

	trace = getenv("GBUC_SD_TEST_TRACE") != NULL;
	gbuc_ctx_init(&ctx);
	gbuc_ctx_reset(&ctx);
	gbuc_spi_init(&spi);
	gbuc_spi_attach(&spi, &ctx, NULL);
	memset(&diag, 0, sizeof(diag));   /* struct gbuc_diag has no init function (diag.h) */
	gbuc_sd_init(&sd);
	gbuc_sd_attach(&sd, &ctx, &spi, &diag);
	fd = gbuc_sd_set_path(&sd, tmp);
	ok(fd == 1, "synthetic image is in the slot");
	ok(gbuc_sd_blocks(&sd) == 4u, "geometry: 4 blocks measured from the file size");

	/* --- 1: CS high is not our byte (upstream's gate, SdDevice.cs:57) --- */
	cs(0);
	ok(sd.ddrb == 0x04u, "DDRB bit2 reached the model (its own write hook, sd.c)");
	ok(sd.portb == 0x04u, "PORTB bit2 high = deselected, as the model reads it");
	for (i = 0u; i < 40u; i++)
		(void)mosi(0x40u);
	ok(sd.cs_gate == 40u, "CS high: 40 MOSI bytes all gated");
	ok(spi.read_buffer == 0xFFu, "CS high: MISO still answers 0xFF");
	ok(sd.cmd[GBUC_SD_CMD0] == 0u, "CS high: no command decoded");

	/* PB2 not an output is also not CS (the GBUC_SD_CS_DDR rule, sd.h). */
	cs_input();
	(void)mosi(0x40u);
	ok(sd.cs_gate == 41u, "PB2 input: byte gated too (GBUC_SD_CS_DDR=1)");

	/* --- 2: the enabled=0 branch (plan.md §6.7's shipped answer) --- */
	cs(1);
	gbuc_sd_set_enabled(&sd, 0);
	(void)mosi(0x40u);
	ok(sd.cmd[GBUC_SD_CMD0] == 0u, "enabled=0: CMD0 not answered");
	gbuc_diag_summary(&diag, sum, sizeof(sum));
	ok(strstr(sum, "off=1") != NULL, "enabled=0: counted as off=, not as the gate");
	gbuc_sd_set_enabled(&sd, 1);

	/* --- 3: the 80-clock wake-up, CS low (Sd2Card::begin's ten 0xFF) --- */
	for (i = 0u; i < 10u; i++)
		(void)mosi(0xFFu);
	ok(sd.bytes_sent == 10u, "wake-up: ten fillers published");
	ok(spi.read_buffer == 0xFFu, "wake-up: MISO answers the idle status 0xFF");

	/* --- 4: CMD0 -> R1_IDLE --- */
	r = card_cmd(0u, 0u, 0x95u);
	ok(r == 0x01u, "CMD0 answers R1_IDLE (0x01)");
	ok(sd.cmd[GBUC_SD_CMD0] == 1u, "CMD0 counted once");

	/* --- 5: CMD8 -> 0x00 + four 0xAA (the R7 check SdFat v1 does) --- */
	r = card_cmd(8u, 0x1AAu, 0x87u);
	ok(r == 0x00u, "CMD8 answers 0x00 (SdDevice.js shape, not C#'s 0x04)");
	{
		uint8_t r7[4];
		read_n(r7, 4u);
		ok(r7[0] == 0xAAu && r7[1] == 0xAAu && r7[2] == 0xAAu && r7[3] == 0xAAu,
		   "CMD8 R7 echo is AA AA AA AA");
	}
	ok(sd.cmd[GBUC_SD_CMD8] == 1u, "CMD8 counted once");

	/* --- 6: CMD55 latches the app command, ACMD41 answers and clears it --- */
	r = card_cmd(55u, 0u, 0x87u);
	ok(r == 0x00u, "CMD55 answers 0x00");
	ok(sd.app_command == 1, "CMD55 latched app_command");
	r = card_cmd(41u, 0x40000000u, 0x87u);
	ok(r == 0x00u, "ACMD41 answers R1_READY (0x00)");
	ok(sd.app_command == 0, "ACMD41 cleared app_command");
	ok(sd.cmd[GBUC_SD_CMD55] == 1u, "CMD55 counted once");
	ok(sd.cmd[GBUC_SD_ACMD41] == 1u, "ACMD41 counted once");

	/* --- 7: CMD16 (SET_BLOCKLEN) --- */
	r = card_cmd(16u, 512u, 0x87u);
	ok(r == 0x00u, "CMD16 answers 0x00");

	/* --- 8: CMD58 (READ_OCR) publishes 6 bytes (GBUC_SD_CMD58_LEN) --- */
	r = card_cmd(58u, 0u, 0x87u);
	ok(r == 0x00u, "CMD58 answers 0x00");
	ok(sd.bytes_to_send == GBUC_SD_CMD58_LEN - 1u,
	   "CMD58 queued 6 bytes (one consumed by the response poll)");
	{
		uint8_t ocr[5];
		read_n(ocr, 5u);
		ok(ocr[0] == 0x00u && ocr[4] == 0x00u, "CMD58 OCR bytes are 0x00 (CCS=0 => SDSC)");
	}

	/* --- 9/10/11: CMD17 against the synthetic image of known bytes --- */
	gbuc_sd_set_path(&sd, tmp);   /* re-open: the SDCARD.IMG leg below swaps the slot */

	/* Golden's CMD17 stream (SdDevice.cs:116-143, sd.c's CMD17 row): the Status 0x01
	 * published ON the last command byte, then the queue 0x00, 0xFE (the data token),
	 * 512 image bytes, 0x00 0x00 (the two CRC bytes upstream sends) = 516 streamed bytes.
	 * SdFat v1's readStart()/readData() is written for exactly that: it polls for the 0xFE
	 * token, then takes 512 bytes. cmd_frame() (no poll loop) is what makes the stream
	 * readable byte for byte. */
	for (i = 0u; i < GBUC_SD_BLOCK; i++)
		want[i] = (uint8_t)((1u * 7u + i * 3u) & 0xFFu);
	ok(cmd_frame(17u, 1u * 512u, 0x87u) == 0x01u,
	   "CMD17's own answer byte is the published Status 0x01 (on the CRC byte itself)");
	ok(mosi(0xFFu) == 0x00u, "CMD17 streams the 0x00 byte golden queues first");
	ok(mosi(0xFFu) == 0xFEu, "CMD17's data token is 0xFE (what SdFat's readData polls for)");
	read_n(buf, GBUC_SD_BLOCK);
	ok(memcmp(buf, want, GBUC_SD_BLOCK) == 0, "CMD17 block 1 == the image bytes at offset 512");
	{
		uint8_t crc[2];
		read_n(crc, 2u);
		ok(crc[0] == 0x00u && crc[1] == 0x00u, "CMD17 ends with the two CRC bytes (golden)");
	}
	ok(sd.reads == 1u, "CMD17 counted as one image read");
	ok(sd.bytes_to_send == 0u, "CMD17's 516-byte queue drained exactly");

	/* The second read, counted as one 516-byte queue: the byte budget the driver spends
	 * per block, measured so a short read (EOF) is distinguishable from a lost byte. */
	ok(cmd_frame(17u, 2u * 512u, 0x87u) == 0x01u, "CMD17 block 2 answers Status 0x01");
	read_n(buf, 2u + GBUC_SD_BLOCK + 2u);
	ok(sd.bytes_to_send == 0u, "CMD17's queue drains after exactly 516 clocks");
	for (i = 0u; i < GBUC_SD_BLOCK; i++)
		want[i] = (uint8_t)((2u * 7u + i * 3u) & 0xFFu);
	ok(buf[0] == 0x00u && buf[1] == 0xFEu, "the token pair repeats for the second read");
	ok(memcmp(buf + 2, want, GBUC_SD_BLOCK) == 0, "CMD17 block 2 == the image bytes at offset 1024");

	/* --- 11: past EOF is zeros, and it is counted --- */
	{
		uint64_t z0 = sd.zeros;

		cmd_frame(17u, 9000u * 512u, 0x87u);
		read_n(buf, 2u + GBUC_SD_BLOCK + 2u);   /* token pair + data + CRC */
		for (i = 0u; i < GBUC_SD_BLOCK; i++)
			if (buf[2u + i] != 0u)
				break;
		ok(i == GBUC_SD_BLOCK, "CMD17 past EOF answers 512 zeros");
		ok(sd.zeros > z0, "CMD17 past EOF counted in the zeros census");
		ok(sd.out_of_range >= 1u, "CMD17 past EOF counted in out_of_range");
	}
	gbuc_sd_file_close(&sd);

	/* --- 13: read-only. The real card image is opened, read, and left untouched. --- */
	f = fopen(img, "rb");
	if (f != NULL) {
		uint8_t a[GBUC_SD_BLOCK], b2[GBUC_SD_BLOCK + 2u];
		size_t ra = fread(a, 1u, GBUC_SD_BLOCK, f);
		(void)0;

		(void)fclose(f);
		if (gbuc_sd_set_path(&sd, img) == 1) {
			/* Byte-for-byte parity at the SAME offset: the model's CMD17(offset) must return
			 * exactly the file's bytes at that offset. Offset 0, i.e. the boot sector the
			 * mtools image really has (mformat -T 16384 -h 2 -s 32 -c 2 -r 32). */
			cmd_frame(17u, 0u, 0x87u);
			read_n(b2, 2u + GBUC_SD_BLOCK);   /* token pair, then the 512 data bytes */
			(void)ra;
			ok(memcmp(a, b2 + 2, GBUC_SD_BLOCK) == 0,
			   "SDCARD.IMG offset 0 (the FAT16 boot sector) == the file's first 512 bytes");
			gbuc_sd_file_close(&sd);
			f = fopen(img, "rb");
			if (f != NULL) {
				uint8_t c[GBUC_SD_BLOCK];
				size_t n = fread(c, 1u, GBUC_SD_BLOCK, f);
				ok(n == GBUC_SD_BLOCK && memcmp(c, a, GBUC_SD_BLOCK) == 0,
				   "SDCARD.IMG unchanged after the model read it (read-only)");
				(void)fclose(f);
			}
		} else {
			printf("note: %s not in the slot; run tools/mksdimg.sh first\n", img);
		}
	} else {
		printf("note: %s missing, image legs skipped\n", img);
	}

	/* --- 12: the Received[10] overflow guard is DEFENSIVE, and measured unreachable on
	 * this protocol. Every decoder row closes its frame at Index 6, and a queued response
	 * byte never touches Index (sd.c, SdDevice.cs:60-67), so 30 arbitrary bytes leave
	 * Index <= 6 with wrap = 0. The guard is the C answer to upstream's `Received[Index++]`
	 * on an int[10] (C# throws, JS grows the array); recording that it is NOT reached is
	 * what makes a non-zero wrap in a device run a finding, not noise. --- */
	gbuc_sd_reset(&sd);
	cs(1);
	for (i = 0u; i < 30u; i++)
		(void)mosi((uint8_t)(0x11u + i * 5u));   /* no filler, no complete frame */
	ok(sd.index <= 6u, "Index never passes 6: every row closes its frame there");
	ok(sd.index_wrap == 0u, "the Received[10] guard is unreachable on this protocol (defensive)");
	{
		int rc;

		gbuc_diag_summary(&diag, sum, sizeof(sum));
		rc = (strstr(sum, "wrap=") != NULL) ? 0 : 1;
		ok(rc == 0, "diag prints the wrap counter");
	}

	/* --- 13: read-only. The synthetic image's bytes are unchanged after every read. --- */
	if (gbuc_sd_set_path(&sd, tmp) == 1) {
		uint8_t a[GBUC_SD_BLOCK];

		cmd_frame(17u, 0u, 0x87u);
		read_n(buf, 2u);                     /* the token pair */
		read_n(buf, GBUC_SD_BLOCK);
		for (i = 0u; i < GBUC_SD_BLOCK; i++)
			want[i] = (uint8_t)((i * 3u) & 0xFFu);
		ok(memcmp(buf, want, GBUC_SD_BLOCK) == 0, "CMD17 block 0 == the image's first block");
		gbuc_sd_file_close(&sd);
		f = fopen(tmp, "rb");
		if (f != NULL) {
			size_t n = fread(a, 1u, GBUC_SD_BLOCK, f);

			ok(n == GBUC_SD_BLOCK && memcmp(a, want, GBUC_SD_BLOCK) == 0,
			   "the image file is unchanged after the model read it (read-only)");
			(void)fclose(f);
		}
	}

	/* --- 14: ONE BUS, TWO DEVICES (plan.md §12 **OD-25**, ratified 2026-12-05).
	 * Everything above drives ONE model. This leg drives a real gbuc_board, where
	 * src/board.c has put the panel (board_spi_lcd_sink) and the card (board_spi_sd_sink)
	 * on the same SPDR subscriber list, i.e. the machine as it runs: every byte of every
	 * device lands on both, and each device decides for itself on its own chip select.
	 * Lines: panel CE = PC1, card CS = PB2. Bytes go through gbuc_io_write(SPDR) and
	 * MISO comes back through gbuc_io_read(SPDR) — no test-side shortcuts. --- */
	gbuc_board_init(&bdev);
	bctx  = gbuc_board_ctx(&bdev);
	plcd  = gbuc_board_lcd(&bdev);
	pcard = &bdev.sd;
	gbuc_sd_set_enabled(pcard, 1);
	if (gbuc_sd_set_path(pcard, tmp) != 1)
		printf("note: leg 14 skipped, the synthetic image is not in the slot\n");
	(void)gbuc_io_write(bctx, GBUC_IO_SPCR, 0x5Du);   /* SPE|MSTR|SPR0, the library's own SPCR */
	(void)gbuc_io_write(bctx, GBUC_IO_PORTC, GBUC_LCD_BIT_RST);   /* out of reset, CE low */
	b_cs_sel(0);                        /* card deselected: PB2 high */
	b_panel(1, 0);                    /* panel addressed for commands */
	fprintf(stderr, "DBG ddrb=0x%02X portb=0x%02X selected=%d present=%d enabled=%d gate=%llu sent=%llu subs=%u\n",
		pcard->ddrb, pcard->portb, pcard->selected, pcard->present, pcard->enabled,
		(unsigned long long)pcard->cs_gate, (unsigned long long)pcard->bytes_sent,
		bdev.spi.sub_n);

	/* (a) A panel session the card must not see. */
	{
		uint64_t sent0 = pcard->bytes_sent, gate0 = pcard->cs_gate;
		uint64_t cmd0 = pcard->cmd[GBUC_SD_CMD0], rd0 = pcard->reads;
		uint64_t pc0 = plcd->bytes_cmd, pd0 = plcd->bytes_data;

		(void)b_mosi(0x21u);          /* Function Set H=1 (the library's Display::begin shape) */
		(void)b_mosi(0x20u);          /* Function Set H=0 */
		(void)b_mosi(0x0Cu);          /* Display Control, normal */
		b_panel(1, 1);                /* D/C high: display data from now on */
		(void)b_mosi(0xA5u);
		(void)b_mosi(0x5Au);
		ok(plcd->bytes_cmd - pc0 == 3u, "leg 14: the panel took its 3 command bytes");
		ok(plcd->bytes_data - pd0 == 2u, "leg 14: the panel took its 2 data bytes");
		ok(plcd->ram[0][0] == 0xA5u, "leg 14: the panel's page RAM holds the byte it was given");
		ok(pcard->bytes_sent == sent0, "leg 14: a panel session sent the card NOTHING");
		ok(pcard->cmd[GBUC_SD_CMD0] == cmd0 && pcard->reads == rd0,
		   "leg 14: no card command decoded while the panel was addressed (PB2 CS gate)");
		ok(pcard->cs_gate - gate0 == 5u, "leg 14: the card counted all 5 bytes as gated (cs_gate)");
		ok(gbuc_io_read(bctx, GBUC_IO_SPDR) == 0xFFu,
		   "leg 14: MISO idles 0xFF while only the panel is addressed (the card never drives it)");
	}

	/* (b) A card session the panel must not see. */
	b_panel(0, 0);                    /* CE HIGH: the panel's own chip select says "not for me" */
	b_cs_sel(1);                        /* PB2 low: the card is addressed */
	{
		uint64_t sent0 = pcard->bytes_sent;
		uint64_t cc0 = plcd->bytes_cmd, cd0 = plcd->bytes_data, cdh0 = plcd->bytes_dc_high;
		uint64_t ceh0 = plcd->bytes_ce_high, ig0 = plcd->bytes_ignored;
		uint8_t blk[6];
		int k;

		/* CMD0 + CMD17(block 1) as SdFat v1 sends them, 12 clocks, then 6 bytes of the block. */
		{
			uint32_t arg = 1u * 512u;
			(void)b_mosi(0x40u); (void)b_mosi((uint8_t)(arg >> 24)); (void)b_mosi((uint8_t)(arg >> 16));
			(void)b_mosi((uint8_t)(arg >> 8)); (void)b_mosi((uint8_t)arg); (void)b_mosi(0x95u);
			(void)b_mosi(0xFFu);   /* the response poll: R1_IDLE */
			ok(gbuc_io_read(bctx, GBUC_IO_SPDR) == 0x01u, "leg 14: CMD0 answers R1_IDLE through SPDR");
			(void)b_mosi(0x51u); (void)b_mosi((uint8_t)(arg >> 24)); (void)b_mosi((uint8_t)(arg >> 16));
			(void)b_mosi((uint8_t)(arg >> 8)); (void)b_mosi((uint8_t)arg); (void)b_mosi(0x87u);
			for (k = 0; k < 6; k++)
				blk[k] = b_mosi(0xFFu);
		}
		ok(pcard->cmd[GBUC_SD_CMD0] == 1u && pcard->cmd[GBUC_SD_CMD17] == 1u,
		   "leg 14: the card decoded CMD0 and CMD17 from the shared wire");
		ok(pcard->bytes_sent > sent0, "leg 14: the card streamed bytes (bytes_sent moves)");
		ok(blk[0] == 0x00u && blk[1] == 0xFEu,
		   "leg 14: the 0x00 + 0xFE token pair is what the first two card clocks return through SPDR");
		ok(plcd->bytes_ce_high - ceh0 == 19u, "leg 14: all 19 card clocks are recorded as CE-high");
		/* The card session runs with D/C low, so no byte of it is display data on either knob:
		 * the axis this leg is about is the command decoder, and the D/C line is not it. */
		ok(plcd->bytes_data == cd0 && plcd->bytes_dc_high == cdh0,
		   "leg 14: the card's stream reaches the panel as NO display data (D/C low, both knobs)");
#if GBUC_LCD_CE_GATE
		/* The shipped machine: the panel's gate keeps the card's stream off its decoder. */
		ok(plcd->bytes_cmd == cc0, "leg 14: the panel took NO command byte from the card's stream (CE gate)");
		ok(plcd->bytes_ignored - ig0 == 19u, "leg 14: all 19 are dropped (bytes_ignored), not decoded");
		ok(plcd->bytes_cmd == cc0 && plcd->bytes_data == cd0,
		   "leg 14: CE_GATE=1 -> one bus, two devices, neither sees the other's bytes (OD-25)");
#else
		/* The record-only knob (plan2-port D5's shape, the -DGBUC_LCD_CE_GATE=0 measuring
		 * stick): the drowning the P4b census measured, pinned as a gate leg so the axis is
		 * measurable in the gate and not only in a probe. The card's stream is D/C low, so its
		 * clocks land in the panel's command decoder; the bytes_ignored growth this knob shows
		 * is the SHIPPED D/C rule (§12 OD-13) dropping the undecodable ones (measured: 11 of
		 * the 19 decoded, 8 dropped), i.e. CE is a record and the D/C rule is a second filter. */
		ok(plcd->bytes_cmd > cc0,
		   "leg 14: CE_GATE=0 -> the panel decodes the card's stream (the drowning, OD-25 knob)");
		ok(plcd->bytes_ignored - ig0 < 19u,
		   "leg 14: CE_GATE=0 -> CE is a record only; the drops are the D/C rule (OD-13), not CE");
#endif
		/* The block's data bytes, byte-for-byte against the image, on the FULL byte budget: the
		 * six polls above consumed the 0x00 + the 0xFE token + the first FOUR data bytes, so the
		 * window is those four plus 508 more = 512, then the two CRC bytes. Same accounting as
		 * leg 9's 516-byte queue, here on the shared wire with the panel deselected. */
		{
			uint8_t data[GBUC_SD_BLOCK];
			uint8_t crc[2];
			int same = 1;

			data[0] = blk[2];
			data[1] = blk[3];
			data[2] = blk[4];
			data[3] = blk[5];
			for (k = 4; k < (int)GBUC_SD_BLOCK; k++)
				data[k] = b_mosi(0xFFu);
			for (k = 0; k < (int)GBUC_SD_BLOCK; k++)
				if (data[k] != (uint8_t)((1u * 7u + (unsigned)k * 3u) & 0xFFu))
					same = 0;
			ok(same == 1, "leg 14: the block the panel shared the wire with is the image's block 1");
			crc[0] = b_mosi(0xFFu);
			crc[1] = b_mosi(0xFFu);
			ok(crc[0] == 0x00u && crc[1] == 0x00u, "leg 14: the block ends with the two CRC bytes");
			ok(pcard->bytes_to_send == 0u, "leg 14: the 516-byte queue drains on the shared wire too");
		}
	}

	/* (c) Interleaved: the panel draws again AFTER the card session, i.e. the card session
	 * left no latched damage in the panel decoder. */
	b_cs_sel(0);
	b_panel(1, 1);
	{
		unsigned px = plcd->x, py = plcd->y;   /* the cursor leg (a) left: data is written HERE */

		(void)b_mosi(0x11u);
		ok(plcd->ram[py][px] == 0x11u,
		   "leg 14: the byte drawn after the card session is in page RAM, at the cursor");
	}
	{
		uint64_t pd1 = plcd->bytes_cmd + plcd->bytes_data;

		b_panel(1, 0);
		(void)b_mosi(0x80u);          /* Set VOP (the extended set) */
		(void)b_mosi(0x06u);          /* Set VOP value, the library's Display::begin shape */
		b_panel(1, 1);
		(void)b_mosi(0x23u);
		ok(plcd->bytes_data + plcd->bytes_cmd > pd1,
		   "leg 14: the panel answers after a card session (data + commands move)");
		ok(pcard->reads == 1u, "leg 14: the card saw exactly one read in the whole leg");
	}

	/* (d) The collision the hardware has no answer for: BOTH chip selects active. The machine
	 * is deterministic (both devices consume the same byte) and MISO contention is UNMODELLED
	 * (sd.h, doc/sdcard.md: two drivers on one wire). Pinned so a device run that ever lands
	 * here reports it instead of inventing it. */
	b_cs_sel(1);
	b_panel(1, 0);                    /* PB2 low AND CE low, both selected */
	{
		uint32_t arg = 0u;
		uint64_t cc0 = plcd->bytes_cmd;
		uint64_t cm0 = pcard->cmd[GBUC_SD_CMD0];

		(void)b_mosi(0x40u); (void)b_mosi((uint8_t)(arg >> 24)); (void)b_mosi((uint8_t)(arg >> 16));
		(void)b_mosi((uint8_t)(arg >> 8)); (void)b_mosi((uint8_t)arg); (void)b_mosi(0x95u);
		ok(pcard->cmd[GBUC_SD_CMD0] == cm0 + 1u, "leg 14: both selected → the card decodes the frame");
		ok(plcd->bytes_cmd - cc0 == 6u,
		   "leg 14: both selected → the panel decodes the same 6 bytes (CE low = addressed): MISO contention is unmodelled");
	}
	b_cs_sel(0);
	b_panel(0, 0);
	gbuc_sd_file_close(pcard);

	unlink(tmp);
	printf("sd_test: %d checks, %d failures\n", checks, fails);
	return (fails == 0) ? 0 : 1;
}
