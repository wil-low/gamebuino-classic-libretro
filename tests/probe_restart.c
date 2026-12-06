/* GBUC — dev probe: who sent the guest back to the reset vector? (host only,
 * not a gate, not shipped)
 *
 * MIT — Gamebuino Classic (GBUC) libretro core, Copyright (c) 2026 Andrii Ivushkin.
 *
 * Why: on tg5040 blocks.hex shows its title, and pressing A makes it blink and
 * return to the title (doc/device-logs/GBUC-blocks.txt.xz, 2026-11-21; read with
 * xzcat). The log's
 * signature is the boot sequence running a second time: frames 28-30 have BTN A
 * pressed (PIND bit 4), frame 31 logs "lcd: RST low -> reset" with vop=0 and 0
 * lit pixels, frame 32 logs "RST high -> out of reset" + "Set VOP = 60" — that is
 * Display::begin(), i.e. setup() running again. So the program reached PC 0.
 *
 * Same family as the stage-8 halts (blocks/a2k/moumou at PC=0x3FFE, opcode
 * 0xFFFF): in both cases the CPU leaves code through a *computed* address. A
 * popped word 0x0000 restarts the program, a popped 0xFFFF halts it. This probe
 * names the transition and the SP around it: it steps instruction by instruction,
 * reports every landing in the reset/vector area with the instruction that caused
 * it, and logs every guest write to SPL/SPH (data 0x5D/0x5E) — the only way a
 * program moves its own stack pointer, which is how GCC's big-argument
 * trampolines and __builtin_alloca allocate at run time.
 *
 * Usage: tests/probe_restart <game.hex> [frames] [frame=pressbits...]
 *   pressbits is a joypad **bitmask**, not a bit id: mask = 1 << id, so with the ids
 *   (B=0 A=8 UP=4 DOWN=5 LEFT=6 RIGHT=7 X=9) A is `256` (0x100), UP is `16`, B is `1`.
 *   Measured 2026-11-28 on braverats (plan.md §13): `60=8` is bit 3 = START, which
 *   src/input.c maps to **no Gamebuino key** (pad_key[3] = -1), so it presses *nothing* —
 *   the run stays on the title screen and every --watchpc on the game code reports 0 hits.
 *   "30=8 presses A from frame 30" (the old comment line here) was the bug, not the recipe.
 *   "30=256" presses A from frame 30, "42=0" releases it. With no masks, the default script
 *   presses A at frame 30 (the reported case).
 * Flags: --watchpc=<word list> --watchcap=N (print cap, default 300) --watchframe=<n> --deep=<addr> --stream=from,to --pokeframe2=ADDR=VAL --pokeflash=WORD=VAL
 *   --watchaddr=<addr list> (per-instruction change census of SRAM words)
 *   --findptr=<16-bit value> (per frame, list the SRAM addresses that hold this
 *   value little-endian — locate a pointer variable you do not know the address of,
 *   then hand the reported address to --watchaddr= to name the write that moves it)
 *   --ywatch --dumpwild (print the execution tail when a watched PC runs with
 *   Y outside SRAM)
 *   --stackshadow[=N] (shadow-stack leg: keep a probe-side copy of SP, updated only
 *   by the instructions that must move it (PUSH/POP/CALL/RCALL/ICALL/RET/RETI/interrupt
 *   entry), and print the first N steps where it disagrees with ctx->sp — that names
 *   an instruction whose stack effect in the engine is not what the ISA says, plus the
 *   guest's own SPL/SPH writes. F14: the base-0 chain starts with a `pop r29` whose
 *   slot holds 0x00 where frame 0 held 0x08.) --savedir=<dir> (plan.md §6.6 EEPROM file: open
 *   <dir>/<rom basename>.SAV at start, tick the ~10 s flush per frame, save at
 *   the end — the A/B of the GBUC_EE_FILE knob and of "the save comes back").
 *   --settings=defaults|erased (the OD-12 settings page written at load, as retro_load_game()
 *   does = the machine the device runs; `erased` is the probe's own default and the machine the
 *   pre-OD-12 numbers were measured on. Same switch as tests/smoke's; plan.md §12 OD-12 measured
 *   the two are NOT frame-identical, so a device symptom has to be reproduced on `defaults`.)
 *   --batch=1|8|32|64 (plan.md §12 OD-9 (b) step batch: sets gbuc_cpu_set_step_batch() on this
 *   machine. NOTE the measured limit of this instrument: the probe steps with gbuc_cpu_step() per
 *   instruction, the batch lives in gbuc_cpu_run() (the board/frame path), so `batch:` census
 *   reports batches=0 here at every value — see the census facts in plan.md §13 2026-11-30; the
 *   batch's speed/A/V axis is measured with tests/hostview and tests/board_test, and the probe's
 *   --batch value is its STATE A/B (halts, panel hash, per-frame IRQ census: identical 1/8/32/64).
 *   --wfp=on|off (F20 prototype, probe-only): emulate the bootloader's write_flash_page at flash
 *   word 0x3FFD (byte 0x7FFA, Gamebuino.h:34 = `0x7ffa/2`) IN THE PROBE — on landing, read the
 *   args the real routine reads (page byte address in r25:r24, SRAM buffer in r23:r22), erase the
 *   128-byte page, copy the 128 bytes from SRAM into ctx->flash[], charge the datasheet's internal
 *   write time and return like a `ret`. It answers ONE question before any engine code exists: does
 *   the sound ISR reading the written page move the audio counters? Nothing in src/ reads it and
 *   the gate never sees it. Reference body (read-only): the real bootloader's 0x7FFA -> 0x7F5E,
 *   poll SPMCSR / erase / 64 x (ld X+ , movw r0, r20, spm) / write / poll / ret.
 *
 *   --pokeflash=WORD=VAL[,...]: overwrite flash WORDS after the load (see the block below).
 *   --mask / --bits-stub are deliberately NOT flags here: plan.md §6.9 measures the input-shape
 *   hedge with tests/hostview (`--mask on|off`, `--bits-stub=VAL`), which emulates the frontend's
 *   input_state contract (MASK vs the per-id ids). This probe drives gbuc_keys_update() directly, so
 *   the same flags here measure a different thing — measured 2026-11-30 on blocks.hex 120 f with
 *   `--bits-stub=64`: the port bytes this probe prints move in BOTH mask modes, while plan.md §6.9's
 *   hostview measurement has them move in one shape only. Run §6.9 in hostview.
 *   --spwatch=LO,HI --spstats[=N] (the stack-pointer census: per frame, hits + min/max of SP inside
 *   the window; and the top N SP values by steps over the run. Sampled per instruction only while a
 *   flag is on. The instrument the §F12/§F14 send-window work needed, next to the existing
 *   SPL/SPH-write log and the run's SP range.)
 *   --loader=shim|off (plan.md §12 OD-10/OD-11: b->loader_shim, applied at the flash load — `off`
 *   is the erased 0x3FFE vector, the measuring stick, `shim` is the shipped `ret`.)
 *   --dcsource=c|d5|d0|d6 (plan2-port §F17: which line the panel reads D/C from, l->dc_source,
 *   set immediately before the measured loop (a mid-run RST re-seeds it, like the census switches);
 *   `c` = PC2 = shipped, the rest are the Adafruit-shaped experiments.)
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../src/board.h"
#include "../src/bus.h"
#include "../src/cpu.h"
#include "../src/ctx.h"
#include "../src/diag.h"
#include "../src/eeprom.h"
#include "../src/ihex.h"
#include "../src/input.h"
#include "../src/lcd.h"
#include "../src/settings.h"
#include "../src/sd.h"   /* plan2-port §4 P4b: --sdimg= / --sd= drive the read-only card */
#include "../src/state.h"
#include "../src/timer.h"

#define RING 8000
#define TAIL 70
#define VECTOR_WORDS 0x33u   /* word 0 (reset) + the 26 avr-libc __vector_N slots */
#define SP_LOG_MAX 60u

struct slot {
	uint16_t pc;   /* word address of the instruction about to execute */
	uint16_t op;   /* that flash word */
	uint16_t sp;   /* SP before the instruction */
	int irq;       /* step() returned 0: an interrupt was taken */
};

static struct slot ring[RING];
static unsigned ring_n, ring_i;

static unsigned frame_now;
static unsigned sp_logs;
static unsigned sp_watch_frame = 0xFFFFFFFFu;
static unsigned sp_min_seen = 0xFFFu;

/* Deep-stack watch (plan.md §10.4, blocks.hex frame 27): log the instructions
 * that take SP below this level, plus how deep the stack is at interrupt entry. */
#define DEEP_MAX 64u
static unsigned deep_watch = 0x700u;
/* --ramwatch=LO,HI[,VAL]: the twin of golden_trace.js --frange/--frmatch over the WHOLE
 * address space (register file 0x00..0x1F = R0..R31, then I/O mirror and SRAM), attributed to
 * the instruction that made the change. §F14: golden's object pointer lives in SRAM cell
 * 0x08CC/0x08CD, so the writer must be named on BOTH engines. */
static unsigned rw_lo = 0u, rw_hi = 0u, rw_have = 0u, rw_val = 0u, rw_have_val = 0u, rw_n = 0u;
static unsigned rw_cap = 150u;   /* --rwcap=N: the game-over windows need more than 150 prints */
#define RW_CAP 150u
#define RW_MAX 0x900u
static uint8_t rw_snap[RW_MAX];

/* --peek=LO,HI[,EVERY]: read an SRAM window straight out of the machine at the frame
 * boundary — the app's own data structures read the way the guest sees them (game-over
 * round cards, hand counts, LCG seed), attributed to a FRAME. --ramwatch names the writer
 * of a change; --peek names the VALUE a frame sees, which is what a draw condition reads. */
static unsigned pk_lo = 0u, pk_hi = 0u, pk_have = 0u, pk_every = 1u, pk_n = 0u;
#define PK_CAP 3000u
#define PK_MAX 0x900u   /* SRAM + register file: what gbuc_mem_read answers (F5) */
#define PK_SPAN 256u

/* --ctxring=N: keep the last N executed steps (PC, opcode, SREG, X/Y/Z/SP) and print the
 * window when PC reaches --ctxat=<word>: "what ran just before this instruction". §F14/§F17:
 * the writer of TCCR1B = 0 (word 0x233C) must be read in context, on both engines. */
#define CTX_RING 60000u
struct ctx_step { uint16_t pc; uint16_t op; uint8_t sreg; uint16_t x, y, z, sp; };
static struct ctx_step ctx_ring[CTX_RING];
static unsigned ctx_ring_n, ctx_i, ctx_cap = 120u, ctx_at = 0xFFFFu, ctx_printed = 0u, ctx_hits = 1u;

/* --pcstats=FROM,TO: the golden twin (tests/golden/golden_trace.js --pcstats): the per-frame
 * landing histogram (top hits) — the shape comparison of the two engines. */
#define PCS_TAB 4096u
struct pcs_ent { uint16_t addr; uint32_t n; };
static struct pcs_ent pcs_tab[PCS_TAB];
static unsigned pcs_n, pcs_from = 0xFFFFFFFFu, pcs_to = 0xFFFFFFFFu;

static void pcs_add(unsigned pc)
{
	unsigned i = (pc * 2654435761u) >> 19 & (PCS_TAB - 1u), k = 0u;

	while (pcs_tab[i].n != 0u && pcs_tab[i].addr != pc) {
		i = (i + 1u) & (PCS_TAB - 1u);
		if (++k > PCS_TAB - 2u)
			return;   /* table full: drop the sample */
	}
	if (pcs_tab[i].n == 0u) {
		pcs_tab[i].addr = (uint16_t)pc;
		pcs_n++;
	}
	pcs_tab[i].n++;
}


static unsigned rw_cell(unsigned a, const struct gbuc_ctx *c)
{
	if (a < 0x20u)
		return GBUC_R((struct gbuc_ctx *)c, (int)a);
	if (a < 0x100u) {
		if (a >= 0x20u)
			return c->io[a];   /* the SFR window: IN/OUT reach it here (ctx.h's alias rule) */
		return a == 0x2Du ? (uint8_t)(c->sp & 0xFFu) : 0u;   /* SPS/SPH: not compared */
	}
	if (a < RW_MAX)
		return c->sram[a - GBUC_SRAM_BASE];
	return 0u;
}

static unsigned g_ytrace = 0u, g_ytrace_n = 0u;   /* --ytrace[=N]: log every step that SETS Y (default cap 400) (§F14) */
static unsigned g_yset = 0u, g_yset_n = 0u;   /* --yset=<hex>: log every step that SETS Y to this value (§F14) */
static uint16_t g_pmwin_lo = 0xFFFFu, g_pmwin_hi = 0u;   /* --pmwin=LO=HI (§F14 LPM window census) */
static int g_settings_page;   /* --settings=defaults: the device machine (plan.md §12 OD-12) */
static int g_batch;           /* --batch=1|8|32|64: gbuc_step_batch (plan.md §12 OD-9 (b)); 0 = compiled default */
static int g_loader = -1;     /* --loader=shim|off: b->loader_shim, the §12 OD-10 measuring stick */
static int g_dcsource = -1;   /* --dcsource=c|d5|d0|d6: l->dc_source, the §F17 D/C axis */

/* --spwatch=LO,HI and --spstats[=N]: the stack-pointer census the §F12/§F14 work needed and
 * the per-instruction SPL/SPH log (the only SP instrument here before) could not give: the frames
 * where SP enters a window and how deep it goes there, and the SP values the run visits most.
 * Sampled per instruction, only while a flag is on. */
static uint16_t sp_watch_lo, sp_watch_hi;
static unsigned sp_stats_n;   /* 0 = off */
static unsigned sp_fr_hits, sp_fr_min, sp_fr_max;
static int sp_fr_first = -1;
#define SP_HIST_MAX 128u
static struct { uint16_t v; uint64_t n; } sp_hist[SP_HIST_MAX];
static unsigned sp_hist_n;

static void sp_sample(uint16_t sp)
{
	unsigned i;

	if (sp_watch_hi != 0u && sp >= sp_watch_lo && sp <= sp_watch_hi) {
		sp_fr_hits++;
		if (sp_fr_first < 0)
			sp_fr_first = (int)sp_fr_hits;
		if (sp < sp_fr_min)
			sp_fr_min = sp;
		if (sp > sp_fr_max)
			sp_fr_max = sp;
	}
	if (sp_stats_n == 0u)
		return;
	for (i = 0u; i < sp_hist_n; i++) {
		if (sp_hist[i].v == sp) {
			sp_hist[i].n++;
			return;
		}
	}
	if (sp_hist_n < SP_HIST_MAX) {
		sp_hist[sp_hist_n].v = sp;
		sp_hist[sp_hist_n].n = 1u;
		sp_hist_n++;
	}
}

static void sp_stats_dump(void)
{
	unsigned i, k;

	if (sp_stats_n == 0u || sp_hist_n == 0u)
		return;
	printf("spstats: %u distinct SP values, top %u (value = steps):\n", sp_hist_n, sp_stats_n);
	for (k = 0u; k < sp_stats_n && k < sp_hist_n; k++) {
		unsigned best = 0u;

		for (i = 0u; i < sp_hist_n; i++)
			if (sp_hist[i].n > sp_hist[best].n)
				best = i;
		printf("  SP=0x%04X = %llu steps\n", sp_hist[best].v,
		       (unsigned long long)sp_hist[best].n);
		sp_hist[best].n = 0u;   /* consumed: the next pass finds the next best */
	}
}

/* plan.md §6.9's input experiment, in the probe.
 * The engine's key state comes from the MASK — the keypad's footprint on ports B/C/D
 * (src/input.c, upstream Buttons.cs:44-84 writes 1 released / 0 pressed); the per-id joypad loop is
 * the other shape libretro.c can build. --bits-stub=VAL injects a joypad bit the MASK never reports
 * (VAL = joypad bit id, 64 = LEFT), and --mask=off switches to the per-id shape, which takes it.
 * Measured there (plan.md §6.9, 2026-11-27, blocks.hex 120 f, scripted key cycle): with the MASK
 * authoritative `--mask on --bits-stub=64` shows NO line with two keys at once (the stub never
 * becomes a key, the footprint fallbacks keep working); with `--mask off --bits-stub=64` the LEFT
 * lands — that is the hedge. The keys: census line below prints the port bytes the app sees. */
/* The menu's axis, from the command line. Two facts this probe measured, both recorded in
 * plan.md §13 2026-11-30:
 *   - this probe steps with gbuc_cpu_step() per instruction; the batch lives in gbuc_cpu_run()
 *     (the board/frame path), so the batch census reads batches=0 here at every --batch= value and
 *     `checks` stays one per instruction (4 731 091 in 30 frames of blocks at batch=8). The batch's
 *     A/B (speed, per-frame panel/audio, the batch census) is measured with tests/hostview on the
 *     libretro path and with tests/board_test; the probe's value is the STATE A/B (halts, panel hash,
 *     per-frame IRQ census), which is identical at 1/8/32/64 on all five gate titles.
 *   - changing the knob by rebuilding is the AGENTS.md stale-object trap, so it is a flag here. */

/* The menu's axis, from the command line: this probe drives the machine directly, so the core option
 * gbuc_step_batch never reaches it and the knob has to be set here. Rebuilding to change it is the
 * AGENTS.md stale-object trap, so the A/B is a flag on one binary. */
static void set_batch(struct gbuc_ctx *ctx, const char *who)
{
	gbuc_cpu_set_step_batch(ctx, g_batch ? g_batch : GBUC_STEP_BATCH);
	(void)who;
}

/* --poke=ADDR=VAL[,...]: probe-only seeding of guest RAM, applied after gbuc_board_load_flash()
 * and before the first frame. It exists to test a pointer hypothesis (plan2-port §F14 C-B: the app's
 * base pair 0x0712:0x0713 is 0 in our core AND in golden — seed the frame-0 value 0x048A and see
 * whether the panel lights). Nothing in src/ reads it. VAL is 8-bit; a 16-bit pointer is two pokes. */
struct poke_req { uint16_t addr; uint8_t val; };
#define POKE_MAX 16u
/* --ioforce=ADDR=VAL[,ADDR=VAL...]: rewrite SFR cells at EVERY frame boundary — the
 * sound-off A/B (TIMSK1 0x6F = 0 kills the Timer1 COMPA vector the app armed in
 * gb.begin()) and any other "what if this register never moves" experiment. A one-shot
 * --poke= cannot do this: the guest re-arms the register itself. */
static struct poke_req ioforce[POKE_MAX];
static unsigned n_ioforce;
static struct poke_req pokes[POKE_MAX];
static unsigned n_pokes;
/* --pokeflash=WORD=VAL[,...]: overwrite flash WORDS after gbuc_board_load_flash()
 * (probe-only, nothing in src/ reads it). The instrument the COMMUNIT.HEX diagnosis needed:
 * word 0x3FFD (byte 0x7FFA = `0x7ffa/2`, the library's `write_flash_page` macro) is erased in
 * every app .hex, and ihex_load() DROPS bytes >= 0x7800 with keep_boot=0, so the only way to
 * A/B "answer that bootloader entry point with our own ret" is to write the word from the
 * probe. VAL is the full 16-bit instruction word (0x9508 = ret). */
static struct { uint16_t word, val; } pokesf[POKE_MAX];
static unsigned n_pokesf;

/* --wfp=on|off: the probe-side write_flash_page (see the header, F20). The ATmega328P's internal
 * write time is 4.6 ms typ per page operation (tPE for the erase+write, tW for the write), so
 * erase + write = 9.2 ms = 147200 cycles at 16 MHz. The ~900 instruction cycles of the real
 * routine's own body are NOT charged: this leg replaces the poll loops with the time they wait. */
#define WFP_ENTRY_WORD 0x3FFDu
#define WFP_PAGE_CYCLES 147200u
static int wfp_on;
static unsigned wfp_calls, wfp_pages;
static uint64_t wfp_cycles;
static unsigned wfp_charge = WFP_PAGE_CYCLES;   /* --wfpms=MS scales it; 0 = write, no time */
static unsigned wfp_max = 8u;                   /* --wfpmax=N: calls to service, then the leg stops */

/* --pokeframe1=ADDR=VAL[,...]: the same seed applied AFTER frame 0. The app's own .bss clear runs
 * in frame 0 and re-zeroes any base pair seeded with --poke= (§F14 item 8b), so a hypothesis about a
 * variable the app clears can only be tested behind the clear. Probe-only, nothing in src/ reads it. */
static struct poke_req pokes2[POKE_MAX];
static unsigned n_pokes2;

/* --pokeframe2=ADDR=VAL[,...]: the same seed applied AFTER frame 1. §F17: the app's own
 * `st Z,r22` at word 0x233A (Z = base+0x7E) writes TCCR1B with the low byte of its 32-bit
 * uptime sum, and with base 0 that sum is 0 → the tick dies in frame 1. Seeding at the frame-1
 * boundary is the loader-era shape (the LOADER ran TCCR1B=9 before the app's main() existed).
 * Probe-only, nothing in src/ reads it. */
static struct poke_req pokes3[POKE_MAX];
static unsigned n_pokes3;

/* --fbnz=LO,HI: non-zero census of an SRAM range at every frame END (the twin of
 * tests/probe_draw --fbnz=, §F14 addendum 5). It lives here too because the frame-1 seed
 * (--pokeframe1=) only shows its effect in this probe's census. */
static unsigned fbnz_lo = 0u, fbnz_hi = 0u;

static unsigned n_deep;
static unsigned irq_sp_min = 0xFFFu, irq_sp_min_pc;
static unsigned irq_deep;

/* Event stream (--stream=from,to): interrupts, calls, returns, jumps and ijmps,
 * normalized to one line each - the twin of tests/golden/golden_trace.js. */
static unsigned stream_from = 0xFFFFFFFFu, stream_to = 0xFFFFFFFFu;

/* --pcset=FILE,from,to: every executed PC of every step in the frame range, one word
 * address per line - the set-comparison half of §F14 add.17 (golden's PCs are app word
 * + 15, so the compare tool shifts them; set comparison is order-free, which is what
 * a 4-cycles-per-instruction engine and a cycle-exact one can both support). */
static FILE *pcset_fp;
static unsigned pcset_from, pcset_to;

/* Optional PC watch list: print every execution of these word addresses with the
 * registers that drive the stack (X = the size a trampoline allocates, Z = its
 * target / the size it frees). */
#define PC_WATCH_MAX 32u
static uint16_t pc_watch[PC_WATCH_MAX];
	static unsigned n_pc_watch, pc_watch_prints, pc_watch_cap = 300u;
static unsigned watch_from; /* --watchfrom=N: print watched PCs only from frame N on */
/* --runframe: run each frame with gbuc_board_run_frame() (the board path, the one that
 * honours ctx->step_batch) instead of stepping gbuc_cpu_step() per instruction. The
 * per-instruction watches are off by construction then; what stays live is the frame
 * census, --peek, the panel/audio stream and the halt tally - which is the shape the
 * batch A/B needs (the probe's own --batch= is inert for the per-instruction loop:
 * plan.md §13 2026-11-30 names that measured limit). */
static int run_frame;

/* --dumpwild: when a watched PC executes with its frame pointer (Y) outside
 * SRAM, print the execution tail. The epilogue's ldd Y+k sequence is where a
 * wild Y becomes a wild SP, so the 70 instructions before that entry are the
 * ones that produced the pointer. */
static int dump_wild;
static unsigned wild_dumps;
#define WILD_DUMP_MAX 4u

/* --watchaddr=ADDR[,ADDR...]: the 32-bit little-endian SRAM words whose content the
 * F-rows say diverges (the 101STARS frame-0 split at 0x4B0..0x500). Checked after every
 * step, so each line names the instruction that moved the word: `A f=0 0x4b0
 * 00000000->0bad0b4e @pc=0x2a42 SP=0x8cf`. The golden twin is golden_trace.js
 * --watchaddr=, which prints the same line from the same protocol. */
#define ADDR_WATCH_MAX 16u
static uint16_t addr_watch[ADDR_WATCH_MAX];
static uint32_t addr_prev[ADDR_WATCH_MAX];
static unsigned n_addr_watch, addr_watch_prints;

/* --findptr=VALUE: probe-only pointer locator (see the leg in the frame loop). */
static unsigned findptr, have_findptr;

/* One stack byte, clamped: outside SRAM reads 0xFF, like the stack census below. */
static unsigned spbyte(const struct gbuc_ctx *ctx, unsigned a)
{
	return a < GBUC_SRAM_BASE + GBUC_SRAM_SIZE ?
	       gbuc_mem_read((struct gbuc_ctx *)ctx, a) : 0xFFu;
}

static int pc_watched(uint16_t word)
{
	unsigned i;

	for (i = 0u; i < n_pc_watch; i++)
		if (pc_watch[i] == word)
			return 1;
	return 0;
}

static void ring_push(const struct gbuc_ctx *ctx, int irq)
{
	ring[ring_i].pc = (uint16_t)(ctx->pc % GBUC_FLASH_WORDS);
	ring[ring_i].op = ctx->flash[ctx->pc % GBUC_FLASH_WORDS];
	ring[ring_i].sp = (uint16_t)(ctx->sp & 0xFFFu);
	ring[ring_i].irq = irq;
	ring_i = (ring_i + 1u) % RING;
	if (ring_n < RING)
		ring_n++;
}

/* Guest SPL/SPH writes: the only self-inflicted moves of the stack pointer.
 * Counters + the first SP_LOG_MAX of them, printed with the PC and the X/Y/Z
 * registers, because the GCC alloca/trampoline pattern sizes the allocation from
 * a register pair. */
/* --spdrstream=N: log the first N SPDR writes of the run, with PORTC (the LCD CE/RST/DC
 * lines) — the "who sends a page" census of plan2-port §F14 addendum 6. Our core's page bytes
 * come from a handful of `out SPDR` sites (words 0x2ED0/0x2ED3, 0x2089/0x208C/0x208F, the SPI
 * spin at 0x1C00); the log shows which frame each page is sent in and from which PC. */
static unsigned pcall;   /* --pcall=N: per-frame histogram dump, see --pcstats= */
static unsigned spdr_stream_max = 0u, spdr_stream_n;

static void spdr_write(void *user, struct gbuc_ctx *ctx, unsigned addr,
	uint8_t oldv, uint8_t newv)
{
	(void)user; (void)addr; (void)oldv;

	if (spdr_stream_n < spdr_stream_max) {
		spdr_stream_n++;
		printf("   spdr f=%u PC=0x%04X byte=0x%02X PORTC=0x%02X SP=0x%04X Y=0x%04X Z=0x%04X\n",
		       frame_now, (unsigned)(ctx->pc % GBUC_FLASH_WORDS), newv,
		       ctx->io[GBUC_IO_PORTC], (unsigned)ctx->sp, GBUC_Y(ctx), GBUC_Z(ctx));
	}
}

static void sp_write(void *user, struct gbuc_ctx *ctx, unsigned addr,
	uint8_t oldv, uint8_t newv)
{
	(void)user; (void)oldv; (void)newv;

	if (ctx->sp < sp_min_seen)
		sp_min_seen = (uint32_t)ctx->sp;
	/* Log every self-inflicted SP move in the frame where the stack left RAM.
	 * RAMEND = 0x8FF, so SP > 0x8FF means the machine popped past the bottom of
	 * its own stack: from there on every push writes SRAM[0x100..] and every pop
	 * reads whatever the program keeps there. */
	if (sp_watch_frame == frame_now && sp_logs < SP_LOG_MAX) {
		sp_logs++;
		printf("   sp-write f=%u PC=0x%04X %s: SPL=%02X SPH=%02X -> SP=0x%04X"
		       "  X=%04X Y=%04X Z=%04X\n",
		       frame_now, (unsigned)(ctx->pc % GBUC_FLASH_WORDS),
		       addr == GBUC_SPL ? "SPL" : "SPH", ctx->io[GBUC_SPL], ctx->io[GBUC_SPH],
		       (unsigned)ctx->sp, GBUC_X(ctx), GBUC_Y(ctx), GBUC_Z(ctx));
		if (sp_logs == SP_LOG_MAX)
			printf("   (sp-write log capped at %u entries)\n", SP_LOG_MAX);
	}
}

static uint8_t *read_file(const char *path, size_t *len_out)
{
	FILE *f = fopen(path, "rb");
	long len;
	uint8_t *buf;

	if (!f) return NULL;
	fseek(f, 0, SEEK_END);
	len = ftell(f);
	fseek(f, 0, SEEK_SET);
	buf = malloc((size_t)len + 1u);
	if (!buf) { fclose(f); return NULL; }
	*len_out = fread(buf, 1, (size_t)len, f);
	buf[*len_out] = '\0';
	fclose(f);
	return buf;
}

struct press { unsigned frame; uint32_t bits; };
static struct press presses[32];
static unsigned n_presses;

static void add_press(unsigned frame, uint32_t bits)
{
	if (n_presses < 32u) {
		presses[n_presses].frame = frame;
		presses[n_presses].bits = bits;
		n_presses++;
	}
}

static uint32_t pad_at(unsigned frame)
{
	uint32_t bits = 0u;
	unsigned i;

	for (i = 0u; i < n_presses; i++)
		if (frame >= presses[i].frame)
			bits = presses[i].bits;
	return bits;
}

static void dump_stack(const struct gbuc_ctx *ctx, const char *why)
{
	uint16_t sp = (uint16_t)(ctx->sp & 0xFFFu);
	unsigned k;

	printf("== %s ==\n", why);
	printf("PC=0x%04X(word) SP=0x%04X SREG=%02X cycles=%llu illegal=%d halted=%d\n",
	       (unsigned)(ctx->pc % GBUC_FLASH_WORDS), sp, ctx->sreg,
	       (unsigned long long)ctx->cycles, ctx->illegal_count, ctx->halted);
	printf("X=%04X Y=%04X Z=%04X  r18..r27=%02X %02X %02X %02X %02X %02X %02X %02X %02X %02X\n",
	       GBUC_X(ctx), GBUC_Y(ctx), GBUC_Z(ctx),
	       GBUC_R(ctx, 18), GBUC_R(ctx, 19), GBUC_R(ctx, 20), GBUC_R(ctx, 21), GBUC_R(ctx, 22),
	       GBUC_R(ctx, 23), GBUC_R(ctx, 24), GBUC_R(ctx, 25), GBUC_R(ctx, 26), GBUC_R(ctx, 27));
	printf("words at/below SP (little-endian, the first is what RET pops):\n   ");
	for (k = 0u; k < 20u; k++) {
		uint16_t a = (uint16_t)((sp + k) & 0xFFFu);
		uint8_t lo, hi;

		if (a < GBUC_SRAM_BASE) {
			printf(" ----");   /* the 12-bit wrap: not SRAM at all */
			continue;
		}
		lo = ctx->sram[a - GBUC_SRAM_BASE];
		hi = (a + 1u <= 0x8FFu) ? ctx->sram[a + 1u - GBUC_SRAM_BASE] : 0u;
		printf(" %04X", (unsigned)(lo | (hi << 8)));
		if ((k % 10u) == 9u) printf("\n   ");
	}
	printf("\n");
}

/* The last 10 executed PCs, oldest first, space separated (slot 0 = the step just
 * taken, so slot 1 is the instruction that landed on the one being reported). */
static void print_prev(void)
{
	for (int k = 9; k >= 0; k--) {
		unsigned idx = (ring_i - (unsigned)k + RING * 2u) % RING;

		printf("%04X ", ring[idx].pc);
	}
}

static void dump_tail(unsigned from, unsigned to)
{
	unsigned i;

	printf("execution tail (PC word / opcode / SP before the step):\n");
	for (i = from; i < to; i++) {
		unsigned idx = (ring_i - (to - i) + RING * 2u) % RING;
		const struct slot *s = &ring[idx];

		printf("   %04X %04X  SP=%04X  %s%s\n", s->pc, s->op, s->sp,
		       gbuc_cpu_table_mnemonic(s->op), s->irq ? "  <- interrupt taken" : "");
	}
}

static uint32_t panel_hash(const struct gbuc_board *b)
{
	static uint16_t fb[GBUC_LCD_W * GBUC_LCD_H];
	uint32_t h = 2166136261u;
	unsigned z;

	gbuc_lcd_compose(&b->lcd, fb, 31);
	for (z = 0u; z < GBUC_LCD_W * GBUC_LCD_H; z++) {
		h = (h ^ (uint32_t)(fb[z] == 0u)) * 16777619u;
	}
	return h;
}

int main(int argc, char **argv)
{
	static struct gbuc_board b;
	struct gbuc_keys keys;
	uint8_t *text, *image;
	size_t len = 0;
	struct ihex_stats st;
	unsigned frames = (argc > 2) ? (unsigned)atoi(argv[2]) : 400u;
	unsigned f, i;
	unsigned sp_min = 0xFFFu, sp_max = 0u;
	unsigned events = 0u, event_frame = 0u;
	uint16_t event_pc = 0u;
	unsigned n_jmp = 0u, n_call = 0u, n_ret = 0u, n_reti = 0u, n_ijmp = 0u, n_icall = 0u;
	/* PUSH/POP encodings = the engine's own table rows (src/cpu.c:206/220: mask 0xFE0F,
	 * value 0x900F for POP and 0x920F for PUSH). The 0x9200..0x921F / 0x9000..0x901F
	 * windows the first version of this probe used are not the families at all: they
	 * match only r0/r1 and they also match LDS r24..r27 (0x9180..0x91BF) and STS, so the
	 * 101STARS "the app restores its save-set by writing SPL/SPH" conclusion was counted
	 * through a window that measured nothing. */
	#define IS_PUSH(op) ((((op) & 0xFE0Fu) == 0x920Fu))
	#define IS_POP(op)  ((((op) & 0xFE0Fu) == 0x900Fu))
	unsigned n_push = 0u, n_pop = 0u;
	unsigned stack_shadow = 0u;      /* --stackshadow[=N]: cap of the mismatch lines */
	unsigned shadow = 0u, shadow_init = 0u, shadow_miss = 0u, shadow_sp_write = 0u;
	unsigned sp_out_events = 0u, sp_out_frame = 0u;
	unsigned y_bad_events = 0u, y_bad_total = 0u, y_low_events = 0u;
	int y_watch = 0;
	unsigned y_exact = 0u;
	unsigned watch_y = 0u;   /* --watchy=<hex>: log every step that SETS Y to this value */
	unsigned watch_yh = 0u, have_watch_yh = 0u, yh_events = 0u;
	unsigned yh_cap = 60u;   /* --watchyhcap=N: how many --watchyh legs to print */
	/* --watchyh=<hex>: the HIGH byte of Y (r29) becomes this value. F14's shape is
	 * 0x08DB -> 0x00DB, i.e. the frame pointer's high byte going to 0 with the low byte
	 * kept: this leg catches that root event with its prev chain. */
	const char *save_dir = NULL;   /* --savedir=: the plan.md §6.6 EEPROM file A/B */
	const char *sd_img = NULL;     /* --sdimg=PATH: the read-only card image (P4b) */
	int sd_on = -1;                /* --sd=on|off: gbuc_sd_enabled for this run */
	/* plan2-port §4 P5: the save-state A/B. `--state=FILE` writes the §6.11 blob at
	 * frame `--stateframe=N`, `--restore=FILE` reads it back at the same frame, and
	 * `--panelhash` prints the per-frame panel fingerprint so the two streams are
	 * comparable line by line:
	 *   ./tests/probe_restart tests/games/blocks.hex 120 8=256 20=0 \
	 *        --panelhash --stateframe=60 --state=/tmp/st.bin      (the reference run)
	 *   ./tests/probe_restart tests/games/blocks.hex 120 8=256 20=0 \
	 *        --panelhash --stateframe=60 --restore=/tmp/st.bin   (the replay from frame 60)
	 */
	const char *state_file = NULL, *restore_file = NULL;
	unsigned stateframe = 60u, panelhash = 0u;
	int no_hooks_attach = 0;   /* --nohooksattach: the A/B that separates the hook
	                          * re-attach from the payload restore (progress.txt,
	                          * the blocks.hex frame-106 divergence) */

	if (argc < 2) { fprintf(stderr, "usage: probe_restart game.hex [frames] [frame=bits...] [--batch=1|8|32|64]\n"); return 2; }
	text = read_file(argv[1], &len);
	if (!text) { fprintf(stderr, "cannot read %s\n", argv[1]); return 2; }
	image = malloc(GBUC_FLASH_SIZE);
	if (!image) { fprintf(stderr, "out of memory\n"); return 2; }
	if (ihex_load((const char *)text, len, image, GBUC_FLASH_SIZE, &st) != 0) {
		fprintf(stderr, "load failed: %s\n", st.error);
		return 2;
	}

	for (i = 3u; i < (unsigned)argc; i++) {
		char *eq = strchr(argv[i], '=');
		/* --wfpmax=N: how many calls the leg services (default 8 = setup()'s loadSong). */
		if (!strncmp(argv[i], "--wfpmax=", 9)) {
			wfp_max = (unsigned)atoi(argv[i] + 9);
			continue;
		}
		/* --wfpms=MS: the page operation time the --wfp=on leg charges (0 = write only). */
		if (!strncmp(argv[i], "--wfpms=", 8)) {
			wfp_charge = (unsigned)(strtod(argv[i] + 8, NULL) * 16000.0);
			continue;
		}
		/* --wfp=on|off: the F20 prototype leg (see the header). */
		if (!strncmp(argv[i], "--wfp=", 6)) {
			if (!strcmp(argv[i] + 6, "on"))
				wfp_on = 1;
			else if (!strcmp(argv[i] + 6, "off"))
				wfp_on = 0;
			else {
				fprintf(stderr, "--wfp=on|off\n");
				return 2;
			}
			printf("wfp: probe-side write_flash_page at flash word 0x%X = %s\n",
			       WFP_ENTRY_WORD, wfp_on ? "ON" : "off");
			continue;
		}
		/* --pokeflash=WORD=VAL: two '=' in one argument, parsed before the generic eq logic. */
		if (!strncmp(argv[i], "--pokeflash=", 12)) {
			char *sep = strchr(argv[i] + 12, '=');

			if (!sep || n_pokesf >= POKE_MAX) {
				fprintf(stderr, "--pokeflash=WORD=VAL[,...] (hex word, max %u)\n", POKE_MAX);
				return 2;
			}
			pokesf[n_pokesf].word = (uint16_t)strtoul(argv[i] + 12, NULL, 0);
			pokesf[n_pokesf].val = (uint16_t)strtoul(sep + 1, NULL, 16);
			n_pokesf++;
			continue;
		}
		/* --poke=ADDR=VAL: two '=' in one argument, so parse it before the generic eq logic. */
		if (!strncmp(argv[i], "--poke=", 7)) {
			char *sep = strchr(argv[i] + 7, '=');

			if (!sep || n_pokes >= POKE_MAX) {
				fprintf(stderr, "--poke=ADDR=VAL (ADDR hex/dec, VAL byte; max %u)\n", POKE_MAX);
				return 2;
			}
			pokes[n_pokes].addr = (uint16_t)strtoul(argv[i] + 7, NULL, 0);
			pokes[n_pokes].val = (uint8_t)strtoul(sep + 1, NULL, 16);   /* hex, see --pokeframe1= */
			n_pokes++;
			continue;
		}

		if (!strncmp(argv[i], "--pcall=", 8))
			pcall = (unsigned)atoi(argv[i] + 8);

		if (!strncmp(argv[i], "--spdrstream=", 13))
			spdr_stream_max = (unsigned)atoi(argv[i] + 13);

		if (!strncmp(argv[i], "--fbnz=", 7)) {
			const char *p = argv[i] + 7;

			fbnz_lo = (unsigned)strtoul(p, (char **)&p, 0);
			if (*p == ',')
				fbnz_hi = (unsigned)strtoul(p + 1, NULL, 0);
			continue;
		}

		if (!strncmp(argv[i], "--pokeframe2=", 13)) {
			char *p = argv[i] + 13;

			while (*p && n_pokes3 < POKE_MAX) {
				char *sep = strchr(p, '=');

				if (!sep)
					break;
				pokes3[n_pokes3].addr = (uint16_t)strtoul(p, (char **)&p, 0);
				pokes3[n_pokes3].val = (uint8_t)strtoul(sep + 1, (char **)&p, 16);
				n_pokes3++;
				if (*p == ',')
					p++;
			}
			continue;
		}

		if (!strncmp(argv[i], "--pokeframe1=", 13)) {
			char *p = argv[i] + 13;

			while (*p && n_pokes2 < POKE_MAX) {
				char *sep = strchr(p, '=');

				if (!sep)
					break;
				pokes2[n_pokes2].addr = (uint16_t)strtoul(p, (char **)&p, 0);
				/* base 16 for the VALUE: with base 0, strtoul("8A") reads the digit 8 and
				 * stops on 'A', which silently yields 08 followed by a bogus 0x000 entry. */
				pokes2[n_pokes2].val = (uint8_t)strtoul(sep + 1, (char **)&p, 16);
				n_pokes2++;
				if (*p == ',')
					p++;   /* consume the separator HERE: strtoul already stopped on it */
			}
			continue;
		}

		if (!strncmp(argv[i], "--settings=", 11)) {			if (!strcmp(argv[i] + 11, "defaults")) g_settings_page = 1;
			else if (!strcmp(argv[i] + 11, "erased")) g_settings_page = 0;
			else fprintf(stderr, "--settings= wants defaults or erased\n");
			continue;
		}
		if (!strncmp(argv[i], "--rwcap=", 8)) {
			rw_cap = (unsigned)atoi(argv[i] + 8);
			continue;
		}
		if (!strncmp(argv[i], "--ioforce=", 10)) {
			char *p = argv[i] + 10;

			while (*p && n_ioforce < POKE_MAX) {
				char *sep = strchr(p, '=');

				if (!sep)
					break;
				ioforce[n_ioforce].addr = (uint16_t)strtoul(p, (char **)&p, 0);
				ioforce[n_ioforce].val = (uint8_t)strtoul(sep + 1, (char **)&p, 16);
				n_ioforce++;
				if (*p == ',')
					p++;
			}
			printf("(ioforce: %d SFR write(s) at every frame boundary)\n", (int)n_ioforce);
			continue;
		}
		if (!strncmp(argv[i], "--peek=", 7)) {
			if (sscanf(argv[i] + 7, "%x,%x", &pk_lo, &pk_hi) < 2) {
				fprintf(stderr, "bad --peek (want LO,HI[,EVERY])\n");
				return 2;
			}
			{
				char *c3 = strchr(argv[i] + 7, ',');
				char *c4 = c3 ? strchr(c3 + 1, ',') : NULL;

				if (c4)
					pk_every = (unsigned)atoi(c4 + 1);
				if (pk_every == 0u)
					pk_every = 1u;
				if (pk_hi < pk_lo || pk_hi - pk_lo + 1u > PK_SPAN
				    || pk_hi >= PK_MAX) {
					fprintf(stderr, "--peek: window must be <= %u bytes below 0x%X\n",
						PK_SPAN, PK_MAX);
					return 2;
				}
				pk_have = 1u;
				printf("(peek 0x%X..0x%X every %u frame(s))\n", pk_lo, pk_hi, pk_every);
			}
			continue;
		}
		if (!strncmp(argv[i], "--watchcap=", 11)) {
			pc_watch_cap = (unsigned)atoi(argv[i] + 11);
			continue;
		}
		if (!strcmp(argv[i], "--runframe")) {
			run_frame = 1;
			continue;
		}
		if (!strncmp(argv[i], "--watchfrom=", 12)) {
			watch_from = (unsigned)strtoul(argv[i] + 12, NULL, 0);
			continue;
		}
		if (!strncmp(argv[i], "--watchpc=", 10)) {
			const char *p = argv[i] + 10;

			while (*p && n_pc_watch < PC_WATCH_MAX) {
				char *end;
				unsigned long v = strtoul(p, &end, 0);

				pc_watch[n_pc_watch++] = (uint16_t)v;
				if (*end != ',') break;
				p = end + 1;
			}
			continue;
		}
		if (!strncmp(argv[i], "--pmwin=", 8)) {   /* §F14: LPM window census, e.g. --pmwin=0x600=0x800 */
			const char *q = argv[i] + 8;
			char *e2 = NULL;
			unsigned long lo = strtoul(q, &e2, 0);
			unsigned long hi = 0u;

			if (e2 != NULL && *e2 == '=')
				hi = strtoul(e2 + 1, NULL, 0);
			if (e2 == NULL || *e2 != '=' || hi < lo || hi >= 0x8000u) {
				fprintf(stderr, "bad --pmwin= (use --pmwin=LO=HI, program byte addresses)\n");
				return 2;
			}
			g_pmwin_lo = (uint16_t)lo;
			g_pmwin_hi = (uint16_t)hi;
			continue;
		}
		if (!strncmp(argv[i], "--ywatch", 8)) { y_watch = 1; continue; }
		if (!strncmp(argv[i], "--watchyh", 9)) {
			watch_yh = argv[i][9] == '=' ? (unsigned)strtoul(argv[i] + 10, NULL, 0) : 0u;
			have_watch_yh = 1;
			continue;
		}
		if (!strncmp(argv[i], "--stackshadow", 13)) {
			stack_shadow = argv[i][13] == '=' ? (unsigned)atoi(argv[i] + 14) : 200u;
			continue;
		}
		if (!strncmp(argv[i], "--pcstats=", 10)) {
			pcs_from = (unsigned)strtoul(argv[i] + 10, NULL, 0);
			{
				const char *c2 = strchr(argv[i] + 10, ',');

				pcs_to = c2 ? (unsigned)strtoul(c2 + 1, NULL, 0) : pcs_from;
			}
			continue;
		}
		if (!strncmp(argv[i], "--ctxhits=", 9)) {
			ctx_hits = (unsigned)strtoul(argv[i] + 9, NULL, 0);
			continue;
		}
		if (!strncmp(argv[i], "--ctxat=", 8)) {
			ctx_at = (unsigned)strtoul(argv[i] + 8, NULL, 0);
			continue;
		}
		if (!strncmp(argv[i], "--ctxring=", 10)) {
			ctx_cap = (unsigned)strtoul(argv[i] + 10, NULL, 0);
			if (ctx_cap > CTX_RING) ctx_cap = CTX_RING;
			continue;
		}
		if (!strncmp(argv[i], "--ramwatch=", 11)) {
			const char *q = argv[i] + 11;
			char *e2 = NULL;
			unsigned long lo = strtoul(q, &e2, 0);
			unsigned long hi;

			if (e2 == NULL || *e2 != ',') {
				fprintf(stderr, "bad --ramwatch= (use --ramwatch=LO,HI[,VAL])\n");
				return 2;
			}
			hi = strtoul(e2 + 1, &e2, 0);
			if (hi > 0x8FFu || hi < lo) {
				fprintf(stderr, "bad --ramwatch= range\n");
				return 2;
			}
			rw_lo = (unsigned)lo;
			rw_hi = (unsigned)hi;
			rw_have = 1u;
			if (*e2 == ',') {
				rw_val = (unsigned)strtoul(e2 + 1, NULL, 0);
				rw_have_val = 1u;
			}
			continue;
		}
		if (!strncmp(argv[i], "--ytrace", 8)) {
			g_ytrace = argv[i][8] == '=' ? (unsigned)strtoul(argv[i] + 9, NULL, 0) : 400u;
			continue;
		}
		if (!strncmp(argv[i], "--yset=", 7)) {
			g_yset = (unsigned)strtoul(argv[i] + 7, NULL, 0);
			continue;
		}
		if (!strncmp(argv[i], "--watchy=", 9)) { watch_y = (unsigned)strtoul(argv[i] + 9, NULL, 0); continue; }
		if (!strncmp(argv[i], "--watchyhcap=", 13)) {
			yh_cap = (unsigned)strtoul(argv[i] + 13, NULL, 0);
			continue;
		}
	if (!strncmp(argv[i], "--savedir=", 10)) { save_dir = argv[i] + 10; continue; }
	if (!strncmp(argv[i], "--sdimg=", 8)) { sd_img = argv[i] + 8; continue; }
	if (!strncmp(argv[i], "--sd=", 5)) {
		sd_on = (strcmp(argv[i] + 5, "off") == 0) ? 0 : 1;
		continue;
	}
		if (!strncmp(argv[i], "--state=", 8)) { state_file = argv[i] + 8; continue; }
		if (!strncmp(argv[i], "--restore=", 10)) { restore_file = argv[i] + 10; continue; }
		if (!strncmp(argv[i], "--stateframe=", 13)) { stateframe = (unsigned)atoi(argv[i] + 13); continue; }
		if (!strcmp(argv[i], "--panelhash")) { panelhash = 1u; continue; }
		if (!strncmp(argv[i], "--batch=", 8)) { g_batch = atoi(argv[i] + 8); continue; }
		if (!strncmp(argv[i], "--loader=", 9)) {
			g_loader = (strcmp(argv[i] + 9, "off") == 0) ? 0 : 1;
			continue;
		}
		if (!strncmp(argv[i], "--dcsource=", 11)) {
			const char *d = argv[i] + 11;

			g_dcsource = (int)((d[0] == 'd' && d[1] == '5') ? GBUC_LCD_DC_PORTD5 :
							(d[0] == 'd' && d[1] == '0') ? GBUC_LCD_DC_PORTD0 :
							(d[0] == 'd' && d[1] == '6') ? GBUC_LCD_DC_PORTD6 :
							GBUC_LCD_DC_PORTC);
			continue;
		}
		if (!strncmp(argv[i], "--spwatch=", 10)) {
			unsigned wlo = 0u, whi = 0u;

			if (sscanf(argv[i] + 10, "%x,%x", &wlo, &whi) != 2) {
				fprintf(stderr, "bad --spwatch (want LO,HI, hex)\n");
				return 2;
			}
			sp_watch_lo = (uint16_t)wlo;
			sp_watch_hi = (uint16_t)whi;
			printf("(SP window 0x%03X..0x%03X, sampled per instruction)\n",
			       sp_watch_lo, sp_watch_hi);
			continue;
		}
		if (!strncmp(argv[i], "--spstats", 9)) {
			sp_stats_n = argv[i][9] == '=' ? (unsigned)atoi(argv[i] + 10) : 10u;
			continue;
		}
		if (!strcmp(argv[i], "--nohooksattach")) { no_hooks_attach = 1; continue; }
		if (!strncmp(argv[i], "--dumpwild", 10)) { dump_wild = 1; continue; }
		if (!strncmp(argv[i], "--stream=", 9)) {
			if (sscanf(argv[i] + 9, "%u,%u", &stream_from, &stream_to) != 2) {
				fprintf(stderr, "bad --stream (want from,to)\n");
				return 2;
			}
			printf("(event stream for frames %u..%u)\n", stream_from, stream_to);
			continue;
		}
		if (!strncmp(argv[i], "--pcset=", 8)) {
			const char *p = argv[i] + 8;
			const char *c1 = strchr(p, ','), *c2 = c1 ? strchr(c1 + 1, ',') : NULL;
			char name[512];
			size_t n;
			if (!c1 || !c2) {
				fprintf(stderr, "bad --pcset (want FILE,from,to)\n");
				return 2;
			}
			n = (size_t)(c1 - p);
			if (n >= sizeof name)
				n = sizeof name - 1;
			memcpy(name, p, n);
			name[n] = '\0';
			pcset_from = (unsigned)atoi(c1 + 1);
			pcset_to = (unsigned)atoi(c2 + 1);
			pcset_fp = fopen(name, "w");
			if (!pcset_fp) {
				perror(name);
				return 2;
			}
			printf("(pc set -> %s, frames %u..%u)\n", name, pcset_from, pcset_to);
			continue;
		}
		if (!strncmp(argv[i], "--deep=", 7)) {
			deep_watch = (unsigned)strtoul(argv[i] + 7, NULL, 0);
			printf("(deep-stack watch below 0x%X)\n", deep_watch);
			continue;
		}
		if (!strncmp(argv[i], "--watchaddr=", 12)) {
			const char *p = argv[i] + 12;

			while (*p && n_addr_watch < ADDR_WATCH_MAX) {
				char *end;
				unsigned long v = strtoul(p, &end, 0);

				addr_watch[n_addr_watch++] = (uint16_t)v;
				addr_prev[n_addr_watch - 1u] = 0xFFFFFFFFu;   /* force a first line */
				if (*end != ',') break;
				p = end + 1;
			}
			printf("(watching %u SRAM words for changes, per instruction)\n",
			       n_addr_watch);
			continue;
		}
		if (!strncmp(argv[i], "--findptr=", 10)) {
			findptr = (unsigned)strtoul(argv[i] + 10, NULL, 0);
			have_findptr = 1;
			printf("(scanning SRAM each frame for the 16-bit value 0x%04X)\n", findptr);
			continue;
		}
		if (!strncmp(argv[i], "--watchframe=", 13)) {
			sp_watch_frame = (unsigned)atoi(argv[i] + 13);
			printf("(logging every guest SPL/SPH write in frame %u)\n", sp_watch_frame);
			continue;
		}
		unsigned frame, bits;

		if (!eq) { fprintf(stderr, "bad mask %s (want frame=bits)\n", argv[i]); return 2; }
		frame = (unsigned)atoi(argv[i]);
		bits = (unsigned)strtoul(eq + 1, NULL, 0);
		add_press(frame, bits);
	}
	if (n_presses == 0u) {   /* the reported case: title shown, then A */
		add_press(30u, 1u << GBUC_PAD_A);
		add_press(42u, 0u);
	}

	gbuc_board_init(&b);
	set_batch(&b.ctx, "boot");
	/* The page written at load = the machine retro_load_game() builds on tg5040; it survives
	 * gbuc_board_reset() (it is flash-side), same as in tests/smoke.c:291-296. */
	if (g_settings_page)
		gbuc_board_set_settings_page(&b, gbuc_settings_defaults);
	if (g_loader >= 0)   /* --loader=shim|off: the §12 OD-10 axis, applied per image at the load below */
		b.loader_shim = g_loader;
	gbuc_board_load_flash(&b, image, GBUC_FLASH_SIZE);
	printf("knob: loader=%s (board field=%s, flash word 0x3FFE = 0x%04X) dc_source=%s batch=%d\n",
	       g_loader < 0 ? "default" : (g_loader ? "shim" : "off"),
	       b.loader_shim ? "shim" : "off",   /* the field only: gbuc_board_loader_shim() APPLIES the shim, it is not a getter */
	       (unsigned)b.ctx.flash[0x3FFE],
	       g_dcsource < 0 ? "default" : (g_dcsource == (int)GBUC_LCD_DC_PORTC ? "PC2" :
		     (g_dcsource == (int)GBUC_LCD_DC_PORTD5 ? "PD5" :
		      (g_dcsource == (int)GBUC_LCD_DC_PORTD0 ? "PD0" : "PD6"))),
	       g_batch ? g_batch : (int)GBUC_STEP_BATCH);
	/* GBUC_LPM_OVERFLASH=0|1|2 (sim-flaws §F16): what a program-memory read at Z >= 0x8000
	 * answers — 0 wraps mod 32 KB (shipped default), 1 answers 0xFF (erased, golden's answer),
	 * 2 answers 0x00 (hardware: above FLASHEND reads zero). Env-read here, not in the engine's
	 * hot path; unset leaves the shipped machine untouched. */
	{
		const char *ov = getenv("GBUC_LPM_OVERFLASH");
		if (ov != NULL)
			b.ctx.lpm_overflash = (uint8_t)atoi(ov);
		fprintf(stderr, "census: lpm_overflash=%u (env '%s')\n",
			(unsigned)b.ctx.lpm_overflash, ov ? ov : "unset");
	}


	(void)gbuc_eeprom_file_open(gbuc_board_eeprom(&b), &b.ctx, save_dir, argv[1]);
	/* plan2-port §4 P4b, doc/sdcard.md: --sdimg= is the probe's card slot. tg5040 has no
	 * stdin, so the path can only come from argv; in the core the same file is
	 * <save dir>/SDCARD.IMG (src/libretro.c's sd_file_open). --sd=off is plan.md §6.7's
	 * measuring stick: the model publishes nothing and MISO stays 0xFF.
	 * ORDER MATTERS, measured 2026-12-06: gbuc_sd_set_path() ends in gbuc_sd_reset(), which re-seeds
	 * `enabled` from GBUC_SD_ENABLED (src/sd.c:476), so a --sd=off applied BEFORE the path was silently
	 * re-enabled and the "no card" side measured the card side. The path goes first, the switch second. */
	{
		int sd_r = gbuc_sd_set_path(gbuc_board_sd(&b), sd_img);
		if (sd_on >= 0)
			gbuc_sd_set_enabled(gbuc_board_sd(&b), sd_on);
		fprintf(stderr, "census: sd %s (enabled=%d, blocks=%u)\n",
			sd_r == 1 ? "image open" : (sd_r == 0 ? "no --sdimg= (no card)" : "refused"),
			gbuc_sd_enabled(gbuc_board_sd(&b)), (unsigned)gbuc_sd_blocks(gbuc_board_sd(&b)));
	}
	/* --pokeflash=: overwrite flash words after the load/shim/settings (probe-only, header). */
	for (i = 0u; i < n_pokesf; i++) {
		if (pokesf[i].word < GBUC_FLASH_WORDS)
			b.ctx.flash[pokesf[i].word] = pokesf[i].val;
		printf("pokeflash: word 0x%04X = 0x%04X\n", pokesf[i].word,
		       (unsigned)b.ctx.flash[pokesf[i].word]);
	}
	/* --poke=: seed guest RAM after the flash decode, before frame 0 (probe-only, see the header). */
	for (i = 0u; i < n_pokes; i++) {
		gbuc_mem_write(&b.ctx, pokes[i].addr, pokes[i].val);
		printf("poke: 0x%03X = %02X (now %02X)\n", pokes[i].addr, pokes[i].val,
		       gbuc_mem_read(&b.ctx, pokes[i].addr));
	}
	if (spdr_stream_max)
		gbuc_bus_attach_write(&b.ctx, GBUC_IO_SPDR, spdr_write, NULL);
	gbuc_bus_attach_write(&b.ctx, GBUC_SPL, sp_write, NULL);
	gbuc_bus_attach_write(&b.ctx, GBUC_SPH, sp_write, NULL);
	gbuc_cpu_census_reset();   /* plan2-port §3 P0.5: the census covers the run below only */
	printf("loaded %s: %u records, %u bytes 0x%04X..0x%04X, crc=%08X\n", argv[1],
	       st.data_records, st.bytes_written, st.min_addr, st.max_addr, (unsigned)st.crc32);
	printf("(guest SPL/SPH writes are logged with their PC; the reset-vector landing is\n"
	       " reported with the instruction that caused it)\n");
	if (stack_shadow)
		shadow = (unsigned)b.ctx.sp, shadow_init = 1u;

	/* §F16 census switches: set LAST, immediately before the measured loop — every reset in this
	 * probe runs gbuc_ctx_reset(), which zeroes them if they are set earlier. */
	{
		const char *ov = getenv("GBUC_LPM_OVERFLASH");
		const char *pm = getenv("GBUC_PM_CENSUS");

		if (ov != NULL)
			b.ctx.lpm_overflash = (uint8_t)atoi(ov);
		if (pm != NULL)
			b.ctx.pm_census = (uint8_t)atoi(pm);
		if (g_dcsource >= 0)   /* §F17: the panel's D/C line, set LAST (a mid-run RST re-seeds it, as it does the census switches) */
			b.lcd.dc_source = (uint8_t)g_dcsource;
		if (g_pmwin_hi >= g_pmwin_lo) {   /* implies the census on: a window with no census is meaningless */
			b.ctx.pm_census = 1u;
			b.ctx.pm_win_lo = g_pmwin_lo;
			b.ctx.pm_win_hi = g_pmwin_hi;
		}
	}

	sp_fr_min = 0xFFFFu, sp_fr_max = 0u;   /* --spwatch: the per-frame min/max seeds */

	for (f = 0u; f < frames; f++) {
		uint64_t budget = GBUC_CYCLES_PER_FRAME;
		unsigned irq_frame = 0u, vec[40];
		unsigned fsp_min = 0xFFFu, fsp_max = 0u;

		frame_now = f;
		memset(vec, 0, sizeof(vec));

		/* The save point is the state AFTER frame `stateframe` ran, so the replay
		 * resumes AFTER that frame too: restoring at the top of frame stateframe
		 * would run that frame twice and shift the streams by one frame. */
		if (restore_file != NULL && f == stateframe + 1u) {
			static uint8_t inbuf[65536];
			struct gbuc_state_refusal why;
			FILE *rf = fopen(restore_file, "rb");
			size_t got = 0u;

			if (rf == NULL) {
				printf("!! cannot read the state %s\n", restore_file);
				return 2;
			}
			got = fread(inbuf, 1u, sizeof(inbuf), rf);
			fclose(rf);
			if (!gbuc_state_deserialize(&b, inbuf, got, st.crc32, st.size, &why)) {
				char msg[256];

				gbuc_state_refusal_message(&why, msg, sizeof(msg));
				printf("!! restore at frame %u refused: %s\n", f, msg);
				return 2;
			}
			if (!no_hooks_attach) {
				gbuc_board_hooks_attach(&b);   /* the payload carries no pointers */
			}
			gbuc_eeprom_file_sync(gbuc_board_eeprom(&b), &b.ctx, save_dir, argv[1]);
			printf("state: restored %zu B at frame %u (fnv1a 0x%08X, PC=0x%04X, "
			       "cycles=%llu, hooks re-attached)\n", got, f,
			       (unsigned)gbuc_state_fnv1a(inbuf, got), (unsigned)b.ctx.pc,
			       (unsigned long long)b.ctx.cycles);
		}
		gbuc_keys_update(&keys, pad_at(f), 0, 0);
		gbuc_board_set_keys(&b, &keys);
		for (i = 0u; i < n_ioforce; i++)
			b.ctx.io[ioforce[i].addr] = ioforce[i].val;

		if (run_frame) {
			/* the board's own frame path: gbuc_cpu_run() with ctx->step_batch honoured, the
			 * path the shipped console and tests/board_test stage 11 run. */
			(void)gbuc_board_run_frame(&b);
			budget = 0u;
			goto frame_end;
		}
		while (budget > 0u && !b.ctx.halted) {
			uint64_t used;
			uint16_t before = (uint16_t)(b.ctx.pc % GBUC_FLASH_WORDS);
			uint16_t op = b.ctx.flash[before];
			uint16_t y_before = GBUC_Y(&b.ctx);
			uint16_t x_before = GBUC_X(&b.ctx), z_before = GBUC_Z(&b.ctx);
			int irq;

			if (sp_watch_hi != 0u || sp_stats_n != 0u)
				sp_sample((uint16_t)(b.ctx.sp & GBUC_SP_MASK));

			/* --wfp=: the guest's icall lands on word 0x3FFD (Gamebuino.h:34 = 0x7ffa/2). On a
			 * real console that word is the bootloader's jump table; GBUC ships no bootloader
			 * (plan.md §12 OD-11), so this leg IS the routine's body: read the args the real body
			 * reads (page byte address in r25:r24, SRAM buffer in r23:r22), erase the 128-byte
			 * page, copy the buffer in, charge the internal write time with the timers running.
			 * The RETURN is deliberately NOT faked: PC stays on 0x3FFD and the next step executes
			 * the word there, so combine it with --pokeflash=0x3FFD=0x9508 and the CORE's own ret
			 * pops the return address (a hand-written pop here is F13/F14/F18 class). Dev-only:
			 * nothing in src/ reads it. */
			if (wfp_on && before == WFP_ENTRY_WORD) {
				uint16_t page = (uint16_t)((GBUC_R(&b.ctx, 25) << 8) | GBUC_R(&b.ctx, 24)) & 0xFF80u;
				uint16_t buf  = (uint16_t)((GBUC_R(&b.ctx, 23) << 8) | GBUC_R(&b.ctx, 22));
				uint16_t retw;
				unsigned k;

				if (wfp_calls >= wfp_max) {
					printf("wfp: leg OFF at call %u (--wfpmax=N), PC=0x%04X page=0x%04X\n",
					       wfp_calls, before, page);
					wfp_on = 0;
					goto wfp_done;
				}
				/* A raw stack PEEK, labelled as such: the bytes at SP-1..SP. The watch line's
				 * ret2/ret3 are two candidate decodings and this machine's pop is neither — use
				 * prev= on --watchpc=0x3FFD to name a caller, that chain is derived from executed
				 * PCs and cannot lie. */
				retw = (uint16_t)((spbyte(&b.ctx, (uint16_t)(b.ctx.sp - 1u)) << 8) |
							spbyte(&b.ctx, (uint16_t)b.ctx.sp));
				if (b.ctx.flash[WFP_ENTRY_WORD] != 0x9508u) {
					printf("wfp: word 0x%X = 0x%04X, not a ret — add --pokeflash=0x%X=0x9508 "
					       "(the core's ret must pop the return); leg OFF\n",
					       WFP_ENTRY_WORD, (unsigned)b.ctx.flash[WFP_ENTRY_WORD], WFP_ENTRY_WORD);
					wfp_on = 0;
					goto wfp_done;
				}
				for (k = 0u; k < 64u; k++)
					b.ctx.flash[(uint16_t)(page / 2u + k)] = 0xFFFFu;   /* page erase */
				for (k = 0u; k < 64u; k++) {
					uint8_t lo = gbuc_mem_read(&b.ctx, (uint16_t)(buf + 2u * k));
					uint8_t hi = gbuc_mem_read(&b.ctx, (uint16_t)(buf + 2u * k + 1u));

					b.ctx.flash[(uint16_t)(page / 2u + k)] = (uint16_t)((hi << 8) | lo);
				}
				b.ctx.cycles += wfp_charge;
				(void)gbuc_timer_update(&b.ctx);
				wfp_calls++; wfp_pages++;
				wfp_cycles += wfp_charge;
				printf("wfp f=%u #%u page=0x%04X buf=0x%04X -> 128 B written, +%u cycles, "
				       "peek[SP-1..SP]=0x%04X (SP=0x%04X)\n",
				       f, wfp_calls, page, buf, wfp_charge, (unsigned)retw, (unsigned)b.ctx.sp);
				budget = (budget > wfp_charge) ? budget - wfp_charge : 0u;
				ring_push(&b.ctx, 0);
				continue;
			}
wfp_done:

			ring_push(&b.ctx, 0);
			if (dump_wild && n_pc_watch && pc_watched(before) && GBUC_Y(&b.ctx) > 0x8FFu
			    && wild_dumps < WILD_DUMP_MAX) {
				wild_dumps++;
				printf("\n** frame %u: PC=0x%04X executes with Y=0x%04X (> RAMEND)\n",
				       f, before, GBUC_Y(&b.ctx));
				dump_tail(ring_n > TAIL ? ring_n - TAIL : 0u, ring_n);
				dump_stack(&b.ctx, "state at this wild-Y entry");
			}
			if (n_pc_watch && frame_now >= watch_from && pc_watched(before) &&
					pc_watch_prints < pc_watch_cap) {
				char stack[40];
				char prev[70];
				unsigned ret2 = 0u, ret3 = 0u;

				/* 8 bytes from SP, space-separated. sprintf with a leading space at
				 * k==0 terminated the string after the first byte, so the caller's
				 * return address (the word at SP+1..SP+2 on a callee's first
				 * instruction) never showed up. Write the pairs and the separators
				 * explicitly. */
				for (int k = 0; k < 8; k++) {
					uint16_t a = (uint16_t)(b.ctx.sp + k);

					sprintf(&stack[k * 3], "%02X",
					        a < GBUC_SRAM_BASE + GBUC_SRAM_SIZE ?
					        gbuc_mem_read(&b.ctx, a) : 0xFFu);
					stack[k * 3 + 2] = ' ';
				}
				stack[8 * 3 - 1] = 0;
				/* The caller, named: a callee's first instruction sees its own return
				 * address on the stack. This core pushes 2 bytes (high then low), real
				 * 12-bit-SP hardware pushes 3 (PCL, PCH, filler at the top), so both
				 * decodings are printed and labelled — read ret2= here, ret3= on a
				 * device log (F14's C-B: which site enters the base-0 callee). */
				/* The 10 PCs that lead to this entry, oldest first: slot 0 is this
				 * instruction, so slot 1 is the instruction that landed here — for a
				 * CALL that is the call site itself, which is what names a caller. */
				for (int k = 9; k >= 1; k--) {
					unsigned idx = (ring_i - (unsigned)k + RING * 2u) % RING;
					unsigned o = (unsigned)(9 - k) * 5u;

					/* sprintf's own NUL would end the string after the first PC,
					 * so write the separator by hand. */
					sprintf(&prev[o], "%04X", ring[idx].pc);
					prev[o + 4u] = ' ';
				}
				prev[9 * 5u - 1u] = 0;
				{
					unsigned s = (unsigned)b.ctx.sp;

					/* This core pushes high first, so the low byte ends at SP:
					 * the return word is (byte[SP+1] << 8) | byte[SP]. */
					ret2 = (spbyte(&b.ctx, s + 1u) << 8) | spbyte(&b.ctx, s);
					ret3 = (spbyte(&b.ctx, s + 1u) << 8) | spbyte(&b.ctx, s + 2u);
				}
				printf("   watch f=%u PC=0x%04X %04X %-8s SP=%04X ret2=%04X ret3=%04X "
				       "X=%04X Y=%04X Z=%04X "
				       "r0:r15=%02X:%02X:%02X:%02X:%02X:%02X:%02X:%02X:%02X:%02X:%02X:%02X:%02X:%02X:%02X:%02X "
				       "r16:r31=%02X:%02X:%02X:%02X:%02X:%02X:%02X:%02X:%02X:%02X:%02X:%02X:%02X:%02X:%02X:%02X "
				       "prev=%s\n",
				       f, before, op, gbuc_cpu_table_mnemonic(op),
				       (unsigned)b.ctx.sp, ret2, ret3,
				       GBUC_X(&b.ctx), GBUC_Y(&b.ctx), GBUC_Z(&b.ctx),
				       GBUC_R(&b.ctx, 0),
				       GBUC_R(&b.ctx, 1),
				       GBUC_R(&b.ctx, 2),
				       GBUC_R(&b.ctx, 3),
				       GBUC_R(&b.ctx, 4),
				       GBUC_R(&b.ctx, 5),
				       GBUC_R(&b.ctx, 6),
				       GBUC_R(&b.ctx, 7),
				       GBUC_R(&b.ctx, 8),
				       GBUC_R(&b.ctx, 9),
				       GBUC_R(&b.ctx, 10),
				       GBUC_R(&b.ctx, 11),
				       GBUC_R(&b.ctx, 12),
				       GBUC_R(&b.ctx, 13),
				       GBUC_R(&b.ctx, 14),
				       GBUC_R(&b.ctx, 15),
				       GBUC_R(&b.ctx, 16),
				       GBUC_R(&b.ctx, 17),
				       GBUC_R(&b.ctx, 18),
				       GBUC_R(&b.ctx, 19),
				       GBUC_R(&b.ctx, 20),
				       GBUC_R(&b.ctx, 21),
				       GBUC_R(&b.ctx, 22),
				       GBUC_R(&b.ctx, 23),
				       GBUC_R(&b.ctx, 24),
				       GBUC_R(&b.ctx, 25),
				       GBUC_R(&b.ctx, 26),
				       GBUC_R(&b.ctx, 27),
				       GBUC_R(&b.ctx, 28),
				       GBUC_R(&b.ctx, 29),
				       GBUC_R(&b.ctx, 30),
				       GBUC_R(&b.ctx, 31),
				       prev);
				pc_watch_prints++;
			}
			if (rw_have) {
				unsigned a2;

				for (a2 = rw_lo; a2 <= rw_hi; a2++)
					rw_snap[a2] = (uint8_t)rw_cell(a2, &b.ctx);
			}
			if (f >= pcs_from && f <= pcs_to)
				pcs_add(before);
			if (ctx_at != 0xFFFFu && ctx_ring_n < CTX_RING) {
				ctx_ring[ctx_i].pc = before;
				ctx_ring[ctx_i].op = op;
				ctx_ring[ctx_i].sreg = b.ctx.sreg;
				ctx_ring[ctx_i].x = GBUC_X(&b.ctx);
				ctx_ring[ctx_i].y = GBUC_Y(&b.ctx);
				ctx_ring[ctx_i].z = GBUC_Z(&b.ctx);
				ctx_ring[ctx_i].sp = (uint16_t)b.ctx.sp;
				ctx_i = (ctx_i + 1u) % CTX_RING;
				ctx_ring_n++;
			}
			if (ctx_at != 0xFFFFu && before == (uint16_t)ctx_at && ctx_printed < ctx_hits) {
				unsigned k, n = ctx_ring_n < ctx_cap ? ctx_ring_n : ctx_cap;

				ctx_printed++;
				printf("ctx window before PC=0x%04X (%u steps, oldest first)\n", ctx_at, n);
				for (k = 0u; k < n; k++) {
					struct ctx_step *cs = &ctx_ring[(ctx_i + CTX_RING - n + k) % CTX_RING];

					printf("  PC=0x%04X %04X %-10s SREG=%02X X=%04X Y=%04X Z=%04X SP=%04X\n",
					       cs->pc, cs->op, gbuc_cpu_table_mnemonic(cs->op), cs->sreg,
					       cs->x, cs->y, cs->z, cs->sp);
				}
			}
			used = gbuc_cpu_step(&b.ctx);
			if (rw_have) {
				unsigned a2;

				for (a2 = rw_lo; a2 <= rw_hi && rw_n < rw_cap; a2++) {
					unsigned v = (unsigned)rw_cell(a2, &b.ctx);

					if (v == rw_snap[a2])
						continue;
					if (rw_have_val && v != rw_val)
						continue;
					rw_n++;
					printf("RW f=%u cell=0x%03X %02X->%02X PC=0x%04X %04X %s "
					       "X=0x%04X Y=0x%04X Z=0x%04X SP=0x%04X\n",
					       f, a2, rw_snap[a2], v, before, op,
					       gbuc_cpu_table_mnemonic(op),
					       (unsigned)GBUC_X(&b.ctx), (unsigned)GBUC_Y(&b.ctx),
					       (unsigned)GBUC_Z(&b.ctx), (unsigned)b.ctx.sp);
					rw_snap[a2] = (uint8_t)v;
				}
			}
			irq = (used == 0u) && !b.ctx.halted;

			/* --watchaddr=: name the instruction that moved a watched SRAM word. */
			if (n_addr_watch && addr_watch_prints < 400u) {
				unsigned k;

				for (k = 0u; k < n_addr_watch; k++) {
					uint16_t a = addr_watch[k];
					uint32_t v = 0u;
					int sh;

					for (sh = 0; sh < 4; sh++)
						v |= (uint32_t)gbuc_mem_read(&b.ctx, (uint16_t)(a + (uint16_t)sh))
						     << (8 * sh);
					if (v == addr_prev[k])
						continue;
					addr_watch_prints++;
					printf("   A f=%u 0x%03X %08X->%08X @pc=0x%04X %s SP=%04X"
					       " Y=%04X Z=%04X\n", f, a, addr_prev[k], v, before,
					       gbuc_cpu_table_mnemonic(op), (unsigned)b.ctx.sp,
					       GBUC_Y(&b.ctx), GBUC_Z(&b.ctx));
					addr_prev[k] = v;
				}
			}
			if (irq) {
				irq_frame++;
				if (b.ctx.pc < 40u) vec[b.ctx.pc]++;
				/* Nesting probe: how deep is the stack when an interrupt is taken?
				 * A real frame ISR entry sits just below the main-loop SP; a run
				 * that keeps taking interrupts with a falling SP is nesting. */
				if ((unsigned)b.ctx.sp < irq_sp_min) {
					irq_sp_min = (unsigned)b.ctx.sp;
					irq_sp_min_pc = before;
				}
				if ((unsigned)b.ctx.sp < 0x700u) irq_deep++;
			}
			if (pcset_fp && f >= pcset_from && f <= pcset_to)
				fprintf(pcset_fp, "%04X\n",
				        (unsigned)(b.ctx.pc % GBUC_FLASH_WORDS));
			if (f >= stream_from && f <= stream_to) {
				uint16_t ev = (uint16_t)(b.ctx.pc % GBUC_FLASH_WORDS);

				if (irq)
					printf("E VT %04X @%04X SP=%04X\n", ev, before, (unsigned)b.ctx.sp);
				else if (op == 0x940Cu)
					printf("E JMP %04X @%04X SP=%04X\n", ev, before, (unsigned)b.ctx.sp);
				else if (op == 0x940Eu)
					printf("E CALL %04X @%04X SP=%04X\n", ev, before, (unsigned)b.ctx.sp);
				else if (op == 0x9508u || op == 0x9518u)
					printf("E %s @%04X SP=%04X\n", op == 0x9508u ? "RET" : "RETI",
					       before, (unsigned)b.ctx.sp);
				else if (op == 0x9401u)
					printf("E IJMP @%04X SP=%04X target=%04X\n", before,
					       (unsigned)b.ctx.sp, ev);
				/* icall is the indirect call: counted but never printed, so the site that
				 * enters a function POINTER was invisible in the stream (F14: the routine
				 * at word 0x22C4 is reached that way). Its ATmega328P encoding is 0x9509
				 * (families.txt/golden); 0x9405, which the old test used, is not a 328P
				 * opcode at all, so the test never fired. */
				else if (op == 0x9509u)
					printf("E ICALL @%04X SP=%04X target=%04X r24:r25=%02X:%02X Y=%04X\n",
					       before, (unsigned)b.ctx.sp, ev,
					       GBUC_R(&b.ctx, 24), GBUC_R(&b.ctx, 25), GBUC_Y(&b.ctx));
			}
			if (op == 0x940Cu) n_jmp++;
			else if (op == 0x940Eu) n_call++;
			/* ret = 0x9508, reti = 0x9518: measured, not remembered. A plain
			 * `avr-gcc -O1` ISR ends in bytes `18 95` (objdump: "reti"), and the
			 * 101STARS image contains 0x9518 twice, 0x95F8 zero times. The old
			 * 0x9500/0x9501 tests matched nothing (the summary said RET=0 in runs
			 * with millions of returns); 0x95F8, which I first "fixed" it to, is the
			 * legacy SPM Z+ word, reserved on the 328P. */
			else if (op == 0x9508u) n_ret++;
			else if (op == 0x9518u) n_reti++;
			else if (op == 0x9401u) n_ijmp++;
			else if (op == 0x9509u) n_icall++;
			/* Register pushes/pops: PUSH = 0x9200..0x921F, POP = 0x9000..0x901F.
			 * With the call/return counts this closes the stack ledger of a run:
			 * net = PUSH - POP - 2*(CALL + ICALL + IRQ) + 2*(RET + RETI), and a
			 * run where the app's register saves are balanced has net = the
			 * interrupt entries alone (each ISR entry pushes, no CALL matches).
			 * F14 needs this number: the pops that restore a frame pointer as
			 * 0x00xx read slots that hold a *counter*, not a saved Y. */
			else if (IS_PUSH(op)) n_push++;
			else if (IS_POP(op)) n_pop++;
			/* --stackshadow=: the probe's own copy of SP, moved only by the stack
			 * instructions. A step where the engine's SP lands somewhere else is
			 * (a) an instruction whose stack effect the engine implements differently,
			 * (b) a guest SPL/SPH write (out/sts/std through a pointer), or (c) an
			 * interrupt entry the leg did not predict. The line says which by naming
			 * the opcode and the SPL/SPH data addresses the store can reach. */
			if (stack_shadow && shadow_init) {
				int delta = 0;
				int known = 1;

				if (irq)                     delta = -2;   /* this core: 2-byte frame */
				else if (IS_PUSH(op))      delta = -1;
				else if (IS_POP(op))       delta = +1;
				else if (op == 0x940Eu || op == 0x9509u || (op & 0xF000u) == 0xD000u)
					                         delta = -2;   /* CALL / ICALL / RCALL */
				else if (op == 0x9508u || op == 0x9518u)
					                         delta = +2;   /* RET / RETI */
				else known = 0;

				if (known) {
					unsigned expect = (shadow + 0x10000u + (unsigned)delta) & 0xFFFu;

					if (expect != ((unsigned)b.ctx.sp & 0xFFFu)) {
						shadow_miss++;
						if (shadow_miss <= stack_shadow) {
							printf("!! frame %u: STACK-SHADOW miss %s PC=0x%04X %04X %s "
							       "shadow=0x%03X engine=0x%03X delta=%d prev=",
							       f, irq ? "(interrupt entry)" : "", before, op,
							       gbuc_cpu_table_mnemonic(op), expect,
							       (unsigned)b.ctx.sp & 0xFFFu, delta);
							print_prev();
							printf(" Y=%04X Z=%04X X=%04X\n", GBUC_Y(&b.ctx),
							       GBUC_Z(&b.ctx), GBUC_X(&b.ctx));
						}
						shadow = (unsigned)b.ctx.sp & 0xFFFu;
					} else {
						shadow = expect;
					}
				} else {
					/* The guest moved SP by itself (an out/sts of SPL/SPH, or a store through a
					 * pointer that landed in data 0x5D/0x5E): resync, count it. */
					if (shadow != ((unsigned)b.ctx.sp & 0xFFFu)) shadow_sp_write++;
					shadow = (unsigned)b.ctx.sp & 0xFFFu;
				}
			}
			budget = (used >= budget) ? 0u : (budget - used);

			{
				uint16_t after = (uint16_t)(b.ctx.pc % GBUC_FLASH_WORDS);

				if (after < VECTOR_WORDS && before >= VECTOR_WORDS && !irq) {
					events++;
					if (events == 1u) {
						event_frame = f;
						event_pc = after;
						printf("\n!! frame %u: PC 0x%04X -> 0x%04X by opcode %04X (%s), SP=%04X\n",
						       f, before, after, op, gbuc_cpu_table_mnemonic(op),
						       (unsigned)b.ctx.sp);
						dump_tail(ring_n > TAIL ? ring_n - TAIL : 0u, ring_n);
						dump_stack(&b.ctx, "machine state at the first reset-area landing");
					}
				}
			}

			/* The frame pointer (GCC AVR uses Y) must live in SRAM. A Y above
			 * RAMEND means the frame pointer itself is garbage, and every
			 * ldd/std/push-pair around it then reads/writes the wrong bytes.
			 * One line per frame (the first transition into the wild), capped, so a
			 * long run shows when the wild Y starts instead of the 12 first ones. */
			/* The other half of the same question: Y below SRAM (data 0x00..0xFF is
			 * the register file + I/O window, RAMSTART is 0x100). A frame pointer
			 * there means the app's object pointer lost its high byte, and every
			 * std around it lands on a register. F14: Y = 0x00DB in 101STARS. */
			if (have_watch_yh && (GBUC_Y(&b.ctx) >> 8) == watch_yh &&
			    (y_before >> 8) != watch_yh && yh_events < yh_cap) {
				yh_events++;
				printf("!! frame %u: Y HIGH 0x%02X -> 0x%02X by PC=0x%04X %04X %s: "
				       "Y=0x%04X (was 0x%04X) SP=0x%04X X=0x%04X Z=0x%04X r24:r25=%02X:%02X prev=",
				       f, (unsigned)(y_before >> 8), (unsigned)(GBUC_Y(&b.ctx) >> 8),
				       before, op, gbuc_cpu_table_mnemonic(op), GBUC_Y(&b.ctx), y_before,
				       (unsigned)b.ctx.sp, GBUC_X(&b.ctx), GBUC_Z(&b.ctx),
				       GBUC_R(&b.ctx, 24), GBUC_R(&b.ctx, 25));
				print_prev();
				printf("\n");
			}
			if (watch_y && GBUC_Y(&b.ctx) == watch_y && y_before != watch_y && y_exact < 40u) {
				y_exact++;
				printf("!! frame %u: Y SET to 0x%04X (was 0x%04X) by PC=0x%04X %04X %s: "
				       "SP=0x%04X X=%04X Z=%04X r24:r25=%02X:%02X prev=",
				       f, GBUC_Y(&b.ctx), y_before, before, op, gbuc_cpu_table_mnemonic(op),
				       (unsigned)b.ctx.sp, GBUC_X(&b.ctx), GBUC_Z(&b.ctx),
				       GBUC_R(&b.ctx, 24), GBUC_R(&b.ctx, 25));
				print_prev();
				printf("\n");
			}
			if (g_ytrace != 0u && GBUC_Y(&b.ctx) != y_before && g_ytrace_n < g_ytrace) {
				g_ytrace_n++;
				printf("Y f=%u PC=0x%04X %04X %s: 0x%04X -> 0x%04X  X=0x%04X Z=0x%04X SP=0x%04X\n",
				       f, before, op, gbuc_cpu_table_mnemonic(op), (unsigned)y_before,
				       (unsigned)GBUC_Y(&b.ctx), (unsigned)GBUC_X(&b.ctx),
				       (unsigned)GBUC_Z(&b.ctx), (unsigned)b.ctx.sp);
			}
			if (g_yset != 0u && GBUC_Y(&b.ctx) == (uint16_t)g_yset && y_before != (uint16_t)g_yset
			    && g_yset_n < 24u) {
				g_yset_n++;
				printf("** Y := 0x%04X (was 0x%04X) at PC=0x%04X %04X %s  f=%u  "
				       "X 0x%04X->0x%04X  Z 0x%04X->0x%04X  SP=0x%04X  "
				       "r24:r25=%02X:%02X r26:r27=%02X:%02X r30:r31=%02X:%02X\n",
				       (unsigned)GBUC_Y(&b.ctx), (unsigned)y_before, before, op,
				       gbuc_cpu_table_mnemonic(op), f,
				       (unsigned)x_before, (unsigned)GBUC_X(&b.ctx),
				       (unsigned)z_before, (unsigned)GBUC_Z(&b.ctx),
				       (unsigned)b.ctx.sp,
				       GBUC_R(&b.ctx,24), GBUC_R(&b.ctx,25),
				       GBUC_R(&b.ctx,26), GBUC_R(&b.ctx,27),
				       GBUC_R(&b.ctx,30), GBUC_R(&b.ctx,31));
			}
			if (y_watch && GBUC_Y(&b.ctx) < GBUC_SRAM_BASE && y_before >= GBUC_SRAM_BASE) {
				y_bad_total++;
				if (y_low_events < 300u) {
					y_low_events++;
					printf("!! frame %u: Y (frame pointer) = 0x%04X (< 0x100, was 0x%04X) after "
					       "PC=0x%04X %04X %s: SP=0x%04X X=%04X Z=%04X r24:r25=%02X:%02X\n",
					       f, GBUC_Y(&b.ctx), y_before, before, op,
					       gbuc_cpu_table_mnemonic(op), (unsigned)b.ctx.sp,
					       GBUC_X(&b.ctx), GBUC_Z(&b.ctx),
					       GBUC_R(&b.ctx, 24), GBUC_R(&b.ctx, 25));
					if (y_low_events == 300u)
						printf("   (Y-below-SRAM log capped at 300 entries)\n");
				}
			}
			if (y_watch && GBUC_Y(&b.ctx) > 0x8FFu && y_before <= 0x8FFu) {
				y_bad_total++;
				if (y_bad_events < 40u) {
					y_bad_events++;
					printf("!! frame %u: Y (frame pointer) = 0x%04X (was 0x%04X) after PC=0x%04X "
					       "%04X %s: SP=0x%04X X=%04X Z=%04X\n", f, GBUC_Y(&b.ctx), y_before,
					       before, op, gbuc_cpu_table_mnemonic(op), (unsigned)b.ctx.sp,
					       GBUC_X(&b.ctx), GBUC_Z(&b.ctx));
					if (y_bad_events == 40u)
						printf("   (Y-out-of-SRAM log capped at 40 entries)\n");
				}
			}
			if ((b.ctx.sp & 0xFFFu) < sp_min) sp_min = (unsigned)b.ctx.sp;
			/* Where does the stack go deep? Log the instruction that takes SP
			 * below the watch level, so the deep code region is named. */
			if ((unsigned)b.ctx.sp < deep_watch && n_deep < DEEP_MAX) {
				n_deep++;
				if (n_deep <= 24u)
					printf("   deep f=%u PC=0x%04X %04X %-9s SP=%04X X=%04X Y=%04X Z=%04X\n",
					       f, before, op, gbuc_cpu_table_mnemonic(op),
					       (unsigned)b.ctx.sp, GBUC_X(&b.ctx), GBUC_Y(&b.ctx), GBUC_Z(&b.ctx));
			}
			if ((b.ctx.sp & 0xFFFu) > sp_max) sp_max = (unsigned)b.ctx.sp;
			if ((b.ctx.sp & 0xFFFu) < fsp_min) fsp_min = (unsigned)b.ctx.sp;
			if ((b.ctx.sp & 0xFFFu) > fsp_max) fsp_max = (unsigned)b.ctx.sp;
			if ((b.ctx.sp & 0xFFFu) > 0x8FFu && sp_out_events < 12u) {
				sp_out_events++;
				if (sp_out_events == 1u) {
					sp_out_frame = f;
					sp_watch_frame = f;   /* the hook now logs this frame's SP moves */
					printf("\n!! frame %u: SP left SRAM at PC=0x%04X opcode %04X (%s): "
					       "SP=0x%04X (RAMEND=0x8FF)\n", f, before, op,
					       gbuc_cpu_table_mnemonic(op), (unsigned)b.ctx.sp);
					dump_tail(ring_n > TAIL ? ring_n - TAIL : 0u, ring_n);
					dump_stack(&b.ctx, "machine state when SP first left SRAM");
				}
			}
		}
frame_end:
		;
		b.frames_ran++;
		if (fbnz_hi >= fbnz_lo && fbnz_hi) {
			unsigned nz = 0u, sum = 0u, first = 0u, last = 0u, a;

			for (a = fbnz_lo; a <= fbnz_hi; a++) {
				const uint8_t v = (a >= GBUC_SRAM_BASE && a < GBUC_SRAM_BASE + GBUC_SRAM_SIZE)
					? b.ctx.sram[a - GBUC_SRAM_BASE] : 0u;

				if (v) { nz++; sum += v; if (!first) first = a; last = a; }
			}
			printf("   fbnz f=%u 0x%X..0x%X nz=%u sum=%u first=0x%X last=0x%X\n",
			       (unsigned)b.frames_ran - 1u, fbnz_lo, fbnz_hi, nz, sum, first, last);
		}
		if (n_pokes2 && b.frames_ran == 1u) {
			for (i = 0u; i < n_pokes2; i++) {
				gbuc_mem_write(&b.ctx, pokes2[i].addr, pokes2[i].val);
				printf("pokeframe1: 0x%03X = %02X (now %02X)\n", pokes2[i].addr, pokes2[i].val,
				       gbuc_mem_read(&b.ctx, pokes2[i].addr));
			}
		}
		if (n_pokes3 && b.frames_ran == 2u) {
			for (i = 0u; i < n_pokes3; i++) {
				gbuc_mem_write(&b.ctx, pokes3[i].addr, pokes3[i].val);
				printf("pokeframe2: 0x%03X = %02X (now %02X)\n", pokes3[i].addr, pokes3[i].val,
				       gbuc_mem_read(&b.ctx, pokes3[i].addr));
			}
		}
		(void)gbuc_eeprom_maybe_flush(gbuc_board_eeprom(&b), &b.ctx);   /* the ~10 s tick */

		/* --findptr=: where does this 16-bit value live in SRAM right now?
		 * Locate a pointer variable without knowing its address: scan the whole
		 * SRAM for the little-endian pair and print the set when it changes.
		 * Then feed the reported address to --watchaddr= to name the write. */
		if (have_findptr) {
			static unsigned last[24];
			static unsigned nlast, printed;
			unsigned now[24], n = 0u, same = nlast, a;

			for (a = GBUC_SRAM_BASE; a + 1u < GBUC_SRAM_BASE + GBUC_SRAM_SIZE && n < 24u; a++) {
				const uint8_t *s = &b.ctx.sram[a - GBUC_SRAM_BASE];

				if (((unsigned)s[1] << 8 | s[0]) == findptr)
					now[n++] = a;
			}
			for (i = 0u; i < n && i < nlast; i++)
				if (now[i] != last[i])
					same = 0u;
			if (n != nlast)
				same = 0u;
			if (!same && printed < 40u) {
				printed++;
				printf("   P f=%3u 0x%04X at", f, findptr);
				for (i = 0u; i < n; i++)
					printf(" 0x%03X", now[i]);
				printf("  (%u site%s)\n", n, n == 1u ? "" : "s");
			}
			for (i = 0u; i < n; i++)
				last[i] = now[i];
			nlast = n;
		}

		if (state_file != NULL && f == stateframe) {
			static uint8_t outbuf[65536];
			size_t n = gbuc_state_serialize(&b, outbuf, sizeof(outbuf), st.crc32, st.size);
			FILE *wf = fopen(state_file, "wb");

			if (n == 0u || wf == NULL) {
				printf("!! cannot write the state %s (bytes=%zu)\n", state_file, n);
				return 2;
			}
			if (fwrite(outbuf, 1u, n, wf) != n) {
				fclose(wf);
				printf("!! short write of %s\n", state_file);
				return 2;
			}
			fclose(wf);
			printf("state: wrote %zu B at frame %u (GBUC_STATE_FLASH=%d, version %u, "
			       "fnv1a 0x%08X, PC=0x%04X, cycles=%llu, lit=%u)\n", n, f,
			       GBUC_STATE_FLASH, GBUC_STATE_VERSION,
			       (unsigned)gbuc_state_fnv1a(outbuf, n), (unsigned)b.ctx.pc,
			       (unsigned long long)b.ctx.cycles,
			       (unsigned)gbuc_lcd_lit_pixels(&b.lcd));
		}

		if (f >= pcs_from && f <= pcs_to) {
			unsigned pi, top[10];
			uint32_t topn[10];

			for (pi = 0u; pi < 10u; pi++) { top[pi] = 0u; topn[pi] = 0u; }
			for (pi = 0u; pi < PCS_TAB; pi++) {
				uint32_t n;
				unsigned j, k;

				if (pcs_tab[pi].n == 0u)
					continue;
				n = pcs_tab[pi].n;
				for (j = 0u; j < 10u; j++) {
					if (n > topn[j]) {
						for (k = 9u; k > j; k--) { top[k] = top[k - 1u]; topn[k] = topn[k - 1u]; }
						top[j] = pcs_tab[pi].addr;
						topn[j] = n;
						break;
					}
				}
			}
			printf("pcstats f=%u distinct=%u", f, pcs_n);
			for (pi = 0u; pi < 10u; pi++)
				if (topn[pi])
					printf(" 0x%X=%u", top[pi], topn[pi]);
			printf("\n");
			/* --pcall=N (used with --pcstats=FROM,TO): dump the whole per-frame histogram
			 * (top N words by executions), so two frames can be DIFFED as word sets — the
			 * §F14 addendum 7 gate hunt needs "which word stops executing", not the top 10. */
			if (pcall) {
				for (unsigned q = 0u; q < pcall && q < 10u; q++)
					printf("ALL f=%u 0x%X=%u\n", f, top[q], topn[q]);
			}
			memset(pcs_tab, 0, sizeof(pcs_tab));
			pcs_n = 0u;
		}
		if (sp_fr_hits != 0u) {   /* --spwatch: this frame entered the window */
			printf("spwatch: f=%u hits=%u first=%d SP 0x%03X..0x%03X (window 0x%03X..0x%03X)\n",
			       f, sp_fr_hits, sp_fr_first, sp_fr_min, sp_fr_max, sp_watch_lo, sp_watch_hi);
			sp_fr_hits = 0u;
			sp_fr_first = -1;
			sp_fr_min = 0xFFFFu, sp_fr_max = 0u;
		}
		if (f < 40u || (f % 30u) == 0u || panelhash) {
			/* PC at the frame boundary: the twin of golden_trace.js'
			 * per-frame line (`frame N: PC=.. SP=.. lit=..`), which is how the
			 * two engines are compared per frame, never per instruction. */
			printf("   frame %3u: PC=%04X IRQ=%3u", f, (unsigned)b.ctx.pc, irq_frame);
			for (i = 0u; i < 40u; i++)
				if (vec[i]) printf(" w%u=%u", i, vec[i]);
			printf("  SP=%04X..%03X  sent=%llu%s", fsp_min, fsp_max,
			       (unsigned long long)b.lcd.bytes_data,
			       panelhash ? "  fbhash=0x" : "\n");
			if (panelhash)
				printf("%08X\n", (unsigned)panel_hash(&b));
		}
		if (pk_have && (f % pk_every) == 0u && pk_n < PK_CAP) {
			unsigned a2;

			pk_n++;
			printf("   peek f=%u", f);
			for (a2 = pk_lo; a2 <= pk_hi; a2++)
				printf(" %02X", (unsigned)gbuc_mem_read(&b.ctx, (uint16_t)a2));
			printf("\n");
		}
	}

	printf("\nframes=%llu cycles=%llu halted=%d illegal=%d lit=%u panel_bytes=%llu isr=%llu\n",
	       (unsigned long long)b.frames_ran, (unsigned long long)gbuc_board_cycles_ran(&b),
	       b.ctx.halted, b.ctx.illegal_count, (unsigned)gbuc_lcd_lit_pixels(&b.lcd),
	       (unsigned long long)b.lcd.bytes_data,
	       (unsigned long long)b.ctx.irq_taken);   /* vectors taken: the device perf line prints the same */
	if (wfp_on)
		printf("wfp: calls=%u pages=%u bytes=%u cycles_charged=%llu (entry word 0x%X, "
		       "spm_writes=%lu)\n", wfp_calls, wfp_pages, wfp_pages * 128u,
		       (unsigned long long)wfp_cycles, WFP_ENTRY_WORD,
		       (unsigned long)b.ctx.spm_writes);
	printf("reset-area landings=%u (first at frame %u, PC=0x%04X)\n", events, event_frame,
	       (unsigned)event_pc);
	sp_stats_dump();   /* --spstats: the SP values this run visited most */
	printf("SP range over the run: 0x%03X .. 0x%03X (SRAM is 0x0100..0x08FF, RAMEND=0x8FF)"
	       "%s\n", sp_min, sp_max,
	       sp_out_events ? " - SP left SRAM, first in frame " : "");
	if (sp_out_events)
		printf("   SP left SRAM %u time(s), first in frame %u\n", sp_out_events, sp_out_frame);
	printf("computed transfers: JMP=%u CALL=%u RET=%u RETI=%u IJMP=%u ICALL=%u\n",
	       n_jmp, n_call, n_ret, n_reti, n_ijmp, n_icall);
	if (stack_shadow)
		printf("stack shadow: misses=%u (printed cap %u), guest-SP-moves=%u, final shadow=0x%03X engine=0x%03X\n",
		       shadow_miss, stack_shadow, shadow_sp_write, shadow,
		       (unsigned)b.ctx.sp & 0xFFFu);
	printf("stack ledger: PUSH=%u POP=%u  register net (PUSH-POP) = %d  "
	       "call net (2*(CALL+ICALL+RETI) - 2*(RET+RETI)) = %d\n",
	       n_push, n_pop, (int)n_push - (int)n_pop,
	       2 * ((int)n_call + (int)n_icall + (int)n_reti) - 2 * (int)n_ret);
	printf("Y-out-of-SRAM transitions: %u\n", y_bad_total);
	/* plan2-port §4 P2 unit 2: the EEPROM file of this run. The save at the end is the
	 * retro_unload_game flush; re-running the same command with the same --savedir is
	 * the "the saved array comes back" leg (and with GBUC_EE_FILE=0 it must not).
	 *   tests/probe_restart tests/games/moumou.ino.hex 600 8=256 20=0 --savedir=/tmp/gbuc-ee
	 */
	(void)gbuc_eeprom_file_save(gbuc_board_eeprom(&b));
	{
		const struct gbuc_eeprom *e = gbuc_board_eeprom(&b);

		printf("eeprom file: GBUC_EE_FILE=%d path=%s load ok=%llu missing=%llu reject=%llu "
		       "save ok=%llu fail=%llu tick=%llu skip=%llu bytes=%llu fnv=0x%08X "
		       "dirty=%llu (writes this run=%llu)\n",
		       GBUC_EE_FILE, e->path[0] ? e->path : "<none>",
		       (unsigned long long)e->load_ok, (unsigned long long)e->load_missing,
		       (unsigned long long)e->load_reject, (unsigned long long)e->save_ok,
		       (unsigned long long)e->save_fail, (unsigned long long)e->flush_tick,
		       (unsigned long long)e->skip_clean, (unsigned long long)e->bytes_written,
		       (unsigned)e->fingerprint, (unsigned long long)e->dirty,
		       (unsigned long long)e->write_ok);
	}
	{
		char sum[GBUC_DIAG_SUMMARY_LEN];
		char bus[96];
		gbuc_diag_summary(&b.diag, sum, sizeof(sum));
		gbuc_bus_summary(&b.ctx, bus, sizeof(bus));
		printf("diag: %s\n", sum);
		{   /* §F14: the window histogram — which 128-byte program regions the app's LPM reads hit */
		unsigned hb, any = 0u;

		if (g_pmwin_hi >= g_pmwin_lo) {
			printf("pmwin [0x%04X..0x%04X]:", (unsigned)g_pmwin_lo, (unsigned)g_pmwin_hi);
			for (hb = 0u; hb < 256u; hb++) {
				if (b.ctx.pm_hist[hb] != 0u) {
					printf(" 0x%04X=%u", (unsigned)(g_pmwin_lo + hb * 128u),
					       (unsigned)b.ctx.pm_hist[hb]);
					any++;
				}
			}
			printf(" (%u bucket%s)\n", any, any == 1u ? "" : "s");
		}
	}
	printf("census: lpm reads=%u over0x8000=%u zmax=0x%04X (GBUC_PM_CENSUS=%u)\n",
		(unsigned)b.ctx.pm_reads, (unsigned)b.ctx.pm_over,
		(unsigned)b.ctx.pm_z_max, (unsigned)b.ctx.pm_census);
	/* plan.md §12 OD-26: the self-programming census of this run — the operations the guest executed,
	 * the refusals, the cycles the 4.6 ms internal writes cost, and the SPMCSR self-timeout expiries. */
	printf("spm:    exec=%u load=%u erase=%u page=%u fuse=%u | refuse priv=%u ee=%u noen=%u win=%u | "
	       "stall=%llu cy | boot exec=%u (SPM_MODEL=%u PAGE_CYCLES=%u BOOT_START=0x%X, BOOT_SHIM=%u)\n",
		(unsigned)b.ctx.spm_writes, (unsigned)b.ctx.spm_loads, (unsigned)b.ctx.spm_erases,
		(unsigned)b.ctx.spm_pages, (unsigned)b.ctx.spm_fuses,
		(unsigned)b.ctx.spm_priv_fail, (unsigned)b.ctx.spm_ee_block, (unsigned)b.ctx.spm_noenable,
		(unsigned)b.ctx.spm_window_expired,
		(unsigned long long)b.ctx.spm_cycles,
		(unsigned)b.ctx.boot_exec,
		(unsigned)GBUC_SPM_MODEL, (unsigned)GBUC_SPM_PAGE_CYCLES,
		(unsigned)GBUC_BOOT_START_WORD, (unsigned)GBUC_BOOT_SHIM);
	printf("bus:  %s\n", bus);
	}

	/* plan2-port §3 P0.5: the opcode-legality census of this run — which side of
	 * the axis the build is on, which families the guest executed on that axis,
	 * and which families reached the illegal path. Counters exist only in a
	 * -DGBUC_EXEC_CENSUS=1 build:
	 *   make tests/probe_restart BUILDDIR=build/census \
	 *        EXTRA_CFLAGS="-DGBUC_EXEC_CENSUS=1 -DGBUC_LEGALITY_GOLDEN=<0|1>" */
	printf("legality: GBUC_LEGALITY_GOLDEN=%d GBUC_EXEC_CENSUS=%d halt_tag=%s(%u) "
	       "word=0x%04X\n", gbuc_cpu_legality_golden(), GBUC_EXEC_CENSUS,
	       b.ctx.illegal_tag ? "golden-throw" : "328p", (unsigned)b.ctx.illegal_tag,
	       (unsigned)b.ctx.illegal_opcode);

	/* plan2-port §3 P0.6: the panel census of this run — the byte census the panel
	 * keeps (data/command/ignored/CE-high/RST-low/frame signatures) plus which
	 * decode branch each command byte took. It is what says whether a panel
	 * divergence is exercised by a title or only reachable in a unit test. */
	printf("panel: RST_GATE=%d data=%llu cmd=%llu ignored=%llu ce_high=%llu "
	       "rst_low=%llu frames=%llu lit=%u mode=%s vop=%u y=%u x=%u "
	       "groups nop00=%llu funcset=%llu display=%llu sety=%llu setx=%llu "
	       "vop=%llu bias=%llu temp=%llu unmod=%llu+%llu sety_oob=%llu\n",
	       GBUC_LCD_RST_GATE,
	       (unsigned long long)b.lcd.bytes_data,
	       (unsigned long long)b.lcd.bytes_cmd,
	       (unsigned long long)b.lcd.bytes_ignored,
	       (unsigned long long)b.lcd.bytes_ce_high,
	       (unsigned long long)b.lcd.bytes_rst_low,
	       (unsigned long long)b.lcd.frames_sent,
	       (unsigned)gbuc_lcd_lit_pixels(&b.lcd), gbuc_lcd_mode_name(&b.lcd),
	       (unsigned)b.lcd.vop, (unsigned)b.lcd.y, (unsigned)b.lcd.x,
	       (unsigned long long)b.lcd.cmd_grp[GBUC_LCD_GRP_NOP00],
	       (unsigned long long)b.lcd.cmd_grp[GBUC_LCD_GRP_FUNCSET],
	       (unsigned long long)b.lcd.cmd_grp[GBUC_LCD_GRP_DISPLAY],
	       (unsigned long long)b.lcd.cmd_grp[GBUC_LCD_GRP_SETY],
	       (unsigned long long)b.lcd.cmd_grp[GBUC_LCD_GRP_SETX],
	       (unsigned long long)b.lcd.cmd_grp[GBUC_LCD_GRP_VOP],
	       (unsigned long long)b.lcd.cmd_grp[GBUC_LCD_GRP_BIAS],
	       (unsigned long long)b.lcd.cmd_grp[GBUC_LCD_GRP_TEMP],
	       (unsigned long long)b.lcd.cmd_grp[GBUC_LCD_GRP_H0_UNMODELLED],
	       (unsigned long long)b.lcd.cmd_grp[GBUC_LCD_GRP_H1_UNMODELLED],
	       (unsigned long long)b.lcd.sety_oob);

	/* plan2-port §3 P0.7: the interrupt census of this run. `rearm` counts the
	 * UpdateInterruptFlags() calls (model sites + Step()'s post-vector call),
	 * `fires` lists the table rows that took a vector, and `gated` counts the
	 * ready sources the GBUC_IRQ_QUEUE=1 gate would have suppressed — i.e. what
	 * upstream's 5-source queue misses on this title (plan.md OD-7).
	 *   make tests/probe_restart BUILDDIR=build/irqc \
	 *        EXTRA_CFLAGS="-DGBUC_EXEC_CENSUS=1 -DGBUC_IRQ_QUEUE=<0|1>" */
	printf("irq: GBUC_IRQ_QUEUE=%d GBUC_EXEC_CENSUS=%d rearm=%llu gated=%llu pending=%u "
	       "udre=%u spi=%u\n", GBUC_IRQ_QUEUE, GBUC_EXEC_CENSUS,
	       (unsigned long long)gbuc_cpu_irq_rearm_calls(),
	       (unsigned long long)gbuc_cpu_irq_gated(),
	       (unsigned)b.ctx.interrupt_pending,
	       (unsigned)b.ctx.irq_pending_udre, (unsigned)b.ctx.irq_pending_spi);
#if GBUC_EXEC_CENSUS
	{
		uint64_t fires_total = 0u;

		for (int r = 0; r < gbuc_cpu_irq_rows(); r++) {
			uint64_t fv = gbuc_cpu_irq_fire_census((unsigned)r);

			if (fv == 0u)
				continue;
			printf("  fires %-11s = %llu\n", gbuc_cpu_irq_row_name((unsigned)r),
			       (unsigned long long)fv);
			fires_total += fv;
		}
		printf("  fires total=%llu gated=%llu rearm=%llu\n",
		       (unsigned long long)fires_total,
		       (unsigned long long)gbuc_cpu_irq_gated(),
		       (unsigned long long)gbuc_cpu_irq_rearm_calls());
	}
#endif
#if GBUC_EXEC_CENSUS
	{
		static const uint16_t watch[] = {
			0x9588, 0x95e8, 0x95f8, 0x9204, 0x9000, 0x9200, 0x95c8, 0x940b,
			0x9598, 0x9419, 0x9519, 0x95d8, 0x9006, 0x9007, 0x0308, 0x0380,
			0x0388, 0x9205, 0x9206, 0x9207, 0xffff
		};
		uint64_t illegal_total = 0u;
		unsigned ci, cf;

		for (ci = 0u; ci < sizeof(watch) / sizeof(watch[0]); ci++) {
			int fam = gbuc_cpu_family_of(watch[ci]);
			uint64_t e = gbuc_cpu_exec_census((unsigned)fam);
			uint64_t l = gbuc_cpu_illegal_census((unsigned)fam);

			if (e == 0u && l == 0u)
				continue;
			printf("  census %-7s w=%04X fam=%d exec=%llu illegal=%llu\n",
			       gbuc_cpu_table_mnemonic(watch[ci]), watch[ci], fam,
			       (unsigned long long)e, (unsigned long long)l);
		}
		for (cf = 0u; cf < (unsigned)gbuc_cpu_family_rows(); cf++) {
			uint64_t l = gbuc_cpu_illegal_census(cf);

			if (l) {
				const char *mn = "?";

				(void)gbuc_cpu_family_info(cf, NULL, NULL, &mn, NULL);
				printf("  illegal family %u (%s) = %llu\n", cf, mn,
				       (unsigned long long)l);
			}
			illegal_total += l;
		}
		printf("  census .word slot: exec=%llu illegal=%llu; illegal total families=%llu\n",
		       (unsigned long long)gbuc_cpu_exec_census((unsigned)gbuc_cpu_family_rows()),
		       (unsigned long long)gbuc_cpu_illegal_census((unsigned)gbuc_cpu_family_rows()),
		       (unsigned long long)illegal_total);
	}
#endif
#if GBUC_EXEC_CENSUS
	/* The batch's counters, read out of the core. The point of the A/B: `checks` is how many
	 * timer+interrupt services the loop performed, and `instr / batches` how many instructions one
	 * service covers. Counted per batch, never per instruction (plan2-port D29). */
	fprintf(stderr, "batch: batches=%llu instr=%llu checks=%llu ends vector=%llu halt=%llu sleep=%llu sync=%llu budget=%llu (batch=%d)\n",
		(unsigned long long)gbuc_cpu_batches(),
		(unsigned long long)gbuc_cpu_batch_instructions(),
		(unsigned long long)gbuc_cpu_irq_checks(),
		(unsigned long long)gbuc_cpu_batch_end(GBUC_BATCH_END_VECTOR),
		(unsigned long long)gbuc_cpu_batch_end(GBUC_BATCH_END_HALT),
		(unsigned long long)gbuc_cpu_batch_end(GBUC_BATCH_END_SLEEP),
		(unsigned long long)gbuc_cpu_batch_end(GBUC_BATCH_END_SYNC),
		(unsigned long long)gbuc_cpu_batch_end(GBUC_BATCH_END_BUDGET),
		g_batch ? g_batch : (int)GBUC_STEP_BATCH);
#else
	fprintf(stderr, "batch: census not compiled (build with -DGBUC_EXEC_CENSUS=1)\n");
#endif
	printf("\ndisassemble: avr-objcopy -I ihex -O binary <hex> flash.bin && avr-objdump "
	       "-b binary -m avr5 -D --start-address=0x<2*PCword> flash.bin\n");
	return 0;
}
