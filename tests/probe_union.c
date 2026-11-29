/* GBUC — dev probe: does the register file alias the SFR window? (host only,
 * not a gate, not shipped)
 *
 * MIT — Gamebuino Classic (GBUC) libretro core, Copyright (c) 2026 Andrii Ivushkin.
 *
 * Why: plan.md §6.2 models the machine as Simbuino's flat array, where the I/O
 * window, the register file and the SRAM share bytes (src/ctx.h's union:
 * io[256] over regfile[32]). The ATmega328P data map is NOT that:
 *   data 0x00..0x1F = register file r0..r31  (datasheet §6.5.1 / iom328p.h)
 *   data 0x20..0x5F = the SFR window, reached by LDS/STS and by IN/OUT+0x20
 *   data 0x100..    = SRAM
 * so r28/r29 (the Y pointer, used by every ld/st Y+ and std Y+n in the
 * Gamebuino library's drawing code) live at data 0x1C/0x1D, while PORTC lives at
 * data 0x28 and DDRC at 0x27. A union at offset 0 puts regfile[28] on the same
 * byte as io[0x28]: a `mov r28, r24` then looks like a PORTC write to every hook
 * on that address, and a real PORTC write lands in the game's Y pointer.
 *
 * This probe runs binutils-encoded words (tools/enc/probes/union-collision.s)
 * through the real engine and prints, per step, the two registers and the two
 * port bytes plus the number of hook fires, so the alias is measured, not argued.
 *
 * Usage: tests/probe_union  (words are compiled in, from the probe source)
 */
#include <stdio.h>
#include <string.h>

#include "../src/bus.h"
#include "../src/ctx.h"
#include "../src/cpu.h"

static int fires_portc, fires_ddrc;

static void note_portc(void *user, struct gbuc_ctx *ctx, unsigned addr,
	uint8_t oldv, uint8_t newv)
{
	(void)user; (void)ctx; (void)addr;
	fires_portc++;
	printf("        hook: PORTC write %02X -> %02X\n", oldv, newv);
}

static void note_ddrc(void *user, struct gbuc_ctx *ctx, unsigned addr,
	uint8_t oldv, uint8_t newv)
{
	(void)user; (void)ctx; (void)addr;
	fires_ddrc++;
	printf("        hook: DDRC write %02X -> %02X\n", oldv, newv);
}

int main(void)
{
	static struct gbuc_ctx ctx;
	/* tools/enc/probes/union-collision.s, assembled with avr-as
	 * -mmcu=atmega328p; the LDS/STS address words are the second word of each
	 * 2-word instruction (cpu.c reads them with gbuc_peek_word). */
	static const uint16_t words[] = {
		0xE188, /* ldi r24, 0x18 */
		0x2FC8, /* mov r28, r24  <- r28 = 0x18 */
		0xE091, /* ldi r25, 0x01  <- Y = 0x0118 (SRAM) */
		0x9380, 0x0028, /* sts 0x0028, r24 : PORTC */
		0x9380, 0x0027, /* sts 0x0027, r24 : DDRC */
		0xE082, /* ldi r24, 0x02 */
		0xB988, /* out 0x08, r24 : PORTC via IN/OUT */
		0x8388, /* st  Y, r24   : SRAM[0x0118] = 0x02 */
		0x81A8, /* ld  r26, Y   : r26 = SRAM[0x0118] */
		0xE080, /* ldi r24, 0x00 */
		0x2FC8, /* mov r28, r24  <- Y low = 0 -> Y = 0x0100 */
		0x81A8, /* ld  r26, Y   : r26 = SRAM[0x0100] */
		0xC000  /* rjmp .+0 (loop stop) */
	};
	unsigned i;

	gbuc_cpu_init();
	gbuc_ctx_init(&ctx);
	gbuc_ctx_reset(&ctx);
	gbuc_bus_attach_write(&ctx, 0x28u, note_portc, NULL);
	gbuc_bus_attach_write(&ctx, 0x27u, note_ddrc, NULL);

	for (i = 0u; i < sizeof(words) / sizeof(words[0]); i++) {
		ctx.flash[i] = words[i];
	}
	ctx.pc = 0u;
	ctx.sram[0x18] = 0x11; /* a canary at SRAM 0x0118 */
	ctx.sram[0x00] = 0x22; /* a canary at SRAM 0x0100 */

	printf("step  word  r24 r26 r28 r29 | PORTC(0x28) DDRC(0x27) "
	       "SRAM118 SRAM100 | hook fires PORTC/DDRC\n");
	for (i = 0u; i < 13u; i++) {
		uint16_t w = ctx.flash[ctx.pc % GBUC_FLASH_WORDS];

		gbuc_cpu_step(&ctx);
		printf("%4u  %04X  %02X  %02X  %02X  %02X |    %02X       %02X    "
		       "  %02X     %02X   | %d/%d\n",
		       i, w, ctx.regfile[24], ctx.regfile[26], ctx.regfile[28],
		       ctx.regfile[29], ctx.io[0x28], ctx.io[0x27],
		       ctx.sram[0x18], ctx.sram[0x00], fires_portc, fires_ddrc);
		if (ctx.halted) break;
	}

	printf("\nverdict reads:\n");
	printf("  after `mov r28,r24` (step 1): PORTC = %02X, regfile[28] = %02X  "
	       "%s\n", ctx.io[0x28], ctx.regfile[28],
	       (ctx.io[0x28] == ctx.regfile[28]) ?
	       "ALIASED (register write moved the LCD control lines)" :
	       "separate (register file is not in the SFR window)");
	printf("  r28/r29 (Y) = %02X %02X; a LDS of data 0x0018 must read r24.\n",
	       ctx.regfile[28], ctx.regfile[29]);
	printf("  PORTC hook fires = %d (expect 2: the STS and the OUT)\n", fires_portc);
	printf("  DDRC hook fires  = %d (expect 1: the STS)\n", fires_ddrc);

	return 0;
}
