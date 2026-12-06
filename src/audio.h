/* GBUC — audio model: the Timer2/OC2B sound path (plan.md §6.5, plan2-port §4 P3)

 * MIT — Gamebuino Classic (GBUC) libretro core, Copyright (c) 2026 Andrii Ivushkin.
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
 *   GBUC_AUDIO_MODE (default 1) — plan.md §6.5's "reconstruct duty d = OCR2B/256
 *     (mode-dependent, incl. inverted COM2B1 polarity and non-PWM -> static level)".
 *     1 (default, the hardware side): the level comes from the DECODED Timer2 output —
 *       WGM22..0 (TCCR2A bits 0/1 + TCCR2B bit 3) picks the waveform, TOP and the
 *       carrier; COM2B1:0 (TCCR2A bits 5/4) picks non-inverting / inverting / toggle /
 *       OC2B disconnected (= the PD3 port pin, §6.3's pull-up rule); TOP = OCR2A in
 *       modes 2/5/7 (which is why the model subscribes to OCR2A too); CS22..0 = 0
 *       stops the timer clock, so the output level is FROZEN.
 *       duty -> level is y = (d - 1/2)/2 in int16 units, which is IDENTICAL to
 *       gbuc_audio_level() when d = OCR2B/256, i.e. on the mode the corpus selects
 *       (phase-correct, TOP = 0xFF, non-inverting) — that is the corpus parity proof.
 *     0 (the unit-1 / golden axis, AudioPlayer.js:50 verbatim): duty = OCR2B/256,
 *       whatever the mode registers say, and only an OCR2B write makes an event.
 *     What the mode side adds that the golden side cannot see: the inverted COM2B1
 *     polarity (a sign flip), the phase-correct-with-TOP=OCR2A half-range, the
 *     toggle modes (d = 1/2 -> silence in baseband), the CTC static levels, the
 *     stopped-clock freeze, and the non-PWM static level of PD3, which at reset is
 *     HIGH (DDRD3 = 0, an input with its pull-up, plan.md §6.3/P0.4).
 *
 *   GBUC_AUDIO_RC (default 0) — plan.md §6.5's first-order low-pass
 *     `y += (target - y) * k`, the RC + speaker bandwidth of plan.md §2's sound
 *     stage. It is a Q16 coefficient k (0 = off = the step response unit 1 plays).
 *     Why 0 is the default: plan.md §10.5 forbids hard-coded guessing, and no source
 *     we have gives this circuit's time constant — the schematics name Q1 2N2222 +
 *     R10 1 k + D1 LL4148 and a "BUZZER/SPK", not a capacitance, and §10.5's real-unit
 *     calibration is a device leg that is parked (doc/device_runs.md). The shipped
 *     side is the inert one; the knob value measured next to it is 14 490 =
 *     round(65536*(1 - exp(-1/4))), a 4-sample time constant = 90.7 us = a 1.75 kHz
 *     corner. Calibrating k on the real unit is the open §10.5 leg.
 *
 *   GBUC_AUDIO_DCBLOCK (default 1) — plan.md §6.5's "DC-block" step. It IS the shipped
 *     side: gbuc_audio_reset() seeds a->dcblock from it, src/state.c carries it across a
 *     save/load, and there is no core option for it (plan.md §12 **OD-14**, 2026-11-30 —
 *     the F11 A/B is now two builds, `make EXTRA_CFLAGS=-DGBUC_AUDIO_DCBLOCK=0`).
 *     1: subtract the running mean of the LEVELS this model has played (the mean of
 *        the source signal, never of its own output: a block fed by its own output
 *        is a feedback loop that converges to half the level, which is not
 *        silence). Nothing is tuned: the mean IS the DC term, and the piezo fact
 *        above is why removing it is the hardware side. A constant level cancels to
 *        0, i.e. the library's silence stays silence and a 0<->amp square wave
 *        becomes ±amp/2.
 *     0: the raw mapping, which is AudioPlayer.js's output (it blocks nothing).
 *
 *     MEASURED, 2026-11-26 (plan2-port §4 P3 unit 5, doc/simulation-flaws.md F11): the
 *     mean is taken over EVERY sample this model has played, so its time constant IS
 *     dc_n samples and it GROWS for the whole run (dc_n = 88 200 after 120 frames = 2 s).
 *     A level step therefore swings (level - the mean it has not caught up with) and
 *     decays over seconds, so:
 *       - a step peaks at TWICE the mapping's full scale (measured peak 16384 against
 *         golden's 8192, on all five corpus titles), and
 *       - the emitted stream changes at EVERY sample: sample-to-sample transitions per
 *         frame measure 734 (max over all five titles, frame 1) where the golden
 *         engine's own AudioPlayer never exceeds 17 (measured on all five, 120 frames),
 *         and DCBLOCK=0 measures 17..18 with peak 8192, i.e. the golden side.
 *     That dense ramp, not the tone, is what the tg5040 hears as repeating buzzes. The
 *     A/B command is in the flaws ledger; the default is the owner's call (plan.md §12
 *     ratification queue), so it stays 1 here until that ruling lands.
 *
 *     MEASURED 2026-11-26 on the owner's device log (doc/device-logs/
 *     GBUC-2026-11-24-braverats-buzz.txt, 406 frames, no keys) plus the pitch of both
 *     sides off one stream dump (tests/probe_audio --wav=), which separates the two
 *     axes the report mixes:
 *       - the TUNE is in BOTH sides. Zero-crossing period of the emitted samples:
 *         frames 1-3 = 130 Hz, 7-10 = 259 Hz, 13-37 = 513..525 Hz (an octave-ascending
 *         3-note jingle) with DCBLOCK=1 and DCBLOCK=0 alike, matching golden's own
 *         plateaus (its tone= 89.9/239.7/479-509 Hz for the same frames). The DC-block
 *         does not move the pitch;
 *       - what the DC-block adds is energy where golden is EXACTLY flat: our ac is
 *         321/229 in frames 4/5, 126/107 in frames 11/12 and 1..17 in the tail frames
 *         38..405, while golden emits a bit-exact constant -8192 there (ac = 0.0,
 *         chg = 0). DCBLOCK=0 reproduces that flatness exactly (measured chg=0,
 *         min=max=-8192 in every frame from 38 on).
 *     So the always-present buzz that is independent of what the game plays is the
 *     device axis (§F11.3: 735 samples/frame at ~21.6 frames/s = 15.9 k samples/s
 *     against the 44 100/s the device consumes), and the DC-block's contribution is
 *     the hum in the frames that should be silent.
 *
 * Volume and enable are NOT menu options: the owner's ruling of 2026-11-30 (plan.md §12
 * **OD-15**, the same rule OD-14 applied to the DC-block/pacing/LOADER axes) took
 * `Audio` and `Audio Volume` out of the menu and kept their defaults in the code —
 * `GBUC_AUDIO_ENABLED = 1` and `GBUC_AUDIO_VOLUME = 100` below, applied as
 * `sample * volume / 100` and mute. The A/B stays reproducible as a build
 * (`make EXTRA_CFLAGS=-DGBUC_AUDIO_VOLUME=80` / `-DGBUC_AUDIO_ENABLED=0`, object tree
 * wiped per the AGENTS.md rule) and, for the harness, as `tests/smoke --vol=N --audio=0`.
 * 100 is the UNITY gain: the mapping's full scale is ±0.25, scaled to ±8192 of int16, so
 * NO volume value can clip and 100 is the model's own output, undiminished.
 *
 * The carrier is NOT modelled, and says so here: the decoded carrier is
 * 31.25 kHz on this corpus, far above 44 100/2, so the model emits the BASEBAND —
 * the mean level of the square wave per sample, the same thing AudioPlayer.js
 * emits. The decoded carrier frequency is computed from TCCR2A/B + OCR2A/B + the
 * prescaler and CENSUSED (never hard-coded, plan.md §6.5), which is what records
 * the axis the baseband model drops. Also unmodelled: the toggle modes' aliasing
 * (their baseband is 1/2 = silence, which is what a 31 kHz toggle means at 44.1 kHz
 * with no anti-alias filter), the piezo's mechanical response (the one-pole RC is
 * the only filter, and its k is uncalibrated), the 16 µs OC2B compare latency (unit
 * 1 argued it), and the 2-cycle/16-cycle costs of the Timer2 path (the corpus pays
 * none: TCNT2/OCR2A are never written).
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
/* plan.md §12 **OD-15** (owner's ruling 2026-11-30: "remove emulator options: Audio, Audio
 * Volume, keep defaults in code: enabled and 100"). The two audio axes the player used to
 * pick in the menu are machine defaults here; `src/options.c` seeds gbuc_opt from them and
 * never asks the frontend for them again. ENABLED = 1 emits the frame's 735 samples, 0 mutes
 * the whole frame (the `muted=` census counts it, tests/board_test stage A5). VOLUME = 100 is
 * unity: the emitted sample is the model's own level, `sample * 100 / 100`. The frozen §10.1
 * audio_rms column is measured on this pair. */
#ifndef GBUC_AUDIO_ENABLED
#define GBUC_AUDIO_ENABLED 1
#endif
#ifndef GBUC_AUDIO_VOLUME
#define GBUC_AUDIO_VOLUME 100
#endif
#ifndef GBUC_AUDIO_MODE
#define GBUC_AUDIO_MODE 1
#endif
#ifndef GBUC_AUDIO_RC
#define GBUC_AUDIO_RC 0     /* Q16 coefficient k of plan.md §6.5's y += (target-y)*k */
#endif

/* The duty axis: Q16 fractions of one PWM period. 65536 = 1.0, 32768 = 1/2. The
 * level of a duty is (d - 1/2)/2 in int16 units, so d = 65536 -> +8192 and
 * d = 0 -> -8192: the same ±8192 full scale unit 1 measured, and the exact image of
 * gbuc_audio_level() at d = OCR2B/256. */
#define GBUC_AUDIO_DUTY_FULL 65536u
#define GBUC_AUDIO_DUTY_HALF 32768u

/* int16 full scale of the mapping: y = (v-128)/512 -> y * 32767. Rounded to the
 * power of two nearest the golden float's scale (32767/512 = 63.96) so the
 * stream is exact integer arithmetic: (v-128) * 64, i.e. ±8192 maximum. */
#define GBUC_AUDIO_STEP 64

/* One decoded Timer2 output (plan.md §6.5's "mode-dependent duty"). DS40011
 * §18.6.5 (Timer2, WGM22..0 + COM2B1:0 + the duty formulas), bit positions from
 * avr/iom328p.h: TCCR2A WGM20=0 WGM21=1 COM2B0=4 COM2B1=5,
 * TCCR2B CS20=0 CS21=1 CS22=2 WGM22=3. */
struct gbuc_audio_wave {
	uint32_t d16;      /* duty in 1/65536 of the period, clamped to 0..65536 */
	uint8_t  mode;     /* WGM22..0 as decoded (0..7) */
	uint8_t  com;      /* COM2B1:0 (0 port, 1 toggle, 2 non-inverting, 3 inverting) */
	uint8_t  cs;       /* CS22..0 (0 = the timer clock is stopped) */
	uint8_t  top;      /* the mode's TOP source: 0 = none, 1 = fixed 0xFF, 2 = OCR2A */
	uint32_t hz100;    /* carrier in 1/100 Hz, derived (0 = no carrier: modes 0/2 port) */
	int      frozen;   /* the level cannot move: CS = 0 in a PWM/CTC mode, WGM 4/6 */
	int      top0;     /* TOP = OCR2A and OCR2A = 0: the divide-by-zero guard fired */
	int      port;     /* OC2B is disconnected: the level IS the PD3 port pin */
};

/* Decode the wave from the machine's register bytes (pure: it reads ctx->io[] and
 * writes nothing, so a probe can decode without subscribing). */
struct gbuc_audio_wave gbuc_audio_wave(const struct gbuc_ctx *ctx);

/* plan.md §6.5's level of a decoded duty: y = (d - 1/2)/2, int16 units. */
int32_t gbuc_audio_duty_level(uint32_t d16);

struct gbuc_audio {
	struct gbuc_diag *diag;

	/* the write stream of the frame being filled (append-only, cycle-stamped:
	 * src/cpu.c charges ctx->cycles AFTER executing the instruction, so the
	 * stamp is the cycle the write takes effect). The LEVEL is stored with the
	 * byte, so both timing fills play the same mapping. */
	uint64_t ev_cycle[GBUC_AUDIO_EVENTS];
	uint8_t  ev_val[GBUC_AUDIO_EVENTS];
	int32_t  ev_lvl[GBUC_AUDIO_EVENTS];
	unsigned ev_n;

	uint8_t  held;             /* the OCR2B byte held from the last consumed write on */
	int32_t  held_lvl;         /* its level (the mode side plays this one) */
	int      have_held;

	/* the mode side's view of the output: the duty the model is currently playing,
	 * and the plan.md §6.5 low-pass state (GBUC_AUDIO_RC). Both are reset to what
	 * the machine's reset leaves on the pin: normal mode, PD3 an input with its
	 * pull-up => duty 1.0. */
	uint32_t d16;
	int32_t  rc;
	uint8_t  mode_cur;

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
	uint64_t w_wave;           /* writes to the registers the duty is made of:
	                            * TCCR2A/TCCR2B/TCNT2/OCR2A/DDRD/PORTD (mode side) */
	uint64_t wave_changed;     /* events the decode installed (a duty that MOVED) */
	uint64_t wave_frozen;      /* writes whose duty cannot move (§6.5's stopped clock) */
	uint64_t wave_top0;        /* the TOP = OCR2A = 0 guard fired (modes 2/5/7) */
	uint64_t mode_w[8];        /* writes per decoded WGM22..0 */
	uint32_t d16_min, d16_max; /* the duty range the model played (Q16) */
	uint32_t hz100_max;        /* the largest carrier decoded (1/100 Hz) */
	uint64_t events_lost;      /* writes that did not fit the frame buffer */
	uint64_t clock_back;       /* pending streams dropped by a machine clock that moved back */
	uint64_t samples;          /* samples emitted */
	uint64_t muted;            /* samples emitted as silence (GBUC_AUDIO_ENABLED = 0) */
	uint64_t frames;
	uint64_t dc_sum;           /* the running mean's numerator (DCBLOCK = 1) */
	uint64_t dc_n;             /* samples in that mean */
	int      dcblock;          /* the side this machine runs (GBUC_AUDIO_DCBLOCK at reset) */
	int32_t  peak;             /* max |sample| over the run */
	int32_t  peak_frame;       /* max |sample| of the last frame */
	int32_t  rms_frame;        /* root mean square of the last frame's samples */
	int32_t  dc;               /* the DC term removed from the last sample */
	uint8_t  val_min, val_max; /* the OCR2B value range (census only) */

	/* The buzz census (plan2-port §4 P3 unit 5, 2026-11-26): what the emitted stream
	 * DOES at the sample axis, which is the axis the ear is on. rms alone does not
	 * separate a tone from a DC offset — a flat -8192 frame (golden's idea of the
	 * library's silence) measures rms 8192 and makes no sound on the piezo, while a
	 * 260 Hz square wave at the same rms is loud. So:
	 *   chg_frame  = sample-to-sample transitions of the last frame. The golden
	 *      engine's own AudioPlayer, measured on all five corpus titles
	 *      (`node tests/golden/golden_trace.js tests/games/<t>.hex 30 42 120 --audio`),
	 *      never exceeds chg=17; our DC-block side reaches 734 (every sample of every
	 *      frame), which is the ramp the tg5040 hears as a buzz. DCBLOCK=0 measures
	 *      17..18, i.e. the golden side of this column.
	 *   mean_frame = the frame's arithmetic mean, so `ac = sqrt(rms^2 - mean^2)` is the
	 *      audible part of the frame's energy (the DC term the piezo passes at 0 Hz).
	 *   tone_hz100 = the baseband this frame's transitions describe, DERIVED from the
	 *      transition count, never from a table: transitions/s = 44100*chg/n and a full
	 *      period is two transitions, so f = 44100*chg/(2n) -> hz100 = 50*44100*chg/n.
	 *      For the corpus's 260 Hz square wave the frames that carry it measure 16..17
	 *      transitions, i.e. ~240 Hz, and a flat frame measures 0.
	 * The gap_* census is the write cadence in machine cycles (min/max/mean over the
	 * run): the ISR rate the guest drives the sound pin at, measured, not assumed. */
	int32_t  mean_frame;
	uint32_t tone_hz100;       /* 1/100 Hz, derived from chg_frame */
	unsigned chg_frame;        /* transitions of the last frame */
	unsigned chg_max;          /* transitions of the densest frame of the run */
	uint64_t gap_min, gap_max, gap_sum, gap_n;
	uint64_t last_ev_cycle;
	int      have_ev_cycle;
};

/* Attach the model to one machine. It subscribes to OCR2B (data 0xB4) — the one
 * register AudioPlayer.js:44 subscribes to — through gbuc_timer_attach_ocr2(),
 * which is the whole Timer2 group (TCCR2A/TCCR2B/TCNT2/OCR2A/OCR2B, the wiring
 * plan.md §6.2/§6.5 asks for), plus DDRD/PORTD for the non-PWM static level of
 * plan.md §6.5. Call after gbuc_ctx_init()/gbuc_ctx_reset() like every other model
 * (src/board.c's models_attach). It has NO read hook: reading these registers
 * answers the stored byte, which is what they do (the model is a pure sink). */
void gbuc_audio_attach(struct gbuc_audio *a, struct gbuc_ctx *ctx, struct gbuc_diag *diag);

/* Forget the frame's stream, the held level, the DC mean and the census. The
 * hooks stay attached (gbuc_board_reset() keeps them, like every model). */
void gbuc_audio_reset(struct gbuc_audio *a);

/* Emit one frame of audio. `t0` is the machine cycle where this frame's budget
 * started and `span` its length in cycles (plan.md §5: 266 666), `n` the samples
 * to produce (735), `enabled` = GBUC_AUDIO_ENABLED (plan.md §12 OD-15), `volume` =
 * GBUC_AUDIO_VOLUME (0..100, default 100 = unity). Consumes the write stream the hook recorded during the frame and
 * updates the census. `out` must hold n int16 samples. */
void gbuc_audio_frame(struct gbuc_audio *a, uint64_t t0, uint64_t span,
	int16_t *out, unsigned n, int enabled, unsigned volume);

/* Which side of the timing knob this build is on (for logs and tests). */
int gbuc_audio_golden(void);
int gbuc_audio_mode_knob(void);   /* 1 = the decoded duty, 0 = golden's OCR2B/256 */
int gbuc_audio_rc_knob(void);     /* the Q16 coefficient k, 0 = off */

/* The prescaler of CS22..0 (AtmelProcessor.cs:1574/:1600's table, DS40011 Table
 * 18-9): index 0 = the clock is stopped. Exported for the unit stage. */
unsigned gbuc_audio_prescaler(uint8_t cs22_0);

/* The mapping, shared by both knob sides: plan.md §6.5's level and
 * AudioPlayer.js:50's `newVal = (newVal - 128) / 512`, as an int16-scale
 * integer (GBUC_AUDIO_STEP). */
int32_t gbuc_audio_level(uint8_t ocr2b);

/* The frame's audible energy: sqrt(rms^2 - mean^2) of the last frame, int16 units.
 * Exported so the log, the probe and the gate read ONE definition of "loud", and
 * `rms` keeps its own meaning (energy including the DC term). */
int32_t gbuc_audio_ac_frame(const struct gbuc_audio *a);

/* plan.md §12 OD-26 (2026-12-06): the loudness, in dB below full scale. The tg5040 report asked
 * "COMMUNIT runs silently": the answer is a NUMBER, not a listening impression. Integer-only and
 * deliberately coarse — 6 dB per bit, the log2 depth of the peak — because the hot path carries no
 * libm (the same rule as isqrt_u64 below) and the question is "is it 48 dB under full scale or 4".
 * 0 = at full scale, -99 = the frame emitted nothing at all. */
int gbuc_audio_peak_db(const struct gbuc_audio *a);

#endif /* GBUC_AUDIO_H */
