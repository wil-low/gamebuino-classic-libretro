/* GBUC — single-instruction probe (dev tool, never linked into the library)
 *
 * Why: F14. tests/probe_restart's --watchyh leg reported a step at PC=0x1EC5
 * (opcode B7CD = `in r28,0x3D`, the avr-libc prologue reading SPL) that left
 * r29 = 0x00 with r28 = 0xC2 — a frame pointer 0x08C2 -> 0x00C2. An IN writes
 * ONE register, so the report and the handler disagree. This probe runs the
 * exact words from a hand-built flash image with the registers and SP pinned,
 * so the engine's own IN/OUT/RCALL/PUSH effect is measured, not inferred.
 *
 * Build: make tests/probe_instr      Run: tests/probe_instr
 * Exit: 0 = every expectation held, 1 = a mismatch.
 */
#include <stdio.h>
#include <string.h>

#include "../src/board.h"
#include "../src/cpu.h"
#include "../src/ctx.h"

static int fails, checks;

#define CHECK(cond, msg) do {                                                   \
	checks++;                                                                  \
	if (!(cond)) {                                                             \
		fails++;                                                              \
		printf("  FAIL: %s (%s:%d)\n", (msg), __FILE__, __LINE__);        \
	}                                                                        \
} while (0)

/* Run one instruction from a hand-built flash image. */
static void one(const char *what, const uint16_t *prog, size_t n, size_t steps,
		uint16_t expect_pc, uint8_t expect_r28, uint8_t expect_r29,
		uint16_t expect_sp)
{
	struct gbuc_board b;
	struct gbuc_ctx *c = NULL;
	uint16_t flash[64];
	size_t i;

	gbuc_board_init(&b);
	for (i = 0; i < 64; i++)
		flash[i] = 0;                       /* nop = 0x0000 */
	for (i = 0; i < n; i++)
		flash[i] = prog[i];
	gbuc_board_load_flash(&b, (const uint8_t *)flash, sizeof(flash));

	c = &b.ctx;
	c->sp = 0x08C2u;                          /* gbuc_sp_set keeps SPL/SPH in sync */
	gbuc_sp_set(c, 0x08C2u);
	GBUC_R(c, 28) = 0xC2u;
	GBUC_R(c, 29) = 0x08u;
	c->sreg = GBUC_FLAG_I;                    /* interrupts enabled, global gate open */

	for (i = 0; i < steps; i++) {
		uint16_t pc = (uint16_t)(c->pc % GBUC_FLASH_WORDS);
		uint16_t w = c->flash[pc];

		printf("  step %zu: PC=0x%04X word=%04X %s -> ", i, pc, w,
		       gbuc_cpu_table_mnemonic(w));
		(void)gbuc_cpu_step(c);
		printf("PC=0x%04X r28=%02X r29=%02X SP=0x%03X\n",
		       (unsigned)(c->pc % GBUC_FLASH_WORDS), GBUC_R(c, 28), GBUC_R(c, 29),
		       (unsigned)c->sp);
	}

	printf("%s: r28=%02X (want %02X) r29=%02X (want %02X) SP=0x%03X (want 0x%03X) "
	       "PC=0x%04X (want 0x%04X)\n", what, GBUC_R(c, 28), expect_r28,
	       GBUC_R(c, 29), expect_r29, (unsigned)c->sp, expect_sp,
	       (unsigned)(c->pc % GBUC_FLASH_WORDS), expect_pc);
	CHECK(GBUC_R(c, 28) == expect_r28, "r28");
	CHECK(GBUC_R(c, 29) == expect_r29, "r29");
	CHECK((uint16_t)c->sp == expect_sp, "SP");
	CHECK((uint16_t)(c->pc % GBUC_FLASH_WORDS) == expect_pc, "PC");
}

int main(void)
{
	/* The prologue shape from 101STARS byte 0x3D84 (word 0x1EC2), verbatim:
	 *   rcall .+0 / rcall .+0 / push r1 / in r28,SPL / in r29,SPH
	 * RCALL = 0xD000 (k=0), push r1 = 0x921F, in r28,0x3D = 0xB7CD,
	 * in r29,0x3E = 0xB7DE. Expectations are the measured, hardware-true numbers:
	 * two RCALL push 2 words each and PUSH pushes one, so SP 0x8C2 -> 0x8BD, and
	 * the prologue's frame pointer is that 0x8BD (not 0x8C2 - the pushes of the
	 * entry sequence are already spent). */
	static const uint16_t prologue[] = {
		0xD000u, 0xD000u, 0x921Fu, 0xB7CDu, 0xB7DEu
	};
	/* The same two registers through the data window, the shape avr-libc's
	 * __epilogue_restores__ uses (encodings from avr-as -mmcu=atmega328p,
	 * 2026-11-28): in r24,SPL / subi r24,0x82 / ldi r25,0x08 /
	 * sts 0x005D,r24 / sts 0x005E,r25 / lds r24,0x005D / lds r25,0x005E. */
	static const uint16_t lds_sph[] = {
		0xB78Du, 0x5882u, 0xE098u, 0x9380u, 0x005Du, 0x9390u, 0x005Eu,
		0x9180u, 0x005Du, 0x9190u, 0x005Eu
	};

	printf("== IN of SPL/SPH with the registers pinned (F14) ==\n");
	one("in r28,SPL only", (const uint16_t[]){ 0xB7CDu }, 1, 1, 1u, 0xC2u, 0x08u, 0x8C2u);
	one("in r29,SPH only", (const uint16_t[]){ 0xB7DEu }, 1, 1, 1u, 0xC2u, 0x08u, 0x8C2u);
	one("avr-libc prologue (2x rcall .+0, push r1, in SPL, in SPH)",
	    prologue, sizeof(prologue) / sizeof(prologue[0]), 5, 5u, 0xBDu, 0x08u, 0x8BDu);
	printf("-- LDS/STS of SPL/SPH (the data-window shape, 11-bit SP) --\n");
	/* 11 words (LDS/STS are 32-bit) executed as 7 instructions. */
	one("in SPL, subi, ldi SPH, sts SPL, sts SPH, lds SPL, lds SPH",
	    lds_sph, sizeof(lds_sph) / sizeof(lds_sph[0]), 7, 11u, 0xC2u, 0x08u, 0x840u);

	printf("\n%u checks, %d failures\n", checks, fails);
	return fails ? 1 : 0;
}
