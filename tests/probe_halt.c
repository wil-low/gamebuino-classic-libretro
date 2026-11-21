/* GBUC — dev probe: trace the instructions before a halt (host only, not a gate)
 *
 * MIT — Gamebuino Classic (GBUC) libretro core contributors, 2026.
 * tests/board_test.c is the committed gate; this is a debugging aid.
 *
 * Usage: tests/probe_halt <game.hex> [maxframes]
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

#define TRACE 400
static struct { uint16_t pc, op, sreg; uint8_t sp; } tr[TRACE];
static unsigned trn, tri;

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
	uint8_t *text, *image;
	size_t len = 0;
	struct ihex_stats st;
	unsigned frames = (argc > 2) ? (unsigned)atoi(argv[2]) : 3u;
	unsigned trig = (argc > 3) ? (unsigned)strtoul(argv[3], 0, 0) : 0xFFFFFFFFu;
	int trace = (argc > 4) && strcmp(argv[4], "trace") == 0;
	unsigned f, i;
	uint64_t total = 0;

	if (argc < 2) { fprintf(stderr, "usage: probe_halt game.hex [frames]\n"); return 2; }
	text = read_file(argv[1], &len);
	if (!text) { fprintf(stderr, "cannot read %s\n", argv[1]); return 2; }
	image = malloc(GBUC_FLASH_SIZE);
	if (ihex_load((const char *)text, len, image, GBUC_FLASH_SIZE, &st) != 0) {
		fprintf(stderr, "load failed: %s\n", st.error);
		return 2;
	}
	gbuc_board_init(&b);
	gbuc_board_load_flash(&b, image, GBUC_FLASH_SIZE);
	printf("loaded %s: data_records=%u bytes=%u size=%u crc=%08X "
	       "reset words=%04X %04X\n",
	       argv[1], st.data_records, st.bytes_written, st.size, st.crc32,
	       (unsigned)(image[0] | (image[1] << 8)),
	       (unsigned)(image[2] | (image[3] << 8)));

	for (f = 0u; f < frames && !b.ctx.halted; f++) {
		uint64_t budget = GBUC_CYCLES_PER_FRAME;
		while (budget > 0u && !b.ctx.halted) {
			uint16_t pc0 = b.ctx.pc;
			uint64_t used;

			if (trace) {
				printf("T %04X %04X %03X %02X\n", (unsigned)pc0,
				       (unsigned)b.ctx.flash[pc0], (unsigned)(b.ctx.sp & 0xFFFu),
				       (unsigned)b.ctx.sreg);
			}
			if (pc0 == trig) {
				uint32_t s0 = b.ctx.sp & 0xFFFu;
				printf("  TRIG pc=0x%X op=0x%04X SP=0x%03X SPL=%02X SPH=%02X "
				       "Y=0x%04X Z=0x%04X  mem[SP..SP+3]=%02X %02X %02X %02X "
				       "mem[SP-1..SP-2]=%02X %02X  r18..r23=%02X %02X %02X %02X %02X %02X\n",
				       (unsigned)pc0, (unsigned)b.ctx.flash[pc0], (unsigned)s0,
				       (unsigned)b.ctx.io[GBUC_SPL], (unsigned)b.ctx.io[GBUC_SPH],
				       (unsigned)GBUC_Y(&b.ctx), (unsigned)GBUC_Z(&b.ctx),
				       (unsigned)gbuc_mem_read(&b.ctx, (uint16_t)s0),
				       (unsigned)gbuc_mem_read(&b.ctx, (uint16_t)(s0 + 1u)),
				       (unsigned)gbuc_mem_read(&b.ctx, (uint16_t)(s0 + 2u)),
				       (unsigned)gbuc_mem_read(&b.ctx, (uint16_t)(s0 + 3u)),
				       (unsigned)gbuc_mem_read(&b.ctx, (uint16_t)(s0 - 1u)),
				       (unsigned)gbuc_mem_read(&b.ctx, (uint16_t)(s0 - 2u)),
				       (unsigned)GBUC_R(&b.ctx,18),(unsigned)GBUC_R(&b.ctx,19),
				       (unsigned)GBUC_R(&b.ctx,20),(unsigned)GBUC_R(&b.ctx,21),
				       (unsigned)GBUC_R(&b.ctx,22),(unsigned)GBUC_R(&b.ctx,23));
			}

			tr[tri].pc = pc0;
			tr[tri].op = b.ctx.flash[pc0];
			tr[tri].sp = b.ctx.sp;
			tr[tri].sreg = b.ctx.sreg;
			used = gbuc_cpu_step(&b.ctx);
			tri = (tri + 1u) % TRACE;
			if (trn < TRACE) trn++;
			if (used == 0u && b.ctx.halted) break;
			total += used;
			budget = (used >= budget) ? 0u : (budget - used);
		}
	}
	printf("halted=%d illegal=%d opcode=0x%04X at PC=0x%X cycles=%llu\n",
	       b.ctx.halted, b.ctx.illegal_count, b.ctx.illegal_opcode, b.ctx.pc,
	       (unsigned long long)gbuc_board_cycles_ran(&b));
	printf("TCCR1A=%02X TCCR1B=%02X TIFR1=%02X TIMSK1=%02X OCR1A=%04X TCNT1=%04X "
	       "TCCR2A=%02X TCCR2B=%02X TIMSK2=%02X TIFR2=%02X OCR2B=%02X TCCR0A=%02X "
	       "TCCR0B=%02X TIMSK0=%02X TIFR0=%02X EIMSK=%02X EIFR=%02X\n",
	       b.ctx.io[GBUC_IO_TCCR1A], b.ctx.io[GBUC_IO_TCCR1B], b.ctx.io[GBUC_IO_TIFR1],
	       b.ctx.io[GBUC_IO_TIMSK1],
	       (b.ctx.io[GBUC_IO_OCR1AH] << 8) | b.ctx.io[GBUC_IO_OCR1AL],
	       (b.ctx.io[GBUC_IO_TCNT1H] << 8) | b.ctx.io[GBUC_IO_TCNT1L],
	       b.ctx.io[GBUC_IO_TCCR2A], b.ctx.io[GBUC_IO_TCCR2B], b.ctx.io[GBUC_IO_TIMSK2],
	       b.ctx.io[GBUC_IO_TIFR2], b.ctx.io[GBUC_IO_OCR2B], b.ctx.io[GBUC_IO_TCCR0A],
	       b.ctx.io[GBUC_IO_TCCR0B], b.ctx.io[GBUC_IO_TIMSK0], b.ctx.io[GBUC_IO_TIFR0],
	       b.ctx.io[GBUC_IO_EIMSK], b.ctx.io[GBUC_IO_EIFR]);

	printf("--- last %u steps (pc op sp sreg)\n", trn);
	for (i = 0u; i < trn; i++) {
		unsigned idx = (tri - trn + i + TRACE) % TRACE;
		if (i + 30u >= trn) {
			printf("  %04X  %04X  %3u  %02X   flash[pc-1..pc+1]=%04X %04X %04X\n",
			       (unsigned)tr[idx].pc, (unsigned)tr[idx].op,
			       (unsigned)tr[idx].sp, (unsigned)tr[idx].sreg,
			       (unsigned)(tr[idx].pc ? b.ctx.flash[tr[idx].pc - 1u] : 0xFFFFu),
			       (unsigned)b.ctx.flash[tr[idx].pc],
			       (unsigned)b.ctx.flash[tr[idx].pc + 1u]);
		}
	}
	(void)gbuc_io_read;
	return 0;
}
