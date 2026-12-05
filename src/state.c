/* GBUC — save state: the plan.md §6.11 payload (plan2-port §4 P5)
 *
 * MIT — Gamebuino Classic (GBUC) libretro core, Copyright (c) 2026 Andrii Ivushkin.
 * See LICENSE (MIT), NOTICE and THIRD-PARTY.md.
 *
 * Layout authority: plan.md §6.11 (turn #30). NOT a Simbuino port — see the header
 * comment in state.h and the ContextSerializer.cs row of THIRD-PARTY.md.
 *
 * Rules this file keeps:
 *   - Little-endian, byte-wise: put/get are byte assembly, never a pointer cast, so
 *     the blob is alignment- and endianness-independent (the same file from an
 *     aarch64 tg5040 core and an x86-64 host). No struct is memcpy'd wholesale: the
 *     layout is written field by field, so a compiler's padding can never leak into a
 *     save file and sizeof() of a model struct is never a format.
 *   - The header gate comes FIRST: magic, version, rom_crc32, rom_size. A refusal
 *     touches NOTHING of the board (risk R10, "state files exchanged across games
 *     silently corrupting a save").
 *   - Pointers are never serialized (ctx.h's save-state note): the bus hook chains,
 *     the SPI subscriber list, the diag/audio/usart/eeprom `diag` back-pointers. The
 *     caller re-attaches them (gbuc_board_hooks_attach) after a restore.
 *   - Every byte a model carries is machine state, so the census fields travel too:
 *     after a load the log's counters continue from the saved moment instead of
 *     restarting, which is what makes a device log comparable across a load. The
 *     exceptions are named in state.h (diag, the §6.6 file block, the perf counters).
 */
#include "state.h"

#include "log.h"

#include <stdio.h>   /* snprintf, for the refusal message only */
#include <string.h>

/* ==================================================== byte order, byte by byte */

static void put16(uint8_t **p, uint16_t v)
{
	*(*p)++ = (uint8_t)(v & 0xFFu);
	*(*p)++ = (uint8_t)((v >> 8) & 0xFFu);
}

static void put32(uint8_t **p, uint32_t v)
{
	unsigned k;

	for (k = 0u; k < 4u; k++) {
		*(*p)++ = (uint8_t)((v >> (8u * k)) & 0xFFu);
	}
}

static void put64(uint8_t **p, uint64_t v)
{
	unsigned k;

	for (k = 0u; k < 8u; k++) {
		*(*p)++ = (uint8_t)((v >> (8u * k)) & 0xFFu);
	}
}

static uint16_t get16(const uint8_t **p)
{
	uint16_t v = (uint16_t)(*(*p)++);

	v |= (uint16_t)((uint16_t)*(*p)++ << 8);
	return v;
}

static uint32_t get32(const uint8_t **p)
{
	uint32_t v = 0u;
	unsigned k;

	for (k = 0u; k < 4u; k++) {
		v |= (uint32_t)(*(*p)++) << (8u * k);
	}
	return v;
}

static uint64_t get64(const uint8_t **p)
{
	uint64_t v = 0u;
	unsigned k;

	for (k = 0u; k < 8u; k++) {
		v |= (uint64_t)(*(*p)++) << (8u * k);
	}
	return v;
}

/* An `int` field is stored as 4 bytes. int is 32-bit two's complement on every
 * target this core builds for (x86-64 host, aarch64 tg5040), and the round trip
 * (int -> uint32_t -> int) is exact there; tests/board_test stage 19 asserts the
 * round trip on a value of every sign. */
#define PUT_INT(pp, v) put32((pp), (uint32_t)(int32_t)(v))
#define GET_INT(pp)    ((int)(int32_t)get32((pp)))

#define PUT_BYTES(pp, src, n) do { memcpy(*(pp), (src), (n)); *(pp) += (n); } while (0)
#define GET_BYTES(pp, dst, n) do { memcpy((dst), *(pp), (n)); *(pp) += (n); } while (0)

/* ============================================================ block sizes (§6.11)
 *
 * One number per block, written here and used by BOTH the table below and the
 * writer. gbuc_state_layout_selftest() is the gate that the two agree: it runs the
 * writers into a scratch buffer and compares each block's consumed bytes with its
 * table size. The measured totals are in progress.txt (plan2-port §4 P5): 7890 bytes
 * at GBUC_STATE_FLASH=0 and 40 658 at 1 — plan.md §6.11's "~35 KB" estimate is this
 * layout read WITH its flash row emitted. */

#if GBUC_STATE_FLASH
#define GBUC_STATE_FLASH_BYTES 32768u
#else
#define GBUC_STATE_FLASH_BYTES 0u
#endif

#define SB_HEADER 16u
#define SB_CPU    (32u + 1u + 4u + 4u + 4u * 8u + 2u * 4u + 6u + 2u * 4u + 3u \
	+ 4u + 2u + 4u + 1u + 2u * 4u)
#define SB_IO     256u
#define SB_SRAM   2048u
#define SB_EEPROM 1024u
#define SB_EEMOD  (1u + 1u + 8u + 8u + 2u + 1u + 8u)
#define SB_FLASH  GBUC_STATE_FLASH_BYTES
#define SB_LCD    (504u + 2u + 6u * 4u + 3u + 4u * 4u)
#define SB_AUDIO  (GBUC_AUDIO_EVENTS * 8u + GBUC_AUDIO_EVENTS + GBUC_AUDIO_EVENTS * 4u \
	+ 4u /* ev_n */ + 1u + 4u + 4u + 4u + 4u + 1u /* held..mode_cur */ \
	+ 8u + 4u /* last_cycle, have_last_cycle */ \
	+ 8u + 8u + 4u + 4u /* dc_sum, dc_n, dcblock, dc */ \
	+ 5u * 8u /* w, w_wave, wave_changed, wave_frozen, wave_top0 */ \
	+ 8u * 8u /* mode_w[8] */ + 3u * 4u /* d16_min/max, hz100_max */ \
	+ 5u * 8u /* events_lost, clock_back, samples, muted, frames */ \
	+ 3u * 4u /* peak, peak_frame, rms_frame */ + 2u /* val_min, val_max */ \
	+ 4u * 4u /* mean_frame, tone_hz100, chg_frame, chg_max */ \
	+ 4u * 8u /* gap_min/max/sum/n */ + 8u + 4u)
#define SB_SPI    (6u + 11u * 8u + 4u)
/* The read-only card of plan2-port §4 P4b (src/sd.c): the golden command engine
 * (Received[10] + Buffer[550] + Status/Index/BytesToSend/SendIndex/AppCommand,
 * SdDevice.cs:23-28), the CS line bytes the gate reads, the card identity (path,
 * size, blocks, enabled), and the census sd.c keeps. The fd is NOT here: a file
 * handle is in the pointer class state.h already excludes (state.h's "hooks are
 * pointers, never serializable"), so a restore re-opens the restored path —
 * src/libretro.c's sd_file_open() after gbuc_board_hooks_attach(). */
#define SB_SD     (10u + 550u + 1u + 3u * 4u + 4u /* engine */ \
	+ 2u + 4u /* portb, ddrb, selected */ \
	+ 4u + 8u + 8u + 4u /* present, bytes, blocks, enabled */ \
	+ GBUC_SD_PATH_MAX /* the image path */ \
	+ 10u * 8u + 6u * 8u + 4u /* census + logged */)
#define SB_USART  (1u + 1u + 64u + 4u + 7u * 8u + 4u)
#define SB_BOARD  (3u + 4u)

#define GBUC_STATE_SIZE \
	(SB_HEADER + SB_CPU + SB_IO + SB_SRAM + SB_EEPROM + SB_EEMOD + SB_FLASH \
	+ SB_LCD + SB_AUDIO + SB_SPI + SB_SD + SB_USART + SB_BOARD)

static const struct gbuc_state_block g_blocks[] = {
	{ "header", SB_HEADER },
	{ "cpu",    SB_CPU },
	{ "io",     SB_IO },
	{ "sram",   SB_SRAM },
	{ "eeprom", SB_EEPROM },
	{ "eemod",  SB_EEMOD },
	{ "flash",  SB_FLASH },
	{ "lcd",    SB_LCD },
	{ "audio",  SB_AUDIO },
	{ "spi",    SB_SPI },
	{ "sd",     SB_SD },
	{ "usart",  SB_USART },
	{ "board",  SB_BOARD }
};

#define GBUC_STATE_BLOCKS (sizeof(g_blocks) / sizeof(g_blocks[0]))

static struct gbuc_state_census g_census;

/* ============================================================ block: header */

static size_t put_header(const struct gbuc_board *b, uint8_t *dst,
	uint32_t rom_crc32, uint32_t rom_size)
{
	uint8_t *p = dst;

	(void)b;
	memcpy(p, GBUC_STATE_MAGIC, GBUC_STATE_MAGIC_LEN);
	p += GBUC_STATE_MAGIC_LEN;
	put32(&p, GBUC_STATE_VERSION);
	put32(&p, rom_crc32);
	put32(&p, rom_size);
	return (size_t)(p - dst);
}

static size_t get_header(const uint8_t *src, uint32_t *version,
	uint32_t *rom_crc32, uint32_t *rom_size)
{
	const uint8_t *p = src + GBUC_STATE_MAGIC_LEN;

	*version = get32(&p);
	*rom_crc32 = get32(&p);
	*rom_size = get32(&p);
	return (size_t)(p - src);
}

/* ============================================================== block: cpu
 * plan.md §6.11's "cpu" row plus the scheduler/interrupt fields §6.11 predates:
 * a restored machine must take its next interrupt on the saved tick, not on the
 * next cycle after the restore (plan2-port §3 P0.7 is what made those fields
 * machine state: the two queue bits and the recompute rule). */

static size_t put_cpu(const struct gbuc_board *b, uint8_t *dst)
{
	const struct gbuc_ctx *c = &b->ctx;
	uint8_t *p = dst;

	PUT_BYTES(&p, c->regfile, sizeof(c->regfile));
	*p++ = c->sreg;
	put32(&p, c->pc);
	put32(&p, c->sp);
	put64(&p, c->cycles);
	put64(&p, c->last_timer_update);
	put64(&p, c->next_timer_event);
	put64(&p, c->frames);
	put32(&p, c->timer0);
	put32(&p, c->timer1);
	*p++ = c->t0_ocf;
	*p++ = c->t1_ocf;
	*p++ = c->t1_ovf;
	*p++ = c->clock_prescale;
	*p++ = c->lockbits;
	*p++ = c->active;
	put32(&p, c->interrupt_pending);
	put32(&p, c->interrupt_flags);
	*p++ = c->irq_pending_udre;
	*p++ = c->irq_pending_spi;
	*p++ = c->eeardy;
	PUT_INT(&p, c->halted);
	put16(&p, c->illegal_opcode);
	PUT_INT(&p, c->illegal_count);
	*p++ = c->illegal_tag;
	put32(&p, c->spm_writes);
	put32(&p, c->rng_seed);
	return (size_t)(p - dst);
}

static size_t get_cpu(struct gbuc_board *b, const uint8_t *src)
{
	struct gbuc_ctx *c = &b->ctx;
	const uint8_t *p = src;

	GET_BYTES(&p, c->regfile, sizeof(c->regfile));
	c->sreg = *p++;
	c->pc = get32(&p);
	c->sp = get32(&p);
	c->cycles = get64(&p);
	c->last_timer_update = get64(&p);
	c->next_timer_event = get64(&p);
	c->frames = get64(&p);
	c->timer0 = get32(&p);
	c->timer1 = get32(&p);
	c->t0_ocf = *p++;
	c->t1_ocf = *p++;
	c->t1_ovf = *p++;
	c->clock_prescale = *p++;
	c->lockbits = *p++;
	c->active = *p++;
	c->interrupt_pending = get32(&p);
	c->interrupt_flags = get32(&p);
	c->irq_pending_udre = *p++;
	c->irq_pending_spi = *p++;
	c->eeardy = *p++;
	c->halted = GET_INT(&p);
	c->illegal_opcode = get16(&p);
	c->illegal_count = GET_INT(&p);
	c->illegal_tag = *p++;
	c->spm_writes = get32(&p);
	c->rng_seed = get32(&p);
	return (size_t)(p - src);
}

/* ============================================================== block: io
 * The whole data window (ctx->io[]), which is §6.11's "io" list AND its "timer"
 * list: the TCCR/TCNT/OCR registers, SPCR/SPSR, ADMUX/ADCSRA/ADCH/ADCL, UCSR*,
 * EECR/EEDR/EEAR
 * all live in these 256 bytes (ctx.h's data-address table). SPL/SPH are its mirrors
 * of ctx->sp (ctx.h's "VERIFIED, DO NOT CHANGE" block) and travel with it. */
static size_t put_io(const struct gbuc_board *b, uint8_t *dst)
{
	uint8_t *p = dst;

	PUT_BYTES(&p, b->ctx.io, sizeof(b->ctx.io));
	return (size_t)(p - dst);
}

static size_t get_io(struct gbuc_board *b, const uint8_t *src)
{
	uint8_t *p = (uint8_t *)src;

	GET_BYTES(&p, b->ctx.io, sizeof(b->ctx.io));
	return (size_t)(p - src);
}

/* ============================================================ block: sram */
static size_t put_sram(const struct gbuc_board *b, uint8_t *dst)
{
	uint8_t *p = dst;

	PUT_BYTES(&p, b->ctx.sram, sizeof(b->ctx.sram));
	return (size_t)(p - dst);
}

static size_t get_sram(struct gbuc_board *b, const uint8_t *src)
{
	uint8_t *p = (uint8_t *)src;

	GET_BYTES(&p, b->ctx.sram, sizeof(b->ctx.sram));
	return (size_t)(p - src);
}

/* ========================================================== block: eeprom
 * The 1 KB array (plan.md §6.6, §6.11's "eeprom" row). NOT the §6.6 FILE: that is
 * the host side of the model and state.h names the rule (gbuc_eeprom_file_sync()
 * re-opens it after a restore; a restore never reads it over the state). */
static size_t put_eeprom(const struct gbuc_board *b, uint8_t *dst)
{
	uint8_t *p = dst;

	PUT_BYTES(&p, b->ctx.eeprom, sizeof(b->ctx.eeprom));
	return (size_t)(p - dst);
}

static size_t get_eeprom(struct gbuc_board *b, const uint8_t *src)
{
	uint8_t *p = (uint8_t *)src;

	GET_BYTES(&p, b->ctx.eeprom, sizeof(b->ctx.eeprom));
	return (size_t)(p - src);
}

/* =========================================================== block: eemod
 * The EEPROM model's write in flight (src/eeprom.c, plan2-port §4 P2 unit 1): a
 * state saved between the EEPE strobe and its completion must still land the write,
 * and an armed EEMPE window must expire. */
static size_t put_eemod(const struct gbuc_board *b, uint8_t *dst)
{
	const struct gbuc_eeprom *e = &b->eeprom;
	uint8_t *p = dst;

	*p++ = e->writing;
	*p++ = e->armed;
	put64(&p, e->commit_cycle);
	put64(&p, e->eempe_cycle);
	put16(&p, e->latch_addr);
	*p++ = e->latch_data;
	put64(&p, e->delay);
	return (size_t)(p - dst);
}

static size_t get_eemod(struct gbuc_board *b, const uint8_t *src)
{
	struct gbuc_eeprom *e = &b->eeprom;
	const uint8_t *p = src;

	e->writing = *p++;
	e->armed = *p++;
	e->commit_cycle = get64(&p);
	e->eempe_cycle = get64(&p);
	e->latch_addr = get16(&p);
	e->latch_data = *p++;
	e->delay = get64(&p);
	return (size_t)(p - src);
}

/* =========================================================== block: flash
 * Only at GBUC_STATE_FLASH = 1 (state.h names both sides). The 16 KB program memory
 * as 32 768 BYTES, low byte of each word first — the same row order
 * gbuc_ctx_load_flash() builds from (ctx.h, plan.md §6.1). */
static size_t put_flash(const struct gbuc_board *b, uint8_t *dst)
{
#if GBUC_STATE_FLASH
	uint8_t *p = dst;
	uint32_t w;

	for (w = 0u; w < GBUC_FLASH_WORDS; w++) {
		put16(&p, b->ctx.flash[w]);
	}
	return (size_t)(p - dst);
#else
	(void)b;   /* knob 0: the block has size 0, nothing to write (see SB_FLASH) */
	(void)dst;
	return 0u;
#endif
}

static size_t get_flash(struct gbuc_board *b, const uint8_t *src)
{
#if GBUC_STATE_FLASH
	const uint8_t *p = src;
	uint32_t w;

	for (w = 0u; w < GBUC_FLASH_WORDS; w++) {
		b->ctx.flash[w] = get16(&p);
	}
	return (size_t)(p - src);
#else
	(void)b;
	(void)src;
	return 0u;
#endif
}

/* ============================================================= block: lcd
 * plan.md §6.11's "lcd" row, in its own words: page RAM 84x6, x, y, extended,
 * powerdown, invert/blank mode, vop, dc, ce, rst. The census counters (bytes_data,
 * cmd_grp[], …) are NOT here: they are diag-family counters (lcd.h calls them the
 * P0.6 census), and the panel's census is printed from the diag summary, which a
 * restore does not rewind. */
static size_t put_lcd(const struct gbuc_board *b, uint8_t *dst)
{
	const struct gbuc_lcd *l = &b->lcd;
	uint8_t *p = dst;

	PUT_BYTES(&p, l->ram, sizeof(l->ram));
	*p++ = l->x;
	*p++ = l->y;
	PUT_INT(&p, l->extended);
	PUT_INT(&p, l->powerdown);
	PUT_INT(&p, l->allon);
	PUT_INT(&p, l->blank);
	PUT_INT(&p, l->invert);
	PUT_INT(&p, l->vertical);
	*p++ = l->vop;
	*p++ = l->temp;
	*p++ = l->bias;
	PUT_INT(&p, l->rst);
	PUT_INT(&p, l->ce);
	PUT_INT(&p, l->dc);
	PUT_INT(&p, l->in_reset);
	return (size_t)(p - dst);
}

static size_t get_lcd(struct gbuc_board *b, const uint8_t *src)
{
	struct gbuc_lcd *l = &b->lcd;
	const uint8_t *p = src;

	GET_BYTES(&p, l->ram, sizeof(l->ram));
	l->x = *p++;
	l->y = *p++;
	l->extended = GET_INT(&p);
	l->powerdown = GET_INT(&p);
	l->allon = GET_INT(&p);
	l->blank = GET_INT(&p);
	l->invert = GET_INT(&p);
	l->vertical = GET_INT(&p);
	l->vop = *p++;
	l->temp = *p++;
	l->bias = *p++;
	l->rst = GET_INT(&p);
	l->ce = GET_INT(&p);
	l->dc = GET_INT(&p);
	l->in_reset = GET_INT(&p);
	return (size_t)(p - src);
}

/* =========================================================== block: audio
 * §6.11's "audio" row is "last ocr2b, low-pass state, resampler phase". This model
 * (src/audio.c, plan2-port §4 P3) has exactly those three, plus the frame's PENDING
 * write stream and the DC-block mean, and both decide the next frame's samples:
 *   - ev_*[]: the writes the frame fill has not consumed yet. The window is the
 *     frame's cycle span, so a restore mid-frame must keep them (the fixed-size
 *     block carries all GBUC_AUDIO_EVENTS slots, consumed and pending alike:
 *     the array content is state, its length is not).
 *   - dc_sum/dc_n/dc: the running mean is the DC term of the levels played so far,
 *     i.e. the model's state (P3 unit 5 measured that its time constant IS dc_n).
 *   - rc: the §6.5 low-pass state (GBUC_AUDIO_RC), d16/mode_cur: the duty axis.
 * The census (w, samples, peak, gap_*, chg_*) travels as well: the log line after a
 * load continues the census of the saved run. */
static size_t put_audio(const struct gbuc_board *b, uint8_t *dst)
{
	const struct gbuc_audio *a = &b->audio;
	uint8_t *p = dst;
	unsigned i;

	for (i = 0u; i < GBUC_AUDIO_EVENTS; i++) {
		put64(&p, a->ev_cycle[i]);
	}
	for (i = 0u; i < GBUC_AUDIO_EVENTS; i++) {
		*p++ = a->ev_val[i];
	}
	for (i = 0u; i < GBUC_AUDIO_EVENTS; i++) {
		PUT_INT(&p, a->ev_lvl[i]);
	}
	put32(&p, a->ev_n);
	*p++ = a->held;
	PUT_INT(&p, a->held_lvl);
	PUT_INT(&p, a->have_held);
	put32(&p, a->d16);
	PUT_INT(&p, a->rc);
	*p++ = a->mode_cur;
	put64(&p, a->last_cycle);
	PUT_INT(&p, a->have_last_cycle);
	put64(&p, a->dc_sum);
	put64(&p, a->dc_n);
	PUT_INT(&p, a->dcblock);
	PUT_INT(&p, a->dc);
	put64(&p, a->w);
	put64(&p, a->w_wave);
	put64(&p, a->wave_changed);
	put64(&p, a->wave_frozen);
	put64(&p, a->wave_top0);
	for (i = 0u; i < 8u; i++) {
		put64(&p, a->mode_w[i]);
	}
	put32(&p, a->d16_min);
	put32(&p, a->d16_max);
	put32(&p, a->hz100_max);
	put64(&p, a->events_lost);
	put64(&p, a->clock_back);
	put64(&p, a->samples);
	put64(&p, a->muted);
	put64(&p, a->frames);
	PUT_INT(&p, a->peak);
	PUT_INT(&p, a->peak_frame);
	PUT_INT(&p, a->rms_frame);
	*p++ = a->val_min;
	*p++ = a->val_max;
	PUT_INT(&p, a->mean_frame);
	put32(&p, a->tone_hz100);
	put32(&p, a->chg_frame);
	put32(&p, a->chg_max);
	put64(&p, a->gap_min);
	put64(&p, a->gap_max);
	put64(&p, a->gap_sum);
	put64(&p, a->gap_n);
	put64(&p, a->last_ev_cycle);
	PUT_INT(&p, a->have_ev_cycle);
	return (size_t)(p - dst);
}

static size_t get_audio(struct gbuc_board *b, const uint8_t *src)
{
	struct gbuc_audio *a = &b->audio;
	const uint8_t *p = src;
	unsigned i;

	for (i = 0u; i < GBUC_AUDIO_EVENTS; i++) {
		a->ev_cycle[i] = get64(&p);
	}
	for (i = 0u; i < GBUC_AUDIO_EVENTS; i++) {
		a->ev_val[i] = *p++;
	}
	for (i = 0u; i < GBUC_AUDIO_EVENTS; i++) {
		a->ev_lvl[i] = GET_INT(&p);
	}
	a->ev_n = (unsigned)get32(&p);
	a->held = *p++;
	a->held_lvl = GET_INT(&p);
	a->have_held = GET_INT(&p);
	a->d16 = get32(&p);
	a->rc = GET_INT(&p);
	a->mode_cur = *p++;
	a->last_cycle = get64(&p);
	a->have_last_cycle = GET_INT(&p);
	a->dc_sum = get64(&p);
	a->dc_n = get64(&p);
	a->dcblock = GET_INT(&p);
	a->dc = GET_INT(&p);
	a->w = get64(&p);
	a->w_wave = get64(&p);
	a->wave_changed = get64(&p);
	a->wave_frozen = get64(&p);
	a->wave_top0 = get64(&p);
	for (i = 0u; i < 8u; i++) {
		a->mode_w[i] = get64(&p);
	}
	a->d16_min = get32(&p);
	a->d16_max = get32(&p);
	a->hz100_max = get32(&p);
	a->events_lost = get64(&p);
	a->clock_back = get64(&p);
	a->samples = get64(&p);
	a->muted = get64(&p);
	a->frames = get64(&p);
	a->peak = GET_INT(&p);
	a->peak_frame = GET_INT(&p);
	a->rms_frame = GET_INT(&p);
	a->val_min = *p++;
	a->val_max = *p++;
	a->mean_frame = GET_INT(&p);
	a->tone_hz100 = get32(&p);
	a->chg_frame = (unsigned)get32(&p);
	a->chg_max = (unsigned)get32(&p);
	a->gap_min = get64(&p);
	a->gap_max = get64(&p);
	a->gap_sum = get64(&p);
	a->gap_n = get64(&p);
	a->last_ev_cycle = get64(&p);
	a->have_ev_cycle = GET_INT(&p);
	return (size_t)(p - src);
}

/* ============================================================ block: spi
 * The transfer state of src/spi.c (plan2-port §3 P0.1). The subscriber LIST is
 * pointers (the panel sink board.c registers) and is never serialized; the re-attach
 * after a restore is gbuc_board_hooks_attach(). */
static size_t put_spi(const struct gbuc_board *b, uint8_t *dst)
{
	const struct gbuc_spi *s = &b->spi;
	uint8_t *p = dst;

	*p++ = s->read_buffer;
	*p++ = s->bb_byte;
	*p++ = s->bb_bit;
	*p++ = s->last_portb;
	*p++ = s->miso_read;
	*p++ = (uint8_t)s->raising;
	put64(&p, s->writes);
	put64(&p, s->writes_active);
	put64(&p, s->reads);
	put64(&p, s->rx);
	put64(&p, s->delivered);
	put64(&p, s->fanout);
	put64(&p, s->spif_set);
	put64(&p, s->spif_clear);
	put64(&p, s->held);
	put64(&p, s->bb_edges);
	put64(&p, s->bb_bytes);
	PUT_INT(&p, s->logged);
	return (size_t)(p - dst);
}

static size_t get_spi(struct gbuc_board *b, const uint8_t *src)
{
	struct gbuc_spi *s = &b->spi;
	const uint8_t *p = src;

	s->read_buffer = *p++;
	s->bb_byte = *p++;
	s->bb_bit = *p++;
	s->last_portb = *p++;
	s->miso_read = *p++;
	s->raising = (int)(*p++);
	s->writes = get64(&p);
	s->writes_active = get64(&p);
	s->reads = get64(&p);
	s->rx = get64(&p);
	s->delivered = get64(&p);
	s->fanout = get64(&p);
	s->spif_set = get64(&p);
	s->spif_clear = get64(&p);
	s->held = get64(&p);
	s->bb_edges = get64(&p);
	s->bb_bytes = get64(&p);
	s->logged = GET_INT(&p);
	return (size_t)(p - src);
}

/* ========================================================== block: usart
 * The transmitter state of src/usart.c (plan2-port §4 P1): the in-progress
 * TransmitLog line is machine state (it is flushed on '\n', so a state mid-line
 * must keep the characters already collected), the counters are the census. */
static size_t put_usart(const struct gbuc_board *b, uint8_t *dst)
{
	const struct gbuc_usart *u = &b->usart;
	uint8_t *p = dst;

	*p++ = (uint8_t)u->raising;
	*p++ = u->last_char;
	PUT_BYTES(&p, u->line, sizeof(u->line));
	put32(&p, u->line_n);
	put64(&p, u->tx);
	put64(&p, u->tx_lines);
	put64(&p, u->held);
	put64(&p, u->ignored);
	put64(&p, u->ucsra_r);
	put64(&p, u->ucsra_w);
	put64(&p, u->ucsrb_w);
	PUT_INT(&p, u->logged);
	return (size_t)(p - dst);
}

static size_t get_usart(struct gbuc_board *b, const uint8_t *src)
{
	struct gbuc_usart *u = &b->usart;
	const uint8_t *p = src;

	u->raising = (int)(*p++);
	u->last_char = *p++;
	GET_BYTES(&p, u->line, sizeof(u->line));
	u->line_n = (unsigned)get32(&p);
	u->tx = get64(&p);
	u->tx_lines = get64(&p);
	u->held = get64(&p);
	u->ignored = get64(&p);
	u->ucsra_r = get64(&p);
	u->ucsra_w = get64(&p);
	u->ucsrb_w = get64(&p);
	u->logged = GET_INT(&p);
	return (size_t)(p - src);
}

/* =========================================================== block: sd
 * The read-only card of plan2-port §4 P4b. The command engine IS machine state: a
 * state taken mid-CMD17 must keep the 516-byte response the card has queued, or the
 * master's next clock gets a byte it never asked for. The fd is not (a handle, like
 * the hook pointers state.h excludes); the path is, so the restore re-opens it. */
static size_t put_sd(const struct gbuc_board *b, uint8_t *dst)
{
	const struct gbuc_sd *s = &b->sd;
	uint8_t *p = dst;
	unsigned i;

	PUT_BYTES(&p, s->received, sizeof(s->received));
	PUT_BYTES(&p, s->buffer, sizeof(s->buffer));
	*p++ = s->status;
	put32(&p, s->index);
	put32(&p, s->bytes_to_send);
	put32(&p, s->send_index);
	put32(&p, (uint32_t)s->app_command);
	*p++ = s->portb;
	*p++ = s->ddrb;
	put32(&p, (uint32_t)s->selected);
	put32(&p, (uint32_t)s->present);
	put64(&p, s->bytes);
	put64(&p, s->blocks);
	put32(&p, (uint32_t)s->enabled);
	PUT_BYTES(&p, s->path, sizeof(s->path));
	for (i = 0u; i < GBUC_SD_N_CMD; i++) {
		put64(&p, s->cmd[i]);
	}
	put64(&p, s->cs_gate);
	put64(&p, s->reads);
	put64(&p, s->zeros);
	put64(&p, s->out_of_range);
	put64(&p, s->bytes_sent);
	put64(&p, s->index_wrap);
	PUT_INT(&p, s->logged);
	return (size_t)(p - dst);
}

static size_t get_sd(struct gbuc_board *b, const uint8_t *src)
{
	struct gbuc_sd *s = &b->sd;
	const uint8_t *p = src;
	unsigned i;

	GET_BYTES(&p, s->received, sizeof(s->received));
	GET_BYTES(&p, s->buffer, sizeof(s->buffer));
	s->status = *p++;
	s->index = get32(&p);
	s->bytes_to_send = (uint32_t)get32(&p);
	s->send_index = (uint32_t)get32(&p);
	s->app_command = (int)get32(&p);
	s->portb = *p++;
	s->ddrb = *p++;
	s->selected = (int)get32(&p);
	s->present = (int)get32(&p);
	s->bytes = get64(&p);
	s->blocks = get64(&p);
	s->enabled = (int)get32(&p);
	GET_BYTES(&p, s->path, sizeof(s->path));
	for (i = 0u; i < GBUC_SD_N_CMD; i++) {
		s->cmd[i] = get64(&p);
	}
	s->cs_gate = get64(&p);
	s->reads = get64(&p);
	s->zeros = get64(&p);
	s->out_of_range = get64(&p);
	s->bytes_sent = get64(&p);
	s->index_wrap = get64(&p);
	s->logged = GET_INT(&p);
	s->fd = -1;   /* a restored handle is not a handle: gbuc_sd_set_path() opens it */
	return (size_t)(p - src);
}

/* =========================================================== block: board
 * pin_level[] is the published PIN bytes (plan.md §6.3). The FRAME/CLOCK counters
 * (cycles_ran, frames_ran, slices_ran, stalls) are NOT here: board.c's own rule is
 * that they are the plan.md §10.2 perf numerator and stay cumulative across a
 * restore. keys are §6.11's "input: none (transient)". */
static size_t put_board(const struct gbuc_board *b, uint8_t *dst)
{
	uint8_t *p = dst;

	PUT_BYTES(&p, b->pin_level, sizeof(b->pin_level));
	PUT_INT(&p, b->stall_logged);
	return (size_t)(p - dst);
}

static size_t get_board(struct gbuc_board *b, const uint8_t *src)
{
	const uint8_t *p = src;

	GET_BYTES(&p, b->pin_level, sizeof(b->pin_level));
	b->stall_logged = GET_INT(&p);
	return (size_t)(p - src);
}

/* ============================================================== the blob API */

size_t gbuc_state_size(void)
{
	size_t n = 0u;
	unsigned i;

	for (i = 0u; i < GBUC_STATE_BLOCKS; i++) {
		n += g_blocks[i].size;
	}
	return n;
}

unsigned gbuc_state_block_count(void)
{
	return (unsigned)GBUC_STATE_BLOCKS;
}

const struct gbuc_state_block *gbuc_state_block(unsigned i)
{
	return (i < GBUC_STATE_BLOCKS) ? &g_blocks[i] : NULL;
}

size_t gbuc_state_block_size(const char *name)
{
	unsigned i;

	for (i = 0u; i < GBUC_STATE_BLOCKS; i++) {
		if (strcmp(g_blocks[i].name, name) == 0) {
			return g_blocks[i].size;
		}
	}
	return 0u;
}

int gbuc_state_flash_knob(void)
{
	return GBUC_STATE_FLASH;
}

uint32_t gbuc_state_fnv1a(const uint8_t *p, size_t n)
{
	uint32_t h = 2166136261u;   /* FNV-1a 32-bit: eeprom.c's file fingerprint family */
	size_t i;

	for (i = 0u; i < n; i++) {
		h = (h ^ (uint32_t)p[i]) * 16777619u;
	}
	return h;
}

size_t gbuc_state_serialize(const struct gbuc_board *b, uint8_t *dst, size_t size,
	uint32_t rom_crc32, uint32_t rom_size)
{
	uint8_t *p = dst;
	unsigned i;

	if (b == NULL || dst == NULL || size < gbuc_state_size()) {
		return 0u;
	}

	/* Block by block, in table order. The index is compile-time static in the
	 * switch; a new block means one case here + one row in the table, and
	 * gbuc_state_layout_selftest() fails if the two disagree. */
	for (i = 0u; i < GBUC_STATE_BLOCKS; i++) {
		const char *name = g_blocks[i].name;

		if (strcmp(name, "header") == 0) {
			p += put_header(b, p, rom_crc32, rom_size);
		} else if (strcmp(name, "cpu") == 0) {
			p += put_cpu(b, p);
		} else if (strcmp(name, "io") == 0) {
			p += put_io(b, p);
		} else if (strcmp(name, "sram") == 0) {
			p += put_sram(b, p);
		} else if (strcmp(name, "eeprom") == 0) {
			p += put_eeprom(b, p);
		} else if (strcmp(name, "eemod") == 0) {
			p += put_eemod(b, p);
		} else if (strcmp(name, "flash") == 0) {
			p += put_flash(b, p);
		} else if (strcmp(name, "lcd") == 0) {
			p += put_lcd(b, p);
		} else if (strcmp(name, "audio") == 0) {
			p += put_audio(b, p);
		} else if (strcmp(name, "spi") == 0) {
			p += put_spi(b, p);
		} else if (strcmp(name, "sd") == 0) {
			p += put_sd(b, p);
		} else if (strcmp(name, "usart") == 0) {
			p += put_usart(b, p);
		} else if (strcmp(name, "board") == 0) {
			p += put_board(b, p);
		} else {
			return 0u;   /* table and writer out of sync: never a partial blob */
		}
	}

	g_census.saves++;
	g_census.bytes_saved += (size_t)(p - dst);
	g_census.last_fnv = gbuc_state_fnv1a(dst, (size_t)(p - dst));
	return (size_t)(p - dst);
}

void gbuc_state_refusal_message(const struct gbuc_state_refusal *why,
	char *out, size_t n)
{
	if (out == NULL || n == 0u) {
		return;
	}
	out[0] = '\0';
	if (why == NULL) {
		return;
	}
	switch (why->kind) {
	case GBUC_STATE_NO_MAGIC:
		snprintf(out, n, "Savestate is not a GBUC state");
		break;
	case GBUC_STATE_REFUSE_VERSION:
		snprintf(out, n, "Savestate version %u is not readable by this core "
			"(core version %u; v%u was a header-only state with no machine body)",
			why->got_version, GBUC_STATE_VERSION, GBUC_STATE_V1_HEADER);
		break;
	case GBUC_STATE_ROM_CRC:
	case GBUC_STATE_ROM_SIZE:
		snprintf(out, n, "Savestate belongs to a different game "
			"(state: crc 0x%08X size %u; loaded ROM: crc 0x%08X size %u)",
			why->got_crc, why->got_size, why->want_crc, why->want_size);
		break;
	case GBUC_STATE_NO_BUFFER:
		snprintf(out, n, "Savestate is too small (%u of %u bytes)",
			(unsigned)why->got_bytes, (unsigned)why->want_bytes);
		break;
	case GBUC_STATE_LAYOUT:
		snprintf(out, n, "Savestate does not match this build's state layout");
		break;
	default:
		snprintf(out, n, "Savestate refused");
		break;
	}
}

/* One refusal leg: name it in `why`, LOG it (plan.md §6.11 requires the refusal to
 * come "with a message", and risk R10 is the silent cross-game save), count it, and
 * leave the board UNTOUCHED — every leg runs before the first byte is stored. */
static int state_refuse(struct gbuc_state_refusal *why, int kind)
{
	if (why != NULL) {
		char msg[256];

		why->kind = kind;
		gbuc_state_refusal_message(why, msg, sizeof(msg));
		LOGE("savestate: refused — %s", msg);
	}
	g_census.refused++;
	return 0;
}

int gbuc_state_deserialize(struct gbuc_board *b, const uint8_t *src, size_t size,
	uint32_t rom_crc32, uint32_t rom_size, struct gbuc_state_refusal *why)
{
	uint32_t version = 0u, st_crc = 0u, st_size = 0u;
	size_t need = gbuc_state_size();
	const uint8_t *p;
	unsigned i;

	if (why != NULL) {
		memset(why, 0, sizeof(*why));
		why->want_bytes = need;
		why->got_bytes = size;
		why->want_crc = rom_crc32;
		why->want_size = rom_size;
	}
	if (b == NULL || src == NULL) {
		return state_refuse(why, GBUC_STATE_NO_BUFFER);
	}
	if (size < GBUC_STATE_HEADER_SIZE) {
		return state_refuse(why, GBUC_STATE_NO_BUFFER);
	}
	if (memcmp(src, GBUC_STATE_MAGIC, GBUC_STATE_MAGIC_LEN) != 0) {
		return state_refuse(why, GBUC_STATE_NO_MAGIC);
	}
	get_header(src, &version, &st_crc, &st_size);
	if (why != NULL) {
		why->got_version = version;
		why->got_crc = st_crc;
		why->got_size = st_size;
	}
	if (version != GBUC_STATE_VERSION) {
		return state_refuse(why, GBUC_STATE_REFUSE_VERSION);
	}
	/* plan.md §6.11's ROM gate (risk R10): a state is only restored onto the ROM it
	 * was made for. A zero field on BOTH sides is the no-ROM case (g_rom_size == 0
	 * in the glue), which is why 0/0 accepts and a one-sided zero refuses. */
	if ((rom_crc32 != 0u || st_crc != 0u) && rom_crc32 != st_crc) {
		return state_refuse(why, GBUC_STATE_ROM_CRC);
	}
	if ((rom_size != 0u || st_size != 0u) && rom_size != st_size) {
		return state_refuse(why, GBUC_STATE_ROM_SIZE);
	}
	if (size < need) {
		/* A v1 (16-byte) state is refused by the version leg above, so this leg is a
		 * truncated v2 blob: refuse it whole, no partial restore. */
		return state_refuse(why, GBUC_STATE_NO_BUFFER);
	}

	/* Validated. The body starts after the header. */
	p = src + GBUC_STATE_HEADER_SIZE;
	for (i = 1u; i < GBUC_STATE_BLOCKS; i++) {
		const char *name = g_blocks[i].name;

		if (strcmp(name, "cpu") == 0) {
			p += get_cpu(b, p);
		} else if (strcmp(name, "io") == 0) {
			p += get_io(b, p);
		} else if (strcmp(name, "sram") == 0) {
			p += get_sram(b, p);
		} else if (strcmp(name, "eeprom") == 0) {
			p += get_eeprom(b, p);
		} else if (strcmp(name, "eemod") == 0) {
			p += get_eemod(b, p);
		} else if (strcmp(name, "flash") == 0) {
			p += get_flash(b, p);
		} else if (strcmp(name, "lcd") == 0) {
			p += get_lcd(b, p);
		} else if (strcmp(name, "spi") == 0) {
			p += get_spi(b, p);
		} else if (strcmp(name, "sd") == 0) {
			p += get_sd(b, p);
		} else if (strcmp(name, "audio") == 0) {
			p += get_audio(b, p);
		} else if (strcmp(name, "usart") == 0) {
			p += get_usart(b, p);
		} else if (strcmp(name, "board") == 0) {
			p += get_board(b, p);
		} else {
			return state_refuse(why, GBUC_STATE_LAYOUT);
		}
	}

	g_census.loads++;
	g_census.bytes_loaded += size;
	g_census.last_fnv = gbuc_state_fnv1a(src, size);
	if (why != NULL) {
		why->kind = GBUC_STATE_OK;
	}
	return 1;
}

const struct gbuc_state_census *gbuc_state_census(void)
{
	return &g_census;
}

void gbuc_state_census_reset(void)
{
	memset(&g_census, 0, sizeof(g_census));
}

/* The layout gate: every block writer must consume exactly its table size, and the
 * sum must be gbuc_state_size(). Run on a live board by tests/board_test stage 19. */
int gbuc_state_layout_selftest(const struct gbuc_board *b,
	size_t *reported, size_t *written)
{
	static uint8_t scratch[GBUC_STATE_SIZE];
	size_t total = 0u;
	int bad = 0;
	unsigned i;

	if (b == NULL) {
		return -1;
	}
	for (i = 0u; i < GBUC_STATE_BLOCKS; i++) {
		const char *name = g_blocks[i].name;
		size_t got = 0u;
		uint8_t *p = scratch + total;

		if (strcmp(name, "header") == 0) {
			got = put_header(b, p, 0u, 0u);
		} else if (strcmp(name, "cpu") == 0) {
			got = put_cpu(b, p);
		} else if (strcmp(name, "io") == 0) {
			got = put_io(b, p);
		} else if (strcmp(name, "sram") == 0) {
			got = put_sram(b, p);
		} else if (strcmp(name, "eeprom") == 0) {
			got = put_eeprom(b, p);
		} else if (strcmp(name, "eemod") == 0) {
			got = put_eemod(b, p);
		} else if (strcmp(name, "flash") == 0) {
			got = put_flash(b, p);
		} else if (strcmp(name, "lcd") == 0) {
			got = put_lcd(b, p);
		} else if (strcmp(name, "audio") == 0) {
			got = put_audio(b, p);
		} else if (strcmp(name, "spi") == 0) {
			got = put_spi(b, p);
		} else if (strcmp(name, "sd") == 0) {
			got = put_sd(b, p);   /* plan2-port §4 P4b */
		} else if (strcmp(name, "usart") == 0) {
			got = put_usart(b, p);
		} else if (strcmp(name, "board") == 0) {
			got = put_board(b, p);
		}
		if (got != g_blocks[i].size) {
			bad++;
			LOGE("state layout: block %s wrote %u bytes, its table row says %u",
				name, (unsigned)got, (unsigned)g_blocks[i].size);
		}
		total += got;
	}
	if (reported != NULL) {
		*reported = gbuc_state_size();
	}
	if (written != NULL) {
		*written = total;
	}
	if (total != gbuc_state_size()) {
		bad++;
	}
	return bad;
}
