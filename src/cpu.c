/* GBUC — ATmega328P CPU implementation (plan.md §6.2, handoff §8)
 *
 * MIT — Gamebuino Classic (GBUC) libretro core contributors, 2026.
 * See LICENSE (MIT), NOTICE and THIRD-PARTY.md.
 *
 * Derived work (plan.md §4, OD-1 Option A) of Myndale/Simbuino's
 * Simbuino.Emulator/AtmelProcessor.cs + FlagsRegister.cs + AtmelInterrupt.cs
 * (MIT, Copyright (c) 2014-2015 Mark Feldman) — see THIRD-PARTY.md
 * "C# source -> C module".
 */

/* STUB (M1-b phase A): replaced by the real decoder in T8-T11.
 * Never executes ROM. Not shippable — do not commit past checkpoint C1. */
#include "cpu.h"

#include "ctx.h"
#include "log.h"

#include <stddef.h>

void gbuc_cpu_init(void)
{
	/* Stub: builds nothing yet. Idempotent (nothing to build). */
}

int gbuc_cpu_step(struct gbuc_ctx *ctx)
{
	if (ctx == NULL) {
		return 0;
	}
	ctx->halted = 1;   /* clean stop, no crash, no ROM execution */
	return 0;
}

uint64_t gbuc_cpu_run(struct gbuc_ctx *ctx, uint64_t cycles)
{
	static int logged;

	if (!logged) {
		logged = 1;
		LOGI("GBUC: cpu stub — the decoder lands in M1-b phase B (T8-T11)");
	}
	if (ctx == NULL) {
		return 0u;
	}
	/* Loop-free: 0 steps, and the caller's slice budget is reported back. */
	return cycles;
}

int gbuc_cpu_check_interrupts(struct gbuc_ctx *ctx)
{
	(void)ctx;
	return 0;
}
