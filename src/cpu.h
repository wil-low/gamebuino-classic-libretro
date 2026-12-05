/* GBUC — ATmega328P CPU: opcode table, step loop, interrupts (plan.md §6.2)
 *
 * MIT — Gamebuino Classic (GBUC) libretro core, Copyright (c) 2026 Andrii Ivushkin.
 * See LICENSE (MIT), NOTICE and THIRD-PARTY.md.
 *
 * Derived work (plan.md §4, OD-1 Option A) of Myndale/Simbuino's
 * Simbuino.Emulator/AtmelProcessor.cs (MIT, Copyright (c) 2014-2015 Mark
 * Feldman), translated to C11 — see THIRD-PARTY.md "C# source -> C module".
 *
 * Ported engine semantics (plan.md §6.2):
 *   - the per-opcode attribute model (opcode pattern -> handler, instruction
 *     size, ModifiesPC), expanded from the doc0856 machine-word strings the
 *     way AtmelProcessor.InitHandler expands them, wildcards included;
 *   - the step loop: timer check, interrupt check, fetch, execute, add cycles,
 *     PC += size when the handler did not modify PC, PC wraps modulo flash;
 *   - the SREG flag formulas (C,Z,N,V,S,H,T,I) per instruction;
 *   - branches: taken 2 cycles, not taken 1, PC += 1 + k;
 *   - skips: 1 + (width of the skipped instruction) cycles, PC += 2;
 *   - stack, call/ret/reti, jump/call/call-absolute, LDS/STS, ld/st with the
 *     X/Y/Z pointer side effects, lpm, in/out, mul/muls/mulsu, adiw/sbiw,
 *     and the interrupt vectors, vector offsets and latencies.
 * Cycles per instruction follow the ATmega328P data sheet, as Simbuino encodes
 * them in the attributes.
 */
#ifndef GBUC_CPU_H
#define GBUC_CPU_H

#include <stdint.h>

struct gbuc_ctx;

/* Build knobs of the legality axis (plan2-port §3 P0.5). Defaults are the shipped
 * model; an A/B build passes them on the compiler command line, e.g.
 *   make -j8 BUILDDIR=build/knob1 EXTRA_CFLAGS="-DGBUC_LEGALITY_GOLDEN=1 -DGBUC_EXEC_CENSUS=1"
 * They live here so tests/cpu_test sees the same values src/cpu.c builds with. */
#ifndef GBUC_LEGALITY_GOLDEN
#define GBUC_LEGALITY_GOLDEN 0
#endif
#ifndef GBUC_EXEC_CENSUS
#define GBUC_EXEC_CENSUS 0
#endif

/* ---- plan2-port §3 P0.7: the interrupt re-arm + the queue gate ---------------
 *
 * Upstream's interrupt layer is TWO halves: AtmelProcessor.CheckInterrupts()
 * (the vector, = gbuc_cpu_check_interrupts below) and AtmelContext
 * .UpdateInterruptFlags() (AtmelContext.cs:118-141), which RECOMPUTES the single
 * InterruptPending flag from the register state. It is called by the models after
 * every event (SPI.cs:58, :73; USART.cs:87, :100) and by Step() right after a
 * serviced vector (AtmelProcessor.cs:130-134). gbuc_irq_rearm() is that half.
 *
 * GBUC_IRQ_QUEUE (build knob, default 0 = the shipped model, hardware-first):
 *   0  the dispatcher is LEVEL-TRIGGERED from the enable registers, like the chip:
 *      flag bit + its enable bit + SREG.I takes the vector. No queue, no re-arm
 *      dependency (plan2-port §2 D6, ratified as plan.md OD-7).
 *   1  golden parity: upstream's `if (AtmelContext.InterruptPending &&
 *      CheckInterrupts())` (AtmelProcessor.cs:130) — a source fires only once
 *      gbuc_irq_rearm() has queued it, and upstream queues exactly five
 *      (Timer0 OCF, Timer1 OCF, Timer1 OVF, the UDRE bit, the SPI bit), the last
 *      two only while SREG.I == 0 (AtmelContext.cs:126, :130). INT0, PCINT0..2,
 *      Timer2, ADC, EEPROM and USART RXC/TXC have no queue entry upstream at all.
 * Census (GBUC_EXEC_CENSUS = 1, probes + tests only): vectors taken per table
 * row, re-arm calls, and `gated` = ready sources the queue gate would suppress
 * (counted on the 0 side, where it is a measurement of what 1 would drop).
 */
#ifndef GBUC_IRQ_QUEUE
#define GBUC_IRQ_QUEUE 0
#endif

/* GBUC_IRQ_EARLY_ENABLE (plan.md §12 OD-16) lives in src/ctx.h, next to the
 * ctx->irq_arm_defer field it drives: the arming side is gbuc_sreg_set() in
 * src/ctx.c, which includes ctx.h only. */

/* Instruction ids. Public: gbuc_cpu_table_get() returns them, the tests and
 * the T13 decode probe compare against them, and the generator
 * (tools/enc/table_scan.py) emits these names into the family table. */enum gbuc_op {
	GBUC_OP_ILLEGAL = 0,
	GBUC_OP_ADC, GBUC_OP_ADD, GBUC_OP_ADIW, GBUC_OP_AND, GBUC_OP_ANDI,
	GBUC_OP_ASR, GBUC_OP_BCLR, GBUC_OP_BLD, GBUC_OP_BRBC, GBUC_OP_BRBS,
	GBUC_OP_BSET, GBUC_OP_BST, GBUC_OP_CALL, GBUC_OP_CBI, GBUC_OP_COM,
	GBUC_OP_CP, GBUC_OP_CPC, GBUC_OP_CPI, GBUC_OP_CPSE, GBUC_OP_DEC,
	GBUC_OP_EOR, GBUC_OP_ICALL, GBUC_OP_IJMP, GBUC_OP_IN, GBUC_OP_INC,
	GBUC_OP_JMP, GBUC_OP_LDI, GBUC_OP_LDS, GBUC_OP_LDR,
	GBUC_OP_LPM, GBUC_OP_LSR, GBUC_OP_MOV, GBUC_OP_MOVW, GBUC_OP_MUL,
	GBUC_OP_MULS, GBUC_OP_MULSU, GBUC_OP_NEG, GBUC_OP_NOP, GBUC_OP_OR,
	GBUC_OP_ORI, GBUC_OP_OUT, GBUC_OP_POP, GBUC_OP_PUSH, GBUC_OP_RCALL,
	GBUC_OP_RET, GBUC_OP_RETI, GBUC_OP_RJMP, GBUC_OP_ROR, GBUC_OP_SBC,
	GBUC_OP_SBCI, GBUC_OP_SBI, GBUC_OP_SBIC, GBUC_OP_SBIW, GBUC_OP_SBIS,
	GBUC_OP_SBRC, GBUC_OP_SBRK, GBUC_OP_SBRS, GBUC_OP_SLEEP, GBUC_OP_SPM,
	GBUC_OP_STR, GBUC_OP_STS, GBUC_OP_SUB, GBUC_OP_SUBI, GBUC_OP_SWAP,
	GBUC_OP_WDR,
	/* GBUC_OP_XCH is only reachable with GBUC_LEGALITY_GOLDEN=1 (plan2-port §3
	 * P0.5): the ATmega328P has no XCH, upstream has a body for it. */
	GBUC_OP_XCH,
	GBUC_OP_MAX   /* id space fits uint8_t (64 of 255 used) */
};

/* Build the decode tables. Idempotent: the tables are core-wide (the handlers
 * depend on no per-game state), so a reload/reset does not need to rebuild them.
 * Must be called before the first gbuc_cpu_step(). */
void gbuc_cpu_init(void);

/* Execute exactly one instruction. Returns the cycles it consumed (0 when an
 * interrupt was taken this call, exactly like Simbuino's Step(), which returns
 * after servicing an interrupt). */
int gbuc_cpu_step(struct gbuc_ctx *ctx);

/* Run the CPU until the machine clock has advanced the requested number of
 * cycles. Returns the CYCLES actually charged (machine-clock delta), which can
 * be less than requested when the machine halted, and can overshoot the request
 * by the tail of the last instruction — src/board.c reads ctx->cycles for the
 * authoritative per-frame count. This is the entry point the frame slice
 * (plan.md §5, §6.7) uses. */
uint64_t gbuc_cpu_run(struct gbuc_ctx *ctx, uint64_t cycles);

/* Interrupt service (plan.md §6.2): the core sets the single pending flag and
 * the modelled flag bits; gbuc_cpu_step() takes the vector. Exported for tests
 * and for the models that raise an interrupt (plan.md §6.5's OCR2B path). */
int gbuc_cpu_check_interrupts(struct gbuc_ctx *ctx);

/* ---- plan.md §12 OD-9 (b) / plan2-port §2 D30: the step batch ----------------
 *
 * The licence source has no batch: AtmelProcessor.cs:125-153 Step() does the timer
 * check, the interrupt check and ONE instruction. Simbuino4Web's RunTo
 * (Index_files/AtmelProcessor.js:179-193) amortizes the pair over 64 instructions
 * (AtmelContext.InterruptPending && CheckInterrupts() per batch, UpdateTimers() when
 * Clock >= NextTimerEvent, then `for (i=0;i<64;i++) InstrTable[PC]()`), and that is the
 * 2.6x the owner's ruling of 2026-11-28 asks us to recover. We take the batch, not the
 * JS engine's frame behaviour: gbuc_cpu_run() caps every batch by the frame slice's
 * cycle budget (golden overshoots 21/78/100 cycles per frame, measured 2026-11-28; we
 * keep plan.md §5's budget exact), and a batch ends EARLY on a taken vector, on a halt,
 * on a SLEEP entry and on any I/O write with a synchronous side effect today
 * (ctx->io_sync, src/ctx.h): the SPI transfer that carries a panel byte, the EEPROM
 * strobe, the USART/ADC event, the pin publish, the timer re-arm, the SREG write that
 * moves I. At n an interrupt is taken 0..n-1 instructions late and a timer flag lands
 * up to ~(n-1)*1.4 cycles late (n = 64 → <= ~90 cycles = 0.034 % of a frame), while the
 * check calls drop from one per instruction to one per batch.
 *
 * GBUC_STEP_BATCH (src/ctx.h) is the machine's default (16 since plan.md §12 **OD-18**, the
 * owner's ruling of 2026-11-28 after the curve of OD-9 (b) was measured); it is NOT a menu
 * option any more, so gbuc_cpu_set_step_batch() is called by src/options.c's code default via
 * src/libretro.c and by the probes. Batch census (GBUC_EXEC_CENSUS = 1, probes + tests only):
 * batches, the instruction count they covered, and WHY each ended. */
void gbuc_cpu_set_step_batch(struct gbuc_ctx *ctx, int n);   /* clamped to 1..256 */
int gbuc_cpu_step_batch(const struct gbuc_ctx *ctx);

/* Census row ids (plan.md §12 OD-9 (b)); row 4 is the batch's own instruction/cycle cap. */
#define GBUC_BATCH_END_VECTOR  0u   /* the pair took a vector: the slice ends, as today */
#define GBUC_BATCH_END_HALT    1u   /* illegal opcode / erase-flash tail / handler land */
#define GBUC_BATCH_END_SLEEP   2u   /* a SLEEP entry */
#define GBUC_BATCH_END_SYNC    3u   /* a synchronous model write (SPI/EEPROM/SREG/…) */
#define GBUC_BATCH_END_BUDGET  4u   /* the batch's instruction/cycle cap was used up */
#define GBUC_BATCH_END_STALL   5u   /* plan.md §12 OD-26: a flash operation's internal write time is being
                                     * paid (CPU on standby, timers served, no interrupt service) */
#define GBUC_BATCH_END_ROWS    6u

/* The cap's divisor: the largest charge the opcode table gives one instruction (4 cycles,
 * RET/RETI). tests/cpu_test stage 11 pins that the table never exceeds it, because the
 * frame-budget proof in gbuc_cpu_run() rests on that number. */
#define GBUC_BATCH_MAX_CYCLES  4u

int gbuc_cpu_batch_census_on(void);
uint64_t gbuc_cpu_batches(void);                 /* batches run */
uint64_t gbuc_cpu_batch_instructions(void);      /* instructions inside batches */
uint64_t gbuc_cpu_batch_end(unsigned reason);    /* GBUC_BATCH_END_* */
uint64_t gbuc_cpu_irq_checks(void);              /* timer+interrupt pairs (both paths) */
void gbuc_cpu_batch_census_reset(void);

/* plan2-port §3 P0.7: upstream's UpdateInterruptFlags() (AtmelContext.cs:
 * 118-141) — recompute ctx->interrupt_pending + the two upstream pending bits
 * (ctx->irq_pending_udre / ctx->irq_pending_spi) from the register state. Every
 * model that raises an interrupt flag calls it, exactly as SPI.cs / USART.cs do,
 * and gbuc_cpu_step() calls it after a serviced vector. Harmless at any
 * GBUC_IRQ_QUEUE: at 0 the queue is informational (the dispatcher reads the
 * registers), at 1 it is the gate. */
void gbuc_irq_rearm(struct gbuc_ctx *ctx);

/* Interrupt census (GBUC_EXEC_CENSUS = 1 only; zero cost in the shipped build).
 * Rows are indexes into src/cpu.c's gbuc_irq_table, in table order. */
int gbuc_cpu_irq_rows(void);
const char *gbuc_cpu_irq_row_name(unsigned row);
uint64_t gbuc_cpu_irq_fire_census(unsigned row);   /* vectors taken on that row */
uint64_t gbuc_cpu_irq_gated(void);      /* ready sources the queue gate skips */
uint64_t gbuc_cpu_irq_rearm_calls(void);
void gbuc_cpu_irq_census_reset(void);

/* Decode-table access for the verification harness only (T7/T13: the host-only
 * decode_probe #includes src/cpu.c and prints id/mnemonic/size/cycles per
 * word). Not used by the interpreter's hot path. Requires gbuc_cpu_init(). */
int gbuc_cpu_table_get(uint16_t w, uint8_t *id, uint8_t *size, uint8_t *cycles);
const char *gbuc_cpu_table_mnemonic(uint16_t w);

/* ---- plan2-port §3 P0.5: opcode legality (handoff §4) -----------------------
 *
 * GBUC_LEGALITY_GOLDEN (build knob, default 0 = ATmega328P-true, the shipped
 * model): re-maps the legality of the rows upstream's own handlers cover, so a
 * golden-parity A/B run is one build flag:
 *   = 0  handoff §4 set: the non-328P forms (FMUL/FMULS/FMULSU, LAC/LAS/LAT/XCH,
 *        DES, EIJMP/EICALL, ELPM*, BREAK, SPM Z+, q>=64 LD/ST) are ILLEGAL,
 *        SLEEP/SPM/LDS/STS execute (plan.md §6.2).
 *   = 1  upstream set: the 14 live `throw new NotImplementedException()` handlers
 *        (AtmelProcessor.cs 405/594/600/606/612/618/624/644/650/715/721/727/1271/
 *        1277 — comment-stripped census, progress.txt 2026-11-24) become the
 *        golden crash path = our halt, tagged golden-throw; XCH executes
 *        upstream's body (AtmelProcessor.cs:1460-1468); LDS/STS/SPM Z+ stay as
 *        they decode, because upstream implements LDS/STS (the throws at 841/1382
 *        are commented-out LDS16/STS16 stubs, not live code).
 * The legality axis is a *decode* axis, so gbuc_cpu_init() applies it once. */
int gbuc_cpu_legality_golden(void);

/* Family-level legality census, counted only when the build defines
 * GBUC_EXEC_CENSUS = 1 (tests/cpu_test + the dev probes): every stepped word
 * adds one to its family's execution counter, every illegal-path hit adds one
 * to the family's illegal counter. Zero cost in the shipped build. The family
 * index space is gbuc_cpu_family_rows(); GBUC_NO_FAMILY (0xFF) is the binutils
 * ".word" set, i.e. words no family row explains. */
int gbuc_cpu_family_rows(void);
int gbuc_cpu_family_of(uint16_t w);           /* row index of a word, 0xFF: .word */
int gbuc_cpu_family_info(unsigned f, uint16_t *mask, uint16_t *pattern,
                         const char **mnemonic, uint8_t *declared_id);
uint64_t gbuc_cpu_exec_census(unsigned f);
uint64_t gbuc_cpu_illegal_census(unsigned f);
void gbuc_cpu_census_reset(void);

#endif /* GBUC_CPU_H */
