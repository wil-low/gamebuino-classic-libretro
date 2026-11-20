/* GBUC — I/O window bus implementation (plan.md §6.2, handoff §7.1)
 *
 * MIT — Gamebuino Classic (GBUC) libretro core contributors, 2026.
 * See LICENSE (MIT), NOTICE and THIRD-PARTY.md.
 *
 * Derived work (plan.md §4, OD-1 Option A) of Myndale/Simbuino's
 * Simbuino.Emulator/AtmelIO.cs + AtmelRegisters.cs (MIT, Copyright (c) 2014-2015
 * Mark Feldman) — see THIRD-PARTY.md "C# source -> C module".
 *
 * Simbuino's AtmelIO keeps one read event and one write event per register
 * address; this table reproduces exactly that, one slot per data address in the
 * 0x00..0xFF window, with the hook tables inside struct gbuc_ctx (handoff §7.1:
 * per-machine state, not process-global state).
 */
#include "bus.h"

#include "ctx.h"

#include <stddef.h>   /* NULL */

void gbuc_bus_init(struct gbuc_ctx *ctx)
{
	unsigned i;

	for (i = 0u; i < 256u; i++) {
		ctx->io_hook_w[i] = NULL;
		ctx->io_hook_w_user[i] = NULL;
		ctx->io_hook_r[i] = NULL;
		ctx->io_hook_r_user[i] = NULL;
	}
}

void gbuc_bus_attach_write(struct gbuc_ctx *ctx, unsigned addr,
	gbuc_io_write_fn fn, void *user)
{
	if (addr > 0xFFu) {
		return;   /* outside the observable I/O window, as in Simbuino */
	}
	ctx->io_hook_w[addr] = fn;
	ctx->io_hook_w_user[addr] = user;
}

void gbuc_bus_attach_read(struct gbuc_ctx *ctx, unsigned addr,
	gbuc_io_read_fn fn, void *user)
{
	if (addr > 0xFFu) {
		return;
	}
	ctx->io_hook_r[addr] = fn;
	ctx->io_hook_r_user[addr] = user;
}

gbuc_io_write_fn gbuc_bus_resolve_write(struct gbuc_ctx *ctx, unsigned addr,
	void **user_out)
{
	if (addr > 0xFFu) {
		if (user_out != NULL) {
			*user_out = NULL;
		}
		return NULL;
	}
	if (user_out != NULL) {
		*user_out = ctx->io_hook_w_user[addr];
	}
	return ctx->io_hook_w[addr];
}

gbuc_io_read_fn gbuc_bus_resolve_read(struct gbuc_ctx *ctx, unsigned addr,
	void **user_out)
{
	if (addr > 0xFFu) {
		if (user_out != NULL) {
			*user_out = NULL;
		}
		return NULL;
	}
	if (user_out != NULL) {
		*user_out = ctx->io_hook_r_user[addr];
	}
	return ctx->io_hook_r[addr];
}
