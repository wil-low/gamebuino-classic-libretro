/* GBUC — I/O window bus: the device attach points (plan.md §6.2, handoff §7.1)
 *
 * MIT — Gamebuino Classic (GBUC) libretro core contributors, 2026.
 * See LICENSE (MIT), NOTICE and THIRD-PARTY.md.
 *
 * Derived work (plan.md §4, OD-1 Option A) of Myndale/Simbuino's
 * Simbuino.Emulator/AtmelIO.cs + AtmelRegisters.cs (MIT, Copyright (c) 2014-2015
 * Mark Feldman) — see THIRD-PARTY.md "C# source -> C module".
 *
 * Simbuino models a device by attaching an event handler to one register's read
 * and/or write (AtmelRegisters.GetObservableRegister + ObservableRegister's
 * ReadOccurred/WriteOccurred events, MemoryMappedRegister's mapped read/write).
 * This is the same thing in C, with two port decisions recorded in handoff §7.1:
 *   - one hook slot per address in the 0x00..0xFF data window, and the hook
 *     signature carries a `user` pointer, because the video, audio, SPI, EEPROM
 *     and pin models of plan.md §6.3-§6.9 are instances attached to addresses,
 *     not singletons (AtmelIO's devices are objects; a bare function pointer
 *     cannot name which one);
 *   - the hook tables live inside struct gbuc_ctx (ctx.h), not in static globals
 *     in bus.c: the I/O bus is per-machine state, it belongs in the plan.md §6.11
 *     save-state payload, and global tables would break multi-instance tests.
 *
 * Addresses are DATA-space addresses 0x00..0xFF (handoff §6 alias rule): a model
 * attaches at the data address of its register (TCCR0A is data 0x44, reached both
 * by `in r24,0x24`/`out 0x24,r24` — cpu.c adds the 0x20 — and by `lds/sts 0x0044`).
 */
#ifndef GBUC_BUS_H
#define GBUC_BUS_H

#include <stdint.h>

/* Forward declaration: ctx.h includes this header for the two typedefs below, so
 * bus.h must not include ctx.h (include cycle). */
struct gbuc_ctx;

/* Write event: the value is already stored in ctx->io[addr] when the hook runs
 * (Simbuino's WriteRegister stores, then raises the event, §6.1). A model that
 * vetoes a guest write does it by writing the value it wants through
 * gbuc_io_write() from inside the hook; that re-stores and re-raises this hook
 * with new == the model's value, so a veto must be self-accepting (idempotent)
 * to keep the fan-out at depth 1. See ctx.c's gbuc_io_write comment. */
typedef void (*gbuc_io_write_fn)(void *user, struct gbuc_ctx *ctx, unsigned addr,
	uint8_t oldv, uint8_t newv);

/* Read event: the hook returns the value the CPU sees (ObservableRegister's
 * ReadOccurred takes a ValueReceivedHandler whose result is returned to the
 * reader). The stored byte is NOT replaced by it. `cur` is the stored value.
 * Used by the M2 device models; M1-b only wires the timer invalidator hooks. */
typedef uint8_t (*gbuc_io_read_fn)(void *user, struct gbuc_ctx *ctx, unsigned addr,
	uint8_t cur);

/* Zero the hook + user slots of one machine. Called by gbuc_ctx_init; models
 * attach after it. */
void gbuc_bus_init(struct gbuc_ctx *ctx);

/* Attach (or clear, with fn == NULL) one device hook for one data address.
 * Attaching outside 0x00..0xFF is ignored — as in Simbuino only the I/O window
 * has observable registers. */
void gbuc_bus_attach_write(struct gbuc_ctx *ctx, unsigned addr,
	gbuc_io_write_fn fn, void *user);
void gbuc_bus_attach_read(struct gbuc_ctx *ctx, unsigned addr,
	gbuc_io_read_fn fn, void *user);

/* Resolvers used by ctx.c's gbuc_io_read/gbuc_io_write. They hand back the hook
 * and its user pointer, or NULL. */
gbuc_io_write_fn gbuc_bus_resolve_write(struct gbuc_ctx *ctx, unsigned addr,
	void **user_out);
gbuc_io_read_fn gbuc_bus_resolve_read(struct gbuc_ctx *ctx, unsigned addr,
	void **user_out);

#endif /* GBUC_BUS_H */
