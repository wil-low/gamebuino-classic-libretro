/* GBUC — audio model implementation (plan.md §6.5, plan2-port §4 P3 unit 1)
 *
 * MIT — Gamebuino Classic (GBUC) libretro core contributors, 2026.
 * See LICENSE (MIT), NOTICE and THIRD-PARTY.md.
 *
 * The model, in the order the header argues it:
 *   1. one subscription, OCR2B (data 0xB4) — AudioPlayer.js:44 subscribes to
 *      exactly that register, and the corpus measurement (tests/probe_audio) says
 *      it is the only one the games write while they play (TCNT2 w=0, OCR2A w=0,
 *      TCCR2A/B written at boot only);
 *   2. the write stream is cycle-stamped, because the mapping is only meaningful
 *      against the machine clock (plan.md §6.5 "cycle deltas from the CPU clock");
 *   3. one window per libretro frame: the libretro audio contract is one batch of
 *      735 samples per frame (plan.md §5, 44 100 Hz / 60 fps). `span` is the
 *      machine time the window represents — the frame budget, 266 666 cycles —
 *      NOT the cycles the CPU actually ran, so a halted CPU (plan.md §9 M4: a
 *      halted core keeps producing frames) is silent, never a click, and every
 *      frame costs exactly 735 samples at the declared rate;
 *   4. both knob sides map every level with gbuc_audio_level() — plan.md §6.5's
 *      level and AudioPlayer.js:50's (v-128)/512 are the same number;
 *   5. volume/mute are the plan.md §6.10 options, applied last.
 */
#include "audio.h"

#include "bus.h"
#include "ctx.h"
#include "diag.h"
#include "timer.h"   /* GBUC_IO_OCR2B (data 0xB4) */

#include <stddef.h>

/* The write hook. src/cpu.c stores the byte, raises the event, and charges
 * ctx->cycles after the handler runs, so ctx->cycles is the cycle this write
 * takes effect — the stamp both timing sides need. */
static void ocr2b_write(void *user, struct gbuc_ctx *ctx, unsigned addr,
	uint8_t oldv, uint8_t newv)
{
	struct gbuc_audio *a = (struct gbuc_audio *)user;

	(void)addr;
	(void)oldv;

	a->w++;
	if (newv < a->val_min)
		a->val_min = newv;
	if (newv > a->val_max)
		a->val_max = newv;

	if (a->have_last_cycle && ctx->cycles < a->last_cycle) {
		/* The machine reset under the guest (the blocks.hex "press A -> the title
		 * again" restart): its clock moved back, so every pending write is stamped in
		 * the new era's FUTURE and could never be played. Drop the stream, like every
		 * other model drops its state at a reset, and COUNT the detection: without it
		 * the queue stalls for the rest of the run. */
		a->clock_back++;
		a->ev_n = 0u;
		a->have_held = 0;
		a->held = 0u;
	}
	a->last_cycle = ctx->cycles;
	a->have_last_cycle = 1;

	if (a->ev_n < GBUC_AUDIO_EVENTS) {
		a->ev_cycle[a->ev_n] = ctx->cycles;
		a->ev_val[a->ev_n] = newv;
		a->ev_n++;
	} else {
		/* A frame with more than GBUC_AUDIO_EVENTS writes: counted, never
		 * silently dropped (the bus.c chain-bound rule). */
		a->events_lost++;
	}

	if (a->diag)
		gbuc_diag_audio_write(a->diag, newv);
}

void gbuc_audio_attach(struct gbuc_audio *a, struct gbuc_ctx *ctx, struct gbuc_diag *diag)
{
	a->diag = diag;
	gbuc_bus_attach_write(ctx, GBUC_IO_OCR2B, ocr2b_write, a);
}

void gbuc_audio_reset(struct gbuc_audio *a)
{
	if (a == NULL)
		return;

	a->ev_n = 0u;
	a->have_held = 0;
	a->held = 0u;
	a->last_cycle = 0u;
	a->have_last_cycle = 0;
	a->clock_back = 0u;
	a->w = 0u;
	a->events_lost = 0u;
	a->samples = 0u;
	a->muted = 0u;
	a->frames = 0u;
	a->dc_sum = 0u;
	a->dc_n = 0u;
	a->peak = 0;
	a->peak_frame = 0;
	a->rms_frame = 0;
	a->dc = 0;
	a->val_min = 255u;
	a->val_max = 0u;
}

int gbuc_audio_golden(void)
{
	return GBUC_AUDIO_GOLDEN;
}

int32_t gbuc_audio_level(uint8_t ocr2b)
{
	/* plan.md §6.5 + AudioPlayer.js:50: y = (v - 128)/512, in int16 units
	 * (GBUC_AUDIO_STEP = 64 is the integer image of 32767/512 = 63.96). */
	return ((int32_t)ocr2b - 128) * GBUC_AUDIO_STEP;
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

#if GBUC_AUDIO_DCBLOCK
	/* plan.md §6.5's "DC-block": subtract the DC term of the signal this model has
	 * played. Nothing is tuned — the running mean of the played LEVELS *is* the DC
	 * term, and the piezo buzzer of plan.md §2's schematics passes no steady
	 * current, so a constant drive is silent on the real unit. The mean is taken
	 * over the SOURCE levels (below), never over the model's own output: a block
	 * fed by its own output is a feedback loop that converges to half the level,
	 * which is not silence. */
	s = (int32_t)(((int64_t)lvl - (int64_t)a->dc) * (int32_t)volume / 100);
#else
	s = (int32_t)((int64_t)lvl * (int32_t)volume / 100);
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
	 * negative mean cannot overflow, and `dc` is the mean of every level played. */
	a->dc_sum += (uint64_t)((int64_t)lvl + 32768);
	a->dc_n++;
	a->dc = (int32_t)((int64_t)a->dc_sum / (int64_t)a->dc_n) - 32768;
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
	uint8_t last = a->held;

	for (i = 0u; i < a->ev_n; i++) {
		uint64_t d = a->ev_cycle[i] >= t0 ? a->ev_cycle[i] - t0 : 0u;
		unsigned sample_num = (unsigned)(d / GBUC_AUDIO_CYCLES_PER_SAMPLE_GOLDEN);

		if (sample_num > n - 1u)
			sample_num = n - 1u;
		while (pos < sample_num)
			emit(a, out, pos++, gbuc_audio_level(a->ev_val[i]), enabled, volume, &sq);
		last = a->ev_val[i];
		have_last = 1;
		a->held = a->ev_val[i];
		a->have_held = 1;
	}
	if (have_last) {
		while (pos < n)
			emit(a, out, pos++, gbuc_audio_level(last), enabled, volume, &sq);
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
	int32_t cur = a->have_held ? gbuc_audio_level(a->held) : 0;
	unsigned k;

	for (k = 0u; k < n; k++) {
		uint64_t c_end = t0 + ((uint64_t)(k + 1u) * span) / (uint64_t)n;

		while (i < a->ev_n && a->ev_cycle[i] < c_end) {
			cur = gbuc_audio_level(a->ev_val[i]);
			a->held = a->ev_val[i];
			a->have_held = 1;
			i++;
		}
		emit(a, out, k, cur, enabled, volume, &sq);
	}
#endif
	(void)i;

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
		}
		a->ev_n = j;
	}

	if (a->diag)
		gbuc_diag_audio_frame(a->diag, n, enabled ? 0u : n, a->events_lost,
			a->peak, a->rms_frame);
}
