/* GBUC — I/O window bus implementation (plan.md §6.2, handoff §7.1, plan2-port P0.2)
 *
 * MIT — Gamebuino Classic (GBUC) libretro core, Copyright (c) 2026 Andrii Ivushkin.
 * See LICENSE (MIT), NOTICE and THIRD-PARTY.md.
 *
 * Simbuino's ObservableRegister keeps two event LISTS per register
 * (MemoryMappedRegister.cs:71-72) and every device subscribes to what it needs
 * (SPI.cs:32, ADC.cs:24, EEPROM.cs:15-19, LcdDevice.cs:110-113,
 * AtmelContext.cs:84-89 — and AtmelRegisters.cs:33, the PORT->PIN mirror, which
 * is a subscriber of the port's own write register). This file is that list in
 * C, bounded to GBUC_BUS_HOOKS slots per address and direction, with the chain
 * tables inside struct gbuc_ctx (handoff §7.1: per-machine state, not
 * process-global state).
 *
 * Firing itself lives in ctx.c's gbuc_io_read()/gbuc_io_write(): walking the
 * chain there costs one indirection on the hot path and no extra call, and keeps
 * the store-then-raise order and the SPL/SPH/SREG mirror rules in one place.
 */
#include "bus.h"

#include "ctx.h"
#include "log.h"

#include <stddef.h>   /* NULL */
#include <stdio.h>

void gbuc_bus_init(struct gbuc_ctx *ctx)
{
	unsigned i;

	for (i = 0u; i < 256u; i++) {
		ctx->io_hook_w_n[i] = 0u;
		ctx->io_hook_r_n[i] = 0u;
	}
	ctx->bus_w_max = 0u;
	ctx->bus_r_max = 0u;
	ctx->bus_attach_refused = 0u;
	ctx->bus_refused_addr = 0xFFFFu;   /* 0xFFFF = no refusal yet */
}

/* Append one slot. A (fn, user) pair already in the chain is a NO-OP, not a
 * refusal: re-subscribing a model that is already subscribed is what a reset does
 * (board.c re-runs gbuc_timer_init on reset, measured 2026-11-24: 8 timer
 * addresses re-attached per reset, first CLKPR 0x61), and the old single-slot bus
 * made that an overwrite, i.e. idempotent. Only a chain that is FULL is a
 * refusal, and that is counted and logged: silently dropping a device is the bug
 * the GBUC_BUS_HOOKS bound must never hide. */
static int chain_add_w(struct gbuc_ctx *ctx, unsigned addr,
	gbuc_io_write_fn fn, void *user)
{
	uint8_t n = ctx->io_hook_w_n[addr];
	unsigned i;

	for (i = 0u; i < n; i++) {
		if (ctx->io_hook_w[addr][i].fn == fn && ctx->io_hook_w[addr][i].user == user) {
			return 1;   /* already subscribed: the chain stays as it is */
		}
	}
	if (n >= GBUC_BUS_HOOKS) {
		ctx->bus_attach_refused++;
		if (ctx->bus_refused_addr == 0xFFFFu) {
			ctx->bus_refused_addr = (uint16_t)addr;
		}
		LOGW("bus: address 0x%02X already has %u write hooks, this one was refused "
			"(GBUC_BUS_HOOKS in src/bus.h)", addr, (unsigned)n);
		return 0;
	}
	ctx->io_hook_w[addr][n].fn = fn;
	ctx->io_hook_w[addr][n].user = user;
	n++;
	ctx->io_hook_w_n[addr] = n;
	if (n > ctx->bus_w_max) {
		ctx->bus_w_max = n;
	}
	return 1;
}

static int chain_add_r(struct gbuc_ctx *ctx, unsigned addr,
	gbuc_io_read_fn fn, void *user)
{
	uint8_t n = ctx->io_hook_r_n[addr];
	unsigned i;

	for (i = 0u; i < n; i++) {
		if (ctx->io_hook_r[addr][i].fn == fn && ctx->io_hook_r[addr][i].user == user) {
			return 1;   /* already subscribed, see chain_add_w */
		}
	}
	if (n >= GBUC_BUS_HOOKS) {
		ctx->bus_attach_refused++;
		if (ctx->bus_refused_addr == 0xFFFFu) {
			ctx->bus_refused_addr = (uint16_t)addr;
		}
		LOGW("bus: address 0x%02X already has %u read hooks, this one was refused "
			"(GBUC_BUS_HOOKS in src/bus.h)", addr, (unsigned)n);
		return 0;
	}
	ctx->io_hook_r[addr][n].fn = fn;
	ctx->io_hook_r[addr][n].user = user;
	n++;
	ctx->io_hook_r_n[addr] = n;
	if (n > ctx->bus_r_max) {
		ctx->bus_r_max = n;
	}
	return 1;
}

void gbuc_bus_attach_write(struct gbuc_ctx *ctx, unsigned addr,
	gbuc_io_write_fn fn, void *user)
{
	if (addr > 0xFFu) {
		return;   /* outside the observable I/O window, as in Simbuino */
	}
	if (fn == NULL) {
		(void)gbuc_bus_detach_write(ctx, addr, user);   /* the documented clear */
		return;
	}
	(void)chain_add_w(ctx, addr, fn, user);
}

void gbuc_bus_attach_read(struct gbuc_ctx *ctx, unsigned addr,
	gbuc_io_read_fn fn, void *user)
{
	if (addr > 0xFFu) {
		return;
	}
	if (fn == NULL) {
		(void)gbuc_bus_detach_read(ctx, addr, user);
		return;
	}
	(void)chain_add_r(ctx, addr, fn, user);
}

/* Drop every slot at this address owned by `user`, compacting the chain so the
 * survivors keep their relative order (upstream unsubscribes one handler at a
 * time with `-=`; a device detaches all of its handlers at one address). */
int gbuc_bus_detach_write(struct gbuc_ctx *ctx, unsigned addr, void *user)
{
	uint8_t n = ctx->io_hook_w_n[addr];
	uint8_t keep = 0u;
	unsigned i;
	int removed = 0;

	if (addr > 0xFFu) {
		return 0;
	}
	for (i = 0u; i < n; i++) {
		if (ctx->io_hook_w[addr][i].user == user) {
			removed++;
			continue;
		}
		ctx->io_hook_w[addr][keep] = ctx->io_hook_w[addr][i];
		keep++;
	}
	for (i = keep; i < n; i++) {
		ctx->io_hook_w[addr][i].fn = NULL;
		ctx->io_hook_w[addr][i].user = NULL;
	}
	ctx->io_hook_w_n[addr] = keep;
	return removed;
}

int gbuc_bus_detach_read(struct gbuc_ctx *ctx, unsigned addr, void *user)
{
	uint8_t n = ctx->io_hook_r_n[addr];
	uint8_t keep = 0u;
	unsigned i;
	int removed = 0;

	if (addr > 0xFFu) {
		return 0;
	}
	for (i = 0u; i < n; i++) {
		if (ctx->io_hook_r[addr][i].user == user) {
			removed++;
			continue;
		}
		ctx->io_hook_r[addr][keep] = ctx->io_hook_r[addr][i];
		keep++;
	}
	for (i = keep; i < n; i++) {
		ctx->io_hook_r[addr][i].fn = NULL;
		ctx->io_hook_r[addr][i].user = NULL;
	}
	ctx->io_hook_r_n[addr] = keep;
	return removed;
}

/* One-line census, appended to the diag line by libretro.c and the probes:
 * the widest chains, how many addresses have fan-out, and the refusals. */
void gbuc_bus_summary(const struct gbuc_ctx *ctx, char *buf, size_t len)
{
	unsigned multi_w = 0u, multi_r = 0u;
	unsigned i;

	if (buf == NULL || len == 0u) {
		return;
	}
	for (i = 0u; i < 256u; i++) {
		if (ctx->io_hook_w_n[i] > 1u) {
			multi_w++;
		}
		if (ctx->io_hook_r_n[i] > 1u) {
			multi_r++;
		}
	}
	if (ctx->bus_refused_addr == 0xFFFFu) {
		snprintf(buf, len,
			"bus wmax=%u rmax=%u multi=%u/%u refused=%u active=%d",
			(unsigned)ctx->bus_w_max, (unsigned)ctx->bus_r_max,
			multi_w, multi_r, (unsigned)ctx->bus_attach_refused,
			ctx->active ? 1 : 0);
		return;
	}
	snprintf(buf, len,
		"bus wmax=%u rmax=%u multi=%u/%u refused=%u first=0x%02X active=%d",
		(unsigned)ctx->bus_w_max, (unsigned)ctx->bus_r_max,
		multi_w, multi_r, (unsigned)ctx->bus_attach_refused,
		(unsigned)ctx->bus_refused_addr, ctx->active ? 1 : 0);
}
