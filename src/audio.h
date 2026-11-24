/* GBUC — audio model: the Timer2/OC2B sound path (plan.md §6.5, plan2-port §4 P3)

 * MIT — Gamebuino Classic (GBUC) libretro core contributors, 2026.
 * See LICENSE (MIT), NOTICE and THIRD-PARTY.md.
 *
 * NOT a C# port: Simbuino.Emulator has no audio model at all (the gaps audit
 * lists `AudioPlayer.js` 72 lines with "no module" on the C side), so the
 * reference here is Simbuino4Web's Index_files/AudioPlayer.js — a READ-ONLY
 * reference tree (plan.md §4: never copied, never a build input). What is taken
 * from it is the mapping and the event semantics, both re-derived below; the
 * provenance row is THIRD-PARTY.md §6 (D20).
 *
 * The golden reference, measured line by line (AudioPlayer.js, plan2-port §6
 * fidelity order: hardware > golden > invent):
 *   :6-13   ctor: BufferSize 4096 samples, StartCycle, CurrentSample, LastSample = 0.
 *   :24     CyclesPerSample = Math.floor(AtmelProcessor.ClockSpeed / SampleRate)
 *           = floor(16 000 000 / 44 100) = 362 cycles/sample.
 *   :39-44  subscribes to EXACTLY ONE register: AtmelContext.RAM[AtmelIO.OCR2B]
 *           ("intercept writes to the OCR2B sound register and start playing").
 *   :28-38  onaudioprocess: copy CurrentSample samples out, pad the rest with
 *           LastSample, then StartCycle = Clock and CurrentSample = 0 — i.e. one
 *           4096-sample window per audio callback (4096 x 362 = 1 484 352 cycles
 *           = 92.8 ms = 5.57 frames).
 *   :49-66  the write handler: `newVal = (newVal - 128) / 512`,
 *           `sampleNum = floor((Clock - StartCycle) / CyclesPerSample)`, clamped
 *           to BufferSize-1, then
 *               `while (CurrentSample < sampleNum) buffer[CurrentSample++] = newVal;`
 *           The comment above it says "fill the buffer up to this point with the
 *           OLD value" and the code writes the NEW one: every sample between the
 *           previous write and this one is overwritten with THIS write's value, so
 *           a value starts EARLY, at the position the previous write had reached.
 *           That quirk is the knob (GBUC_AUDIO_GOLDEN), not a fix.
 *
 * What the real hardware is (plan.md §2's schematics,
 * vendor/simbuino/reference/Gamebuino_r2_schematics.pdf, the SOUND block): PD3 =
 * OC2B drives the "SOUND" net — the same pin is the Gamebuino's expansion **PIN 1**
 * and carries INT1/PCINT19 too (plan.md §2's pin map), so a title using pin 1 for
 * anything else has already taken the sound pin. It goes through a 1 k base resistor
 * (R10) into Q1 (2N2222),
 * the "BUZZER"/"SPK" sits between the 3V3 rail and the transistor, with D1
 * (LL4148) across it. So the drive is UNIPOLAR (a switch, not an H-bridge) and the
 * transducer is a piezo buzzer, which passes no steady current: a constant duty
 * level produces no sound, only transitions do. Consequences used here:
 *   - the DC component of the mapped stream is not audible on the real unit, and
 *     the "DC-block" step of plan.md §6.5 is the hardware's own behaviour, not an
 *     effect we invent (GBUC_AUDIO_DCBLOCK);
 *   - golden's `(v-128)/512` centres the axis at duty 128, which on this circuit
 *     is a phase convention: duty 0 (the library's silence) maps to -0.25, the
 *     largest |value| in the whole mapping.
 *
 * The corpus, measured before this module was written (tests/probe_audio,
 * plan2-port §4 P3 "measure, then design"; progress.txt; all five titles, 120
 * frames + the house key script):
 *   - TCNT2 w=0 and OCR2A w=0 on ALL FIVE titles; TCCR2A/TCCR2B are written twice
 *     each, at boot only. Subscribing to OCR2B alone therefore sees the whole
 *     sound stream — exactly the subscription AudioPlayer.js:44 makes.
 *   - TCCR2A = 0x21 and TCCR2B = 0x01 (analogWrite(3,1) then the prescaler line,
 *     Gamebuino Sound.cpp:61-62): COM2B1 non-inverting (bit 5), WGM2 = (0x21 & 3) |
 *     ((0x01 << 1) & 8) = 1 = **phase-correct PWM, TOP = 0xFF**, prescaler 1. The
 *     carrier is 16e6/(2*256*1) = **31.25 kHz**, which is the library's own comment
 *     ("30 kHz PWM on pin 3"). plan.md §6.5's 16e6/256 = 62.5 kHz is the FAST-PWM
 *     derivation, and the registers the corpus writes do not select it.
 *   - the values are the library's amplitude axis, quantised: blocks.hex writes
 *     {0, 1, 28, 56, 84, 112, 140, 168, 196, 224, 252} (11 distinct), sndfx.ino.hex
 *     {0, 1, 84, 112, 140, 168, 196, 224, 252} (9). 0 is 50 % of the writes
 *     (blocks 431/854) and it is the library's silence (`if (_chanState[i]) output
 *     += _chanOutput[i]`, Sound.cpp:536-563 — the tone is made by alternating
 *     amplitude and 0 in software at the 15 kHz ISR rate). 128, golden's zero
 *     point, is written by NOBODY (==128 = 0 writes on all five titles).
 *   - cadence: blocks 854 writes in 66 of 120 frames, max 18 in one frame, gaps
 *     10 000..50 000 cycles for 817 of 853 gaps (27..138 samples at 362.8
 *     cycles/sample), min gap 47 cycles, mean gap 33 872 cycles. So a level is
 *     held for tens of samples, and the two timing sides differ by tens of samples.
 *
 * Knobs, both values measured (plan2-port §6 rule; numbers in progress.txt +
 * plan.md §13):
 *
 *   GBUC_AUDIO_GOLDEN (default 0) — the event-to-sample timing.
 *     0 (default, plan.md §6.5's own words: "emit samples between successive writes
 *       using cycle deltas from the CPU clock"): a write's value applies from the
 *       write's cycle FORWARD; the frame's samples land on the machine clock at
 *       t0 + k*span/n, and a sample takes the last write that lands INSIDE its own
 *       window (cycle < the next grid point), so the level changes in the sample the
 *       write falls in — the real OC2B duty changes 16 µs after the OUT, well inside
 *       one 362-cycle sample, and it is the sample AudioPlayer.js lands on too.
 *     1 (AudioPlayer.js:52-62 verbatim): the value is written BACKWARD from the
 *       current position to sampleNum = (cycle - StartCycle)/362, the frame tail is
 *       padded with the last value (:35-38), and the sample clock is the fixed 362
 *       cycles/sample.
 *     Recorded divergences of the golden side, both measured: its sample clock
 *     362 cycles/sample = 44 199 Hz against the 44 100 Hz the frame budget gives
 *     (266 666/735 = 362.81), i.e. golden's audio runs 0.22 % fast against the
 *     machine; its window is a 4096-sample buffer drained per audio callback with
 *     StartCycle reset there, ours is one window per frame; its clamp is to 4095,
 *     ours to n-1.
 *
 *   GBUC_AUDIO_DCBLOCK (default 1) — plan.md §6.5's "DC-block" step.
 *     1: subtract the running mean of the LEVELS this model has played (the mean of
 *        the source signal, never of its own output: a block fed by its own output
 *        is a feedback loop that converges to half the level, which is not
 *        silence). Nothing is tuned: the mean IS the DC term, and the piezo fact
 *        above is why removing it is the hardware side. A constant level cancels to
 *        0, i.e. the library's silence stays silence and a 0<->amp square wave
 *        becomes ±amp/2.
 *     0: the raw mapping, which is AudioPlayer.js's output (it blocks nothing).
 *
 * Volume and enable are plan.md §6.10 core options (gbuc_audio_volume 0..100,
 * default 80; gbuc_audio_enabled 1), applied as `sample * volume / 100` and mute.
 * They are the device-visible switch of this feature. The mapping's full scale is
 * ±0.25, scaled to ±8192 of int16, so NO volume value can clip.
 *
 * NOT modelled here (recorded, so the next unit has a named list): the carrier
 * itself (31.25 kHz, far above 44.1 kHz/2 — the model emits the baseband, the
 * same thing AudioPlayer.js does), the mode-aware duty of plan.md §6.5's first
 * bullet (COM2B1 inversion, non-PWM static level, the WGM decode — the registers
 * to watch are TCCR2A/TCCR2B, which the corpus writes at boot only), the
 * first-order RC/speaker bandwidth (`y += (target - y) * k`), the volume curve
 * and the timbre calibration (plan.md §10.5, needs the real unit), and the
 * 2-cycle/16-cycle costs of the Timer2 path (the corpus pays none: TCNT2/OCR2A
 * are never written).
 */
#ifndef GBUC_AUDIO_H
#define GBUC_AUDIO_H

#include <stdint.h>

struct gbuc_ctx;
struct gbuc_diag;

/* Plan §6.5 / plan2-port §4 P3: the frame emits 735 samples at 44 100 Hz
 * (44100/60), and the frame budget is 266 666 cycles, so the machine-clock
 * sample step is 266666/735 = 362.81 cycles. */
#define GBUC_AUDIO_SAMPLE_RATE        44100u
#define GBUC_AUDIO_SAMPLES_PER_FRAME    735u
#define GBUC_AUDIO_CYCLES_PER_SAMPLE_GOLDEN 362u   /* floor(16e6/44100), AudioPlayer.js:24 */

/* Writes kept for one frame's fill. The array holds this frame's PENDING writes
 * (gbuc_audio_frame() compacts out the ones it consumed), so its working set is one
 * frame's stream: the measured maximum is 18 writes in one frame (tests/probe_audio,
 * blocks.hex and sndfx.ino.hex, 120 frames), so 256 is 14x headroom, and an overflow
 * is COUNTED (events_lost), never dropped silently. */
#define GBUC_AUDIO_EVENTS 256u

#ifndef GBUC_AUDIO_GOLDEN
#define GBUC_AUDIO_GOLDEN 0
#endif
#ifndef GBUC_AUDIO_DCBLOCK
#define GBUC_AUDIO_DCBLOCK 1
#endif

/* int16 full scale of the mapping: y = (v-128)/512 -> y * 32767. Rounded to the
 * power of two nearest the golden float's scale (32767/512 = 63.96) so the
 * stream is exact integer arithmetic: (v-128) * 64, i.e. ±8192 maximum. */
#define GBUC_AUDIO_STEP 64

struct gbuc_audio {
	struct gbuc_diag *diag;

	/* the write stream of the frame being filled (append-only, cycle-stamped:
	 * src/cpu.c charges ctx->cycles AFTER executing the instruction, so the
	 * stamp is the cycle the write takes effect) */
	uint64_t ev_cycle[GBUC_AUDIO_EVENTS];
	uint8_t  ev_val[GBUC_AUDIO_EVENTS];
	unsigned ev_n;

	uint8_t  held;             /* the level held from the last consumed write on */
	int      have_held;

	/* The machine clock is not monotone for a guest that resets itself (the blocks.hex
	 * "press A -> the title again" restart, tests/probe_restart): gbuc_ctx_reset()
	 * puts ctx->cycles back. A queue of writes stamped in the clock's FUTURE would
	 * then never drain (every pending write is past the end of every later window),
	 * which is measured: 598 of blocks.hex's 854 writes were counted "lost" in a 120
	 * frame probe run whose key script presses A at frame 30. So the model detects a
	 * clock that moved backwards and drops its pending stream, like every other model
	 * drops its state at a reset (the census is `clock_back` below). */
	uint64_t last_cycle;
	int      have_last_cycle;

	/* census */
	uint64_t w;                /* OCR2B writes seen */
	uint64_t events_lost;      /* writes that did not fit the frame buffer */
	uint64_t clock_back;       /* pending streams dropped by a machine clock that moved back */
	uint64_t samples;          /* samples emitted */
	uint64_t muted;            /* samples emitted as silence (gbuc_audio_enabled = 0) */
	uint64_t frames;
	uint64_t dc_sum;           /* the running mean's numerator (DCBLOCK = 1) */
	uint64_t dc_n;             /* samples in that mean */
	int32_t  peak;             /* max |sample| over the run */
	int32_t  peak_frame;       /* max |sample| of the last frame */
	int32_t  rms_frame;        /* root mean square of the last frame's samples */
	int32_t  dc;               /* the DC term removed from the last sample */
	uint8_t  val_min, val_max; /* the OCR2B value range (census only) */
};

/* Attach the model to one machine: the single register AudioPlayer.js subscribes
 * to (OCR2B, data 0xB4). Call after gbuc_ctx_init()/gbuc_ctx_reset() like every
 * other model (src/board.c's models_attach). It has NO read hook: reading OCR2B
 * answers the stored byte, which is what the register does. */
void gbuc_audio_attach(struct gbuc_audio *a, struct gbuc_ctx *ctx, struct gbuc_diag *diag);

/* Forget the frame's stream, the held level, the DC mean and the census. The
 * hooks stay attached (gbuc_board_reset() keeps them, like every model). */
void gbuc_audio_reset(struct gbuc_audio *a);

/* Emit one frame of audio. `t0` is the machine cycle where this frame's budget
 * started and `span` its length in cycles (plan.md §5: 266 666), `n` the samples
 * to produce (735), `enabled` = gbuc_audio_enabled, `volume` = gbuc_audio_volume
 * (0..100). Consumes the write stream the hook recorded during the frame and
 * updates the census. `out` must hold n int16 samples. */
void gbuc_audio_frame(struct gbuc_audio *a, uint64_t t0, uint64_t span,
	int16_t *out, unsigned n, int enabled, unsigned volume);

/* Which side of the timing knob this build is on (for logs and tests). */
int gbuc_audio_golden(void);

/* The mapping, shared by both knob sides: plan.md §6.5's level and
 * AudioPlayer.js:50's `newVal = (newVal - 128) / 512`, as an int16-scale
 * integer (GBUC_AUDIO_STEP). */
int32_t gbuc_audio_level(uint8_t ocr2b);

#endif /* GBUC_AUDIO_H */
