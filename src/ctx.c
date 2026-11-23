/* GBUC — ATmega328P machine state implementation
 * (plan.md §6.2, §2, §6.1; handoff §7.3 re-check against the amended ctx.h)
 *
 * MIT — Gamebuino Classic (GBUC) libretro core contributors, 2026.
 * See LICENSE (MIT), NOTICE and THIRD-PARTY.md.
 *
 * Derived work (plan.md §4, OD-1 Option A) of Myndale/Simbuino's
 * Simbuino.Emulator/AtmelContext.cs + AtmelRegisters.cs (MIT, Copyright (c)
 * 2014-2015 Mark Feldman) — see THIRD-PARTY.md "C# source -> C module".
 *
 * Ported C# semantics as-is (plan.md §6.1, handoff §2/§7.3):
 *   - the flat RAM array (AtmelContext.R = mapped R0..R31, then the 224 I/O
 *     registers, then 2 KB SRAM). ctx.c keeps that *partitioning* - gbuc_mem_read/
 *     write send data 0x00..0x1F to regfile[], 0x20..0xFF to io[] (through the bus
 *     hooks) and 0x100+ to sram[] - but in two arrays, not one: upstream's R[] puts
 *     the register file at indices 0..31 and the I/O window at 32..255, so r28
 *     (index 28) and PORTC (I/O 0x08, index 40) are different slots, and a union of
 *     regfile over io[0..31] would collide them. Measured symptom in src/ctx.h;
 *     gate in tests/cpu_test.c.
 *   - write-through before the device event fires (AtmelRegisters.WriteRegister
 *     stores, then raises OnRegisterChanged) and a read event's value replacing
 *     the value the reader sees (ObservableRegister's RegisterReadHandler(ref));
 *   - Reset() zeroes the register array, PC, Clock, the timer accumulators and the
 *     timer flags, and leaves EEPROM alone (upstream clears EEPROM once, in the
 *     AtmelContext constructor's ClearEEPROM(), never in Reset);
 *   - register hooks are wired once (AtmelContext's static constructor) and
 *     survive Reset() — upstream Register.Reset() only zeroes the value, so
 *     gbuc_ctx_reset() must not clear ctx's hook tables (§7.3);
 *   - reset and flash load leave PC = 0 and SP = RAMEND = 0x8FF, and
 *     Initialize()/HexDecoder packing writes flash 16 bits per word with the low
 *     byte at the even address, padding the tail with 0xFFFF.
 */
#include "ctx.h"
#include "bus.h"

#include <string.h>

void gbuc_sreg_set(struct gbuc_ctx *ctx, uint8_t v)
{
	ctx->sreg = v;
	ctx->io[GBUC_SREG_ADDR] = v;
}

/* plan.md §2: S = N ^ V, recomputed on every flag change (Simbuino's
 * FlagsRegister.SetS, called from every flag setter in FlagsRegister.cs). */
/* Direct SREG bit set/clear: the upstream BSET/BCLR/BLD-style path
 * ("SREG.Value |= (1 << s)") that writes the bits verbatim, INCLUDING S for
 * BSET 4 / BCLR 4 (upstream writes the S bit directly there, bypassing the
 * S = N ^ V recomputation). Flag-formula handlers use gbuc_flags() instead,
 * which recomputes S on every write. */
void gbuc_sreg_flags(struct gbuc_ctx *ctx, uint8_t mask, int on)
{
	uint8_t v = ctx->sreg;

	if (on) {
		v |= mask;
	} else {
		v &= (uint8_t)~mask;
	}
	gbuc_sreg_set(ctx, v);
}

/* plan.md §2 + handoff §11: the 328P SP is the SPL/SPH register pair (data 0x5D /
 * 0x5E); ctx->sp is the one value, the two io[] bytes are mirrors of it, and the
 * 12-bit mask is the RAMEND 0x8FF window the datasheet's SP limits describe. */
void gbuc_sp_set(struct gbuc_ctx *ctx, uint32_t value)
{
	ctx->sp = value & GBUC_SP_MASK;
	ctx->io[GBUC_SPL] = (uint8_t)(ctx->sp & 0xFFu);
	ctx->io[GBUC_SPH] = (uint8_t)((ctx->sp >> 8) & GBUC_SPH_MASK);
}

/* I/O read. The bus chain wins over the stored byte, as ObservableRegister's
 * read event does: every listener is called with the value accumulated so far
 * and may replace it (`ref int val`, MemoryMappedRegister.cs:85-87), and the
 * value the LAST listener leaves is what the reader gets; the stored byte is
 * untouched. With one listener this is exactly the old single-slot behaviour,
 * which is why the corpus gate is unchanged by plan2-port P0.2.
 * SPL/SPH/SREG are served from ctx->sp/ctx->sreg, the single values the mirrors
 * reflect (handoff §7.3), and only when no listener claims the address. */
uint8_t gbuc_io_read(struct gbuc_ctx *ctx, uint8_t addr)
{
	const struct gbuc_io_hook_r *chain = ctx->io_hook_r[addr];
	uint8_t val = ctx->io[addr];
	unsigned i;

	for (i = 0u; i < (unsigned)ctx->io_hook_r_n[addr]; i++) {
		val = chain[i].fn(chain[i].user, ctx, addr, val);
	}
	if (ctx->io_hook_r_n[addr] != 0u) {
		return val;
	}
	if (addr == GBUC_SPL) {
		return (uint8_t)(ctx->sp & 0xFFu);
	}
	if (addr == GBUC_SPH) {
		return (uint8_t)((ctx->sp >> 8) & GBUC_SPH_MASK);
	}
	if (addr == GBUC_SREG_ADDR) {
		return ctx->sreg;
	}
	return ctx->io[addr];
}

/* I/O write, the §7.1 bus shape: store first (Simbuino's WriteRegister order),
 * then raise the hook with the old and the new value.
 *
 * VETO SHAPE (handoff §7.1/T4, documented decision): a model that must reject a
 * guest write does it by calling gbuc_io_write() from inside its hook with the
 * value it wants. That re-enters this function: the stored byte becomes the
 * model's value and EVERY hook fires again with old = the guest value and
 * new = the model's value, so a veto must be self-accepting — on the second call
 * the model sees its own value, writes nothing and returns. Fan-out is depth 1
 * for a well-behaved model, and a model that keeps writing a new value is a bug
 * in the model, not in the bus. gbuc_io_read always reports the stored byte, so
 * the guest's next read sees the vetoed value.
 *
 * Every listener of the chain sees the same (old, new) pair, which is upstream's
 * multicast shape (MemoryMappedRegister.cs:95-96 passes the caller's oldVal and
 * value to each handler; a handler that sets `.Value` raises a NEW event, exactly
 * like the veto's re-entry here).
 *
 * SPL/SPH/SREG keep ctx->sp / ctx->sreg in sync (gbuc_sp_set / gbuc_sreg_set), and
 * their "old" values come from the single values, not from the stale mirror. */
void gbuc_io_write(struct gbuc_ctx *ctx, uint8_t addr, uint8_t value)
{
	const struct gbuc_io_hook_w *chain = ctx->io_hook_w[addr];
	uint8_t oldv;
	unsigned i;

	if (addr == GBUC_SPL) {
		oldv = (uint8_t)(ctx->sp & 0xFFu);
		/* Keep every SPH bit the model implements: the width is a knob (GBUC_SPH_MASK),
		 * so the "keep the high byte" mask is derived from it, not a literal 0x0F00.
		 * With GBUC_SP_16BIT a literal 0x0F00 dropped SP bits 12..15, and those bits are
		 * exactly what that variant exists to keep (plan2-port P0.3, tests/cpu_test). */
		gbuc_sp_set(ctx, (ctx->sp & (((uint32_t)GBUC_SPH_MASK) << 8)) | value);
	} else if (addr == GBUC_SPH) {
		oldv = (uint8_t)((ctx->sp >> 8) & GBUC_SPH_MASK);
		gbuc_sp_set(ctx, (ctx->sp & 0x00FFu) | ((uint32_t)(value & GBUC_SPH_MASK) << 8));
	} else if (addr == GBUC_SREG_ADDR) {
		oldv = ctx->sreg;
		gbuc_sreg_set(ctx, value);
	} else {
		oldv = ctx->io[addr];
		ctx->io[addr] = value;
	}

	for (i = 0u; i < (unsigned)ctx->io_hook_w_n[addr]; i++) {
		chain[i].fn(chain[i].user, ctx, addr, oldv, value);
	}
}

/* Data space (plan.md §2, handoff §6 alias rule): <0x20 is the register file,
 * 0x20..0xFF is I/O + extended I/O and goes through gbuc_io_read/write so every
 * IN/OUT, LDS/STS and LDD/STD touch reaches the attached models, 0x100..0x8FF is
 * the 2 KB SRAM, and ABOVE RAMEND there is no memory: the address decode
 * selects nothing, so a read returns 0x00 and a write lands nowhere
 * (GBUC_SRAM_WRAP=1 keeps the old 2 KB mirror, 0x100 + ((addr - 0x100) & 0x7FF),
 * for measuring what the wrap is worth).
 *
 * Why this matters (blocks.hex "press A -> console restarts", measured
 * progress.txt 2026-11-22): avr-libc's _epilogue_nalloc (blocks.hex word 0x22D4)
 * restores 18 registers from Y+1..Y+18, and the app carries a wild Y out of
 * _tramp_nalloc's `movw r28, r26` (measured Y = 0x9482 with a healthy SP).
 * With the wrap, those 18 reads alias the middle of the games' .data, the
 * epilogue then writes SP = Y + 18 = 0x4AC-like values from garbage, and its
 * `ret` pops 0x0000 -> PC = 0 -> setup() runs again (the device log's RST cycle).
 * The chip has nothing to read there, so its registers get 0x00. */
#ifndef GBUC_SRAM_WRAP
#define GBUC_SRAM_WRAP 0
#endif

uint8_t gbuc_mem_read(struct gbuc_ctx *ctx, uint16_t addr)
{
	if (addr < 0x20u) {
		return ctx->regfile[addr];
	}
	if (addr < GBUC_SRAM_BASE) {
		return gbuc_io_read(ctx, (uint8_t)addr);
	}
#if GBUC_SRAM_WRAP
	return ctx->sram[(addr - GBUC_SRAM_BASE) & (GBUC_SRAM_SIZE - 1u)];
#else
	if (addr > GBUC_SRAM_TOP) {
		return 0x00u;   /* above RAMEND: no device is selected */
	}
	return ctx->sram[addr - GBUC_SRAM_BASE];
#endif
}

void gbuc_mem_write(struct gbuc_ctx *ctx, uint16_t addr, uint8_t value)
{
	if (addr < 0x20u) {
		ctx->regfile[addr] = value;
		return;
	}
	if (addr < GBUC_SRAM_BASE) {
		gbuc_io_write(ctx, (uint8_t)addr, value);
		return;
	}
#if GBUC_SRAM_WRAP
	ctx->sram[(addr - GBUC_SRAM_BASE) & (GBUC_SRAM_SIZE - 1u)] = value;
	return;
#else
	if (addr > GBUC_SRAM_TOP) {
		return;   /* above RAMEND: no device is selected, the write is lost */
	}
	ctx->sram[addr - GBUC_SRAM_BASE] = value;
#endif
}

/* Full init of one machine: zero everything, clear the bus slots, reset. Calling
 * it again on a live machine is allowed and drops attached hooks on purpose (it is
 * a fresh machine, the models attach again afterwards). */
void gbuc_ctx_init(struct gbuc_ctx *ctx)
{
	memset(ctx, 0, sizeof(*ctx));
	gbuc_bus_init(ctx);
	ctx->active = GBUC_ACTIVE ? 1u : 0u;   /* plan2-port P0.2, ctx.h's knob */
	gbuc_ctx_reset(ctx);
}

/* AtmelContext.Active (ctx.h's field note): 0 answers bus reads and writes
 * without spending their side effects. Upstream's Reset() does not touch Active,
 * so this lives outside gbuc_ctx_reset(). */
void gbuc_ctx_set_active(struct gbuc_ctx *ctx, int on)
{
	ctx->active = on ? 1u : 0u;
}

/* plan.md §6.1: reset leaves PC = 0, SP = RAMEND, and the machine state clean; it
 * is also what a fresh load does after packing flash.
 *
 * What it clears (handoff §7.3, mirroring AtmelContext.Reset's field list): the
 * register file/I/O window, SRAM, pc/sreg/sp, the machine clock, the timer
 * accumulators and flags, the interrupt flags, the halt/illegal counters, the SPM
 * page buffer and lock bits, and the EEPROM array. Upstream's Reset() does not
 * touch EEPROM (ClearEEPROM is constructor-only, EEPROM.cs) — the EEPROM array is
 * refilled here on every reset, ERASED (0xFF) by default (plan2-port §3 P0.3 item 3,
 * closed with the P2 model), and the plan.md §6.6 EEPROM model loads the persisted
 * $SAVES_PATH/GBUC/<rom>.eeprom bytes *after* the reset when persistence lands
 * (plan2-port §4 P2's second unit).
 *
 * What it does NOT clear: the bus hook tables. AtmelContext wires its hooks in the
 * static constructor and Register.Reset() only zeroes the byte, so device models
 * attach once after gbuc_ctx_init/gbuc_bus_init and survive every reset.
 *
 * next_timer_event = 1 s (16,000,000 cycles) is timer.c's minimum horizon;
 * upstream's Reset() sets NextTimerEvent = 0, which produces one zero-delta
 * UpdateTimers() call on the first step and the same 1 s horizon from then on. */
void gbuc_ctx_reset(struct gbuc_ctx *ctx)
{
	ctx->pc = 0u;
	ctx->sreg = 0u;
	ctx->cycles = 0u;
	ctx->last_timer_update = 0u;
	ctx->next_timer_event = GBUC_CLOCK_HZ;
	ctx->frames = 0u;
	ctx->interrupt_pending = 0u;
	ctx->interrupt_flags = 0u;
	ctx->irq_pending_udre = 0u;   /* AtmelContext.cs:108-109 (Reset) */
	ctx->irq_pending_spi = 0u;
	ctx->halted = 0;
	ctx->illegal_opcode = 0u;
	ctx->illegal_count = 0;
	ctx->illegal_tag = 0u;
	ctx->spm_writes = 0u;
	ctx->timer0 = 0u;
	ctx->timer1 = 0u;
	ctx->t0_ocf = 0u;
	ctx->t1_ocf = 0u;
	ctx->t1_ovf = 0u;
	ctx->clock_prescale = 0u;
	ctx->lockbits = 0u;
	memset(ctx->io, 0, sizeof(ctx->io));
	memset(ctx->regfile, 0, sizeof(ctx->regfile));   /* was shared with io[0..31] */
	memset(ctx->sram, 0, sizeof(ctx->sram));
	memset(ctx->spm_page, 0, sizeof(ctx->spm_page));
	ctx->eeardy = 0u;   /* plan2-port §4 P2, see ctx.h: EERDY has no register bit */
	/* plan2-port §3 P0.3 item 3 (lands with P2): an ATmega328P EEPROM reads ERASED
	 * (0xFF) - that is what factory programming leaves behind, what the datasheet's
	 * "Preventing EEPROM Corruption" section assumes, and what upstream's
	 * ClearEEPROM() writes (AtmelContext.cs, constructor-only: the 328P EEPROM is
	 * never cleared by a reset, so a reset must not invent zeros either). A game's
	 * "no high score yet" sentinel is exactly this byte, which is why the fill is a
	 * knob and not a drive-by: GBUC_EE_RESET_ZERO = 1 keeps the M1-b zero fill. */
#if GBUC_EE_RESET_ZERO
	memset(ctx->eeprom, 0, sizeof(ctx->eeprom));
#else
	memset(ctx->eeprom, 0xFF, sizeof(ctx->eeprom));
#endif
	gbuc_sp_set(ctx, GBUC_SP_RESET);
}

/* plan.md §6.1: Simbuino's Initialize()/HexDecoder packing writes the 16 KB image
 * into 16384 words little-endian (low byte at the even address, the ATmega328P row
 * layout) and resets PC/SP. The loader pads the tail with 0xFF, which is what
 * erased ATmega328P flash holds (ihex.c fills gaps with 0xFF, plan.md §6.1). */
void gbuc_ctx_load_flash(struct gbuc_ctx *ctx, const uint8_t *bytes, uint32_t count)
{
	uint32_t i;
	uint32_t words = count / 2u;

	if (words > GBUC_FLASH_WORDS) {
		words = GBUC_FLASH_WORDS;
	}
	for (i = 0u; i < words; i++) {
		ctx->flash[i] = (uint16_t)(bytes[i * 2u] | (bytes[i * 2u + 1u] << 8));
	}
	for (i = words; i < GBUC_FLASH_WORDS; i++) {
		ctx->flash[i] = 0xFFFFu;
	}
	gbuc_ctx_reset(ctx);
}
