/* GBUC — I/O window bus: the device attach points (plan.md §6.2, handoff §7.1)
 *
 * MIT — Gamebuino Classic (GBUC) libretro core, Copyright (c) 2026 Andrii Ivushkin.
 * See LICENSE (MIT), NOTICE and THIRD-PARTY.md.
 *
 * Derived work (plan.md §4, OD-1 Option A) of Myndale/Simbuino's
 * Simbuino.Emulator/AtmelIO.cs + AtmelRegisters.cs + MemoryMappedRegister.cs
 * (MIT, Copyright (c) 2014-2015 Mark Feldman) — see THIRD-PARTY.md
 * "C# source -> C module".
 *
 * Simbuino models a device by subscribing to one register's read and/or write
 * event: ObservableRegister keeps two *event lists* (MemoryMappedRegister.cs:71-72
 * `OnRegisterChanged` / `OnRegisterRead`), so one address has N listeners and
 * every device subscribes to the registers it cares about (SPI.cs:32 subscribes
 * to port B's write register, ADC.cs:24 to ADCSRA, EEPROM.cs:15-19 to EECR/EEDR,
 * LcdDevice.cs:110-113 to the reset port, AtmelContext.cs:84-89 wires its own
 * timer invalidator). This is the same thing in C, with the port decisions
 * recorded in handoff §7.1 and plan2-port §3 P1:
 *   - a bounded CHAIN per address and direction (GBUC_BUS_HOOKS slots), fired in
 *     attach order; the slot carries a `user` pointer, because the video, audio,
 *     SPI, EEPROM and pin models of plan.md §6.3-§6.9 are instances attached to
 *     addresses, not singletons (AtmelIO's devices are objects; a bare function
 *     pointer cannot name which one);
 *   - the chain tables live inside struct gbuc_ctx (ctx.h), not in static globals
 *     in bus.c: the I/O bus is per-machine state, it belongs in the plan.md §6.11
 *     save-state payload, and global tables would break multi-instance tests.
 *
 * Addresses are DATA-space addresses 0x00..0xFF (handoff §6 alias rule): a model
 * attaches at the data address of its register (TCCR0A is data 0x44, reached both
 * by `in r24,0x24`/`out 0x24,r24` — cpu.c adds the 0x20 — and by `lds/sts 0x0044`).
 */
#ifndef GBUC_BUS_H
#define GBUC_BUS_H

#include <stddef.h>   /* size_t, for gbuc_bus_summary() */
#include <stdint.h>   /* uint8_t, the register bytes the hooks carry */

/* Forward declaration: ctx.h includes this header for the typedefs and the slot
 * structs below, so bus.h must not include ctx.h (include cycle). */
struct gbuc_ctx;

/* Write event: the value is already stored in ctx->io[addr] when the hook runs
 * (Simbuino's WriteRegister stores, then raises the event, §6.1 — and it raises
 * it on EVERY listener with the same old/new pair, MemoryMappedRegister.cs:95-96).
 * A model that vetoes a guest write does it by writing the value it wants through
 * gbuc_io_write() from inside the hook; that re-stores and re-raises the WHOLE
 * chain with new == the model's value, so a veto must be self-accepting
 * (idempotent) to keep the fan-out at depth 1. See ctx.c's gbuc_io_write comment. */
typedef void (*gbuc_io_write_fn)(void *user, struct gbuc_ctx *ctx, unsigned addr,
	uint8_t oldv, uint8_t newv);

/* Read event: the hook returns the value the CPU sees. Upstream's read event is
 * `RegisterReadHandler(ref int val)` (MemoryMappedRegister.cs:72, :85-87): every
 * listener is called with the value accumulated so far and may overwrite it, and
 * the value after the LAST listener is what the reader gets. The stored byte is
 * NOT replaced by it. ctx.c's gbuc_io_read() is that pipeline.
 * Used by the M2 device models; M1-b only wires the timer invalidator hooks. */
typedef uint8_t (*gbuc_io_read_fn)(void *user, struct gbuc_ctx *ctx, unsigned addr,
	uint8_t cur);

/* One subscriber slot: the hook and the instance it belongs to. */
struct gbuc_io_hook_w { gbuc_io_write_fn fn; void *user; };
struct gbuc_io_hook_r { gbuc_io_read_fn fn; void *user; };

/* Chain width per address per direction. Upstream's event lists are unbounded;
 * this bound is deliberate. The widest chain the Gamebuino's models need is 2
 * (the register model + the ioport mirror, or the model + diag's counter:
 * ADCSRA is exactly that pair, plan2-port §3 P1), so 4 is headroom. A 5th
 * subscriber is refused, counted in ctx->bus_attach_refused and logged once —
 * silently dropping a device is the bug this bound must never hide. */
#define GBUC_BUS_HOOKS 4

/* Zero the chain lengths of one machine. Called by gbuc_ctx_init; models
 * attach after it. */
void gbuc_bus_init(struct gbuc_ctx *ctx);

/* Append (or clear, with fn == NULL) one device hook at one data address:
 * appended at the END of the chain, so the firing order is the attach order,
 * which is upstream's subscription order (C# `+=`). Attaching outside 0x00..0xFF
 * is ignored — as in Simbuino only the I/O window has observable registers.
 * Attaching a (fn, user) pair that is already in the chain is a NO-OP: a model
 * that re-subscribes on a reset (board.c re-runs gbuc_timer_init) keeps the slot
 * it already has and fires exactly once. Only a FULL chain refuses an attach, and
 * that is counted in ctx->bus_attach_refused and logged — a dropped subscriber
 * must never be silent. */
void gbuc_bus_attach_write(struct gbuc_ctx *ctx, unsigned addr,
	gbuc_io_write_fn fn, void *user);
void gbuc_bus_attach_read(struct gbuc_ctx *ctx, unsigned addr,
	gbuc_io_read_fn fn, void *user);

/* Remove every chain entry at this address that carries this `user` pointer
 * (plan2-port §3 P1's "detach by user pointer"). Returns how many were removed;
 * the survivors keep their relative order. Used by the probes (AGENTS: a probe
 * detaches its hooks before the measured section) and by the unit tests. */
int gbuc_bus_detach_write(struct gbuc_ctx *ctx, unsigned addr, void *user);
int gbuc_bus_detach_read(struct gbuc_ctx *ctx, unsigned addr, void *user);

/* Census line for the log: chain widths, the number of addresses with more than
 * one listener, and the refusals. `buf`/`len` as in gbuc_diag_summary(). */
void gbuc_bus_summary(const struct gbuc_ctx *ctx, char *buf, size_t len);

#endif /* GBUC_BUS_H */
