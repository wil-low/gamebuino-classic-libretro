/* GBUC — dev probe: which interrupt does the core take, and on whose word?
 * (host only, not a gate, not shipped)
 *
 * MIT — Gamebuino Classic (GBUC) libretro core, Copyright (c) 2026 Andrii Ivushkin.
 *
 * Why: 101STARS.HEX (tests/games/, an old-collection title) renders an empty
 * screen on tg5040 and runs fine on golden + real hardware
 * (doc/device-logs/GBUC-2026-11-24-101stars-notitle.txt). Host reproduces it
 * (tests/probe_lcdpins: lit=0, panel stops at 1008 bytes, SPDR=0x40 stuck,
 * SPCR=0x2F = SPE off), and tests/probe_restart shows the mechanism:
 * frame 2 ends with PC 0x06F4 -> 0x0000 by opcode 940C, i.e. a vector landing
 * in __bad_interrupt (`jmp 0` = software reset), after 276 and 772 interrupts in
 * frames 0 and 1. This game installs ONE handler: word 0x16 = __vector_11 =
 * TIMER1_COMPA; every other vector slot is `jmp 0x6F4` -> `jmp 0`.
 *
 * So the question is exactly: which source, armed by what, takes a vector the
 * guest has no handler for — and is the flag it fires on a real flag or a flag
 * the guest itself wrote (the TIFR/EIFR/SPSR bits are "write 1 to clear").
 *
 * This probe answers with three views, all per frame:
 *   1. per-vector census + the interrupt-relevant register set (TCCR/TCNT/OCR/
 *      TIMSK/TIFR x3, EIMSK/EIFR/PCIFR/PCMSK, SPCR/SPSR, UCSR0A/B, ADCSRA, CLKPR, PRR)
 *   2. one line per vector taken: the vector word, the PC it interrupted, SREG,
 *      and the flag/enable bytes of that row plus the timer wiring
 *   3. one line per write to any of those registers: PC, old -> new
 *
 * Usage: tests/probe_irq <game.hex> [frames] [--vectors=<n>] [--take=<n>]
 *                        [--writes=<n>] [--from=<frame>] [--reads=<n>]
 *
 * --reads=<n> also attaches a READ census at SPL/SPH/SREG (data 0x5D/0x5E/0x5F):
 * one line per guest read of the stack pointer, with the value the guest gets and
 * ctx->sp next to it. Measured 2026-11-27 on 101STARS.HEX (flaws F14): the guest's
 * own frame-pointer setup reads SPH (`in r22,0x3E`, 18 sites in the image), and a
 * truncated SPH read is exactly the 0x08DB -> 0x00DB (missing 0x800) pointers we
 * measured in its frame path, so the read value is the quantity to see. Attaching a
 * read hook bypasses ctx.c's SPL/SPH/SREG special case (src/ctx.c:89-101: the
 * special case runs only when no listener claims the address), so the hook below
 * mirrors that rule verbatim - the probe must serve the same value it observes.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../src/board.h"
#include "../src/bus.h"
#include "../src/cpu.h"
#include "../src/ctx.h"
#include "../src/diag.h"
#include "../src/ihex.h"
#include "../src/input.h"
#include "../src/lcd.h"
#include "../src/timer.h"

/* The watched register set: data addresses (ctx->io[] index space, handoff §6). */
struct reg {
	uint8_t addr;
	const char *name;
	int watched;
};

static struct reg regs[] = {
	{ GBUC_IO_TIFR0,  "TIFR0", 1 }, { GBUC_IO_TIFR1,  "TIFR1", 1 },
	{ GBUC_IO_TIFR2,  "TIFR2", 1 }, { GBUC_IO_EIFR,   "EIFR",  1 },
	{ GBUC_IO_EIMSK,  "EIMSK", 1 },
	{ 0x3Bu,          "PCIFR", 1 },
	/* The wake-interrupt arming the sleep libraries write before SLEEP:
	 * EICRA picks INT0's trigger type, PCICR/PCMSK0..2 arm the pin-change
	 * groups, PIND/PORTD/DDRD are the pins themselves (BTN B = PD2 = INT0,
	 * plan.md §2/§6.9). Measured on 101STARS.HEX, 2026-11-27. */
	{ GBUC_IO_EICRA,  "EICRA", 1 }, { 0x68u, "PCICR", 1 },
	{ GBUC_IO_PCMSK0, "PCMSK0", 1 }, { GBUC_IO_PCMSK1, "PCMSK1", 1 },
	{ GBUC_IO_PCMSK2, "PCMSK2", 1 },
	{ GBUC_IO_PIND,   "PIND",  1 }, { GBUC_IO_PORTD, "PORTD", 1 },
	{ GBUC_IO_DDRD,   "DDRD",  1 },
	/* The panel's control lines (plan.md §2: PC0 RST, PC1 CE, PC2 DC) and the other port the
	 * corpus touches: F14's CE-high census needs the writes that SET them, and a `out <PINA>`
	 * is the toggle idiom. Measured 2026-11-26 on the device log pair. */
	{ GBUC_IO_PORTC,  "PORTC", 1 }, { GBUC_IO_PINC,   "PINC",  1 },
	{ GBUC_IO_DDRC,   "DDRC",  1 }, { GBUC_IO_PORTB,  "PORTB", 1 },
	{ GBUC_IO_TCCR0A, "TCCR0A", 1 }, { GBUC_IO_TCCR0B, "TCCR0B", 1 },
	{ GBUC_IO_TCNT0,  "TCNT0",  1 }, { GBUC_IO_OCR0A,  "OCR0A",  1 },
	{ GBUC_IO_OCR0B,  "OCR0B",  1 }, { GBUC_IO_TIMSK0, "TIMSK0", 1 },
	{ GBUC_IO_TIMSK1, "TIMSK1", 1 }, { GBUC_IO_TIMSK2, "TIMSK2", 1 },
	{ GBUC_IO_TCCR1A, "TCCR1A", 1 }, { GBUC_IO_TCCR1B, "TCCR1B", 1 },
	{ GBUC_IO_TCCR1C, "TCCR1C", 1 }, { GBUC_IO_TCNT1L, "TCNT1L", 1 },
	{ GBUC_IO_TCNT1H, "TCNT1H", 1 }, { GBUC_IO_OCR1AL, "OCR1AL", 1 },
	{ GBUC_IO_OCR1AH, "OCR1AH", 1 },
	{ 0xB0u,          "TCCR2A", 1 }, { 0xB1u,          "TCCR2B", 1 },
	{ 0xB2u,          "TCNT2",  1 }, { 0xB3u,          "OCR2A",  1 },
	{ 0xB4u,          "OCR2B",  1 },
	{ GBUC_IO_SPCR,   "SPCR",   1 }, { GBUC_IO_SPSR,   "SPSR",  1 },
	{ GBUC_IO_SPDR,   "SPDR",   1 },
	{ 0xC0u,          "UCSR0A", 1 }, { 0xC1u,          "UCSR0B", 1 },
	{ GBUC_IO_CLKPR,  "CLKPR",  1 }, { GBUC_IO_PRR,    "PRR",    1 },
};
#define NREG ((int)(sizeof(regs) / sizeof(regs[0])))

static struct gbuc_board *pb;

/* --pokeframe1=ADDR=VAL[,...]: seed guest RAM AFTER frame 0 (the twin of tests/probe_restart's
 * flag, plan2-port §F14 addendum 6). The app's .bss clear runs in frame 0 and re-zeroes the base
 * pair 0x0712:0x0713, so the seed that keeps Timer1 alive must be applied behind that clear.
 * Values are hex; probe-only, nothing in src/ reads it. */
struct poke_req { uint16_t addr; uint8_t val; };
#define POKE_MAX 16u
static struct poke_req pokes2[POKE_MAX];
static unsigned n_pokes2;
static unsigned frame_now;
static unsigned max_writes = 400u, max_take = 200u, n_writes, n_take;
static unsigned max_reads = 0u, n_reads;
static unsigned from_frame;

/* Read census at the stack registers. The chain's return value IS the value the
 * guest reads, so this hook reproduces gbuc_io_read()'s special case (sp/sreg
 * mirrors) and adds the log line. */
static uint8_t note_read(void *user, struct gbuc_ctx *ctx, unsigned addr, uint8_t cur)
{
	const char *name = "SREG";
	uint8_t val = cur;

	(void)user;
	if (addr == GBUC_SPL) {
		name = "SPL";
		val = (uint8_t)(ctx->sp & 0xFFu);
	} else if (addr == GBUC_SPH) {
		name = "SPH";
		val = (uint8_t)((ctx->sp >> 8) & GBUC_SPH_MASK);
	} else if (addr == GBUC_SREG_ADDR) {
		/* SREG reads come from ctx->sreg, not from the io[] mirror. */
		val = ctx->sreg;
	}
	if (frame_now >= from_frame && n_reads++ < max_reads)
		printf("  R f%-4u pc=0x%04X read %-4s -> %02X  sp=%03X sreg=%02X\n",
		       frame_now, (unsigned)(ctx->pc & 0xFFFFu), name, val,
		       (unsigned)(ctx->sp & 0xFFFu), ctx->sreg);
	return val;
}

static void note_write(void *user, struct gbuc_ctx *ctx, unsigned addr,
	uint8_t oldv, uint8_t newv)
{
	int i;

	(void)user;
	for (i = 0; i < NREG; i++) {
		if (!regs[i].watched || regs[i].addr != (uint8_t)addr)
			continue;
		if (frame_now < from_frame)
			break;
		if (n_writes++ < max_writes)
			printf("  W f%-4u pc=0x%04X %-6s %02X -> %02X  sp=%03X sreg=%02X\n",
			       frame_now, (unsigned)(ctx->pc & 0xFFFFu), regs[i].name,
			       oldv, newv, (unsigned)(ctx->sp & 0xFFFu), ctx->sreg);
		break;
	}
}

static uint8_t *read_file(const char *path, size_t *len_out)
{
	FILE *f = fopen(path, "rb");
	long len;
	uint8_t *buf;

	if (!f)
		return NULL;
	fseek(f, 0, SEEK_END);
	len = ftell(f);
	fseek(f, 0, SEEK_SET);
	buf = malloc((size_t)len + 1u);
	if (!buf) {
		fclose(f);
		return NULL;
	}
	*len_out = fread(buf, 1, (size_t)len, f);
	buf[*len_out] = '\0';
	fclose(f);
	return buf;
}

int main(int argc, char **argv)
{
	static struct gbuc_board b;
	struct gbuc_keys keys;
	uint8_t *text, *image;
	size_t len = 0u;
	struct ihex_stats st;
	unsigned frames = 30u, f, i, vec[64] = { 0 }, irq_frame, irq_total = 0u;
	unsigned max_vec_print = 40u;

	if (argc < 2) {
		fprintf(stderr, "usage: probe_irq game.hex [frames] [--writes=N] "
			"[--take=N] [--from=F] [--reads=N]\n");
		return 2;
	}
	if (argc > 2)
		frames = (unsigned)atoi(argv[2]);
	for (i = 3u; i < (unsigned)argc; i++) {
		if (!strncmp(argv[i], "--writes=", 9))
			max_writes = (unsigned)atoi(argv[i] + 9);
		else if (!strncmp(argv[i], "--take=", 7))
			max_take = (unsigned)atoi(argv[i] + 7);
		else if (!strncmp(argv[i], "--from=", 7))
			from_frame = (unsigned)atoi(argv[i] + 7);
		else if (!strncmp(argv[i], "--reads=", 8))
			max_reads = (unsigned)atoi(argv[i] + 8);
		else if (!strncmp(argv[i], "--pokeframe1=", 13)) {
			const char *p2 = argv[i] + 13;

			while (*p2 && n_pokes2 < POKE_MAX) {
				const char *sep = strchr(p2, '=');
				long v;

				if (!sep)
					break;
				v = strtol(p2, (char **)&p2, 0);
				pokes2[n_pokes2].addr = (uint16_t)v;
				pokes2[n_pokes2].val = (uint8_t)strtol(p2 + 1, (char **)&p2, 16);
				n_pokes2++;
				if (*p2 == ',')
					p2++;
			}
		}
	}

	text = read_file(argv[1], &len);
	if (!text) {
		fprintf(stderr, "cannot read %s\n", argv[1]);
		return 2;
	}
	image = malloc(GBUC_FLASH_SIZE);
	if (ihex_load((const char *)text, len, image, GBUC_FLASH_SIZE, &st) != 0) {
		fprintf(stderr, "load failed: %s\n", st.error);
		return 2;
	}
	gbuc_board_init(&b);
	pb = &b;
	for (i = 0u; i < (unsigned)NREG; i++)
		gbuc_bus_attach_write(&b.ctx, regs[i].addr, note_write, NULL);
	if (max_reads)
		for (i = 0u; i < 3u; i++)
			gbuc_bus_attach_read(&b.ctx, 0x5Du + i, note_read, NULL);
	gbuc_board_load_flash(&b, image, GBUC_FLASH_SIZE);
	gbuc_keys_update(&keys, 0u, 0, 0);
	gbuc_board_set_keys(&b, &keys);

	printf("loaded %s: %u records, %u bytes 0x%04X..0x%04X, crc=%08X\n", argv[1],
	       st.data_records, st.bytes_written, (unsigned)st.min_addr, (unsigned)st.max_addr,
	       (unsigned)st.crc32);

	for (f = 0u; f < frames; f++) {
		uint64_t budget = GBUC_CYCLES_PER_FRAME;
		unsigned sp_min = 0xFFFu, sp_max = 0u;

		irq_frame = 0u;
		frame_now = f;

		while (budget > 0u && !b.ctx.halted) {
			uint32_t before = (uint32_t)(b.ctx.pc & 0xFFFFu);
			uint8_t sreg_before = b.ctx.sreg;
			uint8_t t0 = b.ctx.io[GBUC_IO_TIFR0], t1 = b.ctx.io[GBUC_IO_TIFR1];
			uint8_t t2 = b.ctx.io[GBUC_IO_TIFR2], eifr = b.ctx.io[GBUC_IO_EIFR];
			uint8_t k0 = b.ctx.io[GBUC_IO_TIMSK0], k1 = b.ctx.io[GBUC_IO_TIMSK1];
			uint8_t k2 = b.ctx.io[GBUC_IO_TIMSK2];
			uint8_t spsr = b.ctx.io[GBUC_IO_SPSR];
			uint64_t used = gbuc_cpu_step(&b.ctx);

			if (used == 0u) {
				/* an interrupt was taken: ctx->pc is the vector word */
				unsigned v = (unsigned)(b.ctx.pc & 0xFFFFu);
				unsigned n = v < 64u ? v : 64u;

				if (n < 64u)
					vec[n]++;
				irq_frame++;
				irq_total++;
				if (f >= from_frame && n_take++ < max_take)
					printf("TAKEN f%-4u vec=0x%02X from pc=0x%04X sreg=%02X "
					       "TIFR012=%02X/%02X/%02X TIMSK012=%02X/%02X/%02X "
					       "SPSR=%02X SPCR=%02X TCCR1B=%02X OCR1A=%02X%02X "
					       "TCNT1=%02X%02X TCCR2A=%02X TCCR2B=%02X TCNT2=%02X "
					       "EIFR=%02X  (before: sreg=%02X)\n",
					       f, v, before, b.ctx.sreg, t0, t1, t2, k0, k1, k2,
					       spsr, b.ctx.io[GBUC_IO_SPCR],
					       b.ctx.io[GBUC_IO_TCCR1B],
					       b.ctx.io[GBUC_IO_OCR1AH], b.ctx.io[GBUC_IO_OCR1AL],
					       b.ctx.io[GBUC_IO_TCNT1H], b.ctx.io[GBUC_IO_TCNT1L],
					       b.ctx.io[0xB0u], b.ctx.io[0xB1u], b.ctx.io[0xB2u],
					       eifr, sreg_before);
			}
			{
				unsigned sp = (unsigned)(b.ctx.sp & 0xFFFu);

				if (sp < sp_min)
					sp_min = sp;
				if (sp > sp_max)
					sp_max = sp;
			}
			budget = (used >= budget) ? 0u : (budget - used);
			if (used == 0u && b.ctx.halted)
				break;
		}
		b.frames_ran++;
		if (n_pokes2 && b.frames_ran == 1u) {
			for (i = 0u; i < n_pokes2; i++)
				gbuc_mem_write(&b.ctx, pokes2[i].addr, pokes2[i].val);
			printf("   pokeframe1 applied (n=%u): ", n_pokes2);
			for (i = 0u; i < n_pokes2; i++)
				printf("0x%03X=%02X ", pokes2[i].addr, gbuc_mem_read(&b.ctx, pokes2[i].addr));
			printf("\n");
		}

		printf("frame %3u: IRQ=%3u", f, irq_frame);
		for (i = 0u; i < max_vec_print; i++)
			if (vec[i])
				printf(" w%u=%u", i, vec[i]);
		printf("  SP=%04X..%03X lit=%u bytes=%llu halted=%d\n", sp_min, sp_max,
		       (unsigned)gbuc_lcd_lit_pixels(&b.lcd),
		       (unsigned long long)b.lcd.bytes_data, b.ctx.halted);
		for (i = 0u; i < 64u; i++)
			vec[i] = 0u;
		printf("     regs: TIFR012=%02X/%02X/%02X TIMSK012=%02X/%02X/%02X "
		       "TCCR0A/B=%02X/%02X TCNT0=%02X OCR0A/B=%02X/%02X "
		       "TCCR1A/B/C=%02X/%02X/%02X TCNT1=%02X%02X OCR1A=%02X%02X "
		       "TCCR2A/B=%02X/%02X TCNT2=%02X OCR2A/B=%02X/%02X "
		       "SPCR/SPSR=%02X/%02X EIMSK=%02X EIFR=%02X PCIFR=%02X "
		       "EICRA=%02X PCICR=%02X PCMSK012=%02X/%02X/%02X "
		       "PIND/PORTD/DDRD=%02X/%02X/%02X "
		       "UCSR0A/B=%02X/%02X CLKPR=%02X PRR=%02X SREG=%02X\n",
		       b.ctx.io[GBUC_IO_TIFR0], b.ctx.io[GBUC_IO_TIFR1], b.ctx.io[GBUC_IO_TIFR2],
		       b.ctx.io[GBUC_IO_TIMSK0], b.ctx.io[GBUC_IO_TIMSK1], b.ctx.io[GBUC_IO_TIMSK2],
		       b.ctx.io[GBUC_IO_TCCR0A], b.ctx.io[GBUC_IO_TCCR0B], b.ctx.io[GBUC_IO_TCNT0],
		       b.ctx.io[GBUC_IO_OCR0A], b.ctx.io[GBUC_IO_OCR0B],
		       b.ctx.io[GBUC_IO_TCCR1A], b.ctx.io[GBUC_IO_TCCR1B], b.ctx.io[GBUC_IO_TCCR1C],
		       b.ctx.io[GBUC_IO_TCNT1H], b.ctx.io[GBUC_IO_TCNT1L],
		       b.ctx.io[GBUC_IO_OCR1AH], b.ctx.io[GBUC_IO_OCR1AL],
		       b.ctx.io[0xB0u], b.ctx.io[0xB1u], b.ctx.io[0xB2u],
		       b.ctx.io[0xB3u], b.ctx.io[0xB4u],
		       b.ctx.io[GBUC_IO_SPCR], b.ctx.io[GBUC_IO_SPSR],
		       b.ctx.io[GBUC_IO_EIMSK], b.ctx.io[GBUC_IO_EIFR], b.ctx.io[0x3Bu],
		       b.ctx.io[GBUC_IO_EICRA], b.ctx.io[0x68u],
		       b.ctx.io[GBUC_IO_PCMSK0], b.ctx.io[GBUC_IO_PCMSK1], b.ctx.io[GBUC_IO_PCMSK2],
		       b.ctx.io[GBUC_IO_PIND], b.ctx.io[GBUC_IO_PORTD], b.ctx.io[GBUC_IO_DDRD],
		       b.ctx.io[0xC0u], b.ctx.io[0xC1u],
		       b.ctx.io[GBUC_IO_CLKPR], b.ctx.io[GBUC_IO_PRR], b.ctx.sreg);
		(void)irq_total;
	}

	printf("\nframes=%llu cycles=%llu halted=%d illegal=%d lit=%u\n",
	       (unsigned long long)b.frames_ran,
	       (unsigned long long)gbuc_board_cycles_ran(&b), b.ctx.halted,
	       b.ctx.illegal_count, (unsigned)gbuc_lcd_lit_pixels(&b.lcd));
	return 0;
}
