/* GBUC — dev probe: who drives the LCD control lines? (host only, not a gate,
 * not shipped)
 *
 * MIT — Gamebuino Classic (GBUC) libretro core, Copyright (c) 2026 Andrii Ivushkin.
 *
 * Why: on device a2k.hex renders an empty screen with the CPU healthy
 * (halted=0, stalls=0, no illegal opcode) and the panel census reading
 * "0 data bytes, N frames sent = 0, all MOSI bytes ignored" — i.e. the guest
 * IS sending display bytes and src/lcd.c is dropping every one of them.
 * gbuc_lcd_mosi() drops a byte when CE (PC1) is high or the panel is in reset,
 * so the question is exactly: which instruction drives CE low, and does a2k
 * execute it?
 *
 * This probe traces, instruction by instruction, every write to the two port
 * registers the panel lives on and the three SPI registers, with the PC and the
 * panel's line state at that moment, then prints a PC histogram per event kind.
 * Feed the hot PCs to
 *   avr-objdump -d --start-address=0xPC Release/A2K.elf
 * (the A2K source tree's own ELF carries the library's symbol names, and the
 * user confirmed that build reproduces the device symptom).
 *
 * Usage: tests/probe_lcdpins <game.hex> [frames] [-v] [-c]
 *   -v = print every event (default: first 300, then the histograms)
 *   -c = print the MOSI stream as the panel sees it: every SPDR write with the
 *        control-line state at that instant, decoded into PCD8544 commands (page /
 *        column / function set) and data bytes. That is what separates "the game
 *        draws nothing" from "the game draws 504 bytes into the wrong place": a
 *        frame is a case-select, then 6 x (page, column, 84 data bytes).
 */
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
#include "../src/timer.h"

#define HIST 1024

struct hist {
	uint32_t pc;
	uint64_t n;
};

/* Event classes: one histogram each. */
enum { EV_PORTC, EV_DDRB_UNUSED, EV_PORTB, EV_SPDR, EV_SPSR, EV_SPCR, EV_DDRC,
       EV_PORTD, EV_DDRD, EV_N };
static struct hist hist[EV_N][HIST];

static void note(int ev, uint32_t pc)
{
	unsigned i;

	for (i = 0u; i < HIST; i++) {
		if (hist[ev][i].pc == pc) { hist[ev][i].n++; return; }
		if (hist[ev][i].n == 0u) { hist[ev][i].pc = pc; hist[ev][i].n = 1u; return; }
	}
}

static void dump_hist(const char *name, int ev)
{
	unsigned i, shown = 0u;

	printf("--- PC histogram: %s ---\n", name);
	for (i = 0u; i < HIST && shown < 12u; i++) {
		if (hist[ev][i].n == 0u) continue;
		printf("  pc=0x%04X  %llu\n", hist[ev][i].pc,
		       (unsigned long long)hist[ev][i].n);
		shown++;
	}
	if (shown == 0u) printf("  (no events at all)\n");
}

/* The bus hook is the authority on "who wrote PORTC": bus.c keeps one slot per
 * address and src/board.c owns PORTC to fan the byte out to gbuc_lcd_port_write,
 * so the probe takes the slot and forwards it. gbuc_io_write fires this from the
 * instruction the CPU is executing, which is the only way to tell a guest port
 * write (STS/OUT to data 0x28) from a model-internal write, and it beats the
 * per-step compare, whose PC is the word *after* a 2-word instruction. */
static struct gbuc_board *probe_board;

static void hook_portc(void *user, struct gbuc_ctx *ctx, unsigned addr,
	uint8_t oldv, uint8_t newv)
{
	(void)user; (void)addr;
	
	printf("HOOK pc=0x%04X(byte) PORTC %02X -> %02X  sp=%03X  "
	       "RST %d->%d CE %d->%d DC %d->%d\n",
	       (unsigned)(ctx->pc & 0xFFFFu) * 2u, oldv, newv, (unsigned)ctx->sp,
	       (oldv & 1) ? 1 : 0, (newv & 1) ? 1 : 0,
	       (oldv & 2) ? 1 : 0, (newv & 2) ? 1 : 0,
	       (oldv & 4) ? 1 : 0, (newv & 4) ? 1 : 0);
	gbuc_lcd_port_write(&probe_board->lcd, newv);
}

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

int main(int argc, char **argv)
{
	static struct gbuc_board b;
	struct gbuc_keys keys;
	uint8_t *text, *image;
	size_t len = 0u;
	struct ihex_stats st;
	unsigned frames = 30u, events = 0u, verbose = 0u, trace = 0u, f;
	uint8_t prev[6];
	unsigned i;
	int zero_keys = 1;

	if (argc < 2) { fprintf(stderr, "usage: probe_lcdpins game.hex [frames] [-v]\n"); return 2; }
	if (argc > 2) frames = (unsigned)atoi(argv[2]);
	if (argc > 3 && !strcmp(argv[3], "-v")) verbose = 1u;
	for (i = 3u; i < (unsigned)argc; i++)
		if (!strcmp(argv[i], "-c")) trace = 1u;

	text = read_file(argv[1], &len);
	if (!text) { fprintf(stderr, "cannot read %s\n", argv[1]); return 2; }
	image = malloc(GBUC_FLASH_SIZE);
	if (ihex_load((const char *)text, len, image, GBUC_FLASH_SIZE, &st) != 0) {
		fprintf(stderr, "load failed: %s\n", st.error);
		return 2;
	}
	gbuc_board_init(&b);
	probe_board = &b;
	gbuc_bus_attach_write(&b.ctx, GBUC_IO_PORTC, hook_portc, NULL);
	gbuc_board_load_flash(&b, image, GBUC_FLASH_SIZE);
	gbuc_keys_update(&keys, 0u, 0, 0);
	gbuc_board_set_keys(&b, &keys);
	(void)zero_keys;

	printf("loaded %s: %u data records, %u bytes, crc=%08X\n", argv[1],
	       st.data_records, st.bytes_written, (unsigned)st.crc32);
	printf("watch: PORTC(0x28) DDRC(0x27) PORTB(0x25) DDRB(0x24) "
	       "SPDR(0x4E) SPSR(0x4D) SPCR(0x4C)\n");
	printf("panel lines at start: RST=%d CE=%d DC=%d in_reset=%d\n",
	       b.lcd.rst, b.lcd.ce, b.lcd.dc, b.lcd.in_reset);

	prev[0] = b.ctx.io[GBUC_IO_PORTC];
	prev[1] = b.ctx.io[GBUC_IO_DDRC];
	prev[2] = b.ctx.io[GBUC_IO_PORTB];
	prev[3] = b.ctx.io[GBUC_IO_SPDR];
	prev[4] = b.ctx.io[GBUC_IO_SPSR];
	prev[5] = b.ctx.io[GBUC_IO_SPCR];
	prev[6] = b.ctx.io[GBUC_IO_PORTD];
	prev[7] = b.ctx.io[GBUC_IO_DDRD];

	for (f = 0u; f < frames; f++) {
		uint64_t budget = GBUC_CYCLES_PER_FRAME;

		while (budget > 0u && !b.ctx.halted) {
			uint64_t used = gbuc_cpu_step(&b.ctx);
			uint8_t cur[8];
			uint32_t pc = (uint32_t)(b.ctx.pc & 0xFFFFu);

			cur[0] = b.ctx.io[GBUC_IO_PORTC];
			cur[1] = b.ctx.io[GBUC_IO_DDRC];
			cur[2] = b.ctx.io[GBUC_IO_PORTB];
			cur[3] = b.ctx.io[GBUC_IO_SPDR];
			cur[4] = b.ctx.io[GBUC_IO_SPSR];
			cur[5] = b.ctx.io[GBUC_IO_SPCR];
			cur[6] = b.ctx.io[GBUC_IO_PORTD];
			cur[7] = b.ctx.io[GBUC_IO_DDRD];

			if (cur[0] != prev[0]) {
				note(EV_PORTC, pc);
				if (verbose || events < 300u)
					printf("f%-4u pc=0x%04X PORTC %02X->%02X (CE%s->%s DC%s->%s RST%s->%s)"
					       " DDRC=%02X DDRB=%02X SPI: spdr=%02X spsr=%02X spcr=%02X\n",
					       f, pc, prev[0], cur[0],
					       (prev[0] & 0x02u) ? "hi" : "lo",
					       (cur[0] & 0x02u) ? "hi" : "lo",
					       (prev[0] & 0x04u) ? "hi" : "lo",
					       (cur[0] & 0x04u) ? "hi" : "lo",
					       (prev[0] & 0x01u) ? "hi" : "lo",
					       (cur[0] & 0x01u) ? "hi" : "lo",
					       cur[1], b.ctx.io[GBUC_IO_DDRB], cur[3], cur[4], cur[5]);
				events++;
			}
			if (trace && (cur[0] != prev[0] || cur[6] != prev[6]) && events < 4000u) {
				printf("      f%-4u PORTC %02X->%02X | PORTD %02X->%02X | DDRD=%02X DDRC=%02X"
				       "  SPDR=%02X\n", f, prev[0], cur[0], prev[6], cur[6],
				       cur[7], cur[1], cur[3]);
			}
			if (cur[6] != prev[6]) note(EV_PORTD, pc);
			if (cur[7] != prev[7]) { note(EV_DDRD, pc); events++; }
			if (cur[1] != prev[1]) { note(EV_DDRC, pc); events++; }
			if (cur[2] != prev[2]) note(EV_PORTB, pc);
			if (cur[3] != prev[3]) {
				note(EV_SPDR, pc);
				if (trace && events < 4000u) {
					uint8_t v = cur[3];
					const char *what = "data";
					int extra = -1;

					if (!(cur[0] & 0x04u)) {
						if ((v & 0xF0u) == 0x80u && !(v & 0x08u)) {
							what = "column"; extra = v & 0x0Fu;
						} else if ((v & 0xF0u) == 0xB0u) {
							what = "page"; extra = v & 0x0Fu;
						} else if (v == 0x21u) what = "TM=static";
						else if (v == 0x20u) what = "POWERDOWN";
						else if (v == 0x22u) what = "chip-select";
						else if (v == 0x30u) what = "TEMP-mode";
						else if (v == 0x06u) what = "TX-off";
						else if (v == 0x04u) what = "TX-on";
						else if ((v & 0xF8u) == 0x40u) { what = "VP"; extra = v & 0x07u; }
						else if ((v & 0xE0u) == 0xE0u) { what = "PD"; extra = v & 0x07u; }
						else if ((v & 0xF8u) == 0x10u) { what = "V0"; extra = v & 0x07u; }
						else what = "cmd";
					}
					printf("      f%-4u %-10s %02X", f, what, v);
					if (extra >= 0) printf(" [=%d]", extra);
					printf("  PORTC=%02X PORTD=%02X DDRD=%02X  data=%llu cmd=%llu ignored=%llu sent=%llu\n",
					       cur[0], cur[6], cur[7],
					       (unsigned long long)b.lcd.bytes_data,
					       (unsigned long long)b.lcd.bytes_cmd,
					       (unsigned long long)b.lcd.bytes_ignored,
					       (unsigned long long)b.lcd.frames_sent);
				}
				if (verbose && events < 800u)
					printf("f%-4u pc=0x%04X SPDR=%02X  panel CE=%d DC=%d RST=%d "
					       "in_reset=%d  census data=%llu cmd=%llu ignored=%llu\n",
					       f, pc, cur[3], b.lcd.ce, b.lcd.dc, b.lcd.rst,
					       b.lcd.in_reset,
					       (unsigned long long)b.lcd.bytes_data,
					       (unsigned long long)b.lcd.bytes_cmd,
					       (unsigned long long)b.lcd.bytes_ignored);
				events++;
			}
			if (cur[4] != prev[4]) note(EV_SPSR, pc);
			if (cur[5] != prev[5]) note(EV_SPCR, pc);

			prev[0] = cur[0]; prev[1] = cur[1]; prev[2] = cur[2];
			prev[3] = cur[3]; prev[4] = cur[4]; prev[5] = cur[5];
			prev[6] = cur[6]; prev[7] = cur[7];

			budget = (used >= budget) ? 0u : (budget - used);
			if (used == 0u && b.ctx.halted) break;
		}
		b.frames_ran++;
	}

	printf("\nframes=%u halted=%d illegal=%d lit=%u\n",
	       (unsigned)b.frames_ran, b.ctx.halted, b.ctx.illegal_count,
	       (unsigned)gbuc_lcd_lit_pixels(&b.lcd));
	printf("panel census: data=%llu cmd=%llu ignored=%llu frames_sent=%llu "
	       "lines CE=%d DC=%d RST=%d in_reset=%d\n",
	       (unsigned long long)b.lcd.bytes_data,
	       (unsigned long long)b.lcd.bytes_cmd,
	       (unsigned long long)b.lcd.bytes_ignored,
	       (unsigned long long)b.lcd.frames_sent,
	       b.lcd.ce, b.lcd.dc, b.lcd.rst, b.lcd.in_reset);
	printf("registers: PORTC=%02X DDRC=%02X PINC=%02X | PORTB=%02X DDRB=%02X PINB=%02X "
	       "| SPCR=%02X SPSR=%02X SPDR=%02X\n",
	       b.ctx.io[GBUC_IO_PORTC], b.ctx.io[GBUC_IO_DDRC], b.ctx.io[GBUC_IO_PINC],
	       b.ctx.io[GBUC_IO_PORTB], b.ctx.io[GBUC_IO_DDRB], b.ctx.io[GBUC_IO_PINB],
	       b.ctx.io[GBUC_IO_SPCR], b.ctx.io[GBUC_IO_SPSR], b.ctx.io[GBUC_IO_SPDR]);

	dump_hist("PORTC writes", EV_PORTC);
	dump_hist("DDRC writes", EV_DDRC);
	dump_hist("SPDR writes (MOSI bytes)", EV_SPDR);
	dump_hist("PORTD writes (pre-R2 candidate lines)", EV_PORTD);
	dump_hist("DDRD writes", EV_DDRD);
	dump_hist("SPSR writes", EV_SPSR);
	dump_hist("SPCR writes", EV_SPCR);
	dump_hist("PORTB writes", EV_PORTB);

	return 0;
}
