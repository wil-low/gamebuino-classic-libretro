/* GBUC — audio model implementation (plan.md §6.5, plan2-port §4 P3 units 1-2)
 *
 * MIT — Gamebuino Classic (GBUC) libretro core, Copyright (c) 2026 Andrii Ivushkin.
 * See LICENSE (MIT), NOTICE and THIRD-PARTY.md.
 *
 * The model, in the order the header argues it:
 *   1. the subscriptions. AudioPlayer.js:44 subscribes to OCR2B alone, and the
 *      corpus measurement (tests/probe_audio) says OCR2B is the only register the
 *      games write while they play. plan.md §6.5's duty is MODE-dependent, so the
 *      model takes the whole Timer2 group through gbuc_timer_attach_ocr2()
 *      (TCCR2A/TCCR2B/TCNT2/OCR2A/OCR2B — upstream wires a device to exactly those
 *      registers, AtmelContext.cs:254-291) plus DDRD/PORTD for §6.5's "non-PWM ->
 *      static level". On GBUC_AUDIO_MODE = 0 the extra subscriptions only COUNT:
 *      an event is installed by an OCR2B write with golden's mapping, unit 1 exactly.
 *   2. the write stream is cycle-stamped, because the mapping is only meaningful
 *      against the machine clock (plan.md §6.5 "cycle deltas from the CPU clock");
 *   3. one window per libretro frame: the libretro audio contract is one batch of
 *      735 samples per frame (plan.md §5, 44 100 Hz / 60 fps). `span` is the
 *      machine time the window represents — the frame budget, 266 666 cycles —
 *      NOT the cycles the CPU actually ran, so a halted CPU (plan.md §9 M4: a
 *      halted core keeps producing frames) is silent, never a click, and every
 *      frame costs exactly 735 samples at the declared rate;
 *   4. both knob sides map every event to a level at write time, so both timing
 *      fills play the same mapping: gbuc_audio_level() (plan.md §6.5's level and
 *      AudioPlayer.js:50's (v-128)/512 are the same number) on the golden axis, and
 *      gbuc_audio_duty_level() on the decoded one — which is the SAME number when
 *      the decoded duty is OCR2B/256, i.e. on the mode the corpus selects;
 *   5. the low-pass of plan.md §6.5 (`y += (target - y) * k`) runs on the target
 *      level, then the DC-block, then volume/mute (the plan.md §6.10 options).
 */
#include "audio.h"

#include "bus.h"
#include "ctx.h"
#include "diag.h"
#include "timer.h"   /* GBUC_IO_TCCR2A..GBUC_IO_OCR2B (data 0xB0..0xB4), attach_ocr2 */

#include <stddef.h>

/* DS40011 Table 18-9 CS22..0, the same table AtmelProcessor.cs:1574/:1600 uses.
 * Index 0 is "no clock": the counter stops, so the output level freezes. */
unsigned gbuc_audio_prescaler(uint8_t cs22_0)
{
	static const unsigned p[8] = { 0u, 1u, 8u, 32u, 64u, 128u, 256u, 1024u };

	return p[cs22_0 & 7u];
}

int32_t gbuc_audio_duty_level(uint32_t d16)
{
	/* plan.md §6.5's duty -> level: y = (d - 1/2)/2. In the Q16 axis of the header,
	 * y = (d16 - 32768)/4, which for d16 = OCR2B*256 is exactly
	 * (OCR2B - 128)*64 = gbuc_audio_level(OCR2B): the mode axis contains unit 1. */
	return ((int32_t)d16 - (int32_t)GBUC_AUDIO_DUTY_HALF) / 4;
}

/* The PD3 port-pin level (§6.5's "non-PWM -> static level"), on §6.3's ioport rule:
 * an output follows PORTD3, an input reads HIGH on this board (the pull-up), so the
 * level at reset — DDRD3 = 0, PORTD3 = 0 — is HIGH. */
static uint32_t port_pin_duty(const struct gbuc_ctx *ctx)
{
	if (!(ctx->io[GBUC_IO_DDRD] & 0x08u))
		return GBUC_AUDIO_DUTY_FULL;                        /* input, pull-up high */
	return (ctx->io[GBUC_IO_PORTD] & 0x08u) ? GBUC_AUDIO_DUTY_FULL : 0u;
}

struct gbuc_audio_wave gbuc_audio_wave(const struct gbuc_ctx *ctx)
{
	const uint8_t tccra = ctx->io[GBUC_IO_TCCR2A];
	const uint8_t tccrb = ctx->io[GBUC_IO_TCCR2B];
	const uint8_t ocr2a = ctx->io[GBUC_IO_OCR2A];
	const uint8_t ocr2b = ctx->io[GBUC_IO_OCR2B];
	struct gbuc_audio_wave w;
	unsigned p;
	uint32_t d = GBUC_AUDIO_DUTY_HALF;

	w.mode = (uint8_t)(((((uint8_t)(tccrb >> 3)) & 1u) << 2)
		| ((((uint8_t)(tccra >> 1)) & 1u) << 1) | (uint8_t)(tccra & 1u));
	w.com = (uint8_t)((tccra >> 4) & 3u);
	w.cs = (uint8_t)(tccrb & 7u);
	w.top = 0u;
	w.hz100 = 0u;
	w.frozen = 0;
	w.top0 = 0;
	w.port = 0;

	p = gbuc_audio_prescaler(w.cs);

	/* COM2B1:0 (DS40011 Table 18-8): 0 = normal port operation (OC2B disconnected),
	 * 1 = toggle OC2B, 2 = non-inverting PWM / clear on compare match,
	 * 3 = inverting PWM / set on compare match. */
	switch (w.mode) {
	case 0:   /* Normal: OC2B disconnected, PD3 is a port pin. Port operation needs no
	           * timer clock, so CS = 0 does NOT freeze it. */
		w.port = 1;
		d = port_pin_duty(ctx);
		break;

	case 1:   /* 8-bit Phase Correct PWM, TOP = 0xFF. Carrier F/(2*256*P) = 31.25 kHz
	           * at P = 1, the library's "30 kHz PWM on pin 3" (Sound.cpp:61-62). */
		w.top = 1u;
		if (p)
			w.hz100 = (uint32_t)(((uint64_t)GBUC_CLOCK_HZ * 100u) / (2u * 256u * p));
		if (w.com == 2u)
			d = (uint32_t)ocr2b * 256u;
		else if (w.com == 3u)
			d = (uint32_t)(255u - ocr2b) * 256u;
		else if (w.com == 1u)
			d = GBUC_AUDIO_DUTY_HALF;   /* toggle: baseband 1/2 */
		else
			w.port = 1;
		break;

	case 3:   /* Fast PWM, TOP = 0xFF. Carrier F/(256*P) = 62.5 kHz at P = 1 —
	           * the carrier plan.md §6.5's formula names, which this corpus does not
	           * select (it writes WGM20 = 1, mode 1). */
		w.top = 1u;
		if (p)
			w.hz100 = (uint32_t)(((uint64_t)GBUC_CLOCK_HZ * 100u) / (256u * p));
		if (w.com == 2u)
			d = (uint32_t)ocr2b * 256u;
		else if (w.com == 3u)
			d = (uint32_t)(255u - ocr2b) * 256u;
		else if (w.com == 1u)
			d = GBUC_AUDIO_DUTY_HALF;
		else
			w.port = 1;
		break;

	case 5:   /* 8-bit Phase Correct PWM, TOP = OCR2A. The datasheet's duty is
	           * OCR2B/(2*OCR2A): with TOP = OCR2A the reachable range is HALF scale. */
		w.top = 2u;
		if (!ocr2a) {
			w.top0 = 1;
			d = (w.com == 2u) ? GBUC_AUDIO_DUTY_FULL : GBUC_AUDIO_DUTY_HALF;
		} else {
			w.hz100 = p ? (uint32_t)(((uint64_t)GBUC_CLOCK_HZ * 100u) / (2u * (unsigned)ocr2a * p)) : 0u;
			if (w.com == 2u)
				d = ((uint32_t)ocr2b * GBUC_AUDIO_DUTY_FULL) / (2u * (uint32_t)ocr2a);
			else if (w.com == 3u)
				d = ocr2b > ocr2a ? 0u
					: (((uint32_t)(ocr2a - ocr2b) * GBUC_AUDIO_DUTY_FULL) / (uint32_t)ocr2a);
			else if (w.com == 1u)
				d = GBUC_AUDIO_DUTY_HALF;
			else
				w.port = 1;
		}
		break;

	case 7:   /* Fast PWM, TOP = OCR2A: duty = OCR2B/OCR2A. */
		w.top = 2u;
		if (!ocr2a) {
			w.top0 = 1;
			d = (w.com == 2u) ? GBUC_AUDIO_DUTY_FULL : GBUC_AUDIO_DUTY_HALF;
		} else {
			w.hz100 = p ? (uint32_t)(((uint64_t)GBUC_CLOCK_HZ * 100u) / ((unsigned)ocr2a * p)) : 0u;
			if (w.com == 2u)
				d = ocr2b >= ocr2a ? GBUC_AUDIO_DUTY_FULL
					: ((uint32_t)ocr2b * GBUC_AUDIO_DUTY_FULL) / (uint32_t)ocr2a;
			else if (w.com == 3u)
				d = ocr2b > ocr2a ? 0u
					: (((uint32_t)(ocr2a - ocr2b) * GBUC_AUDIO_DUTY_FULL) / (uint32_t)ocr2a);
			else if (w.com == 1u)
				d = GBUC_AUDIO_DUTY_HALF;
			else
				w.port = 1;
		}
		break;

	case 2:   /* CTC, TOP = OCR2A: OC2B toggles on the compare match (COM2B1 = 1) —
	           * baseband 1/2 — or is set/cleared once and stays (COM2B1:0 = 3/2). */
		w.top = 2u;
		w.hz100 = p ? (uint32_t)(((uint64_t)GBUC_CLOCK_HZ * 100u) / (2u * ((unsigned)ocr2a + 1u) * p)) : 0u;
		if (!ocr2a)
			w.top0 = 1;
		if (w.com == 1u)
			d = GBUC_AUDIO_DUTY_HALF;
		else if (w.com == 2u)
			d = 0u;
		else if (w.com == 3u)
			d = GBUC_AUDIO_DUTY_FULL;
		else
			w.port = 1;
		break;

	default:  /* WGM22..0 = 4 and 6 are RESERVED (DS40011 Table 18-8: "their
	           * definitions will follow"). No duty is claimed: the level freezes and
	           * the writes are counted. */
		w.frozen = 1;
		break;
	}

	if (w.port)
		d = port_pin_duty(ctx);
	if (d > GBUC_AUDIO_DUTY_FULL)
		d = GBUC_AUDIO_DUTY_FULL;

	/* CS22..0 = 0 stops the counter, so no compare match can move the output. Mode 0
	 * is exempt: port operation has no need of the timer clock. */
	if (!p && !w.port)
		w.frozen = 1;

	w.d16 = d;
	return w;
}

/* One write to a register the duty is made of: re-decode, and install an event only
 * when the level actually MOVED (that keeps the frame window for the stream that
 * matters, and it is what makes the frozen clock and the reserved modes measurable
 * instead of invisible). */
static void gbuc_audio_note(struct gbuc_audio *a, struct gbuc_ctx *ctx, uint8_t addr)
{
	struct gbuc_audio_wave w = gbuc_audio_wave(ctx);
	int is_ocr2b = (addr == GBUC_IO_OCR2B);
	int32_t lvl;

	a->mode_w[w.mode]++;
	a->mode_cur = w.mode;
	if (!is_ocr2b)
		a->w_wave++;

	if (is_ocr2b) {
		uint8_t newv = ctx->io[GBUC_IO_OCR2B];

		a->w++;
		if (newv < a->val_min)
			a->val_min = newv;
		if (newv > a->val_max)
			a->val_max = newv;
		if (a->diag)
			gbuc_diag_audio_write(a->diag, newv);
	}

	/* The machine clock is not monotone for a guest that resets itself (the blocks.hex
	 * "press A -> the title again" restart, tests/probe_restart): gbuc_ctx_reset()
	 * puts ctx->cycles back. A queue of writes stamped in the clock's FUTURE would
	 * then never drain (every pending write is past the end of every later window),
	 * which is measured: 598 of blocks.hex's 854 writes were counted "lost" in a 120
	 * frame probe run whose key script presses A at frame 30. So the model detects a
	 * clock that moved backwards and drops its pending stream, like every other model
	 * drops its state at a reset (the census is `clock_back`). */
	if (a->have_last_cycle && ctx->cycles < a->last_cycle) {
		a->clock_back++;
		a->ev_n = 0u;
		a->have_held = 0;
		a->held = 0u;
		a->d16 = GBUC_AUDIO_DUTY_FULL;      /* what the reset leaves on the pin (§6.3) */
		a->rc = gbuc_audio_duty_level(a->d16);
		a->mode_cur = 0u;
		a->have_ev_cycle = 0;   /* the gap census restarts with the clock */
	}
	a->last_cycle = ctx->cycles;
	a->have_last_cycle = 1;

#if GBUC_AUDIO_MODE
	if (w.frozen) {
		a->wave_frozen++;      /* the duty cannot move: counted, not invented */
		return;
	}
	if (w.top0)
		a->wave_top0++;
	if (w.d16 == a->d16)
		return;                /* a write that does not change the level makes no event */

	a->d16 = w.d16;
	lvl = gbuc_audio_duty_level(w.d16);
	if (w.d16 < a->d16_min)
		a->d16_min = w.d16;
	if (w.d16 > a->d16_max)
		a->d16_max = w.d16;
	if (w.hz100 > a->hz100_max)
		a->hz100_max = w.hz100;
	a->wave_changed++;
#else
	(void)w;
	lvl = gbuc_audio_level(is_ocr2b ? ctx->io[GBUC_IO_OCR2B] : 0u);
	if (!is_ocr2b)
		return;                /* unit 1: AudioPlayer.js:44 subscribes to OCR2B alone */
#endif

	if (a->ev_n < GBUC_AUDIO_EVENTS) {
		a->ev_cycle[a->ev_n] = ctx->cycles;
		a->ev_val[a->ev_n] = ctx->io[GBUC_IO_OCR2B];
		a->ev_lvl[a->ev_n] = lvl;
		a->ev_n++;

		/* The write cadence, in machine cycles (the buzz census's machine side):
		 * the corpus's densest titles write the sound pin at the library's Timer1
		 * ISR rate, and this census is what names that rate without assuming it. */
		if (a->have_ev_cycle) {
			const uint64_t d = ctx->cycles >= a->last_ev_cycle
				? ctx->cycles - a->last_ev_cycle : 0u;

			if (d < a->gap_min)
				a->gap_min = d;
			if (d > a->gap_max)
				a->gap_max = d;
			a->gap_sum += d;
			a->gap_n++;
		}
		a->last_ev_cycle = ctx->cycles;
		a->have_ev_cycle = 1;
	} else {
		/* A frame with more than GBUC_AUDIO_EVENTS writes: counted, never silently
		 * dropped (the bus.c chain-bound rule). */
		a->events_lost++;
	}
}

static void timer2_write(void *user, struct gbuc_ctx *ctx, unsigned addr,
	uint8_t oldv, uint8_t newv)
{
	(void)oldv;
	(void)newv;
	gbuc_audio_note((struct gbuc_audio *)user, ctx, (uint8_t)addr);
}

static void portd_write(void *user, struct gbuc_ctx *ctx, unsigned addr,
	uint8_t oldv, uint8_t newv)
{
	(void)oldv;

	/* Only bit 3 (PD3 = OC2B = the SOUND pin, plan.md §2) can move the level; a write
	 * that leaves it alone is not a sound event. */
	if (((oldv ^ newv) & 0x08u) == 0u)
		return;
	gbuc_audio_note((struct gbuc_audio *)user, ctx, (uint8_t)addr);
}

void gbuc_audio_attach(struct gbuc_audio *a, struct gbuc_ctx *ctx, struct gbuc_diag *diag)
{
	a->diag = diag;
	gbuc_timer_attach_ocr2(ctx, timer2_write, a);   /* TCCR2A/TCCR2B/TCNT2/OCR2A/OCR2B */
	gbuc_bus_attach_write(ctx, GBUC_IO_DDRD, portd_write, a);
	gbuc_bus_attach_write(ctx, GBUC_IO_PORTD, portd_write, a);
}

void gbuc_audio_reset(struct gbuc_audio *a)
{
	if (a == NULL)
		return;

	a->ev_n = 0u;
	a->have_held = 0;
	a->held = 0u;
	a->held_lvl = 0;
	a->last_cycle = 0u;
	a->have_last_cycle = 0;
	a->clock_back = 0u;
	a->w = 0u;
	a->w_wave = 0u;
	a->wave_changed = 0u;
	a->wave_frozen = 0u;
	a->wave_top0 = 0u;
	a->events_lost = 0u;
	a->samples = 0u;
	a->muted = 0u;
	a->frames = 0u;
	a->dc_sum = 0u;
	a->dc_n = 0u;
	a->dcblock = GBUC_AUDIO_DCBLOCK;
	a->peak = 0;
	a->peak_frame = 0;
	a->rms_frame = 0;
	a->mean_frame = 0;
	a->tone_hz100 = 0u;
	a->chg_frame = 0u;
	a->chg_max = 0u;
	a->gap_min = ~0ull;
	a->gap_max = 0u;
	a->gap_sum = 0u;
	a->gap_n = 0u;
	a->last_ev_cycle = 0u;
	a->have_ev_cycle = 0;
	a->dc = 0;
	a->val_min = 255u;
	a->val_max = 0u;
	a->mode_cur = 0u;
	a->hz100_max = 0u;
	{
		int i;

		for (i = 0; i < 8; i++)
			a->mode_w[i] = 0u;
	}
	/* The state the machine's reset leaves on the sound pin: TCCR2A/B = 0 (normal
	 * mode, clock stopped), DDRD3 = 0, PORTD3 = 0 => PD3 is an input with its
	 * pull-up => the line is HIGH (§6.3, P0.4's default). The low-pass starts on the
	 * level the pin is at, so a model reset never ramps from an imaginary silence. */
	a->d16 = GBUC_AUDIO_DUTY_FULL;
	a->d16_min = a->d16_max = a->d16;
	a->rc = gbuc_audio_duty_level(a->d16);
#if GBUC_AUDIO_MODE
	a->have_held = 1;
	a->held_lvl = a->rc;
#endif
}

int gbuc_audio_golden(void)
{
	return GBUC_AUDIO_GOLDEN;
}

int gbuc_audio_mode_knob(void)
{
	return GBUC_AUDIO_MODE;
}

int gbuc_audio_rc_knob(void)
{
	return GBUC_AUDIO_RC;
}

int32_t gbuc_audio_level(uint8_t ocr2b)
{
	/* plan.md §6.5 + AudioPlayer.js:50: y = (v - 128)/512, in int16 units
	 * (GBUC_AUDIO_STEP = 64 is the integer image of 32767/512 = 63.96). */
	return ((int32_t)ocr2b - 128) * GBUC_AUDIO_STEP;
}

int32_t gbuc_audio_ac_frame(const struct gbuc_audio *a)
{
	int64_t sq;
	int32_t ac;

	if (a == NULL)
		return 0;

	sq = (int64_t)a->rms_frame * (int64_t)a->rms_frame
		- (int64_t)a->mean_frame * (int64_t)a->mean_frame;
	if (sq <= 0)
		return 0;

	/* Integer square root, no libm in the hot path (the same rule as isqrt_u64). */
	for (ac = 1; (int64_t)ac * (int64_t)ac <= sq; ac++)
		;
	return ac - 1;
}

int gbuc_audio_peak_db(const struct gbuc_audio *a)
{
	int p;
	int db = 0;

	if (a == NULL)
		return -99;

	p = a->peak_frame ? a->peak_frame : a->peak;   /* this frame's peak, the run's as a fallback */
	if (p < 0)
		p = -p;
	if (p == 0)
		return -99;   /* the frame emitted nothing at all: name it, do not report -∞ */

	/* 6 dB per doubling = the bit distance to full scale. Integer-only, no libm in the hot path
	 * (the same rule as isqrt_u64 below). A 152-count peak reads -48 dB: that is the COMMUNIT
	 * answer to "I hear nothing" (doc/device-logs/GBUC-2026-12-06-communit-1.txt, peak 80..152,
	 * ac 62). */
	while (p < 32767 && db < 180) {
		p <<= 1;
		db += 6;
	}
	return -db;
}

/* Integer square root for the RMS census (no libm in the hot path). */
static uint32_t isqrt_u64(uint64_t v)
{
	uint32_t r;

	if (v < 2u)
		return (uint32_t)v;
	for (r = 1u; (uint64_t)r * (uint64_t)r <= v; r++)
		;
	return r - 1u;
}

static void emit(struct gbuc_audio *a, int16_t *out, unsigned k, int32_t lvl,
	int enabled, unsigned volume, uint64_t *sq)
{
	int32_t s;

	if (!enabled) {
		out[k] = 0;
		a->muted++;
		return;   /* nothing is played, so nothing joins the DC mean */
	}

#if GBUC_AUDIO_RC
	/* plan.md §6.5's `y += (target - y) * k`: the RC + speaker bandwidth, as a
	 * one-pole on the TARGET level (the DC-block and the volume come after it, in
	 * §6.5's order). k is a Q16 coefficient, so this is integer-only, and the
	 * arithmetic shift on a negative delta floors toward -inf, which keeps the
	 * settle monotone from both sides. At k = 0 the state IS the target: the unit-1
	 * stream, bit for bit (that is the knob's parity claim). */
	a->rc += (int32_t)(((int64_t)(lvl - a->rc) * (int64_t)GBUC_AUDIO_RC) >> 16);
	s = a->rc;
#else
	s = lvl;
#endif

#if GBUC_AUDIO_DCBLOCK
	/* plan.md §6.5's "DC-block": subtract the DC term of the signal this model has
	 * played. Nothing is tuned — the running mean of the played levels *is* the DC
	 * term, and the piezo buzzer of plan.md §2's schematics passes no steady
	 * current, so a constant drive is silent on the real unit. The mean is taken over
	 * the SOURCE levels (below), never over the model's own output: a block fed by
	 * its own output is a feedback loop that converges to half the level, which is
	 * not silence. With the RC on, the mean of the filtered stream converges on the
	 * same number, so the term stays the signal's, not the filter's.
	 *
	 * Runtime side: a->dcblock carries the side this machine runs - gbuc_audio_reset()
	 * seeds it from GBUC_AUDIO_DCBLOCK (the build knob, src/audio.h) and src/state.c
	 * carries it across a save/load. No core option since plan.md §12 **OD-14** (2026-11-30),
	 * so the A/B is two builds: `make EXTRA_CFLAGS=-DGBUC_AUDIO_DCBLOCK=0`. */
	if (a->dcblock) {
		s = (int32_t)(((int64_t)s - (int64_t)a->dc) * (int32_t)volume / 100);
	} else {
		s = (int32_t)((int64_t)s * (int32_t)volume / 100);
	}
#else
	s = (int32_t)((int64_t)s * (int32_t)volume / 100);
#endif
	if (s > 32767)
		s = 32767;
	if (s < -32768)
		s = -32768;
	out[k] = (int16_t)s;

	a->samples++;
	*sq += (uint64_t)((int32_t)s * (int32_t)s);
	if (s < 0)
		s = -s;
	if (s > a->peak)
		a->peak = s;
	if (s > a->peak_frame)
		a->peak_frame = s;

#if GBUC_AUDIO_DCBLOCK
	/* the running mean of the source level, signed-safe: the sum is kept biased so a
	 * negative mean cannot overflow, and `dc` is the mean of every level played.
	 * Fed only on the side that uses it, so dc_n counts the samples the mean saw. */
	if (a->dcblock) {
		a->dc_sum += (uint64_t)((int64_t)lvl + 32768);
		a->dc_n++;
		a->dc = (int32_t)((int64_t)a->dc_sum / (int64_t)a->dc_n) - 32768;
	}
#endif
}

void gbuc_audio_frame(struct gbuc_audio *a, uint64_t t0, uint64_t span,
	int16_t *out, unsigned n, int enabled, unsigned volume)
{
	uint64_t sq = 0u;
	unsigned i = 0u;

	if (a == NULL || out == NULL || n == 0u)
		return;

	a->peak_frame = 0;
	if (volume > 100u)
		volume = 100u;

#if GBUC_AUDIO_GOLDEN
	/* AudioPlayer.js:49-66 verbatim. StartCycle = t0 (the JS re-arms it at each
	 * buffer drain, :37), CurrentSample = 0, and each write fills
	 * [CurrentSample, sampleNum] with ITS OWN value — the samples between the
	 * previous write and this one get the NEW value, so every level starts early.
	 * The tail is padded with the last value (:35-38), the sample step is the
	 * fixed 362 cycles, and the clamp is to the window end (JS: BufferSize-1). */
	unsigned pos = 0u;
	int have_last = a->have_held;
	int32_t last = a->held_lvl;

	for (i = 0u; i < a->ev_n; i++) {
		uint64_t d = a->ev_cycle[i] >= t0 ? a->ev_cycle[i] - t0 : 0u;
		unsigned sample_num = (unsigned)(d / GBUC_AUDIO_CYCLES_PER_SAMPLE_GOLDEN);

		if (sample_num > n - 1u)
			sample_num = n - 1u;
		while (pos < sample_num)
			emit(a, out, pos++, a->ev_lvl[i], enabled, volume, &sq);
		last = a->ev_lvl[i];
		have_last = 1;
		a->held = a->ev_val[i];
		a->held_lvl = a->ev_lvl[i];
		a->have_held = 1;
	}
	if (have_last) {
		while (pos < n)
			emit(a, out, pos++, last, enabled, volume, &sq);
	} else {
		while (pos < n)
			emit(a, out, pos++, 0, enabled, volume, &sq);
	}
	(void)span;
#else
	/* plan.md §6.5: samples between successive writes, on the machine clock. The
	 * level a write installs applies FROM its cycle FORWARD, and the sample grid is
	 * t0 + k*span/n — integer, so 735 samples land on 266 666 cycles with no
	 * accumulated drift.
	 *
	 * A sample takes the last write that lands INSIDE ITS WINDOW (cycle < the next
	 * grid point), not the last write before its start: the duty of the real OC2B
	 * output changes at the next counter compare, 16 µs after the OUT (plan.md §6.5,
	 * 62.5 kHz), i.e. within the same 362-cycle sample, and this is also the side
	 * AudioPlayer.js lands on (its fill is [CurrentSample, sampleNum], the sample
	 * containing the write's cycle). A write in the tail of the last window is then
	 * never stranded: it is consumed by the next frame's first window, so a level is
	 * never dropped and a late write is never a click.
	 *
	 * Writes older than this frame's window are consumed by the k = 0 window (the
	 * array is append-only in cycle order), which is what carries the held level
	 * across a frame boundary. */
	int32_t cur = a->have_held ? a->held_lvl : 0;
	unsigned k;

	for (k = 0u; k < n; k++) {
		uint64_t c_end = t0 + ((uint64_t)(k + 1u) * span) / (uint64_t)n;

		while (i < a->ev_n && a->ev_cycle[i] < c_end) {
			cur = a->ev_lvl[i];
			a->held = a->ev_val[i];
			a->held_lvl = cur;
			a->have_held = 1;
			i++;
		}
		emit(a, out, k, cur, enabled, volume, &sq);
	}
#endif
	(void)i;

	/* The buzz census of THIS frame's emitted stream (see the header's block for what
	 * each column means and for the golden-side numbers it is compared against).
	 * Counted on the samples that go out, after the DC-block/volume, because that is
	 * the signal the device plays. */
	{
		int64_t sum = 0;
		unsigned chg = 0u;
		unsigned j;

		for (j = 0u; j < n; j++) {
			sum += (int32_t)out[j];
			if (j && out[j] != out[j - 1u])
				chg++;
		}
		a->chg_frame = chg;
		if (chg > a->chg_max)
			a->chg_max = chg;
		a->mean_frame = (int32_t)(sum / (int64_t)n);
		a->tone_hz100 = chg
			? (uint32_t)(((uint64_t)50u * GBUC_AUDIO_SAMPLE_RATE * (uint64_t)chg)
				/ (uint64_t)n)
			: 0u;
	}

	a->frames++;
	a->rms_frame = (int32_t)isqrt_u64(sq / (uint64_t)n);

	/* The event array is this frame's PENDING writes, not the run's: drop the ones
	 * this fill consumed and keep the rest (a write in the slice overshoot past the
	 * window end, which the next frame's first window applies). Without this the
	 * array only ever grows, and every write after the 256th of the whole run would
	 * be counted "lost". */
	if (i) {
		unsigned j = 0u;

		for (; i < a->ev_n; i++, j++) {
			a->ev_cycle[j] = a->ev_cycle[i];
			a->ev_val[j] = a->ev_val[i];
			a->ev_lvl[j] = a->ev_lvl[i];
		}
		a->ev_n = j;
	}

	if (a->diag)
		gbuc_diag_audio_frame(a->diag, n, enabled ? 0u : n, a->events_lost,
			a->peak, a->rms_frame, a->mode_cur, a->d16, a->hz100_max,
			a->wave_changed, a->wave_frozen);
}
