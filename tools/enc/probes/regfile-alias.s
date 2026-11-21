; words for tests/cpu_test.c's register-file / SFR-window separation gate
	ldi	r24, 0x18
	movw	r28, r24
	ldi	r29, 0x01	; Y = 0x0118 : SRAM
	sts	0x0028, r24	; PORTC (data 0x28)
	ldi	r24, 0x02
	out	0x08, r24	; PORTC via IN/OUT
	st	Y, r24		; SRAM[0x0118] = 0x02
	rjmp	.+0
	sbi	0x08, 0	; PORTC bit0 = the panel's RST line, via SBI
	cbi	0x08, 1	; PORTC bit1 = CE
	sbi	0x08, 2	; PORTC bit2 = DC
