/* GBUC — ATmega328P CPU: opcode table, step loop, interrupts (plan.md §6.2)
 *
 * MIT — Gamebuino Classic (GBUC) libretro core contributors, 2026.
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

/* Build the decode tables. Idempotent: the tables are core-wide (the handlers
 * depend on no per-game state), so a reload/reset does not need to rebuild them.
 * Must be called before the first gbuc_cpu_step(). */
void gbuc_cpu_init(void);

/* Execute exactly one instruction. Returns the cycles it consumed (0 when an
 * interrupt was taken this call, exactly like Simbuino's Step(), which returns
 * after servicing an interrupt). */
int gbuc_cpu_step(struct gbuc_ctx *ctx);

/* Run the CPU until the machine clock has advanced the requested number of
 * cycles. Returns the number of instructions executed. This is the entry point
 * the frame slice (plan.md §6.7) uses. */
uint64_t gbuc_cpu_run(struct gbuc_ctx *ctx, uint64_t cycles);

/* Interrupt service (plan.md §6.2): the core sets the single pending flag and
 * the modelled flag bits; gbuc_cpu_step() takes the vector. Exported for tests
 * and for the models that raise an interrupt (plan.md §6.5's OCR2B path). */
int gbuc_cpu_check_interrupts(struct gbuc_ctx *ctx);

#endif /* GBUC_CPU_H */
