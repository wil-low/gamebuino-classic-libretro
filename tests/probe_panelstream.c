/* GBUC — dev probe: what decides the panel MODE at the end of each frame?
 * (host only, not a gate, not shipped)
 *
 * MIT — Gamebuino Classic (GBUC) libretro core, Copyright (c) 2026 Andrii Ivushkin.
 *
 * Why: the owner's 101STARS device report (2026-11-26, "empty screen, blinking every
 * 5 s", plan.md §12 OD-11 build, gbuc_loader=shim) is a *temporal* symptom: the panel
 * census of doc/device-logs/GBUC-2026-11-26-101stars-notitle-new-emu2.txt says
 * "blank, 0 lit" for 505 of 507 frames and "normal" for exactly 2 of them, so the
 * blink is one frame of a different mode inside a long blank stretch. Which byte
 * decides that, once per frame, is what this probe counts: per frame it prints the
 * panel mode, the lit count, VOP, the data/command byte deltas and the two
 * command-group deltas that the display-control decode touches
 * (NOP00 = the 0x00 bytes, DISPLAY = the 0x0x bytes with the library's 0x08 base).
 *
 * The groups are the plan2-port P0.6 census already in struct gbuc_lcd (src/lcd.h),
 * so the probe adds no engine API: it reads the board, it does not instrument it.
 *
 * Usage: tests/probe_panelstream <game.hex> [frames] [--settings=defaults|erased]
 *                                  [--every=N]  (print a row every N frames, default 1)
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../src/board.h"
#include "../src/cpu.h"
#include "../src/ctx.h"
#include "../src/diag.h"
#include "../src/ihex.h"
#include "../src/input.h"
#include "../src/lcd.h"
#include "../src/settings.h"
#include "../src/timer.h"

static int g_settings_page;   /* --settings=defaults: the device machine (plan.md §12 OD-12) */
static int g_dc = -1;         /* --dc=portc|portd5|portd0: which line is D/C (§F17) */
static int g_strict = -1;     /* --strict=0|1: PCD8544-strict Display-Control decode (§F17) */
static int g_nop00 = -1;      /* --nop00=nop|blank: runtime GBUC_LCD_NOP00_NOP (§F17) */
static int g_overflash = -1;  /* --overflash=0|1|2: what an LPM at Z >= 0x8000 answers (§F16) */

static uint8_t *read_file(const char *path, size_t *len_out)
{
	FILE *f = fopen(path, "rb");
	long len;
	uint8_t *buf;

	if (!f) return NULL;
	fseek(f, 0, SEEK_END);
	len = ftell(f);
	fseek(f, 0, SEEK_SET);
	buf = malloc((size_t)len + 1u);
	if (!buf) { fclose(f); return NULL; }
	*len_out = fread(buf, 1, (size_t)len, f);
	buf[*len_out] = '\0';
	fclose(f);
	return buf;
}

static const char *mode_of(const struct gbuc_lcd *l)
{
	if (l->blank) return "blank";
	if (l->allon) return "all-on";
	if (l->invert) return "inverted";
	return "normal";
}

int main(int argc, char **argv)
{
	static struct gbuc_board b;
	struct gbuc_keys keys;
	uint8_t *text, *image;
	size_t len = 0u;
	struct ihex_stats st;
	unsigned frames = 600u, every = 1u, f;
	unsigned flips = 0u, blank_frames = 0u, normal_frames = 0u;
	unsigned prev_mode = 0u;      /* 0 blank, 1 normal, 2 all-on, 3 inverted */
	uint64_t last_data = 0u, last_cmd = 0u, last_nop = 0u, last_disp = 0u;
	uint64_t last_sent = 0u;
	unsigned long long first_flip_frame = 0u, prev_flip = 0u;

	if (argc < 2) {
		fprintf(stderr, "usage: probe_panelstream game.hex [frames] "
			"[--settings=defaults|erased] [--every=N]\n");
		return 2;
	}
	if (argc > 2) frames = (unsigned)atoi(argv[2]);
	for (unsigned i = 3u; i < (unsigned)argc; i++) {
		if (!strncmp(argv[i], "--settings=", 11)) {
			if (!strcmp(argv[i] + 11, "defaults")) g_settings_page = 1;
			else if (!strcmp(argv[i] + 11, "erased")) g_settings_page = 0;
			else { fprintf(stderr, "bad --settings=%s\n", argv[i] + 11); return 2; }
			continue;
		}
		if (!strncmp(argv[i], "--strict=", 9)) g_strict = atoi(argv[i] + 9);
		if (!strncmp(argv[i], "--dc=", 5)) {
			if (!strcmp(argv[i] + 5, "portc")) g_dc = GBUC_LCD_DC_PORTC;
			else if (!strcmp(argv[i] + 5, "portd5")) g_dc = GBUC_LCD_DC_PORTD5;
			else if (!strcmp(argv[i] + 5, "portd0")) g_dc = GBUC_LCD_DC_PORTD0;
			else if (!strcmp(argv[i] + 5, "portd6")) g_dc = GBUC_LCD_DC_PORTD6;
			else { fprintf(stderr, "bad --dc\n"); return 2; }
			continue;
		}
		if (!strncmp(argv[i], "--nop00=", 8)) {
			if (!strcmp(argv[i] + 8, "nop")) g_nop00 = 1;
			else if (!strcmp(argv[i] + 8, "blank")) g_nop00 = 0;
			else { fprintf(stderr, "bad --nop00\n"); return 2; }
			continue;
		}
		if (!strncmp(argv[i], "--overflash=", 12)) {
			g_overflash = atoi(argv[i] + 12);
			if (g_overflash < 0 || g_overflash > 2) { fprintf(stderr, "bad --overflash\n"); return 2; }
			continue;
		}
		if (!strncmp(argv[i], "--every=", 8)) {
			every = (unsigned)strtoul(argv[i] + 8, NULL, 0);
			if (every == 0u)
				every = 1u;
			continue;
		}
	}

	text = read_file(argv[1], &len);
	if (!text) { fprintf(stderr, "cannot read %s\n", argv[1]); return 2; }
	image = malloc(GBUC_FLASH_SIZE);
	if (ihex_load((const char *)text, len, image, GBUC_FLASH_SIZE, &st) != 0) {
		fprintf(stderr, "load failed: %s\n", st.error);
		return 2;
	}
	gbuc_board_init(&b);
	if (g_settings_page)   /* --settings=defaults: the device machine (plan.md §12 OD-12) */
		gbuc_board_set_settings_page(&b, gbuc_settings_defaults);
	gbuc_board_load_flash(&b, image, GBUC_FLASH_SIZE);
	/* Set the switches AFTER the load: gbuc_board_load_flash() ends in gbuc_ctx_reset() +
	 * models_attach() (gbuc_lcd_init), which zero a field set earlier. */
	if (g_dc >= 0)
		b.lcd.dc_source = (uint8_t)g_dc;
	if (g_strict >= 0)
		gbuc_lcd_set_dc_rule(&b.lcd, (unsigned)g_strict);   /* after load: gbuc_lcd_init() re-seeds it */
	if (g_nop00 >= 0)   /* §F17: the 0x00 reading, in one binary */
		b.lcd.nop00_nop = (uint8_t)g_nop00;
	if (g_overflash >= 0)   /* §F16: wrap / erased 0xFF / hardware 0x00 above FLASHEND */
		b.ctx.lpm_overflash = (uint8_t)g_overflash;
	gbuc_keys_update(&keys, 0u, 0, 0);
	gbuc_board_set_keys(&b, &keys);

	printf("loaded %s: %u records, %u bytes, crc=%08X; frames=%u settings=%d\n",
	       argv[1], st.data_records, st.bytes_written, (unsigned)st.crc32, frames,
	       g_settings_page);
	printf("D/C from: %s; ",
	       g_dc == GBUC_LCD_DC_PORTD5 ? "PORTD bit5" :
	       (g_dc == GBUC_LCD_DC_PORTD0 ? "PORTD bit0" :
		(g_dc == GBUC_LCD_DC_PORTD6 ? "PORTD bit6" : "PORTC bit2 (plan.md §2)")));
	printf("0x00 as command: %s; ",
	       g_nop00 < 0 ? "default (display-control 0 = blank)" :
	       (g_nop00 ? "NOP (upstream + chip)" : "display-control 0 = blank"));
	printf("Display-Control reading: %s (l->strict=%u, set after load)\n",
	       g_strict == 2 ? "STRICT-2 (bit5 group | library 0x08 base, §F17)" :
	       (g_strict == 1 ? "STRICT-1 (bit5 group only, §F17)" : (g_strict == 0 ? "loose (shipped)" : "default")),
	       (unsigned)b.lcd.dc_rule);
	printf("lpm over-FLASHEND answer: %s\n",
	       g_overflash < 0 ? "default (wrap, shipped)" :
	       (g_overflash == 1 ? "0xFF (erased, golden's answer)" :
	       (g_overflash == 2 ? "0x00 (hardware above FLASHEND)" : "wrap mod 32 KB")));
	printf("f     mode      lit vop  data+  cmd+  nop00+ disp+ sent+  note\n");

	for (f = 0u; f < frames; f++) {
		uint64_t budget = GBUC_CYCLES_PER_FRAME;
		const struct gbuc_lcd *l = &b.lcd;
		uint64_t data, cmd, nop, disp, sent;
		unsigned mode;

		gbuc_keys_update(&keys, 0u, 0, 0);
		gbuc_board_set_keys(&b, &keys);

		while (budget > 0u && !b.ctx.halted) {
			uint64_t used = gbuc_cpu_step(&b.ctx);

			/* Same accounting as tests/probe_restart.c:492-736: one instruction per
			 * step, the timers advance inside the ctx (src/timer.h hooks), an IRQ step
			 * reports used = 0. */
			budget = (used >= budget) ? 0u : (budget - used);
		}

		data = l->bytes_data - last_data; last_data = l->bytes_data;
		cmd  = l->bytes_cmd  - last_cmd;  last_cmd  = l->bytes_cmd;
		nop  = l->cmd_grp[GBUC_LCD_GRP_NOP00] - last_nop; last_nop = l->cmd_grp[GBUC_LCD_GRP_NOP00];
		disp = l->cmd_grp[GBUC_LCD_GRP_DISPLAY] - last_disp; last_disp = l->cmd_grp[GBUC_LCD_GRP_DISPLAY];
		sent = l->frames_sent - last_sent; last_sent = l->frames_sent;

		mode = (unsigned)(l->blank ? 0u : (l->allon ? 2u : (l->invert ? 3u : 1u)));
		if (mode == 0u) blank_frames++;
		if (mode == 1u) normal_frames++;
		if (f > 0u && mode != prev_mode) {
			flips++;
			if (first_flip_frame == 0u) first_flip_frame = f;
			printf("       ** mode flip at frame %u: %u -> %u (spacing %llu frames"
			       " = %.2f s emulated, %.2f s wall at 25%%)\n",
			       f, prev_mode, mode, (unsigned long long)(f - prev_flip),
			       (f - prev_flip) / 60.0, (f - prev_flip) / 60.0 * 4.0);
			prev_flip = f;
		}
		prev_mode = mode;

		if ((f % every) == 0u) {
			char mb[8];

			/* §F17: the byte that last set the panel's mode ("" = never). */
			mb[0] = '\0';
			if (l->mode_byte != 0xFFu)
				snprintf(mb, sizeof(mb), "0x%02X", (unsigned)l->mode_byte);
			printf("%-5u %-9s %3u %3u %6llu %5llu %6llu %5llu %5llu %5s %s\n",
			       f, mode_of(l), (unsigned)gbuc_lcd_lit_pixels(l), (unsigned)l->vop,
			       (unsigned long long)data, (unsigned long long)cmd,
			       (unsigned long long)nop, (unsigned long long)disp,
			       (unsigned long long)sent, mb,
			       l->powerdown ? "PD" : "");
		}
	}

	printf("frames=%u blank=%u normal=%u flips=%u  (nop00=%llu display=%llu data=%llu)\n",
	       frames, blank_frames, normal_frames, flips,
	       (unsigned long long)last_nop, (unsigned long long)last_disp,
	       (unsigned long long)last_data);
	return 0;
}
