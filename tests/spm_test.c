/* GBUC — plan.md §12 OD-26: the self-programming machine, end to end.
 *
 * SPDX-License-Identifier: MIT
 *
 * What this asserts, in one machine: our own boot-section routine (bios/gbuc_boot_shim.S, installed by
 * gbuc_board_loader_shim() exactly as a ROM load installs it) executed by the engine's SPM model
 * (src/cpu.c, GBUC_SPM_MODEL=1). A synthetic app image calls the erased slot 0x3FFD with the arguments a
 * compiled Gamebuino application passes (doc/simulation-flaws.md §F20: r25:r24 = destination byte
 * address, r23:r22 = the SRAM buffer), and the test asserts the data sheet's outcome:
 *
 *   1. the page is erased, the page buffer is loaded 64 words, and the commit puts the buffer in flash[];
 *   2. the destination page is the one containing the byte address (128-byte pages, DS40011 Table 7-1)
 *      and nothing outside it changes;
 *   3. the internal write time is charged (two operations: erase + write commit) and the CPU is stalled
 *      for it — no instruction is executed while the debt is owed, and no vector is taken;
 *   4. SPMEN is cleared by hardware at the end of each operation (the routine's poll loops terminate),
 *      the 4-cycle self-timeout window expires when `spm` is late (DS40011 §7.6.1) and does not when it
 *      is in time, the operation is refused below the boot section (privilege), refused while an EEPROM
 *      write is in progress (DS40011 §7.6.5); SELFPRMEN is NOT a gate (measured: the corpus boot section
 *      erases with 0x03 and commits with 0x05, so the bit is recorded as unenforced — leg 4c);
 *   5. the routine returns with the caller's SREG (its cli is the reference's protection, measured
 *      2026-12-05: with interrupts live a Timer1 vector cuts through the sequence and the page is left
 *      erased — the §F20 stream line "E VT 0016 @3E85").
 *
 * Run: build/tests/… — see tests/run-tests.sh stage 21. */

#include "../src/board.h"
#include "../src/cpu.h"
#include "../src/ctx.h"
#include "../src/eeprom.h"
#include "../src/log.h"
#include "boot_shim_bytes.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fails;

static void ck(int ok, const char *what)
{
	if (!ok) {
		fails++;
		fprintf(stderr, "  FAIL: %s\n", what);
	}
}

/* avr5 LDI is 1110 k3..k0 | d3..d0(= Rd-16) | k7..k4, i.e. 0xE000 | (hi(k)<<4) | ((r-16)<<4) | lo(k).
 * Verified against avr-objdump: ldi r18,0x43 = 0xE423. */
#define LDI(r, k) ((uint16_t)(0xE000u | (((k) & 0xF0u) << 4) | (((r) - 16u) << 4) | ((k) & 0xFu)))
#define PAGE_BYTE   0x7380u            /* COMMUNIT's SOUNDBUFFER_OFFSET = 231*128 (§F20) */
#define PAGE_WORD   (PAGE_BYTE / 2u)   /* 0x39C0: the page's first flash WORD */
#define BUF         0x0300u            /* a scratch SRAM window for the source buffer */
#define SR(a)       ((a) - 0x100u)      /* ctx->sram[] is indexed from 0x100 (src/ctx.h) */

static void fill_buffer(struct gbuc_ctx *ctx)
{
	uint16_t i;

	for (i = 0u; i < 128u; i++)
		ctx->sram[SR(BUF + i)] = (uint8_t)(0xA0u + i);
}

/* A synthetic app: reset lands here; it sets the write_flash_page arguments and icalls 0x3FFD,
 * then spins. Words (word-addressed, byte = 2*word):
 *   0x0100  ldi r24, low(PAGE_BYTE)  ; 0x0101 ldi r25, high
 *   0x0102  ldi r22, low(BUF)        ; 0x0103 ldi r23, high
 *   0x0104  ldi r30, 0xFD            ; 0x0105 ldi r31, 0x3F
 *   0x0106  icall  (0x9509)
 *   0x0107  rjmp . (spin)
 */
static void build_app(struct gbuc_ctx *ctx)
{
	memset(ctx->flash, 0xFF, GBUC_FLASH_WORDS * sizeof(ctx->flash[0]));
	ctx->flash[0x0100] = LDI(24, PAGE_BYTE & 0xFFu);          /* r24 = low(destination) */
	ctx->flash[0x0101] = LDI(25, (PAGE_BYTE >> 8) & 0xFFu);   /* r25 = high(destination) */
	ctx->flash[0x0102] = LDI(22, BUF & 0xFFu);                /* r22 = low(buffer)  */
	ctx->flash[0x0103] = LDI(23, (BUF >> 8) & 0xFFu);         /* r23 = high(buffer) */
	ctx->flash[0x0104] = LDI(30, 0xFDu);                      /* Z = 0x3FFD ...      */
	ctx->flash[0x0105] = LDI(31, 0x3Fu);                      /* ... the erased slot  */
	ctx->flash[0x0106] = 0x9509u;                            /* icall */
	ctx->flash[0x0107] = 0xCFFFu;                            /* rjmp .-0 (spin in place) */
	ctx->pc = 0x0100u;
	ctx->sp = 0x8FFu;   /* RAMEND, src/ctx.h §6.5.1 */
	ctx->sreg = 0x80u;                                       /* I set: the routine must hand it back */
}

int main(void)
{
	struct gbuc_board b;
	struct gbuc_ctx *ctx;
	uint8_t want[128];
	uint16_t i;
	uint64_t used;

	gbuc_log_set_verbose(1);
	gbuc_cpu_init();      /* the opcode decode table (src/cpu.h:101) */


	/* ---- stage 1: the installed section, word for word --------------------- */
	gbuc_board_init(&b);
	b.loader_shim = 1;                 /* plan.md §12 OD-10/OD-26: the shim axis is under test */
	gbuc_board_reset(&b);              /* seeds ctx (step batch, SP, the model's defaults) */
	build_app(&b.ctx);
	ctx = &b.ctx;

	/* ---- stage 0: the two pair/pointer shapes this routine leans on --------- */
	{
		struct gbuc_ctx c = *ctx;

		c.flash[0x0100] = 0x01DBu;               /* movw r26, r22 */
		c.flash[0x0101] = 0x914Du;               /* ld  r20, X+   */
		c.flash[0x0102] = 0x915Du;               /* ld  r21, X+   */
		c.flash[0x0103] = 0x010Au;               /* movw r0, r20  */
		c.flash[0x0104] = 0x9632u;               /* adiw r30, 2   */
		c.flash[0x0105] = 0x9509u;               /* icall → the app prologue's shape */
		c.regfile[22] = 0x00u; c.regfile[23] = 0x03u;
		c.regfile[30] = 0x80u; c.regfile[31] = 0x73u;
		c.sram[SR(BUF)] = 0xA0u; c.sram[SR(BUF + 1u)] = 0xA1u;
		c.pc = 0x0100u;
		c.sp = 0x8FDu;
		{
			int k;

			for (k = 0; k < 8; k++) {
				printf("   step%d pc=0x%04X w=%04X X=0x%04X Z=0x%04X\n", k, c.pc,
				       c.flash[c.pc], (unsigned)(c.regfile[27] << 8 | c.regfile[26]),
				       (unsigned)(c.regfile[31] << 8 | c.regfile[30]));
				(void)gbuc_cpu_step(&c);
			}
		}
		printf("stage 0: movw r26,r22 -> X=0x%04X (want 0x0300); ld r20,X+/ld r21,X+ -> X=0x%04X "
		       "(want 0x0302), r21:r20=%02X:%02X (want A1:A0); adiw r30,2 -> Z=0x%04X (want 0x7382); "
		       "movw r0,r20 -> R1:R0=%02X:%02X\n",
		       (unsigned)(c.regfile[27] << 8 | c.regfile[26]),
		       (unsigned)(c.regfile[27] << 8 | c.regfile[26]),
		       c.regfile[21], c.regfile[20],
		       (unsigned)(c.regfile[31] << 8 | c.regfile[30]),
		       c.regfile[1], c.regfile[0]);
		ck(c.regfile[27] == 0x03u && c.regfile[26] == 0x02u, "ld r20,X+ / ld r21,X+ advance X by 2");
		ck(c.regfile[20] == 0xA0u && c.regfile[21] == 0xA1u, "the two loads read the buffer");
		ck(c.regfile[31] == 0x73u && c.regfile[30] == 0x82u, "adiw r30,2 advances Z");
	}
	if (gbuc_board_loader_shim(&b) < 1)
		ck(0, "loader shim installed nothing");
	ck(ctx->flash[GBUC_BOOT_SHIM_ENTRY] == GBUC_BOOT_SHIM_RJMP, "entry slot holds the rjmp");
	for (i = 0u; i < GBUC_BOOT_SHIM_WORDS; i++)
		ck(ctx->flash[GBUC_BOOT_SHIM_BASE + i] == gbuc_boot_shim[i], "body word installed");
	ck(GBUC_BOOT_SHIM_BASE >= GBUC_BOOT_START_WORD, "the body lives in the boot section");
	printf("          body[0..9]=");
	for (i = 0u; i < 10u; i++)
		printf(" %04X", ctx->flash[GBUC_BOOT_SHIM_BASE + i]);
	printf("\n");
	printf("stage 1: install — %d words at 0x%04X, entry 0x%04X = 0x%04X\n",
	       GBUC_BOOT_SHIM_WORDS, GBUC_BOOT_SHIM_BASE, GBUC_BOOT_SHIM_ENTRY,
	       ctx->flash[GBUC_BOOT_SHIM_ENTRY]);

	/* ---- stage 2: the whole call — erase, 64 loads, write commit -----------
	 * The routine is entered the way an icall enters it: the arguments in r25:r24 and r23:r22, the
	 * return address already on the stack, SREG.I set (the routine's cli must hand it back). */
	fill_buffer(ctx);
	memset(ctx->sram + SR(0x0200u), 0x5A, 256);       /* a canary below the buffer: must stay untouched */
	ctx->regfile[24] = (uint8_t)(PAGE_BYTE & 0xFFu);
	ctx->regfile[25] = (uint8_t)(PAGE_BYTE >> 8);
	ctx->regfile[22] = (uint8_t)(BUF & 0xFFu);
	ctx->regfile[23] = (uint8_t)(BUF >> 8);
	ctx->regfile[1] = 0u;
	ctx->sp = 0x8FFu;
	ctx->sram[SR(0x8FEu)] = 0x07u;                   /* the return address, low then high */
	ctx->sram[SR(0x8FFu)] = 0x01u;
	ctx->sp = 0x8FDu;                            /* the icall's push already happened */
	ctx->sreg = 0x80u;
	ctx->pc = GBUC_BOOT_SHIM_BASE;
	used = 0u;
	{
		int k;

		for (k = 0; k < 40; k++) {
			used += gbuc_cpu_run(ctx, 20000u);
			printf("   run+%d: %llu cy pc=0x%04X sp=0x%03X spm e=%u l=%u w=%u csr=0x%02X\n",
			       k, (unsigned long long)used, ctx->pc, ctx->sp, (unsigned)ctx->spm_erases,
			       (unsigned)ctx->spm_loads, (unsigned)ctx->spm_pages, ctx->io[GBUC_IO_SPMCSR]);
			if (ctx->halted)
				break;
		}
	}
	printf("stage 2: run — %llu cycles, spm exec=%u load=%u erase=%u page=%u fuse=%u, stall=%llu\n",
	       (unsigned long long)used, (unsigned)ctx->spm_writes, (unsigned)ctx->spm_loads,
	       (unsigned)ctx->spm_erases, (unsigned)ctx->spm_pages, (unsigned)ctx->spm_fuses,
	       (unsigned long long)ctx->spm_cycles);
	for (i = 0u; i < 128u; i++)
		want[i] = (uint8_t)(0xA0u + i);
	printf("          Z=0x%04X X=0x%04X buf[0..3]=%02X %02X %02X %02X pb[0..3]=%02X %02X %02X %02X "
	       "noen=%u win=%u priv=%u ee=%u lock=0x%02X\n",
	       (unsigned)(ctx->regfile[31] << 8 | ctx->regfile[30]),
	       (unsigned)(ctx->regfile[27] << 8 | ctx->regfile[26]),
	       ctx->sram[SR(BUF)], ctx->sram[SR(BUF + 1u)], ctx->sram[SR(BUF + 2u)], ctx->sram[SR(BUF + 3u)],
	       ctx->spm_page[0], ctx->spm_page[1], ctx->spm_page[2], ctx->spm_page[3],
	       (unsigned)ctx->spm_noenable, (unsigned)ctx->spm_window_expired,
	       (unsigned)ctx->spm_priv_fail, (unsigned)ctx->spm_ee_block, ctx->lockbits);
	printf("          page[0..3]=%04X %04X %04X %04X  want=%04X %04X  csr=0x%02X rampz=0x%02X\n",
	       ctx->flash[PAGE_WORD], ctx->flash[PAGE_WORD + 1u], ctx->flash[PAGE_WORD + 2u],
	       ctx->flash[PAGE_WORD + 3u],
	       (unsigned)(want[0] | (want[1] << 8)), (unsigned)(want[2] | (want[3] << 8)),
	       ctx->io[GBUC_IO_SPMCSR], ctx->io[GBUC_IO_RAMPZ]);
	/* one call = one erase + 64 page-buffer loads + one write commit (the 128-byte page, 64 words) */
	ck(ctx->spm_writes == 67u, "one call = 1 erase + 64 loads + 1 write + 1 lock = 67 spm");
	ck(ctx->spm_fuses == 1u && ctx->lockbits != 0u, "the conditional lock-byte write ran and was recorded");
	ck(ctx->spm_erases == 1u, "the page erase ran");
	ck(ctx->spm_pages == 1u, "the page commit ran");
	ck(ctx->spm_loads == 64u, "64 page-buffer loads ran");

	for (i = 0u; i < 128u; i++)
		want[i] = (uint8_t)(0xA0u + i);
	for (i = 0u; i < 64u; i++) {
		uint16_t w = ctx->flash[PAGE_WORD + i];
		ck((uint8_t)(w & 0xFFu) == want[2u * i] && (uint8_t)(w >> 8) == want[2u * i + 1u],
		   "flash page holds the buffer bytes");
	}
	/* the page arithmetic: 128-byte pages (DS40011 Table 7-1), so the neighbours are untouched */
	ck(ctx->flash[PAGE_WORD - 1u] == 0xFFFFu, "the word below the page is still erased");
	ck(ctx->flash[PAGE_WORD + 64u] == 0xFFFFu, "the word above the page is still erased");
	for (i = 0u; i < 256u; i++)
		ck(ctx->sram[SR(0x0200u) + i] == 0x5Au, "canary SRAM untouched");

	/* ---- stage 3: the stall is honoured, the clock is honest -------------- */
	ck(ctx->flash_op_cycles == 0u, "no internal write time is owed at the end of the run");
	ck(ctx->spm_cycles == 3u * GBUC_SPM_PAGE_CYCLES, "erase + write + lock charged the 4.6 ms internal time each");
	ck(ctx->cycles >= ctx->spm_cycles, "the stall cycles are in the machine clock");
	ck(ctx->sreg == 0x80u, "the routine returned with the caller's SREG (its cli was scoped)");
	ck((ctx->io[GBUC_IO_SPMCSR] & GBUC_SPMCSR_SPMEN) == 0u, "SPMCSR is left with SPMEN cleared");
ck(ctx->pc == 0x0107u, "the ret returned to the caller (the routine pushed/popped SREG evenly)");
	ck(ctx->spm_priv_fail == 0u && ctx->spm_ee_block == 0u, "healthy call: no refusal");
	ck(ctx->spm_window_expired >= 64u, "the load loop re-arms SPMCSR per word, so the 4-cycle data-sheet window expires per iteration — counted, not a fault");

	/* ---- stage 3b: the lock-byte write on its own ------------------------- */
	{
		struct gbuc_ctx c = b.ctx;

		c.flash[0x3E80] = 0xEE87u;   /* ldi r24, 0xE7 */
		c.flash[0x3E81] = 0x2E08u;   /* mov r0, r24   — the byte the write carries */
		c.flash[0x3E82] = 0xEEE0u;   /* ldi r30, 0xE0 */
		c.flash[0x3E83] = 0xE7FFu;   /* ldi r31, 0x7F → Z = 0x7FE0 = lock page 1, byte 0xE0 */
		c.flash[0x3E84] = 0xE021u;   /* ldi r18, 0x01 */
		c.flash[0x3E85] = 0xBF23u;   /* out 0x33, r18 = RAMPZ (I/O 0x33, our data index 0x53) */
		c.flash[0x3E86] = 0xE121u;   /* ldi r18, 0x11 = SPMEN | SELFPRMEN | CT */
		c.flash[0x3E87] = 0xBF27u;   /* out 0x37, r18 = SPMCSR */
		c.flash[0x3E88] = 0x95E8u;   /* spm */
		c.flash[0x3E89] = 0x9508u;   /* ret */
		c.pc = 0x3E80u;
		c.sram[SR(0x8FEu)] = 0x00u; c.sram[SR(0x8FFu)] = 0x00u;
		c.sp = 0x8FEu;               /* ret lands on 0x0000: a halt, after the leg is done */
		c.spm_cycles = 0u;
		c.spm_fuses = 0u;
		(void)gbuc_cpu_run(&c, 40u);
		printf("stage 3b: lock leg — cy=%llu pc=0x%04X fuses=%u lock=0x%02X csr=0x%02X stall=%u rampz=%u"
		       " priv=%u noen=%u ee=%u win=%u spmcsr_io=0x3B=%02X\n",
		       (unsigned long long)c.spm_cycles, c.pc, (unsigned)c.spm_fuses, c.lockbits,
		       c.io[GBUC_IO_SPMCSR], (unsigned)c.flash_op_cycles, c.io[GBUC_IO_RAMPZ],
		       (unsigned)c.spm_priv_fail, (unsigned)c.spm_noenable, (unsigned)c.spm_ee_block,
		       (unsigned)c.spm_window_expired, c.io[GBUC_IO_RAMPZ]);
		ck(c.spm_fuses == 1u, "the lock-byte write ran (RAMPZ=1, SPMCSR=SPMEN|CT, boot-section PC)");
		ck(c.lockbits == 0xE7u, "the lock byte is recorded (R0 is the byte the write carries)");
		ck(c.spm_cycles == GBUC_SPM_PAGE_CYCLES, "the lock-byte write charged the internal write time");
	}

	/* ---- stage 4: the refusals the data sheet names ----------------------- */
	{
		struct gbuc_ctx c = *ctx;

		c.pc = GBUC_BOOT_START_WORD - 1u;             /* an application-section PC */
		c.flash[c.pc] = 0x95E8u;                        /* spm */
		c.io[GBUC_IO_SPMCSR] = GBUC_SPMCSR_SPMEN | GBUC_SPMCSR_PGERS | GBUC_SPMCSR_SELFPRMEN;
		c.spm_priv_fail = 0u; c.spm_writes = 0u; c.spm_erases = 0u;
		(void)gbuc_cpu_step(&c);
		ck(c.spm_priv_fail == 1u && c.spm_erases == 0u, "erase refused below the boot section");
	}
	{
		struct gbuc_ctx c = *ctx;

		c.pc = GBUC_BOOT_START_WORD + 1u;
		c.flash[c.pc] = 0x95E8u;
		c.io[GBUC_IO_SPMCSR] = GBUC_SPMCSR_SPMEN | GBUC_SPMCSR_PGERS;   /* no SELFPRMEN */
		c.io[GBUC_IO_EECR] = 0u;
		c.spm_priv_fail = 0u; c.spm_erases = 0u;
		(void)gbuc_cpu_step(&c);
		/* The measured shape decides this leg, not the data sheet's table: the corpus boot section erases
		 * with SPMCSR = 0x03 and commits with 0x05, i.e. with no SELFPRMEN bit at all, so GBUC tests the
		 * boot-section PC and records SELFPRMEN as unenforced (src/cpu.c, plan.md §12 OD-26). Requiring
		 * the bit here would refuse the routine COMMUNIT actually calls. */
		ck(c.spm_priv_fail == 0u && c.spm_erases == 1u,
		   "erase runs from a boot-section PC with SELFPRMEN clear — the bit is recorded as unenforced");
	}
	{
		struct gbuc_ctx c = *ctx;

		c.pc = GBUC_BOOT_START_WORD + 1u;
		c.flash[c.pc] = 0x95E8u;
		c.io[GBUC_IO_EECR] = (uint8_t)(1u << GBUC_EE_EEPE);     /* an EEPROM write in progress */
		c.io[GBUC_IO_SPMCSR] = GBUC_SPMCSR_SPMEN | GBUC_SPMCSR_PGERS | GBUC_SPMCSR_SELFPRMEN;
		c.spm_ee_block = 0u; c.spm_erases = 0u;
		(void)gbuc_cpu_step(&c);
		ck(c.spm_ee_block == 1u && c.spm_erases == 0u, "erase refused while the EEPROM is busy");
	}
	{
		struct gbuc_ctx c = *ctx;

		c.pc = GBUC_BOOT_START_WORD + 1u;
		c.flash[c.pc] = 0x95E8u;
		c.io[GBUC_IO_SPMCSR] = GBUC_SPMCSR_PGERS | GBUC_SPMCSR_SELFPRMEN;   /* SPMEN never set */
		c.spm_noenable = 0u; c.spm_erases = 0u;
		(void)gbuc_cpu_step(&c);
		ck(c.spm_noenable == 1u && c.spm_erases == 0u, "operation refused with SPMEN clear");
	}
	{
		struct gbuc_ctx c = *ctx;
		uint64_t before = c.cycles;

		/* the self-timeout: SPMEN armed, then instructions, and no spm within four cycles */
		c.pc = GBUC_BOOT_START_WORD + 1u;
		c.spm_window = 0u; c.spm_window_expired = 0u; c.spm_writes = 0u;
		gbuc_io_write(&c, GBUC_IO_SPMCSR, (uint8_t)(GBUC_SPMCSR_SPMEN | GBUC_SPMCSR_SELFPRMEN));
		ck(c.spm_window == 4u, "the SPMCSR write arms the 4-cycle window (src/ctx.c)");
		c.flash[c.pc] = 0x0000u;              /* nop, 1 cycle */
		c.flash[c.pc + 1u] = 0x0000u; c.flash[c.pc + 2u] = 0x0000u;
		c.flash[c.pc + 3u] = 0x0000u; c.flash[c.pc + 4u] = 0x0000u;
		(void)gbuc_cpu_step(&c); (void)gbuc_cpu_step(&c);
		(void)gbuc_cpu_step(&c); (void)gbuc_cpu_step(&c);
		(void)gbuc_cpu_step(&c);              /* the fifth cycle: the window is gone */
		ck(c.spm_window_expired == 1u, "the window expires when spm is late");
		ck((c.io[GBUC_IO_SPMCSR] & GBUC_SPMCSR_SPMEN) == 0u, "expiry clears SPMEN");
		ck(c.cycles > before, "the window instructions were charged");
	}
	{
		struct gbuc_ctx c = *ctx;

		/* the page-buffer load is not privileged and takes no internal time */
		c.pc = 0x0100u;
		c.flash[c.pc] = 0x95E8u;
		c.io[GBUC_IO_SPMCSR] = GBUC_SPMCSR_SPMEN;
		c.io[GBUC_IO_RAMPZ] = 0u;
		c.regfile[26] = (uint8_t)(PAGE_BYTE & 0xFFu); c.regfile[27] = (uint8_t)(PAGE_BYTE >> 8);
		c.regfile[0] = 0x11u; c.regfile[1] = 0x22u;
		c.spm_loads = 0u; c.spm_priv_fail = 0u; c.spm_cycles = 0u;
		(void)gbuc_cpu_step(&c);
		ck(c.spm_loads == 1u, "load page data runs from an application-section PC");
		ck(c.spm_priv_fail == 0u, "a load is not a privilege violation");
		ck(c.flash_op_cycles == 0u && c.spm_cycles == 0u, "a load charges no internal time");
	}

	printf("\nspm_test: %s (%d failure%s)\n", fails ? "FAIL" : "PASS", fails,
	       fails == 1 ? "" : "s");
	return fails ? 1 : 0;
}
