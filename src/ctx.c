/* GBUC — ATmega328P machine state implementation
 * (plan.md §6.2, §2, §6.1; handoff §7.3 re-check against the amended ctx.h)
 *
 * MIT — Gamebuino Classic (GBUC) libretro core, Copyright (c) 2026 Andrii Ivushkin.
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
#if GBUC_IRQ_EARLY_ENABLE
	/* plan.md §12 OD-16: the datasheet's "early enable of global interrupt".
	 * Any write that takes I 0->1 (the io_write funnel, gbuc_sreg_flags from
	 * SEI/BSET, RETI's exit) arms ONE skipped interrupt check, so at least one
	 * instruction runs with the new SREG before a vector is taken. This is what
	 * makes avr-libc's `cli; out SPH; out SREG; out SPL` window safe on hardware:
	 * the SPL write is that instruction, so the ISR never sees a half-updated SP
	 * (F18: our ISR entry at SP=0x08CA = 0x08<<8|0xCC). */
	if ((ctx->sreg & GBUC_FLAG_I) == 0u && (v & GBUC_FLAG_I) != 0u) {
		ctx->irq_arm_defer = 1u;
		ctx->irq_arm_seq = ctx->instr_seq;   /* THIS instruction is the arming one: a vector
		                             * needs a LATER instruction's execution first */
	}
#endif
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

	/* plan.md §12 OD-9 (b): the step batch ends on this write. An address WITH a
	 * write hook is, by construction, the set of registers whose write has a
	 * synchronous side effect in this core today (SPDR → the SPI transfer and the
	 * panel byte, EECR → the EEPROM strobe, UDR0, ADCSRA, the timer registers, the
	 * pins, OCR2B — see the ctx.h field note), and SREG is named with them because
	 * its write moves SREG.I, i.e. what the dispatcher accepts. Tested once per I/O
	 * write, on a value this function already reads. */
	if (ctx->io_hook_w_n[addr] != 0u || addr == GBUC_SREG_ADDR)
		ctx->io_sync = 1u;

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
	} else if (addr == GBUC_IO_SPMCSR) {
		/* plan.md §12 OD-26: writing SPMEN arms the data sheet's 4-cycle self-timeout (DS40011 §7.6.1);
		 * gbuc_cpu_exec() spends it per instruction and clears SPMEN on expiry. Clearing SPMEN by hand
		 * disarms it. */
		oldv = ctx->io[addr];
		ctx->io[addr] = value;
		ctx->spm_window = (value & GBUC_SPMCSR_SPMEN) ? 4u : 0u;
	} else {
		oldv = ctx->io[addr];
		ctx->io[addr] = value;
	}

	for (i = 0u; i < (unsigned)ctx->io_hook_w_n[addr]; i++) {
		chain[i].fn(chain[i].user, ctx, addr, oldv, value);
	}
}

/* ===================================================================== */
/* plan.md §6.2 — the guest-write rules of the flag registers            */
/* ===================================================================== */

/* On the ATmega328P every interrupt-flag bit is written by HARDWARE, and a guest
 * write can only CLEAR it: "cleared by writing a logic 1" (DS40011 §12.6.2 for
 * TIFR0/1/2, §12.6.4 for PCIFR/EIFR, §21.5.4 for ADCSRA.ADIF). SPSR's SPIF and
 * WCOL are hardware-only (§19.4.2 "Bits 7,6 – SPIF, WCOL … these bits are copied
 * zero/on write" — writing them has no effect); SPSR.SPI2X stays the guest's.
 * So for the flagged bits: new = (written AND ~flags) | (old AND ~written AND flags);
 * every other bit takes the written byte (a register write writes the whole byte).
 * A guest can never SET a flag bit - and SBI/CBI inherit that, because they write
 * the byte they read back with their bit applied.
 *
 * Why we ship it, and what it measured (2026-11-27, doc/simulation-flaws.md F13).
 * The rule is a datasheet fact, and a core with the full 26-row vector table
 * (src/cpu.c) needs it: with a verbatim store a guest byte can arm a vector on a
 * flag no hardware ever raised.
 *
 * It was opened as the cause of the 101STARS.HEX empty screen (device log
 * doc/device-logs/GBUC-2026-11-24-101stars-notitle.txt), on the strength of a
 * 2026-11-27 session measurement (a TIFR2 = 0x01 write at PC=0x511C arming
 * __vector_9, whose slot in that title is avr-libc's __bad_interrupt = jmp 0, so
 * PC 0x06F4 -> 0x0000). That chain does NOT reproduce on today's build, and this
 * rule is NOT what fixes the title. Same commands, both sides of the change:
 *   tests/probe_irq tests/games/101STARS.HEX 300 2=1 8=256 20=0 30=16 40=0 60=1 70=0
 *     --writes=100000 -> the only TIFR2 write in 300 frames is `pc=0x288F TIFR2 00 -> 00`;
 *   tests/probe_restart tests/games/101STARS.HEX 120 8=256 20=0
 *     -> reset-area landings=0, sent=504, panel mode=blank, lit=0.
 * The §10.4 corpus is unaffected too: stage 5 cycles 159999934/159999854/159999842/
 * 159999869/159999833, the two PC=0x3FFE halt lines and board_test's 481 checks /
 * 2 failures are identical before and after. 101STARS' stall is F14.
 * The rule stays because it is what the chip does (AGENTS.md fidelity order:
 * hardware first) and tests/cpu_test stage 10 pins it bit by bit.
 */
struct gbuc_io_flag_row {
	uint8_t addr;    /* ctx->io[] index = DATA address (handoff §6 alias rule) */
	uint8_t w1c;     /* bits a guest write of 1 clears */
	uint8_t ro;      /* hardware-only bits: the guest write leaves them */
};

static const struct gbuc_io_flag_row gbuc_io_flag_rows[] = {
	{ GBUC_IO_TIFR0,   0x07u, 0u    },   /* TOV0, OCF0A, OCF0B (iom328p TIFR0 0x15) */
	{ GBUC_IO_TIFR1,   0x2Bu, 0u    },   /* TOV1, OCF1A, OCF1B, ICF1 (0x16) */
	{ GBUC_IO_TIFR2,   0x07u, 0u    },   /* TOV2, OCF2A, OCF2B (0x17) */
	{ 0x3Bu,           0x07u, 0u    },   /* PCIFR PCIF0..2 (iom328p PCIFR _SFR_IO8(0x1B)) */
	{ GBUC_IO_EIFR,    0x1Fu, 0u    },   /* INTF0, INTF1, PCIF0..2 (0x1C) */
	{ GBUC_IO_ADCSRA,  0x10u, 0u    },   /* ADIF only; ADEN/ADSC/ADCSx are the guest's */
	{ GBUC_IO_SPSR,    0u,    0xC0u },   /* SPIF, WCOL: hardware-only, SPI2X is the guest's */
};
#define GBUC_IO_FLAG_ROWS ((int)(sizeof(gbuc_io_flag_rows) / sizeof(gbuc_io_flag_rows[0])))

#if GBUC_EXEC_CENSUS
static uint64_t gbuc_io_flag_writes;   /* guest writes the rule changed */
#endif

/* The byte a guest write to addr really leaves in the register. */
static uint8_t gbuc_io_guest_byte(const struct gbuc_ctx *ctx, uint8_t addr, uint8_t value)
{
	int i;

	for (i = 0; i < GBUC_IO_FLAG_ROWS; i++) {
		const struct gbuc_io_flag_row *r = &gbuc_io_flag_rows[i];
		uint8_t oldv, mask, eff;

		if (r->addr != addr)
			continue;
		oldv = ctx->io[addr];
		mask = (uint8_t)(r->w1c | r->ro);
		eff = (uint8_t)((value & ~mask) | ((oldv & ~value) & r->w1c) | (oldv & r->ro));
#if GBUC_EXEC_CENSUS
		if (eff != value)
			gbuc_io_flag_writes++;
#endif
		return eff;
	}
	return value;
}

void gbuc_io_write_guest(struct gbuc_ctx *ctx, uint8_t addr, uint8_t value)
{
	gbuc_io_write(ctx, addr, gbuc_io_guest_byte(ctx, addr, value));
}

uint64_t gbuc_io_guest_flag_writes(void)
{
#if GBUC_EXEC_CENSUS
	return gbuc_io_flag_writes;
#else
	return 0u;
#endif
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
		gbuc_io_write_guest(ctx, (uint8_t)addr, value);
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
 * $SAVES_PATH/GBUC/<rom>.SAV bytes *after* the reset when persistence lands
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
	ctx->irq_arm_defer = 0u;    /* plan.md §12 OD-16: the early-enable gap is not carried over a reset */
	ctx->irq_arm_seq = 0u;
	ctx->instr_seq = 0u;
	ctx->irq_taken = 0u;   /* a measurement, not machine state: not serialized (src/state.c) */
	ctx->irq_arm_seq = 0u;
	ctx->halted = 0;
	ctx->illegal_opcode = 0u;
	ctx->illegal_count = 0;
	ctx->illegal_tag = 0u;
	ctx->spm_writes = 0u;
	/* plan.md §12 OD-26: the self-programming state. flash_op_cycles is the internal write time still
	 * owed (the CPU is on standby while it drains), spm_window the 4-cycle self-timeout armed by the
	 * SPMCSR write; the counters are the census the gate reports (doc/simulation-flaws.md §F20). */
	ctx->flash_op_cycles = 0u;
	ctx->spm_cycles = 0u;
	ctx->spm_loads = 0u;
	ctx->spm_erases = 0u;
	ctx->spm_pages = 0u;
	ctx->spm_fuses = 0u;
	ctx->spm_priv_fail = 0u;
	ctx->spm_ee_block = 0u;
	ctx->spm_noenable = 0u;
	ctx->spm_window_expired = 0u;
	ctx->spm_window = 0u;
	ctx->boot_exec = 0u;   /* plan.md §12 OD-26: boot-section executions (the shim entry census) */
	ctx->timer0 = 0u;
	ctx->timer1 = 0u;
	ctx->t0_ocf = 0u;
	ctx->t1_ocf = 0u;
	ctx->t1_ovf = 0u;
	ctx->clock_prescale = 0u;
	ctx->lockbits = 0u;
	/* plan.md §12 OD-9 (b): the step batch is re-seeded to its compiled default on
	 * every reset; src/libretro.c's apply_step_batch() overwrites it afterwards (the
	 * glue re-applies it after gbuc_board_reset/retro_load_game). */
	ctx->step_batch = (uint16_t)GBUC_STEP_BATCH;
	ctx->io_sync = 0u;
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
