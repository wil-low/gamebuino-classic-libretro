/* GBUC — dev probe: what do the Arduino pin tables read back? (host only, not a
 * gate, not shipped)
 *
 * MIT — Gamebuino Classic (GBUC) libretro core, Copyright (c) 2026 Andrii Ivushkin.
 *
 * Why: the A2K Release build (target ATmega328P: avr-nm __stack = 0x08ff =
 * RAMEND) drives its LCD through the generic Arduino functions, not through
 * direct port writes. Display::begin() at 0x17de disassembles to
 *
 *   1824 ldi r22, 1 ; 1826 ldd r24, Y+13 ; 1828 call 0x3224 <pinMode>   (x3)
 *   185a ldi r22, 0 ; 185c call 0x3296 <digitalWrite>   (RESET low)
 *   1868 call 0x304e <delay>
 *   186e ldd r24, Y+16 ; 1870 call 0x3296 <digitalWrite> (RESET high)
 *
 * and both resolve the pin through the PROGMEM tables with LPM:
 *
 *   pinMode       322a movw r30,r24 / 322c subi r30,0x20 / 322e sbci r31,0xfa
 *                 3230 lpm r18, Z          <- digital_pin_to_bit_mask_PGM[pin]
 *                 3238 lpm r24, Z          <- digital_pin_to_port_PGM[pin]
 *                 323a and r24,r24 / 323c breq +82  <- NOT_A_PORT returns here
 *                 3240 add r24,r24 / 324a-324c lpm r26,Z+;lpm r27,Z  -> X=&DDRx
 *                 3252-3256        lpm r28,Z+;lpm r29,Z  -> Y=&PORTx
 *                 3288 ld r24,X / 328a or r24,r18 / 328c st X,r24     (OUTPUT)
 *   digitalWrite  32dc-32de lpm r26,Z+;lpm r27,Z -> X=&PORTx
 *                 32e4 ld r24,X / 32f0 or r24,r17 / 32f2 st X,r24
 *
 * If the table LPMs come back 0, pinMode() returns at 0x323c: DDRC never leaves
 * 0x00, the panel's RST line (PC0) is never driven, the panel stays in reset and
 * every MOSI byte is ignored - the A2K symptom. This probe prints every table
 * read, the pointer each one produces, the store that follows and the resulting
 * DDRC/PORTC, plus the tables as the loaded flash image holds them.
 *
 * Usage: tests/probe_lpm <game.hex> [frames]
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../src/board.h"
#include "../src/bus.h"
#include "../src/cpu.h"
#include "../src/ctx.h"
#include "../src/ihex.h"
#include "../src/input.h"
#include "../src/lcd.h"

/* Byte addresses, A2K Release build (avr-objdump -d Release/A2K.elf). */
#define PC_PM_MASK   0x3230u   /* lpm  r18, Z  : bit mask for the pin */
#define PC_PM_PORT   0x3238u   /* lpm  r24, Z  : port index for the pin */
#define PC_PM_CHK    0x323au   /* and  r24, r24 : 0 -> return */
#define PC_PM_MODE   0x324au   /* lpm  r26, Z+ : X = &DDRx */
#define PC_PM_OUT    0x3254u   /* lpm  r28, Z+ : Y = &PORTx */
#define PC_PM_ST     0x328cu   /* st   X, r24  : DDx |= bit */
#define PC_DW_BIT    0x32aeu   /* lpm  r17, Z  : bit mask */
#define PC_DW_PORT   0x32b6u   /* lpm  r16, Z  : port index */
#define PC_DW_PORTP  0x32dcu   /* lpm  r26, Z+ : X = &PORTx */
#define PC_DW_ST     0x32f2u   /* st   X, r24  : *port = value */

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

static uint8_t fbyte(const struct gbuc_ctx *ctx, unsigned addr)
{
	return (uint8_t)((ctx->flash[(addr >> 1) % GBUC_FLASH_WORDS] >>
		((addr & 1u) * 8u)) & 0xFFu);
}

static void dump_table(const struct gbuc_ctx *ctx, const char *name,
	unsigned byte_addr, unsigned n)
{
	unsigned i;

	printf("  %-26s flash byte 0x%04X:", name, byte_addr);
	for (i = 0u; i < n; i++)
		printf(" %02X", fbyte(ctx, byte_addr + i));
	printf("\n");
}

int main(int argc, char **argv)
{
	static struct gbuc_board b;
	struct gbuc_keys keys;
	uint8_t *text, *image;
	size_t len = 0u;
	struct ihex_stats st;
	unsigned frames = 30u, f, pm_calls = 0u, pm_stores = 0u, dw_stores = 0u;
	unsigned store_hist[256], pin_hist[256], bit_hist[256];
	unsigned i;

	if (argc < 2) { fprintf(stderr, "usage: probe_lpm game.hex [frames]\n"); return 2; }
	if (argc > 2) frames = (unsigned)atoi(argv[2]);

	text = read_file(argv[1], &len);
	if (!text) { fprintf(stderr, "cannot read %s\n", argv[1]); return 2; }
	image = malloc(GBUC_FLASH_SIZE);
	if (ihex_load((const char *)text, len, image, GBUC_FLASH_SIZE, &st) != 0) {
		fprintf(stderr, "load failed: %s\n", st.error);
		return 2;
	}
	memset(store_hist, 0, sizeof(store_hist));
	memset(pin_hist, 0, sizeof(pin_hist));
	memset(bit_hist, 0, sizeof(bit_hist));
	gbuc_board_init(&b);
	gbuc_board_load_flash(&b, image, GBUC_FLASH_SIZE);
	gbuc_keys_update(&keys, 0u, 0, 0);
	gbuc_board_set_keys(&b, &keys);

	printf("loaded %s: %u records, %u bytes, crc=%08X\n", argv[1],
	       st.data_records, st.bytes_written, (unsigned)st.crc32);

	/* The Arduino core's tables, as the loaded image holds them. The addresses
	 * come from the LPM arithmetic in pinMode/digitalWrite above: a pin index p
	 * is read at 0x05C0 + p (bit mask), 0x05E0 + p (port), and a port index q
	 * is read at 0x061C + 2q (mode) and 0x061C + ... (output). */
	printf("pin tables (29 pins):\n");
	dump_table(&b.ctx, "pin_to_bit_mask", 0x04E0u, 29u);
	dump_table(&b.ctx, "pin_to_port", 0x05F4u, 29u);
	printf("port tables (4 ports x 16-bit pointers at 0x061C+2p / 0x062E+2p):\n");
	dump_table(&b.ctx, "port_to_mode", 0x061Cu, 8u);
	dump_table(&b.ctx, "port_to_output", 0x062Eu, 8u);
	
	printf("port tables (4 ports, 16-bit data pointers):\n");
	
	

	printf("\ntrace (frames=%u):\n", frames);
	for (f = 0u; f < frames; f++) {
		uint64_t budget = GBUC_CYCLES_PER_FRAME;

		while (budget > 0u && !b.ctx.halted) {
			uint64_t used;
			unsigned byte_pc = (unsigned)(b.ctx.pc & 0xFFFFu) * 2u;
			const char *what = NULL;
			unsigned pin, portp;

			/* Snapshot the registers the instruction is about to read, step, then
			 * print what it produced - printing before the step reports stale
			 * registers, which is how the first run of this probe read as
			 * "LPM returns 0xFF". */
			pin = b.ctx.regfile[24];
			portp = 0u;
			switch (byte_pc) {
			case PC_PM_MASK: case PC_PM_PORT: case PC_PM_MODE: case PC_PM_OUT:
			case PC_DW_BIT: case PC_DW_PORT: case PC_DW_PORTP:
				portp = (unsigned)(b.ctx.regfile[30] | (b.ctx.regfile[31] << 8));
				break;
			default:
				break;
			}

			switch (byte_pc) {
			case PC_PM_MASK:   what = "pinMode: lpm bit mask";  pm_calls++; break;
			case PC_PM_PORT:   what = "pinMode: lpm port"; break;
			case PC_PM_CHK:    what = "pinMode: port byte test"; break;
			case PC_PM_MODE:   what = "pinMode: lpm &DDRx"; break;
			case PC_PM_OUT:    what = "pinMode: lpm &PORTx"; break;
			case PC_PM_ST:     what = "pinMode: st X (DDx)"; pm_stores++; break;
			case PC_DW_BIT:    what = "digitalWrite: lpm bit mask"; break;
			case PC_DW_PORT:   what = "digitalWrite: lpm port"; break;
			case PC_DW_PORTP:  what = "digitalWrite: lpm &PORTx"; break;
			case PC_DW_ST:     what = "digitalWrite: st X (PORTx)"; dw_stores++; break;
			default: break;
			}

			used = gbuc_cpu_step(&b.ctx);

			if (what != NULL) {
				printf("  %-26s", what);
				switch (byte_pc) {
				case PC_PM_MASK:
				case PC_DW_BIT:
					pin_hist[pin]++;
					bit_hist[b.ctx.regfile[17]]++;
					printf(" pin=%u Z=0x%04X flash=%02X -> mask=%02X",
					       pin, portp, fbyte(&b.ctx, portp),
					       byte_pc == PC_PM_MASK ? b.ctx.regfile[18]
								: b.ctx.regfile[17]);
					break;
				case PC_PM_PORT:
					printf(" pin=%u Z=0x%04X flash=%02X -> port=%02X%s",
					       pin, portp, fbyte(&b.ctx, portp),
					       b.ctx.regfile[24],
					       b.ctx.regfile[24] ? "" : "  <- NOT_A_PORT, returns");
					break;
				case PC_DW_PORT:
					printf(" pin=%u Z=0x%04X flash=%02X -> port=%02X%s",
					       pin, portp, fbyte(&b.ctx, portp),
					       b.ctx.regfile[16],
					       b.ctx.regfile[16] ? "" : "  <- NOT_A_PORT, returns");
					break;
				case PC_PM_CHK:
					printf(" port=%02X", b.ctx.regfile[24]);
					break;
				case PC_PM_MODE:
					printf(" Z=0x%04X flash=%02X %02X -> X=&0x%04X", portp,
					       fbyte(&b.ctx, portp), fbyte(&b.ctx, portp + 1u),
					       (unsigned)(b.ctx.regfile[26] | (b.ctx.regfile[27] << 8)));
					break;
				case PC_PM_OUT:
					printf(" Z=0x%04X -> Y=&0x%04X", portp,
					       (unsigned)(b.ctx.regfile[28] | (b.ctx.regfile[29] << 8)));
					break;
				case PC_DW_PORTP:
					printf(" Z=0x%04X -> X=&0x%04X", portp,
					       (unsigned)(b.ctx.regfile[26] | (b.ctx.regfile[27] << 8)));
					break;
				case PC_PM_ST:
					store_hist[b.ctx.regfile[26]]++;
					printf(" X=0x%04X bit=%02X  DDRC %02X -> %02X",
					       (unsigned)(b.ctx.regfile[26] | (b.ctx.regfile[27] << 8)),
					       b.ctx.regfile[18], b.ctx.io[GBUC_IO_DDRC],
					       b.ctx.io[GBUC_IO_DDRC]);
					break;
				case PC_DW_ST:
					store_hist[b.ctx.regfile[26]]++;
					printf(" X=0x%04X bit=%02X val=%02X  PORTC %02X -> %02X",
					       (unsigned)(b.ctx.regfile[26] | (b.ctx.regfile[27] << 8)),
					       b.ctx.regfile[17], b.ctx.regfile[24],
					       b.ctx.io[GBUC_IO_PORTC], b.ctx.io[GBUC_IO_PORTC]);
					break;
				default: break;
				}
				printf("\n");
			}

			budget = (used >= budget) ? 0u : (budget - used);
			if (used == 0u && b.ctx.halted) break;
		}
		b.frames_ran++;
	}

	printf("\nDDRC=%02X PORTC=%02X PINC=%02X DDRC: RST(PC0)=%d CE(PC1)=%d DC(PC2)=%d\n",
	       b.ctx.io[GBUC_IO_DDRC], b.ctx.io[GBUC_IO_PORTC], b.ctx.io[GBUC_IO_PINC],
	       (b.ctx.io[GBUC_IO_DDRC] & 1) ? 1 : 0,
	       (b.ctx.io[GBUC_IO_DDRC] & 2) ? 1 : 0,
	       (b.ctx.io[GBUC_IO_DDRC] & 4) ? 1 : 0);
	printf("panel: data=%llu cmd=%llu ignored=%llu frames_sent=%llu "
	       "RST=%d CE=%d DC=%d in_reset=%d\n",
	       (unsigned long long)b.lcd.bytes_data,
	       (unsigned long long)b.lcd.bytes_cmd,
	       (unsigned long long)b.lcd.bytes_ignored,
	       (unsigned long long)b.lcd.frames_sent,
	       b.lcd.rst, b.lcd.ce, b.lcd.dc, b.lcd.in_reset);
	printf("pinMode calls=%u pinMode DDx stores=%u digitalWrite stores=%u\n",
	       pm_calls, pm_stores, dw_stores);
	printf("store targets (data addr = count):");
	for (i = 0u; i < 256u; i++)
		if (store_hist[i]) printf(" 0x%02X=%u", i, store_hist[i]);
	printf("\n");
	printf("digitalWrite pins used:");
	for (i = 0u; i < 256u; i++)
		if (pin_hist[i]) printf(" pin%u=%u", i, pin_hist[i]);
	printf("\n");
	printf("bit masks stored:");
	for (i = 0u; i < 256u; i++)
		if (bit_hist[i]) printf(" bit%02X=%u", i, bit_hist[i]);
	printf("\n");

	return 0;
}
