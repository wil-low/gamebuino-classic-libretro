/* GBUC — ADC model (plan.md §6.8)

 * MIT — Gamebuino Classic (GBUC) libretro core, Copyright (c) 2026 Andrii Ivushkin.
 * See LICENSE (MIT), NOTICE and THIRD-PARTY.md.
 *
 * What this models (plan.md §6.8 "ADC"): a conversion started by writing
 * ADCSRA.ADSC completes *immediately* - ADSC self-clears and ADIF is set - and the
 * channel the app selected in ADMUX answers a fixed code:
 *
 *   channel 6 (the Gamebuino battery pin)  = 0x308, the value the golden engine
 *                                           hard-codes (ADC.js BatteryLevel) and
 *                                           plan.md §6.8's battery code;
 *   channel 7 (the ambient light sensor)   = 0, ADC.js AmbientLightSensor;
 *   any other channel                      = 0.
 *
 * Why it matters (measured, progress.txt 2026-11-22): blocks.hex performs 8 ADC
 * conversions in the first 120 frames, and with no ADC model ADCH/ADCL read 0.
 * The Gamebuino library turns that reading into battery.voltage
 * (Battery.cpp:35 `voltage = analogRead(BAT_PIN) * 6.4453`) and
 * Gamebuino.cpp:213 seeds the RNG from
 * `~battery.voltage * ~micros() * ~micros() + backlight.ambientLight + micros()`,
 * so a 0 reading gives every title a different random start than hardware.
 * The user's decision for this core is "battery probe = max, no sampling"
 * (the device has no probe wired and the ADC path is pure cycle cost on tg5040),
 * which 0x308 implements: 0x308 * 6.4453 = 5001 mV, a full LiPo, so the library
 * never takes its battery-critical path (Gamebuino.cpp:459).
 *
 * "No sampling" is also the cycle-cost rule: the model is arithmetic on a fixed
 * code, so it adds no timing and no per-frame work.
 */
#ifndef GBUC_ADC_H
#define GBUC_ADC_H

struct gbuc_ctx;
struct gbuc_diag;

/* Attach the ADC model to one machine: ADCSRA (write: start/complete a
 * conversion) and ADCL/ADCH (read: the conversion result). Pass diag (may be
 * NULL) to have conversions counted in the §6.6-§6.8 diagnostic summary.
 * Call after gbuc_ctx_init(); diag.c must not own ADCSRA when this is used. */
void gbuc_adc_attach(struct gbuc_ctx *ctx, struct gbuc_diag *diag);

#endif /* GBUC_ADC_H */
