/* GBUC — ADC model implementation (see adc.h for the purpose and the numbers)
 *
 * MIT — Gamebuino Classic (GBUC) libretro core, Copyright (c) 2026 Andrii Ivushkin.
 * See LICENSE (MIT), NOTICE and THIRD-PARTY.md.
 *
 * Reference behaviour, used read-only (plan.md §4): Simbuino4Web's ADC.js
 * "finish adc conversions immediately" + BatteryLevel 0x308 / AmbientLightSensor
 * 0. The values are plan.md §6.8's; the code here is ours.
 */
#include "adc.h"

#include "bus.h"
#include "ctx.h"
#include "diag.h"
#include "log.h"

/* Bit numbers from avr/iom328p.h: ADCSRA = ADEN7 ADSC6 ADATE5 ADIF4 ADIE3
 * ADPS2..0, ADMUX = REFS7 REFS6 ADLAR5 MUX3..0. */
#define ADCSRA_ADEN 7u
#define ADCSRA_ADSC 6u
#define ADCSRA_ADIF 4u
#define ADMUX_ADLAR 5u
#define ADMUX_MUX   0x0Fu

/* plan.md §6.8 + adc.h: the fixed codes, and the channels they answer. */
#define GBUC_ADC_BATTERY_CH 6u
#define GBUC_ADC_AMBIENT_CH 7u
#define GBUC_ADC_BATTERY    0x308u
#define GBUC_ADC_AMBIENT    0u

struct gbuc_adc {
	struct gbuc_diag *diag;
	int logged;   /* log the first conversion only: no per-conversion firehose */
	uint64_t held;   /* conversion starts the machine refused (ctx->active == 0) */
};

static unsigned adc_code(const struct gbuc_ctx *ctx)
{
	unsigned ch = (unsigned)(ctx->io[GBUC_IO_ADMUX] & ADMUX_MUX);

	if (ch == GBUC_ADC_BATTERY_CH) {
		return GBUC_ADC_BATTERY;
	}
	if (ch == GBUC_ADC_AMBIENT_CH) {
		return GBUC_ADC_AMBIENT;
	}
	return 0u;
}

/* Conversion start (ADCSRA.ADSC written by the guest, ADEN on): complete it on
 * the spot. The write is vetoed (src/ctx.c's documented veto shape - re-enter
 * gbuc_io_write with the value the model wants, self-accepting because the
 * second call sees ADSC already clear), which is what the hardware does to the
 * guest's poll of ADSC in Arduino's analogRead(). */
static void adc_write(void *user, struct gbuc_ctx *ctx, unsigned addr,
	uint8_t oldv, uint8_t newv)
{
	struct gbuc_adc *a = (struct gbuc_adc *)user;
	uint8_t v;

	(void)oldv;

	if (addr != GBUC_IO_ADCSRA) {
		return;
	}
	if ((oldv & (1u << ADCSRA_ADSC)) != 0u && (newv & (1u << ADCSRA_ADSC)) == 0u) {
		return;   /* our own veto re-entry (src/ctx.c: old = the guest value,
		           * new = the model's) - the guest write is already counted */
	}
	if (a->diag != NULL) {
		gbuc_diag_adc_write(a->diag, newv);
	}
	if ((newv & (1u << ADCSRA_ADSC)) == 0u) {
		return;   /* not a conversion start - accept the byte as written */
	}
	if ((newv & (1u << ADCSRA_ADEN)) == 0u) {
		return;   /* ADC powered down: the hardware starts nothing */
	}
	if (!ctx->active) {
		/* plan2-port P0.2: AtmelContext.Active (AtmelContext.cs:52-59) suppresses
		 * register side effects for accesses made outside the running machine.
		 * The conversion start is one (it self-clears ADSC, sets ADIF and wakes the
		 * dispatcher), so an inactive machine leaves the guest's byte standing and
		 * the poll keeps seeing the busy bit — the census column `adc held=`. */
		a->held++;
		if (a->diag != NULL) {
			gbuc_diag_adc_held(a->diag);
		}
		return;
	}

	v = (uint8_t)((newv & ~(1u << ADCSRA_ADSC)) | (1u << ADCSRA_ADIF));
	gbuc_io_write(ctx, GBUC_IO_ADCSRA, v);

	/* ADIF is up: let the dispatcher look at it. It raises the conversion
	 * vector only when ADCSRA.ADIE is set (src/cpu.c's ADC row gates on the
	 * enable bit), so a polling app - every Gamebuino title - stays quiet.
	 *
	 * No gbuc_irq_rearm() call here, deliberately (plan2-port P0.7): upstream's
	 * ADC.cs raises no interrupt at all, so its queue half (AtmelContext.cs:
	 * 118-141) has no ADC source to recompute, and calling it here would CLEAR
	 * the flag we are raising (the re-arm recomputes from the 5 sources it knows).
	 * The queue side of the axis is measured in tests/cpu_test stage 9: at
	 * GBUC_IRQ_QUEUE=1 the ADC vector has no source, at 0 (shipped) it fires on
	 * ADIF + ADIE, which is plan.md OD-7. */
	ctx->interrupt_pending = 1;

	if (a->diag != NULL) {
		gbuc_diag_adc_conv(a->diag);
	}
	if (!a->logged) {
		a->logged = 1;
		LOGI("adc: ch=%u -> 0x%X (ADLAR=%d) at PC=0x%X - conversion completes "
			"immediately (plan.md §6.8)",
		     (unsigned)(ctx->io[GBUC_IO_ADMUX] & ADMUX_MUX), adc_code(ctx),
		     (ctx->io[GBUC_IO_ADMUX] >> ADMUX_ADLAR) & 1u, (unsigned)ctx->pc);
	}
}

/* Result reads. Right-adjusted (ADLAR = 0): ADCL = bits 7:0, ADCH = bits 9:8.
 * Left-adjusted (ADLAR = 1): ADCH = bits 9:2, ADCL = bits 1:0 shifted into the
 * top of the byte (the hardware leaves its low 6 bits zero). */
static uint8_t adc_read_adch(void *user, struct gbuc_ctx *ctx, unsigned addr,
	uint8_t cur)
{
	unsigned code;

	(void)user; (void)addr; (void)cur;
	code = adc_code(ctx);

	if ((ctx->io[GBUC_IO_ADMUX] >> ADMUX_ADLAR) & 1u) {
		return (uint8_t)((code >> 2) & 0xFFu);
	}
	return (uint8_t)((code >> 8) & 0x03u);
}

static uint8_t adc_read_adcl(void *user, struct gbuc_ctx *ctx, unsigned addr,
	uint8_t cur)
{
	unsigned code;

	(void)user; (void)addr; (void)cur;
	code = adc_code(ctx);

	if ((ctx->io[GBUC_IO_ADMUX] >> ADMUX_ADLAR) & 1u) {
		return (uint8_t)((code << 6) & 0xC0u);
	}
	return (uint8_t)(code & 0xFFu);
}

/* One static model per machine is enough: struct gbuc_adc is 2 words and the
 * board owns exactly one machine (plan.md §6.10 single-instance core). Keeping
 * the state here also means gbuc_board_init()/reset() does not have to clear it
 * - "logged" is a log-politeness flag, not machine state. */
static struct gbuc_adc adc_model;

void gbuc_adc_attach(struct gbuc_ctx *ctx, struct gbuc_diag *diag)
{
	if (ctx == NULL) {
		return;
	}
	adc_model.diag = diag;
	adc_model.logged = 0;
	adc_model.held = 0u;

	gbuc_bus_attach_write(ctx, GBUC_IO_ADCSRA, adc_write, &adc_model);
	gbuc_bus_attach_read(ctx, GBUC_IO_ADCH, adc_read_adch, &adc_model);
	gbuc_bus_attach_read(ctx, GBUC_IO_ADCL, adc_read_adcl, &adc_model);
}
