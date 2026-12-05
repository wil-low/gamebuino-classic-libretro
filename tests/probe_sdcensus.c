/* GBUC — SD session census probe (dev tool, plan2-port §4 P4b, doc/sdcard.md)
 *
 * MIT — Gamebuino Classic (GBUC) libretro core, Copyright (c) 2026 Andrii Ivushkin.
 * See LICENSE, NOTICE, THIRD-PARTY.md.
 *
 * NOT linked into the library, never shipped. The question it answers is the one the
 * diag line cannot: WHAT the read-only card model and the panel each heard on the ONE
 * SPI bus, in order, per PB2-CS session.
 *
 *   --sdimg=PATH  the card image (the model's slot; the core uses <save dir>/SDCARD.IMG)
 *   --sd=on|off   gbuc_sd_enabled for this run (plan.md §6.7's measuring stick is off)
 *   --settings=defaults|erased  the OD-12 settings page, as in tests/probe_restart
 *   --sess=NN     print at most NN session records (default 40)
 *   --spdr=NN     print at most NN SPDR writes (byte + PC + CS state), default 0
 *   --fb          dump the 84x48 framebuffer as '#'/'.' at the last frame
 *   --fbframe=N   also dump the framebuffer of frame N
 *
 * A "session" is the window where PB2 CS reads active (DDRB bit2 output, PORTB bit2
 * low — sd.h's rule). The probe counts the SPDR bytes and the model's own counters
 * (struct gbuc_sd is public: cmd[], reads, bytes_sent, cs_gate) inside each window, so
 * the panel's byte count and the card's byte count for the same window sit on one line:
 * that is how a "the panel ate the card's bytes" divergence (lcd.h GBUC_LCD_CE_GATE) is
 * seen, not argued.
 *
 * Key masks are joypad bit ids given as 1<<id (A = 256, UP = 16, B = 1) — AGENTS.md.
 * Usage: tests/probe_sdcensus <hex> <frames> [key=mask ...] [--sdimg=PATH] [--sd=on|off]
 *                             [--settings=defaults] [--sess=NN] [--spdr=NN] [--fb] [--fbframe=N]
 */
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../src/board.h"
#include "../src/bus.h"
#include "../src/cpu.h"
#include "../src/ctx.h"
#include "../src/diag.h"
#include "../src/ihex.h"
#include "../src/input.h"
#include "../src/lcd.h"
#include "../src/log.h"
#include "../src/sd.h"
#include "../src/settings.h"

static unsigned frame_now;
static unsigned sess_max = 40u;
static unsigned spdr_max;
static unsigned n_spdr;

static uint8_t *read_file(const char *path, size_t *len_out)
{
	FILE *f = fopen(path, "rb");
	long n;
	uint8_t *buf;

	if (f == NULL)
		return NULL;
	if (fseek(f, 0L, SEEK_END) != 0) {
		(void)fclose(f);
		return NULL;
	}
	n = ftell(f);
	if (n <= 0) {
		(void)fclose(f);
		return NULL;
	}
	rewind(f);
	buf = malloc((size_t)n);
	if (buf == NULL) {
		(void)fclose(f);
		return NULL;
	}
	if (fread(buf, 1u, (size_t)n, f) != (size_t)n) {
		(void)fclose(f);
		free(buf);
		return NULL;
	}
	(void)fclose(f);
	*len_out = (size_t)n;
	return buf;
}

/* The machine, reachable from the bus hooks. */
static struct gbuc_board *B;

/* CS state as the model reads it (sd.h's rule, mirrored here for the census). */
static int cs_now(void)
{
	uint8_t pb = gbuc_mem_read(gbuc_board_ctx(B), GBUC_IO_PORTB);
	uint8_t dd = gbuc_mem_read(gbuc_board_ctx(B), GBUC_IO_DDRB);

	if ((dd & 0x04u) == 0u)
		return 0;                       /* PB2 is not an output: not CS (sd.h GBUC_SD_CS_DDR) */
	return (pb & 0x04u) == 0u;
}

/* ------------------------------------------------- per-session counters (deltas) */
static uint64_t last_spdr, last_bytes, last_reads, last_gate, last_cmd[GBUC_SD_N_CMD];
static uint64_t last_lcdfb, last_lcdcmd;
static uint64_t spdr_total;
static int cs_last;
static unsigned n_sess;

static void spdr_write(void *user, struct gbuc_ctx *ctx, unsigned addr,
	uint8_t oldv, uint8_t newv)
{
	(void)user; (void)addr; (void)oldv;
	spdr_total++;
	if (n_spdr < spdr_max) {
		n_spdr++;
		printf("   spdr f=%u PC=0x%X byte=0x%02X cs=%s PORTB=0x%02X DDRB=0x%02X\n",
		       frame_now, (unsigned)(ctx->pc % GBUC_FLASH_WORDS), newv,
		       cs_now() ? "low" : "high",
		       (unsigned)gbuc_mem_read(ctx, GBUC_IO_PORTB),
		       (unsigned)gbuc_mem_read(ctx, GBUC_IO_DDRB));
	}
}

/* The panel's own counters are read off the struct: the SPI subscriber list feeds
 * both devices from one MOSI stream, so this is the coexistence measurement. */
static void panel_counts(uint64_t *data, uint64_t *cmd)
{
	*data = gbuc_board_lcd(B)->bytes_data;
	*cmd = gbuc_board_lcd(B)->bytes_cmd;
}

static void session_line(void)
{
	uint64_t d[GBUC_SD_N_CMD], sum = 0u;
	uint64_t db, cb;
	unsigned i;

	for (i = 0u; i < GBUC_SD_N_CMD; i++) {
		d[i] = B->sd.cmd[i] - last_cmd[i];
		last_cmd[i] = B->sd.cmd[i];
		sum += d[i];
	}
	panel_counts(&db, &cb);
	printf("sess %u ends f=%u: spdr=%llu card_bytes=%llu cmd_frames=%llu"
	       " reads=%llu cs_gate=%llu | panel data=%llu cmd=%llu",
	       n_sess, frame_now,
	       (unsigned long long)(spdr_total - last_spdr),
	       (unsigned long long)(B->sd.bytes_sent - last_bytes),
	       (unsigned long long)sum,
	       (unsigned long long)(B->sd.reads - last_reads),
	       (unsigned long long)(B->sd.cs_gate - last_gate),
	       (unsigned long long)(db - last_lcdfb),
	       (unsigned long long)(cb - last_lcdcmd));
	if (sum > 0u) {
		printf(" [");
		for (i = 0u; i < GBUC_SD_N_CMD; i++)
			if (d[i] != 0u)
				printf(" cmd%u=%llu", i, (unsigned long long)d[i]);
		printf(" ]");
	}
	printf("\n");
	last_spdr = spdr_total;
	last_bytes = B->sd.bytes_sent;
	last_reads = B->sd.reads;
	last_gate = B->sd.cs_gate;
	last_lcdfb = db;
	last_lcdcmd = cb;
}

static void portb_write(void *user, struct gbuc_ctx *ctx, unsigned addr,
	uint8_t oldv, uint8_t newv)
{
	int now;

	(void)user; (void)addr; (void)oldv; (void)newv;
	now = cs_now();
	if (now && !cs_last) {
		if (n_sess < sess_max)
			printf("sess %u opens f=%u PC=0x%X PORTB=0x%02X DDRB=0x%02X\n",
			       n_sess + 1u, frame_now, (unsigned)(ctx->pc % GBUC_FLASH_WORDS),
			       (unsigned)gbuc_mem_read(ctx, GBUC_IO_PORTB),
			       (unsigned)gbuc_mem_read(ctx, GBUC_IO_DDRB));
		cs_last = 1;
		return;
	}
	if (!now && cs_last) {
		cs_last = 0;
		n_sess++;
		if (n_sess <= sess_max)
			session_line();
	}
}

static int fbhash;
static int fb_white = 1;   /* --fbwhite=0 for an inverted panel: the ink is the 0 bits */

static void dump_fb(const struct gbuc_lcd *l, unsigned f)
{
	static uint16_t fb[GBUC_LCD_W * GBUC_LCD_H];
	unsigned y, x;

	gbuc_lcd_compose(l, fb, fb_white);
	printf("--- framebuffer at frame %u ---\n", f);
	for (y = 0u; y < GBUC_LCD_H; y++) {
		printf("  ");
		for (x = 0u; x < GBUC_LCD_W; x++)
			printf("%c", fb[y * GBUC_LCD_W + x] ? '#' : '.');
		printf("\n");
	}
}

int main(int argc, char **argv)
{
	struct gbuc_board b;
	struct gbuc_keys keys;
	char sum[1024];
	const char *img = NULL;
	int sd_on = -1;   /* -1 = do not touch the compiled default; --sd=on|off overrides it */
	unsigned frames = 60u;
	unsigned i, f;
	unsigned fbframe = 0u;
	int fb = 0;
	uint32_t pad = 0u;

	if (argc < 3) {
		fprintf(stderr, "usage: %s <hex> <frames> [key=mask] [--sdimg=PATH]"
			" [--sd=on|off] [--settings=defaults|erased] [--sess=NN] [--spdr=NN]"
			" [--fb] [--fbwhite=0|1] [--fbframe=N] [--fbhash]\n", argv[0]);
		return 2;
	}
	B = &b;
	frames = (unsigned)atoi(argv[2]);
	gbuc_board_init(&b);
	for (i = 3u; i < (unsigned)argc; i++) {
		if (!strncmp(argv[i], "--sdimg=", 8)) { img = argv[i] + 8; continue; }
		if (!strncmp(argv[i], "--sd=", 5)) { sd_on = strcmp(argv[i] + 5, "off") == 0 ? 0 : 1; continue; }
		if (!strncmp(argv[i], "--sess=", 7)) { sess_max = (unsigned)atoi(argv[i] + 7); continue; }
		if (!strncmp(argv[i], "--spdr=", 7)) { spdr_max = (unsigned)atoi(argv[i] + 7); continue; }
		if (!strcmp(argv[i], "--fb")) { fb = 1; continue; }
		if (!strcmp(argv[i], "--fbhash")) { fbhash = 1; continue; }
		if (!strncmp(argv[i], "--fbwhite=", 10)) { fb_white = atoi(argv[i] + 10); continue; }
		if (!strncmp(argv[i], "--fbframe=", 10)) { fbframe = (unsigned)atoi(argv[i] + 10); continue; }
		if (!strncmp(argv[i], "--settings=", 11)) {
			if (!strcmp(argv[i] + 11, "defaults"))
				gbuc_board_set_settings_page(&b, gbuc_settings_defaults);
			continue;
		}
		{
			char *eq = strchr(argv[i], '=');
			unsigned k, m;

			if (eq == NULL)
				continue;
			k = (unsigned)atoi(argv[i]);
			m = (unsigned)strtoul(eq + 1, NULL, 0);
			if (k < 32u)
				pad |= (m & 1u) << k;
		}
	}
	gbuc_bus_attach_write(&b.ctx, GBUC_IO_SPDR, spdr_write, NULL);
	gbuc_bus_attach_write(&b.ctx, GBUC_IO_PORTB, portb_write, NULL);
	gbuc_bus_attach_write(&b.ctx, GBUC_IO_DDRB, portb_write, NULL);

	{
		struct ihex_stats st;
		size_t len = 0u;
		uint8_t *text = read_file(argv[1], &len);
		uint8_t *image = malloc(GBUC_FLASH_SIZE);

		if (text == NULL || image == NULL) {
			fprintf(stderr, "sdcensus: cannot read %s\n", argv[1]);
			return 2;
		}
		if (ihex_load((const char *)text, len, image, GBUC_FLASH_SIZE, &st) != 0) {
			fprintf(stderr, "sdcensus: %s\n", st.error);
			return 2;
		}
		gbuc_board_load_flash(&b, image, GBUC_FLASH_SIZE);
		printf("sdcensus: loaded %s: %u records, 0x%04X..0x%04X\n", argv[1],
		       st.data_records, st.min_addr, st.max_addr);
		free(text);
		free(image);
	}
	/* The card slot is filled AFTER the flash load: gbuc_board_load_flash() runs
	 * models_attach(), which calls gbuc_sd_init() (board.c) — opening the image earlier
	 * would be wiped by it. Measured 2026-12-05: an early open left every SPDR byte in the
	 * model's off branch (diag `off=344298`, cmd0=0), which is plan.md §6.7's silent-card
	 * census, not a card session. The core has the same order for the same reason
	 * (src/libretro.c calls sd_file_open() after gbuc_board_load_flash). */
	if (sd_on >= 0)
		gbuc_sd_set_enabled(&b.sd, sd_on);
	if (gbuc_sd_set_path(&b.sd, img) != 1)
		fprintf(stderr, "sdcensus: no card in the slot (%s)\n", img ? img : "no --sdimg=");
	else
		printf("sdcensus: card %s blocks=%u enabled=%d\n", img,
		       (unsigned)gbuc_sd_blocks(&b.sd), gbuc_sd_enabled(&b.sd));

	cs_last = cs_now();
	panel_counts(&last_lcdfb, &last_lcdcmd);
	printf("sdcensus: CS active at start = %s (PORTB=0x%02X DDRB=0x%02X)\n",
	       cs_last ? "yes" : "no", (unsigned)gbuc_mem_read(&b.ctx, GBUC_IO_PORTB),
	       (unsigned)gbuc_mem_read(&b.ctx, GBUC_IO_DDRB));

	for (f = 0u; f < frames; f++) {
		frame_now = f;
		gbuc_keys_update(&keys, pad, 0, 0);
		gbuc_board_set_keys(&b, &keys);
		(void)gbuc_board_run_frame(&b);
		if (f + 1u == fbframe)
			dump_fb(gbuc_board_lcd(&b), f + 1u);
	}
	if (cs_last) {          /* a session still open at the end: report it */
		n_sess++;
		if (n_sess <= sess_max)
			session_line();
	}
	if (fb)
		dump_fb(gbuc_board_lcd(&b), frames);

	/* --fbhash: the last frame's pixels as one number. Two runs whose panel hashes
	 * differ drew different things, which is the device-visible half of an A/B
	 * (AGENTS.md "new features get a device-visible switch"): the sd_read_test app
	 * prints "SD init OK" on the success path and "SD init FAIL!" on the failure
	 * path, so the hash is the discriminator without needing the ROM's font. */
	if (fbhash) {
		static uint16_t hfb[GBUC_LCD_W * GBUC_LCD_H];
		unsigned long long h = 1469598103934618503ULL;
		unsigned k;

		gbuc_lcd_compose(gbuc_board_lcd(&b), hfb, fb_white);
		for (k = 0u; k < GBUC_LCD_W * GBUC_LCD_H; k++) {
			h ^= hfb[k] ? 1u : 0u;
			h *= 1099511628211ULL;
		}
		printf("fbhash: frame=%u %016llX\n", frames, h);
	}

	printf("sdcensus: frames=%u cs_sessions=%u spdr_writes=%llu\n",
	       frames, n_sess, (unsigned long long)spdr_total);
	gbuc_diag_summary(&b.diag, sum, sizeof(sum));
	printf("diag: %s\n", sum);
	printf("panel: data=%llu cmd=%llu ignored=%llu ce_high=%llu lit=%d\n",
	       (unsigned long long)b.lcd.bytes_data,
	       (unsigned long long)b.lcd.bytes_cmd,
	       (unsigned long long)b.lcd.bytes_ignored,
	       (unsigned long long)b.lcd.bytes_ce_high,
	       gbuc_lcd_lit_pixels(gbuc_board_lcd(&b)));
	return 0;
}
