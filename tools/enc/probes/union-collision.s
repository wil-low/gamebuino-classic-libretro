; encoding probe: register file vs the SFR window (data 0x20..0x5F)
; r28/r29 = Y pointer. On ATmega328p the register file is data 0x00..0x1F,
; PORTC is data 0x28 (I/O 0x08) and DDRC is data 0x27 (I/O 0x07).
	ldi	r24, 0x18
	mov	r28, r24	; Y low = 0x18 : must NOT touch data 0x28
	ldi	r25, 0x01	; Y high = 1  -> Y = 0x0118 (SRAM)
	sts	0x0028, r24	; real PORTC write (data 0x28)
	sts	0x0027, r24	; real DDRC write (data 0x27)
	ldi	r24, 0x02
	out	0x08, r24	; OUT I/O 0x08 = PORTC (data 0x28)
	std	Y+0, r24	; SRAM 0x0118 = 0x02
	ldd	r26, Y+0	; r26 = SRAM[0x0118]
	ldi	r24, 0x00
	mov	r28, r24	; Y low = 0 : data 0x00..0x1F alias test
	ldd	r26, Y+0	; LDS 0x0000 -> r0
	rjmp .
