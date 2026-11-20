/* GBUC — host-side engine probe for the M1-b handler gates (T10/T11 verify).
 *
 * Host verification only (tools/enc discipline, tools/enc/README.md): never
 * built into gbuc_libretro.so, never shipped, never linked into the core.
 *
 * Reads a list of flash words (from tools/enc/asmwords.py, i.e. binutils-
 * assembled code), runs it through the real gbuc_cpu_step() loop, and prints
 * one canonical state line per executed instruction in the same format as
 * tools/enc/model.py. diff the two: the engine must match an independent
 * implementation of the datasheet semantics, instruction by instruction.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ctx.h"
#include "cpu.h"

static struct gbuc_ctx ctx;

static void snapshot(int step, uint16_t w, const char *name, int cyc)
{
	printf("STEP %d w=%04X %-7s regs=", step, w, name);
	for (int r = 0; r < 32; r++)
		printf("%s%02X", r ? " " : "", ctx.regfile[r]);
	printf(" sreg=%02X pc=%04X sp=%03X cyc=%llu io20=%02X io44=%02X io5f=%02X sram100=",
	       ctx.sreg, ctx.pc, ctx.sp, (unsigned long long)ctx.cycles,
	       ctx.io[0x20], ctx.io[0x44], ctx.io[0x5F]);
	for (int i = 0; i < 16; i++)
		printf("%02X", ctx.sram[i]);
	printf(" spm=%d spb=", ctx.spm_writes);
	for (int i = 0; i < 16; i++)
		printf("%02X", ctx.spm_page[i]);
	printf(" halted=%d\n", ctx.halted);
	(void)cyc;
}

int main(int argc, char **argv)
{
	int max_steps = argc > 2 ? atoi(argv[2]) : 400;
	FILE *f;
	uint16_t words[8192];
	int n = 0;
	char line[64];

	if (argc < 2) {
		fprintf(stderr, "usage: engine_probe words.txt [max_steps]\n");
		return 2;
	}
	f = fopen(argv[1], "r");
	if (!f) {
		perror(argv[1]);
		return 2;
	}
	while (n < 8192 && fgets(line, sizeof(line), f)) {
		char *p = strtok(line, " \t\n");

		if (!p)
			continue;
		words[n++] = (uint16_t)strtoul(p, NULL, 16);
	}
	fclose(f);

	gbuc_cpu_init();
	gbuc_ctx_init(&ctx);
	gbuc_ctx_reset(&ctx);
	for (int i = 0; i < n; i++)
		ctx.flash[i] = words[i];
	ctx.pc = 0;

	for (int step = 0; step < max_steps; step++) {
		uint16_t w = ctx.flash[ctx.pc % GBUC_FLASH_WORDS];
		uint8_t id, size, cycles;
		const char *name;
		int taken;

		if (ctx.halted) {
			printf("STEP %d HALTED\n", step);
			return 0;
		}
		if (!gbuc_cpu_table_get(w, &id, &size, &cycles)) {
			printf("STEP %d w=%04X ILLEGAL\n", step, w);
			return 0;
		}
		name = gbuc_cpu_table_mnemonic(w);
		taken = gbuc_cpu_step(&ctx);
		if (taken <= 0) {
			printf("STEP %d w=%04X %-7s step=%d (halted/interrupt)\n", step, w, name, taken);
			return 0;
		}
		snapshot(step, w, name, taken);
		if (ctx.pc >= (uint32_t)n) {
			printf("STEP %d END pc=%04X (past program)\n", step, ctx.pc);
			return 0;
		}
	}
	return 0;
}
