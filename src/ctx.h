/* GBUC — ATmega328P machine state: register file, SRAM, flash, EEPROM, SREG,
 * the stack pointer, the data-space window, reset and flash load
 * (plan.md §6.2, §2, §6.1)
 *
 * MIT — Gamebuino Classic (GBUC) libretro core, Copyright (c) 2026 Andrii Ivushkin.
 * See LICENSE (MIT), NOTICE and THIRD-PARTY.md.
 *
 * Derived work (plan.md §4, OD-1 Option A) of Myndale/Simbuino's
 * Simbuino.Emulator/AtmelContext.cs + AtmelRegisters.cs (MIT, Copyright (c)
 * 2014-2015 Mark Feldman) — see THIRD-PARTY.md "C# source -> C module".
 *
 * Ported C# semantics as-is (plan.md §6.1): the flat RAM array with the I/O
 * window living in the same bytes as the register file (Simbuino's
 * AtmelContext.RAM), SP = RAMEND = 0x8FF and PC = 0 on reset/load, and flash
 * packed 16 bits per word from the 16 KB image. The ATmega328P addressing facts
 * (SRAM 0x100..0x8FF, register file R0..R31 at 0x00..0x1F, SPL/SPH as one 12-bit
 * SP, SREG at 0x5F) are the data sheet's (plan.md §2).
 */
#ifndef GBUC_CTX_H
#define GBUC_CTX_H

#include <stdint.h>

#include "bus.h"   /* gbuc_io_write_fn / gbuc_io_read_fn; bus.h forward-declares
                     struct gbuc_ctx, so this include direction is the only one */

/* plan.md §3/§2 geometry: ATmega328P at 16 MHz, 32 KB word-addressed flash,
 * 2 KB SRAM at 0x0100..0x08FF, 1 KB EEPROM, 256-byte I/O window. */
#define GBUC_CYCLES_PER_US 16u
#define GBUC_CLOCK_HZ      16000000u
#define GBUC_FLASH_WORDS   16384u
#define GBUC_FLASH_BYTES   32768u
#define GBUC_SRAM_SIZE     2048u

/* plan.md §12 OD-16 (ratified 2026-11-28): the datasheet's "Early enable of global
 * interrupt" (DS40011 §12.6.1): "if the I-bit in SREG is set, the next instruction
 * is executed before the interrupt is served". Our dispatcher checks the sources
 * between every instruction, so with the rule OFF a vector is taken in the gap that
 * avr-libc's __pro_saves/__pro_restores leave open (`cli; out SPH; out SREG; out
 * SPL`): the ISR frame is pushed with SP = (new SPH)<<8 | (old SPL), a half-updated
 * stack pointer. doc/simulation-flaws.md F18 measures the consequence on braverats:
 * the ISR enters at SP = 0x08CA (f=1381), ten ISR bytes land inside main's live
 * 147-byte by-value GameState temp at 0x0866..0x08F9, and the 147-loop
 * `ld r0,Z+ / st X+,r0` copies them into gameState -> the '?' card. The real DIY
 * Gamebuino and the JS golden are deterministic on the same hex and never show it
 * (the golden takes no interrupts at all, F8), so the rule is a hardware fact.
 *   0  measuring stick: every interrupt check is live (the pre-OD-16 behaviour)
 *   1  shipped: a write that takes SREG.I 0->1 spends ONE check
 * The knob lives HERE, not in cpu.h, because the arming side is gbuc_sreg_set() in
 * src/ctx.c, which sees ctx.h only: measured 2026-11-28, with the knob in cpu.h the
 * #if in ctx.c saw an undefined macro as 0 and the fix compiled out silently.
 */
#ifndef GBUC_IRQ_EARLY_ENABLE
#define GBUC_IRQ_EARLY_ENABLE 1
#endif

/* SP width - the modelled choice.
 *
 * Default (datasheet shape): the ATmega328P implements an 11-bit SP for its 2 KB
 * SRAM (SPL = SP7:SP0 at data 0x5D, SPH = SP10:SP8 at data 0x5E; the user notes for
 * 328P that bits above SP10/SP11 have no flip-flops, read as 0 and ignore writes).
 * So gbuc_sp_set masks the pair to GBUC_SP_MASK and SPH keeps GBUC_SPH_MASK bits.
 *
 * GBUC_SP_16BIT: model SP as the full 16-bit register pair, which is what the golden
 * engine does (Index_files/MemoryMappedRegister.js: SP = R[SPL] | (R[SPH] << 8), and
 * push/pop/ret update it with & 0xffff). The difference shows when a program's own
 * arithmetic drives SP past RAMEND: the masked model truncates at the SPL/SPH write,
 * the 16-bit model keeps the value and the out-of-SRAM address then goes through the
 * 2 KB SRAM wrap in gbuc_mem_read/write. Measured against the corpus, progress.txt.
 *
 * GBUC_SP_11BIT (plan2-port §2 D3 + §3 P0.3, flaws F4): the datasheet's Register Summary
 * reading. DS40011 "Memory Map" lists
 *     0x3E (0x5E)  SPH   –  –  –  –  –  (SP10)5.  SP9  SP8
 * with note 5 "Only valid for ATmega88PA/168PA", i.e. on the 328P SPH implements SP9..SP8
 * and SP is 11 bits. That cannot hold the datasheet's own reset value: §6.5 "Initial Stack
 * Pointer value equals the last address of the internal SRAM" and §7.3 fig. 7-3 puts the
 * 328P's SRAM top at 0x08FF, whose bit 11 is SP11 — so the same document names both an
 * 11-bit SP and a RAMEND that needs 12 bits (§6.5.1's generic table even prints SP15..SP8
 * all as R/W with initial value RAMEND, "the number of bits actually used is
 * implementation dependent", §6.5 p.12).
 *
 * Measured, both sides (plan.md §13, 2026-11-24): the 11-bit mask truncates the reset SP
 * to 0x0FF, the top of the EXTENDED I/O window (data 0x60..0xFF, §7.3), so the stack
 * starts outside SRAM; blocks.hex then runs its stack through the register file/I/O space
 * (SP 0x075..0x496) and lands at PC 0 exactly once, as the default does. It does not fix
 * flaws F1 and it is worse, so the default is 12-bit and 11-bit stays the measured
 * alternate. tests/cpu_test's SP-width stage asserts the mask rules for each knob value. */
#if defined(GBUC_SP_16BIT)
#define GBUC_SP_MASK  0xFFFFu
#define GBUC_SPH_MASK 0xFFu
#elif defined(GBUC_SP_11BIT)
#define GBUC_SP_MASK  0x7FFu
#define GBUC_SPH_MASK 0x07u
#else
#define GBUC_SP_MASK  0xFFFu
#define GBUC_SPH_MASK 0x0Fu
#endif

/* ---- plan.md §12 OD-26 (owner ruling 2026-12-05, "full path"): the self-programming model.
 * A ROM that calls the boot section's write_flash_page (COMMUNIT, sim-flaws §F20) halts on erased
 * flash today; this axis makes `spm` do what the data sheet says (DS40011 §7.6 "Self-Programming")
 * so the boot routine our own core provides can put a downloaded song into flash.
 *
 *   GBUC_SPM_MODEL   0 = the pre-OD-26 shape (R1:R0 lands in ctx->spm_page, flash untouched, no
 *                      timing) — the measuring stick, the shipped behaviour up to 2026-12-05;
 *                    1 = decode SPMCSR, honour the self-timeout window and the boot-section
 *                      privilege, and commit erase / load / write to flash[].
 *   GBUC_SPM_PAGE_CYCLES  the data sheet's "Internal Write Time: 4.6 ms" at 16 MHz = 73 600 cycles,
 *                      charged for an erase, for a write commit and for a fuse/lock write. The CPU
 *                      is stalled for it (no fetch, no interrupt service), timers keep running.
 *   GBUC_BOOT_START_WORD  word address of the boot section: the ATmega328P default BOOTSZ gives a
 *                      2048-byte boot section at byte 0x7800 = word 0x3C00, which is what the
 *                      Gamebuino fuse bytes carry (the reference boot section starts at 0x7FA0).
 *                      self-programming of the application section is accepted from PC >= here, with
 *                      SPMCSR.SELFPRMEN set, and refused below it.
 *   GBUC_SPM_LOCK    1 = the SPM Lock bit (LMB) is modelled as programmed, i.e. the boot section may
 *                      erase/write an application page — the state the retail card ends in, because
 *                      the reference write_flash_page ends by writing the lock byte itself. 0 = LMB
 *                      unprogrammed: application-page writes from the boot section are refused.
 *                      Lock bits are otherwise not modelled (plan.md §2), and fuse writes are counted
 *                      and answered 0, never applied (a fuse write is a chip-configuration act, not a
 *                      part of the machine's state). */
#ifndef GBUC_SPM_MODEL
#define GBUC_SPM_MODEL 1
#endif
#ifndef GBUC_SPM_PAGE_CYCLES
#define GBUC_SPM_PAGE_CYCLES 73600u
#endif
#ifndef GBUC_BOOT_START_WORD
#define GBUC_BOOT_START_WORD 0x3C00u
#endif
#ifndef GBUC_SPM_LOCK
#define GBUC_SPM_LOCK 1
#endif

/* The stall is charged in slices of GBUC_BATCH_MAX_CYCLES (= 4) so plan.md §12 OD-9 (b)'s frame-budget
 * proof keeps holding: that proof divides the batch's instruction cap by the table's largest charge, so
 * no exec() may charge more than 4 cycles. A slice is that number, and a slice ends the batch, which is
 * what gets the timer service running during a 4.6 ms write. */
#define GBUC_SPM_SLICE 4u

/* SPMCSR bit ids, DS40011 Table 7-2 (ATmega328P): the operations the reference boot section uses are
 * 0x01 load page data, 0x03 erase page, 0x05 write page, 0x11 write lock/fuse. */
#define GBUC_SPMCSR_SPMEN     0x01u   /* SELFPRGEN — the operation enable, cleared by hardware on completion */
#define GBUC_SPMCSR_PGERS     0x02u   /* erase enable */
#define GBUC_SPMCSR_PGMEN     0x04u   /* program (write) enable */
#define GBUC_SPMCSR_RFLB      0x08u   /* read fuse and lock byte */
#define GBUC_SPMCSR_CT        0x10u   /* conditional write (fuse/lock) */
#define GBUC_SPMCSR_SPMIE     0x20u   /* interrupt enable — not modelled, counted */
#define GBUC_SPMCSR_SELFPRMEN 0x40u   /* self-programming enable (application section) */
#define GBUC_SPMCSR_SPMEE     0x80u   /* EEPROM write enable — see GBUC_SPM_EE_GUARD note in cpu.c */

/* IN/OUT/SBI/CBI/SBIC/SBIS carry the 5-bit I/O address; ctx->io[] is indexed
 * by DATA address, so every I/O access adds 0x20 (plan.md §6.2 OD-14, iom328p
 * _SFR_IO8(x) == _SFR_MEM8(x + 0x20)). */
#define GBUC_IO_BASE       0x20u
#define GBUC_SRAM_BASE     0x0100u
#define GBUC_SRAM_TOP      0x08FFu
#define GBUC_EEPROM_SIZE   1024u
#define GBUC_SP_RESET      0x08FFu
/* VERIFIED, DO NOT CHANGE (handoff §6). The ATmega328P stack pointer is the I/O
 * pair SPL 0x3D / SPH 0x3E and SREG is I/O 0x3F (datasheet §6.5.1 rows
 * "0x3D (0x5D) SPL", "0x3E (0x5E) SPH", "0x3F (0x5F) SREG"; _SFR_IO8(x) ⇒ data
 * address x + 0x20 in /usr/lib/avr/include/avr/iom328p.h), so the DATA addresses
 * below are 0x5D / 0x5E / 0x5F. avr-as evidence:
 *     lds r24,0x005D  = 80 91 5d 00      in r24,0x3D = 8d b7
 * A mid-session draft of this file claimed SPL 0x5C / SPH 0x5D / a SPH that shares
 * its address with SPSR: that is the classic-ATmega8 layout, it is WRONG for the
 * 328P, and it is recorded in handoff §6 as NOT a to-do (the 328P's SPSR is the SPI
 * status register, data 0x4D, an unrelated register). */
#define GBUC_SPL           0x5Du
#define GBUC_SPH           0x5Eu
#define GBUC_SREG_ADDR     0x5Fu

/* Data-space register addresses, the index space of ctx->io[] (handoff §6).
 *
 * Verified against /usr/lib/avr/include/avr/iom328p.h: a register declared
 * _SFR_IO8(x) has DATA address x + 0x20, one declared _SFR_MEM8(y) has data
 * address y (spot-checked: TCCR0A _SFR_IO8(0x24) ⇒ 0x44, SPL 0x3D ⇒ 0x5D,
 * SPH 0x3E ⇒ 0x5E, SREG 0x3F ⇒ 0x5F, EECR 0x1F ⇒ 0x3F, PORTD 0x0B ⇒ 0x2B).
 *
 * THE ALIAS RULE (handoff §6 — the rule cpu.c implements): ctx->io[] is indexed by
 * DATA address 0x00..0xFF. IN/OUT carry the 6-bit I/O address, so their handlers
 * add 0x20 before calling gbuc_io_read/gbuc_io_write; LDS/STS/LDD/STD already carry
 * data addresses and pass them unchanged. One register is therefore reached both
 * ways — avr-as/avr-objdump evidence: in r20,0x24 = 44 b5 and sts 0x0044,r20 =
 * 40 93 44 00 (TCCR0A); in r24,0x3D = 8d b7 and lds r24,0x005D = 80 91 5d 00 (SPL).
 * Data-address ranges (plan.md §2, datasheet §6.1.1): <0x20 register file,
 * 0x20..0xFF I/O + extended I/O (extended I/O is reachable only by LDS/STS/LD/ST/
 * LDD/STD), >=0x100 SRAM with the 2 KB wrap.
 */
#define GBUC_IO_PINB     0x23u   /* I/O 0x03 */
#define GBUC_IO_DDRB     0x24u   /* I/O 0x04 */
#define GBUC_IO_PORTB    0x25u   /* I/O 0x05 */
#define GBUC_IO_PINC     0x26u   /* I/O 0x06 */
#define GBUC_IO_DDRC     0x27u   /* I/O 0x07 */
#define GBUC_IO_PORTC    0x28u   /* I/O 0x08 */
#define GBUC_IO_PIND     0x29u   /* I/O 0x09 */
#define GBUC_IO_DDRD     0x2Au   /* I/O 0x0A */
#define GBUC_IO_PORTD    0x2Bu   /* I/O 0x0B */
#define GBUC_IO_TIFR0    0x35u   /* I/O 0x15 */
#define GBUC_IO_TIFR1    0x36u   /* I/O 0x16 */
#define GBUC_IO_TIFR2    0x37u   /* I/O 0x17 */
#define GBUC_IO_EIFR     0x3Cu   /* I/O 0x1C */
#define GBUC_IO_EIMSK    0x3Du   /* I/O 0x1D */
#define GBUC_IO_GPIOR0   0x5Eu   /* I/O 0x1E (shares its byte with SPH, plan.md §2) */
#define GBUC_IO_EECR     0x3Fu   /* I/O 0x1F (plan.md §6.6 EEPROM control) */
#define GBUC_IO_EEDR     0x40u   /* I/O 0x20 */
#define GBUC_IO_EEARL    0x41u   /* I/O 0x21 */
#define GBUC_IO_EEARH    0x42u   /* I/O 0x22 */
#define GBUC_IO_TCCR0A   0x44u   /* I/O 0x24 */
#define GBUC_IO_TCCR0B   0x45u   /* I/O 0x25 */
#define GBUC_IO_TCNT0    0x46u   /* I/O 0x26 */
#define GBUC_IO_OCR0A    0x47u   /* I/O 0x27 */
#define GBUC_IO_OCR0B    0x48u   /* I/O 0x28 (backlight PWM, PD5, plan.md §2) */
#define GBUC_IO_GPIOR1   0x4Au   /* I/O 0x2A */
#define GBUC_IO_GPIOR2   0x4Bu   /* I/O 0x2B */
#define GBUC_IO_SPCR     0x4Cu   /* I/O 0x2C (LCD/SD SPI, plan.md §6.4) */
#define GBUC_IO_SPSR     0x4Du   /* I/O 0x2D — SPI status; NOT the stack-pointer SPSR */
#define GBUC_IO_SPDR     0x4Eu   /* I/O 0x2E */
#define GBUC_IO_RAMPZ    0x53u   /* I/O 0x33 — program-memory read/write address high byte (plan.md §12 OD-26) */
#define GBUC_IO_SPMCSR   0x57u   /* I/O 0x37 — Store Program Memory Control and Status (OD-26) */
#define GBUC_IO_CLKPR    0x61u
#define GBUC_IO_PRR      0x64u
#define GBUC_IO_OSCCAL   0x66u
#define GBUC_IO_PCICR    0x68u
#define GBUC_IO_EICRA    0x69u
#define GBUC_IO_PCMSK0   0x6Bu
#define GBUC_IO_PCMSK1   0x6Cu
#define GBUC_IO_PCMSK2   0x6Du
#define GBUC_IO_TIMSK0   0x6Eu
#define GBUC_IO_TIMSK1   0x6Fu
#define GBUC_IO_TIMSK2   0x70u
#define GBUC_IO_ADCL     0x78u
#define GBUC_IO_ADCH     0x79u
#define GBUC_IO_ADCSRA   0x7Au
#define GBUC_IO_ADCSRB   0x7Bu
#define GBUC_IO_ADMUX    0x7Cu
#define GBUC_IO_DIDR0    0x7Eu
#define GBUC_IO_DIDR1    0x7Fu
#define GBUC_IO_TCCR1A   0x80u
#define GBUC_IO_TCCR1B   0x81u
#define GBUC_IO_TCCR1C   0x82u
#define GBUC_IO_TCNT1L   0x84u
#define GBUC_IO_TCNT1H   0x85u
#define GBUC_IO_ICR1L    0x86u
#define GBUC_IO_ICR1H    0x87u
#define GBUC_IO_OCR1AL   0x88u   /* millis tick when == 280, plan.md §6.2 */
#define GBUC_IO_OCR1AH   0x89u
#define GBUC_IO_OCR1BL   0x8Au   /* SD CARD ENABLE (PB2), plan.md §2 */
#define GBUC_IO_OCR1BH   0x8Bu
#define GBUC_IO_TCCR2A   0xB0u
#define GBUC_IO_TCCR2B   0xB1u   /* OC2B = SOUND PWM (PD3), plan.md §6.5 */
#define GBUC_IO_TCNT2    0xB2u
#define GBUC_IO_OCR2A    0xB3u
#define GBUC_IO_OCR2B    0xB4u
#define GBUC_IO_ASSR     0xB6u
#define GBUC_IO_TWBR     0xB8u
#define GBUC_IO_TWSR     0xB9u
#define GBUC_IO_TWAR     0xBAu
#define GBUC_IO_TWDR     0xBBu
#define GBUC_IO_TWCR     0xBCu   /* plan.md §12 OD-28: the TWI control register twi.h models
	                               * (TWINT/TWEN/TWEA/TWSTA/TWSTO/TWWC/TWIE) — the register the
	                               * ctx.h comment above called "the TWI register nothing here
	                               * has a reason to name" until B-RALLY.HEX pinned in twi.c */
#define GBUC_IO_TWAMR    0xBDu
#define GBUC_IO_UCSR0A   0xC0u
#define GBUC_IO_UCSR0B   0xC1u
#define GBUC_IO_UCSR0C   0xC2u
#define GBUC_IO_UBRR0L   0xC4u
#define GBUC_IO_UDR0     0xC6u

/* SREG bits, ATmega328P order C,Z,N,V,S,H,T,I (plan.md §2). */
#define GBUC_FLAG_C 0x01u
#define GBUC_FLAG_Z 0x02u
#define GBUC_FLAG_N 0x04u
#define GBUC_FLAG_V 0x08u
#define GBUC_FLAG_S 0x10u
#define GBUC_FLAG_H 0x20u
#define GBUC_FLAG_T 0x40u
#define GBUC_FLAG_I 0x80u

/* Modelled interrupt sources (plan.md §6.2). The value is a bit index in
 * ctx->interrupt_flags (the model mirror of the hardware flags); the comment is
 * the ATmega328P vector as the datasheet's BYTE address (§12.6.1 Table 12-1:
 * INT0 0x02 ... EEPROM 0x30) with the datasheet's priority order (Table 12-2,
 * 1 = RESET ... 25 = EEPROM). src/cpu.c's dispatcher stores the WORD address
 * (datasheet address >> 1) because ctx->pc is a word address.
 *
 * T15: the vectors this list used to name were the ATmega2560/32U4 numbers
 * (TIM0_OVF 0x52, INT1 0x72, USB 0x74). The ATmega328P has 26 vectors ending at
 * 0x30 and has no INT1 and no USB, so those two sources are gone entirely. */
enum gbuc_irq {
	GBUC_IRQ_OVF0    = 0,   /* __vector_16, word 0x20, priority 16 Timer0 overflow           */
	GBUC_IRQ_STC0    = 1,   /* __vector_14, word 0x1C, priority 14 Timer0 compare A          */
	GBUC_IRQ_STC1B   = 2,   /* __vector_12, word 0x18, priority 12 Timer1 compare B          */
	GBUC_IRQ_OVF1    = 3,   /* __vector_13, word 0x1A, priority 13 Timer1 overflow           */
	GBUC_IRQ_STC1A   = 4,   /* __vector_11, word 0x16, priority 11 Timer1 compare A: the Gamebuino frame/sound tick (TIMSK1.OCIE1A + OCR1A = 280) */
	GBUC_IRQ_INT0    = 5,   /* __vector_1,  word 0x02, priority 2  External interrupt 0     */
	GBUC_IRQ_OVF2    = 10,  /* __vector_9,  word 0x12, priority 9  Timer2 overflow          */
	GBUC_IRQ_STC2A   = 12,  /* __vector_7,  word 0x0E, priority 7  Timer2 compare A         */
	GBUC_IRQ_STC2B   = 11,  /* __vector_8,  word 0x10, priority 8  Timer2 compare B (audio) */
	GBUC_IRQ_TOC1    = 15,  /* __vector_10, word 0x14, priority 10 Timer1 capture           */
	GBUC_IRQ_EEREADY = 13,  /* __vector_22, word 0x2C, priority 22 EEPROM ready             */
	GBUC_IRQ_SPDR    = 7,   /* __vector_17, word 0x22, priority 17 SPI transfer complete    */
	GBUC_IRQ_UDR     = 8,   /* __vector_18, word 0x24, priority 18 USART RX complete        */
	GBUC_IRQ_STCU    = 20,  /* __vector_19, word 0x26, priority 19 USART data register empty*/
	GBUC_IRQ_TXC     = 9,   /* __vector_20, word 0x28, priority 20 USART TX complete        */
	GBUC_IRQ_ADC     = 21,  /* __vector_21, word 0x2A, priority 21 ADC conversion complete  */
	GBUC_IRQ_PCINT0  = 17,  /* __vector_3,  word 0x06, priority 3  Pin change 0 (port B)    */
	GBUC_IRQ_PCINT1  = 18,  /* __vector_4,  word 0x08, priority 4  Pin change 1 (port C)    */
	GBUC_IRQ_PCINT2  = 19   /* __vector_5,  word 0x0A, priority 5  Pin change 2 (port D)    */,
	GBUC_IRQ_TWI     = 22   /* __vector_24, word 0x30, priority 24 TWI (I2C) — the flag is TWCR.TWINT,
	                         * its enable TWCR.TWIE. The bit 22 was free in this list (the mirror the
	                         * §6.2 flag picture carries); the row lives in src/cpu.c, the model raising
	                         * the flag is src/twi.c (plan.md §12 OD-28). */
};

/* plan.md §6.1: this struct is the save-state payload together with the state
 * blocks of the bus/timer/video/audio modules and the plan.md §6.10 option state
 * in options.c. */
struct gbuc_ctx {
	/* Data space, in the ATmega328P's own partitioning (datasheet "ATmega328P",
	 * DS40011, "Data Memory": the register file is 0x0000..0x001F, the I/O and
	 * extended I/O registers are 0x0020..0x005F, SRAM starts at 0x0100):
	 *
	 *   regfile[32]  = r0..r31, reached as register numbers by the instruction
	 *                  handlers (GBUC_R/GBUC_SET_R) and as data 0x00..0x1F by
	 *                  LDS/STS (gbuc_mem_read/write routes that range here)
	 *   io[256]      = data 0x20..0xFF: the SFR window, which IN/OUT reach by
	 *                  adding 0x20 to their 6-bit I/O address (iom328p.h: PORTC is
	 *                  _SFR_MEM8(0x28), i.e. I/O 0x08 + 0x20)
	 *
	 * These must NOT share bytes. Simbuino's single flat array makes the register
	 * file and the I/O window neighbours of one array (plan.md §6.2), and the
	 * obvious C spelling of that is a union over io[] - which is wrong on this
	 * part, because regfile[n] then lands on data 0x00+n and the r26..r31 pair
	 * registers alias the port registers: X = io[0x26]/io[0x27] = PINC/DDRC,
	 * Y = io[0x28]/io[0x29] = PORTC/PIND, Z = io[0x2A]/io[0x2B] = DDRD/PORTD.
	 * Measured on a2k.hex (tests/games, crc32 7cc82dcf): every Y-pointer write in
	 * the display code moved the LCD control lines, with PORTC running
	 * 08 18 1C 1A 12 3A 3B 3F (the low byte of _displayBuffer's address) with no
	 * bus hook firing at all - so the panel's RST line (PC0) tracked bit 0 of the
	 * frame-buffer pointer, the panel sat in reset, and 135991 MOSI bytes in 200
	 * frames were dropped (tests/probe_lcdpins). In the other direction a real
	 * PORTC write from the library's digitalWrite clobbers the game's r28. Gate:
	 * tests/cpu_test.c's register-file/I/O-window separation test. */
	uint8_t io[256];                        /* data 0x20..0xFF: SFR window */
	uint8_t regfile[32];                    /* r0..r31: data 0x00..0x1F */
	uint8_t sram[GBUC_SRAM_SIZE];          /* 0x0100..0x08FF */
	uint16_t flash[GBUC_FLASH_WORDS];      /* word-addressed program memory */
	uint8_t eeprom[GBUC_EEPROM_SIZE];      /* plan.md §6.6 */

	uint32_t pc;            /* word address (plan.md §2) */
	/* SP: the ATmega328P stack pointer is a full 16-bit register pair, SPL (data
	 * 0x5D) + SPH (data 0x5E) (datasheet §6.5.1). ctx->sp is the single value, the
	 * two io[] bytes are its mirrors, and only the low 12 bits are meaningful
	 * because RAMEND = 0x8FF (plan.md §2; divergence recorded in handoff §11). */
	uint32_t sp;            /* 12-bit SP value, SPL/SPH are its mirrors (plan.md §2) */
	uint8_t sreg;           /* SREG at 0x5F (plan.md §2) */
	/* plan.md §12 OD-16 (2026-11-28), the datasheet's "Early enable of global
	 * interrupt" (DS40011 §12.6.1 "if the I-bit in SREG is set, the next
	 * instruction is executed before the interrupt is served"): armed by any write
	 * that takes I from 0 to 1 (out SREG, SBI/CBI on it, SEI/BSET, RETI), spent by
	 * ONE interrupt check. Without it our dispatcher takes the vector in the gap
	 * avr-libc's __pro_saves/__pro_restores leave open - `cli; out SPH; out SREG;
	 * out SPL` - so the ISR frame is pushed with SP = (new SPH)<<8 | (old SPL),
	 * which is where doc/simulation-flaws.md F18's corrupted GameState bytes come
	 * from (measured: ISR entry f=1381 SP=0x08CA, inside main's live 147-byte
	 * by-value GameState temp at 0x0866..0x08F9). Knob: GBUC_IRQ_EARLY_ENABLE.
	 *
	 * The defer is keyed to irq_arm_pc = the flash WORD that must execute first, NOT to a
	 * count of checks. With step_batch > 1 (plan.md §12 OD-9 (b)) a check-counted defer is
	 * spent by the first batch boundary that finds I clear, so the boundary that lands in
	 * the gap vectors with no defer left: measured 2026-11-28, tests/cpu_test stage 16, with
	 * the shipped check-counted form EVERY batch size >= 5 took the ISR inside the gap
	 * (240/240 entries at SP = 0x08AB) while n = 1..4 stayed clean. At n = 1 the two forms
	 * coincide, because there is a check after every instruction. */
	uint8_t irq_arm_defer;
	uint64_t irq_arm_seq;  /* gbuc_cpu_exec's instruction id at the arming write: the vector
	                       * is allowed once a LATER instruction has executed (see above) */

	uint64_t cycles;            /* machine clock, in CPU cycles (plan.md §4.5) */
	/* Vectors actually taken since the reset (one increment per taken vector, at the same spot
	 * that charges the 4-cycle latency, plan.md §8.4). Deliberately NOT in the save state
	 * (src/state.c serializes field by field and this one is not in the list), because it is a
	 * measurement, not machine state. It exists because the tg5040 log carried no ISR cadence at
	 * all: plan2-port F19's rule x step_batch split (rule ON collapses to 9.4 panel bytes/frame
	 * at batch 64, rule OFF keeps 163.8) is decided by whether the app's interrupts arrive, and
	 * the host has no twin of the collapse at any n (measured 2026-11-28: 164.22 bytes/frame and
	 * 1624 cycles/LCD-byte for both rule sides at n = 1..64), so only the device can measure it.
	 * Printed on the perf line as `isr=`. */
	uint64_t irq_taken;
	uint64_t instr_seq;         /* gbuc_cpu_exec() calls executed: the instruction id OD-16 keys
	                             * its early-enable defer to, because ctx->pc is advanced AFTER an
	                             * instruction runs and a batch boundary is not an instruction */
	uint64_t last_timer_update;
	uint64_t next_timer_event;
	uint64_t frames;

	uint32_t interrupt_pending; /* Simbuino's single pending flag (§6.2) */
	uint32_t interrupt_flags;   /* modelled flag bits (§6.2) */
	/* plan2-port §3 P0.7: upstream's two queue bits, mirrors of AtmelContext
	 * .UDRE_InterruptPending / .SPI_InterruptPending (AtmelContext.cs:27-28).
	 * Only gbuc_irq_rearm() writes them; the dispatcher reads them only at
	 * GBUC_IRQ_QUEUE=1. Part of the §6.11 payload with interrupt_pending (P5). */
	uint8_t irq_pending_udre;
	uint8_t irq_pending_spi;
	/* plan2-port §4 P2 unit 1 (2026-11-24): the EEPROM Ready flag (EERDY). The ATmega328P gives this
	 * source an enable (EECR.EERIE) and NO flag bit in any register (Table 12-1 #23,
	 * "EE READY"), so the flag lives here and src/eeprom.c raises it at every
	 * completed access; src/cpu.c's EEPROM row reads it at GBUC_EE_EERIE = 1 and
	 * clears it when the vector is taken. gbuc_irq_rearm() does NOT touch it:
	 * AtmelContext.cs:118-141 has no EEPROM source (the same shape as adc.c/ADIF).
	 * Part of the plan.md §6.11 payload with interrupt_pending (plan2-port P5). */
	uint8_t eeardy;

	int halted;             /* non-zero: stop stepping, keep the core alive */
	uint16_t illegal_opcode;
	int illegal_count;
	/* plan2-port §3 P0.5: which legality axis produced the halt.
	 * 0 = the ATmega328P-true illegal set (handoff §4, the shipped model),
	 * 1 = golden-throw: a word upstream's opcode map cannot run
	 *     (the GBUC_LEGALITY_GOLDEN=1 build, src/cpu.c map). */
	uint8_t illegal_tag;

	/* plan.md §2: flash self-programming (SPM) and lock bits are not modelled.
	 * A ROM that executes SPM is counted here so the README divergence row and
	 * the progress ledger name it, and the game keeps running. */
	uint32_t spm_writes;

	/* GBUC_LPM_OVERFLASH (sim-flaws §F16) — what a program-memory read at Z >= 0x8000 answers.
	 * ATmega328P flash ends at byte 0x7FFF (FLASHEND), and the LPM/ELPM Z operand is 16 bits, so a
	 * Z above FLASHEND is not in program memory at all. Measured 2026-11-27: 101STARS asks for exactly
	 * that (its `lpm` chain computes Z = RAM pointer + 0xBB9 and, with the pointer our machine ends
	 * up with, Z = 0xA108). The three candidate answers are listed here so the experiment is one knob:
	 *   0 = wrap mod 32 KB (what this core did first, and what the gate is green with): 0xA108 reads
	 *       the app's OWN code at byte 0x2108 — hardware has no such wrap;
	 *   1 = 0xFF, the same answer as the golden engine after F13's twin fix (erased cell);
	 *   2 = 0x00, out-of-range (hardware: reading program memory above FLASHEND reads zero).
	 * Default 0 keeps the shipped behaviour byte-identical; set it from the environment in the glue. */
	uint8_t lpm_overflash;

	/* Program-memory-read census (sim-flaws §F16): GBUC_PM_CENSUS=1 in the probe build counts every
	 * executed LPM so "does this ROM ever read past FLASHEND?" becomes a measured number instead of a
	 * reading of the disassembly. pm_reads counts LPM executions, pm_over counts those with Z >= 0x8000,
	 * pm_z_max is the highest Z this machine read. Counted in gbuc_cpu_step()'s LPM case only when the
	 * flag is set, so the shipped machine pays a single test against 0. */
	uint8_t  pm_census;
	uint32_t pm_reads;
	uint32_t pm_over;
	uint16_t pm_z_max;
	/* §F14: the window census. When pm_win_lo <= pm_win_hi, every LPM with Z inside
	 * [pm_win_lo, pm_win_hi] is tallied in pm_hist[(Z - pm_win_lo) / 128] (256 buckets of
	 * 128 program bytes) - the probe asks "which program-memory region does the app read
	 * its globals from, and how often", i.e. is the .init8/.ndata table the source of our
	 * pointer values? Flag-gated by pm_census, so the shipped LPM path pays one test. */
	uint16_t pm_win_lo, pm_win_hi;
	uint32_t pm_hist[256];

	uint32_t rng_seed; /* plan.md §6.10 RNG seed core option */

	/* ---- M1-b engine fields (handoff §6 field list). All of them are part of the
	 * plan.md §6.11 save-state payload: the §6.11 "timer" block already lists the
	 * TCCR/TCNT/OCR bytes (they live in io[]), and these are the rest of the
	 * scheduler/machine state the payload carries.
	 *
	 * Deliberately NOT added here (handoff §6): the optional uint16_t eear /
	 * uint8_t eedr / uint8_t eecr duplicates. EEARL 0x41, EEARH 0x42, EEDR 0x40 and
	 * EECR 0x3F live in io[] already, and the M2 EEPROM model (plan.md §6.6) reads
	 * and writes them through its bus hooks; adding ctx copies of them would create
	 * two sources of truth. Decide the model in M2, not here. */
	uint32_t timer0;      /* timer0 fractional cycle accumulator (Simbuino AtmelContext.Timer0) */
	uint32_t timer1;      /* timer1 fractional cycle accumulator (AtmelContext.Timer1) */
	uint8_t t0_ocf;       /* AtmelContext.Timer0OutputCompareFlag */
	uint8_t t1_ocf;       /* AtmelContext.Timer1OutputCompareFlag (the millis tick) */
	uint8_t t1_ovf;       /* AtmelContext.Timer1OverflowFlag */
	uint8_t clock_prescale; /* CLKPR divide, plan.md §2 (16 MHz fixed; recorded, not applied) */
	uint8_t spm_page[256];  /* SPM landing buffer — plan.md §12 OD-26: with GBUC_SPM_MODEL=1 the low
	                       * 128 bytes (the ATmega328P page size, DS40011 Table 7-1) are the page buffer
	                       * and a write commit copies them into flash[]; with the knob 0 this stays the
	                       * pre-OD-26 landing buffer that never reaches flash. */
	uint8_t lockbits;       /* lock bits: counted/documented divergence, not modelled (handoff §11);
	                         * OD-26 records a lock-byte write here (the CT operation's R0 value). */

	/* ---- plan.md §12 OD-26: self-programming state and census -----------------
	 * flash_op_cycles is the data sheet's internal write time still owed: while it is non-zero the CPU
	 * is stalled (no instruction fetch, no interrupt service — DS40011 §7.6.2 "the CPU is on standby"),
	 * GBUC_SPM_SLICE cycles are charged per exec() and the batch ends, so the timers are served during
	 * the operation and their vectors are taken as soon as it completes. spm_window is the 4-cycle
	 * self-timeout (DS40011 §7.6.1: "the SPM ... instruction must be executed within four cycles after
	 * SPMEN has been written"); it is armed by the SPMCSR write in gbuc_io_write() and spent per
	 * instruction. The counters are the census the gate reports: every refusal is counted, and the
	 * doc/simulation-flaws.md §F20 repro reads them. */
	uint64_t flash_op_cycles;
	uint64_t spm_cycles;
	uint32_t spm_loads;
	uint32_t spm_erases;
	uint32_t spm_pages;
	uint32_t spm_fuses;
	uint32_t spm_priv_fail;
	uint32_t spm_ee_block;
	uint32_t spm_noenable;
	uint32_t spm_window_expired;
	uint8_t spm_window;

	/* plan.md §12 **OD-26** (2026-12-06): the boot-section EXECUTION census. COMMUNIT.HEX is the first
	 * corpus title that calls the bootloader's page-write routine (`write_flash_page` is the macro at
	 * libraries/Gamebuino/Gamebuino.h:34, the function pointer at flash word 0x3FFD), so "did the guest
	 * ever reach our shim, and how many times" has to be a number, not a reading of the disassembly.
	 * Counted once per executed instruction with PC in the boot section (one compare in gbuc_cpu_exec),
	 * printed on src/libretro.c's short `key:` line — the tg5040 logger cuts long lines at 1083 chars,
	 * which is why this is not appended to the perf line (measured on doc/device-logs/
	 * GBUC-2026-12-06-communit-1.txt: its spm census is cut mid-row). */
	uint32_t boot_exec;

	/* plan2-port P0.2: AtmelContext.Active (AtmelContext.cs:52-59, "some registers
	 * cause hardware changes when simply read e.g. reading SPDR clears the SPIF
	 * flag ... this flag is used to disable such changes"). 1 = a bus access may
	 * do what the hardware does with it (the running machine). 0 = an out-of-band
	 * read answers without spending the side effect, which is how upstream's GUI
	 * reads SPDR/EECR without disturbing the machine. Upstream gates exactly one
	 * site with it (SPI.cs:45, the SPDR-read SPIF clear); plan2-port §3 P3 widens
	 * it to the ADC conversion start, and the EEPROM model takes it at P2.
	 * Default 1 (GBUC_ACTIVE). Upstream's Reset() does not touch Active, so
	 * gbuc_ctx_reset() leaves this field alone; gbuc_ctx_init() seeds it. */
	uint8_t active;

	/* plan.md §12 OD-9 (b) / plan2-port §2 D30 — the step batch, in force for this
	 * machine. gbuc_ctx_reset() seeds it from GBUC_STEP_BATCH (= 16 since plan.md §12 **OD-18**),
	 * gbuc_options_set_defaults() + src/libretro.c's apply_step_batch() write it, and src/state.c
	 * deliberately does NOT serialize it: it is a configuration, like ctx->active and
	 * ctx->lpm_overflash, not machine state. No frontend key writes it any more (OD-18).
	 *
	 * io_sync is the sticky "a synchronous model write just happened" flag the batch's
	 * early end reads. gbuc_io_write() sets it when the written address has a write
	 * hook attached — that IS the set of writes with a synchronous side effect today
	 * (SPDR completes the SPI transfer and the panel byte, src/spi.c; EECR strobes the
	 * EEPROM access, src/eeprom.c; UDR0 the USART, src/usart.c; ADCSRA starts the
	 * conversion, src/adc.c; the TCCR/TCNT/CLKPR writes re-arm the scheduler,
	 * src/timer.c; PIN/DDR/PORT writes publish the pins, src/board.c, and OCR2B moves
	 * the speaker, src/audio.c) — plus SREG, whose write moves SREG.I and therefore
	 * what the dispatcher accepts. Served (cleared) at every batch boundary in
	 * src/cpu.c, and by gbuc_cpu_step() at n = 1. */
	uint16_t step_batch;
	uint8_t io_sync;

	/* I/O bus hooks: a bounded CHAIN per data address 0x00..0xFF and direction
	 * (handoff §7.1, plan.md §6.2, plan2-port P0.2: upstream's ObservableRegister
	 * event lists, MemoryMappedRegister.cs:71-72, fired in subscription order).
	 * bus.c's tables live here, not in bus.c statics, because the bus is
	 * per-machine state. Save-state note (plan.md §6.11): these fields belong
	 * to the serialize payload as the *fact* that an address is observable — the
	 * pointers themselves are never serialized; the models re-attach their hooks
	 * at init/unserialize, exactly as Simbuino's AtmelIO constructor does. */
	struct gbuc_io_hook_w io_hook_w[256][GBUC_BUS_HOOKS];
	struct gbuc_io_hook_r io_hook_r[256][GBUC_BUS_HOOKS];
	uint8_t io_hook_w_n[256];   /* chain lengths, 0 == an unobserved address */
	uint8_t io_hook_r_n[256];
	uint8_t bus_w_max;          /* census: widest write chain this machine ran */
	uint8_t bus_r_max;
	uint32_t bus_attach_refused;/* 5th subscriber, or a duplicate (bus.c) */
	uint16_t bus_refused_addr;  /* address of the first refusal, 0xFFFF = none */
};

/* GBUC_EE_RESET_ZERO — plan2-port §3 P0.3 item 3, closed with the P2 model
 * (src/eeprom.c): the byte gbuc_ctx_reset() fills the 1 KB EEPROM array with.
 * 0 (default): 0xFF, an ERASED EEPROM — what an ATmega328P reads after factory
 *   programming, what upstream's ClearEEPROM() writes, and what a "no high score
 *   yet" sentinel compares against.
 * 1: the M1-b zero fill, kept for the A/B measurement. */
#ifndef GBUC_EE_RESET_ZERO
#define GBUC_EE_RESET_ZERO 0
#endif

/* GBUC_ACTIVE — plan2-port P0.2's knob: the reset value of ctx->active.
 * 1 (default): a bus access spends its side effect, the running machine.
 * 0: reads and writes are answered without side effects (upstream's GUI mode,
 *   AtmelContext.cs:52-59). Both values are measured on the corpus,
 *   progress.txt 2026-11-24. */
#ifndef GBUC_ACTIVE
#define GBUC_ACTIVE 1
#endif

/* GBUC_STEP_BATCH — the step batch, the machine's default (plan.md §12 **OD-9 (b)** and
 * **OD-18**, plan2-port §2 **D30**). Owner's ruling 2026-11-28: "we'll need that batching, our
 * performance is low compared to JS"; owner's ruling the same day, after the curve was
 * measured: "make 16 as define in code, remove Step batch emulator option".
 *
 * It is the number of instructions gbuc_cpu_run() executes between two services of
 * the timer + interrupt pair. The licence source has none: AtmelProcessor.cs:125-153
 * Step() does the timer check, the interrupt check and ONE instruction per call, and
 * that is what this core shipped with until **OD-18**. Simbuino4Web's own performance decision
 * is the 64-batch (Index_files/AtmelProcessor.js:179-193 RunTo), measured 2026-11-28 as
 * 87.3 M AVR cycles/s against our 33.8 M on 200 frames of 101STARS.HEX.
 *
 * WHY 16 (measured 2026-11-28 with tests/probe_batchspeed, five titles x 3 runs, written at
 * plan.md §12 OD-9 (b)): the curve saturates — marginals from n = 1 are x2.72 (8), x1.18 (16),
 * x1.07 (32), x1.05 (64), x1.02 (128), x1.00 (256) — because the EARLY ENDS cap the batch (mean
 * 23.7 instructions per batch at n = 64, 24.4 at 256: taken vectors, synchronous model writes
 * and the slice-budget cap), and 16 is the smallest value the measured device anchors put over
 * plan.md §10.2's 16 M cycles/s (8 ≈ 92 % of real time, 16 ≈ 103 %, 32 ≈ 106 %, 64 = 109 %).
 * Above real time tg5040 does NOT throttle, so a surplus is gameplay tempo, not a saving: the
 * rule is the SMALLEST n whose worst case clears the gate. The fidelity cost is at its first
 * step here too: the engine's per-frame RMS is identical to n = 1 up to n = 8 on every gate
 * title, moves at 16 on three of five (+3.9 %) and at 32 on the other two; the composed panel
 * is identical 1..128 and moves at 256.
 *
 * Cost, in the machine's own units (plan.md §12 OD-9 (b)): at n an interrupt is taken
 * 0..n-1 instructions late and a timer flag lands up to ~(n-1)*1.4 cycles late
 * (1.43 cycles/instruction measured 2026-11-28), so n = 16 is <= ~21 cycles = 0.008 %
 * of a 266 666-cycle frame. A batch ends EARLY — before its instruction count is used
 * up — on a taken vector, on a halt, on a SLEEP entry and on any I/O write whose side
 * effect is synchronous today (see ctx->io_sync below), and gbuc_cpu_run() caps it by
 * the frame slice's cycle budget, so the batch runs *inside* the frame: golden's own
 * batch overshoots the budget by 21/78/100 cycles (measured), ours never does.
 *
 * The value is per machine (ctx->step_batch) and is a *configuration*, not state:
 * gbuc_options_set_defaults() seeds it from this constant, src/libretro.c's apply_step_batch()
 * re-applies it after every reset/flash load/option read, gbuc_ctx_reset() re-seeds it, and
 * state.c does not serialize it. It is **not a menu option** (plan.md §12 OD-18): the A/B stays
 * a build knob (`make EXTRA_CFLAGS=-DGBUC_STEP_BATCH=8`, object tree wiped — host build/obj AND
 * cross build/cross/tg5040/obj, AGENTS.md), and tests/probe_batchspeed measures any value
 * 1..256 without a rebuild. */
#ifndef GBUC_STEP_BATCH
#define GBUC_STEP_BATCH 16
#endif

/* Register file (plan.md §2: R0..R31, X = R26:R27, Y = R28:R29, Z = R30:R31,
 * low byte at the even register). */
#define GBUC_R(ctx, n)        ((ctx)->regfile[n])
#define GBUC_SET_R(ctx, n, v) ((ctx)->regfile[n] = (uint8_t)(v))
#define GBUC_X(ctx) ((uint16_t)((ctx)->regfile[26] | ((ctx)->regfile[27] << 8)))
#define GBUC_Y(ctx) ((uint16_t)((ctx)->regfile[28] | ((ctx)->regfile[29] << 8)))
#define GBUC_Z(ctx) ((uint16_t)((ctx)->regfile[30] | ((ctx)->regfile[31] << 8)))
#define GBUC_SET_X(ctx, v) do { (ctx)->regfile[26] = (uint8_t)(v); (ctx)->regfile[27] = (uint8_t)((v) >> 8); } while (0)
#define GBUC_SET_Y(ctx, v) do { (ctx)->regfile[28] = (uint8_t)(v); (ctx)->regfile[29] = (uint8_t)((v) >> 8); } while (0)
#define GBUC_SET_Z(ctx, v) do { (ctx)->regfile[30] = (uint8_t)(v); (ctx)->regfile[31] = (uint8_t)((v) >> 8); } while (0)

/* SREG. gbuc_sreg_flags() keeps S = N ^ V after every flag change, as Simbuino's
 * FlagsRegister.SetS() does (plan.md §2). */
void gbuc_sreg_set(struct gbuc_ctx *ctx, uint8_t v);
void gbuc_sreg_flags(struct gbuc_ctx *ctx, uint8_t mask, int on);
#define GBUC_SREG(ctx)     ((ctx)->sreg)
#define GBUC_SREG_IS(ctx, f) (((ctx)->sreg & (f)) != 0)

/* Stack pointer, 12-bit like the ATmega328P, mirrored into SPL/SPH. */
void gbuc_sp_set(struct gbuc_ctx *ctx, uint32_t value);

/* AtmelContext.Active, see the ctx->active field above: set 0 to read registers
 * without spending their side effects, set 1 to run the machine. */
void gbuc_ctx_set_active(struct gbuc_ctx *ctx, int on);

/* Data space (plan.md §2): 0x00..0x1F register file, 0x20..0xFF I/O and
 * extended I/O, 0x100..0x8FF SRAM. Every access below 0x100 goes through
 * gbuc_io_read/gbuc_io_write so attached device hooks fire for IN/OUT, LDS/STS
 * and LDD/STD alike (plan.md §6.2). */
uint8_t gbuc_mem_read(struct gbuc_ctx *ctx, uint16_t addr);
void gbuc_mem_write(struct gbuc_ctx *ctx, uint16_t addr, uint8_t value);

/* I/O window access with the bus hooks (plan.md §6.2). */
uint8_t gbuc_io_read(struct gbuc_ctx *ctx, uint8_t addr);
void gbuc_io_write(struct gbuc_ctx *ctx, uint8_t addr, uint8_t value);

/* The GUEST half of the I/O window: OUT/STS/SBI/CBI as the chip writes them.
 * Flag-register bits (TIFR0/1/2, PCIFR, EIFR, ADCSRA.ADIF) are write-1-to-clear
 * and SPSR.SPIF/WCOL are hardware-only, so a guest byte can never set them;
 * every other bit is stored as written. gbuc_io_write() stays the model's own
 * store (it is what src/spi.c and src/usart.c raise their flags with). The rule,
 * the measurement and the repro are in src/ctx.c's flag table comment. */
void gbuc_io_write_guest(struct gbuc_ctx *ctx, uint8_t addr, uint8_t value);

/* Census (GBUC_EXEC_CENSUS = 1, probes + tests only): how many guest writes the
 * rule above changed. 0 means the title never fights the flag bits. */
uint64_t gbuc_io_guest_flag_writes(void);

void gbuc_ctx_init(struct gbuc_ctx *ctx);
void gbuc_ctx_reset(struct gbuc_ctx *ctx);

/* plan.md §6.1: pack the 16 KB image into 16384 words little-endian
 * (low byte at the even address, as Simbuino's Initialize() and the ATmega328P
 * row layout do), PC = 0, SP = RAMEND. */
void gbuc_ctx_load_flash(struct gbuc_ctx *ctx, const uint8_t *bytes, uint32_t count);

/* Fetch the instruction word at PC; PC is a word address and wraps at the flash
 * size, like Simbuino's PC Addresser (plan.md §2). */
static inline uint16_t gbuc_fetch(struct gbuc_ctx *ctx)
{
	return ctx->flash[ctx->pc % GBUC_FLASH_WORDS];
}

#endif /* GBUC_CTX_H */
