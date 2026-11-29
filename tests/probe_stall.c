/* GBUC — dev probe: find a software spin (host only, not a gate, not shipped)
 *
 * MIT — Gamebuino Classic (GBUC) libretro core, Copyright (c) 2026 Andrii Ivushkin.
 *
 * Why: a game can hang with a perfectly healthy CPU - the panel stops changing,
 * no halt, no illegal opcode - because the guest is polling a register no model
 * answers yet (plan.md §6.6 EEPROM / §6.8 ADC / §6.7 SD). src/diag.c counts the
 * touches; this probe finds the loop itself: it steps instruction by instruction,
 * keeps a ring of executed (pc, op), detects the freeze (panel bytes not
 * advancing while cycles are) and prints the PC histogram + tail of that window
 * plus the timer/ADC/EEPROM register snapshot. Feed the PC range to
 *   avr-objdump -b binary -m avr -D <flash.bin>
 * to read the loop.
 *
 * Usage: tests/probe_stall <game.hex> [frames] [pressmask...]
 *   pressmask = hex joypad bitmask applied at that frame index, e.g.
 *   tests/probe_stall tests/games/braverats.ino.hex 600 0=8 20=0 40=10
 *   (bit ids: B=0 A=8 UP=4 DOWN=5 LEFT=6 RIGHT=7 X=9, plan.md §6.9)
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
#include "../src/timer.h"

#define RING 4096

static struct { uint16_t pc, op; } ring[RING];
static unsigned ring_n, ring_i;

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

/* Scripted presses (mirrors tests/hostview's keypad script when no masks given). */
static uint32_t scripted_pad(unsigned frame)
{
	static const uint32_t slots[10] = {
		1u << GBUC_PAD_A, 0u,
		1u << GBUC_PAD_UP, 1u << GBUC_PAD_DOWN,
		1u << GBUC_PAD_LEFT, 1u << GBUC_PAD_RIGHT,
		1u << GBUC_PAD_A, 1u << GBUC_PAD_B,
		1u << GBUC_PAD_X, 0u
	};
	const unsigned dwell = 12u;

	return slots[(frame / dwell) % 10u];
}

int main(int argc, char **argv)
{
	static struct gbuc_board b;
	struct gbuc_keys keys;
	uint8_t *text, *image;
	size_t len = 0;
	struct ihex_stats st;
	unsigned frames = (argc > 2) ? (unsigned)atoi(argv[2]) : 600u;
	uint64_t last_sent = 0;
	unsigned frozen = 0, detect_frame = 0;
	unsigned f, i;

	if (argc < 2) { fprintf(stderr, "usage: probe_stall game.hex [frames]\n"); return 2; }
	text = read_file(argv[1], &len);
	if (!text) { fprintf(stderr, "cannot read %s\n", argv[1]); return 2; }
	image = malloc(GBUC_FLASH_SIZE);
	if (ihex_load((const char *)text, len, image, GBUC_FLASH_SIZE, &st) != 0) {
		fprintf(stderr, "load failed: %s\n", st.error);
		return 2;
	}
	gbuc_board_init(&b);
	gbuc_board_load_flash(&b, image, GBUC_FLASH_SIZE);
	printf("loaded %s: %u records, %u bytes, crc=%08X\n", argv[1],
	       st.data_records, st.bytes_written, (unsigned)st.crc32);

	for (f = 0u; f < frames; f++) {
		uint64_t budget = GBUC_CYCLES_PER_FRAME;

		gbuc_keys_update(&keys, scripted_pad(f), 0, 0);
		gbuc_board_set_keys(&b, &keys);

		while (budget > 0u && !b.ctx.halted) {
			uint64_t used;

			ring[ring_i].pc = (uint16_t)b.ctx.pc;
			ring[ring_i].op = b.ctx.flash[b.ctx.pc % GBUC_FLASH_WORDS];
			ring_i = (ring_i + 1u) % RING;
			if (ring_n < RING) ring_n++;

			used = gbuc_cpu_step(&b.ctx);
			budget = (used >= budget) ? 0u : (budget - used);
			if (used == 0u && b.ctx.halted) break;
		}
		b.frames_ran++;

		if ((f % 60u) == 59u) {
			const uint64_t sent = b.lcd.bytes_data;
			int prog = (sent != last_sent);

			last_sent = sent;
			frozen = prog ? 0u : frozen + 1u;
			if (frozen == 3u && detect_frame == 0u) {
				detect_frame = f;
			}
		}
	}

	printf("frames=%llu cycles=%llu halted=%d illegal=%d lit=%u panel_bytes=%llu\n",
	       (unsigned long long)b.frames_ran,
	       (unsigned long long)gbuc_board_cycles_ran(&b), b.ctx.halted,
	       b.ctx.illegal_count, (unsigned)gbuc_lcd_lit_pixels(&b.lcd),
	       (unsigned long long)b.lcd.bytes_data);
	{
		char sum[GBUC_DIAG_SUMMARY_LEN];
		gbuc_diag_summary(&b.diag, sum, sizeof(sum));
		printf("diag: %s\n", sum);
	}
	printf("regs: ADCSRA=%02X ADMUX=%02X ADCH=%02X ADCL=%02X | EECR=%02X EEAR=%02X%02X "
	       "EEDR=%02X | TCCR1A=%02X TCCR1B=%02X TIMSK1=%02X TIFR1=%02X OCR1A=%04X "
	       "TCNT1=%04X | TCCR0A=%02X TCCR0B=%02X TIMSK0=%02X TIFR0=%02X | SREG=%02X "
	       "SP=%03X | DDRB=%02X PORTB=%02X PINB=%02X SPCR=%02X SPSR=%02X\n",
	       b.ctx.io[GBUC_IO_ADCSRA], b.ctx.io[GBUC_IO_ADMUX], b.ctx.io[GBUC_IO_ADCH],
	       b.ctx.io[GBUC_IO_ADCL], b.ctx.io[GBUC_IO_EECR], b.ctx.io[GBUC_IO_EEARH],
	       b.ctx.io[GBUC_IO_EEARL], b.ctx.io[GBUC_IO_EEDR],
	       b.ctx.io[GBUC_IO_TCCR1A], b.ctx.io[GBUC_IO_TCCR1B], b.ctx.io[GBUC_IO_TIMSK1],
	       b.ctx.io[GBUC_IO_TIFR1],
	       (b.ctx.io[GBUC_IO_OCR1AH] << 8) | b.ctx.io[GBUC_IO_OCR1AL],
	       (b.ctx.io[GBUC_IO_TCNT1H] << 8) | b.ctx.io[GBUC_IO_TCNT1L],
	       b.ctx.io[GBUC_IO_TCCR0A], b.ctx.io[GBUC_IO_TCCR0B], b.ctx.io[GBUC_IO_TIMSK0],
	       b.ctx.io[GBUC_IO_TIFR0], b.ctx.sreg, (unsigned)(b.ctx.sp & 0xFFFu),
	       b.ctx.io[GBUC_IO_DDRB], b.ctx.io[GBUC_IO_PORTB], b.ctx.io[GBUC_IO_PINB],
	       b.ctx.io[GBUC_IO_SPCR], b.ctx.io[GBUC_IO_SPSR]);

	if (detect_frame == 0u) {
		printf("no freeze detected (panel bytes advanced at every 1 s watch)\n");
		return 0;
	}

	printf("\n== panel frozen for 3 s at frame %u: %u most recent executed words ==\n",
	       detect_frame, ring_n);
	{
		static uint32_t count[GBUC_FLASH_WORDS];

		for (i = 0u; i < ring_n; i++)
			count[ring[i].pc]++;
		printf("-- PC histogram (word address, count over the last %u steps) --\n", ring_n);
		for (unsigned k = 0; k < 15u; k++) {
			uint32_t best = 0, bestpc = 0;
			for (uint32_t pc = 0; pc < GBUC_FLASH_WORDS; pc++)
				if (count[pc] > best) { best = count[pc]; bestpc = pc; }
			if (best == 0u) break;
			printf("   PC=0x%04X (byte 0x%04X) %6u  op=%04X\n", bestpc, bestpc * 2u,
			       best, b.ctx.flash[bestpc]);
			count[bestpc] = 0u;
		}
		printf("-- tail --\n");
		for (i = (ring_n > 40u) ? ring_n - 40u : 0u; i < ring_n; i++) {
			unsigned idx = (ring_i - ring_n + i + RING) % RING;
			printf("   %04X %04X\n", ring[idx].pc, ring[idx].op);
		}
		printf("\ndisassemble: avr-objdump -b binary -m avr -D <(dd if=flash.bin bs=2 skip=PC count=64)\n");
	}
	return 0;
}
