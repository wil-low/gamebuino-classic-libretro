; T10 handler-probe program: group 1 (data / ALU / flags / bit-I-O / LDS-STS /
; stack / plain + q + post-inc Y,Z pointer LD-ST). Canonical avr-as forms only
; (Rd >= 16 for the pointer and stack nibbles, handoff §8.3).
;
; Assembled with avr-as -mmcu=atmega328p; tools/enc/asmwords.py extracts the
; words and the binutils label text. tools/enc/engine_probe.c runs the words
; through the real engine, tools/enc/model.py runs them through an independent
; model of the datasheet semantics, and diff compares the two traces.
	mul  r20, r21
	muls r20, r21
	mulsu r20, r21
	ldi  r24, 0x00
	ldi  r25, 0x80
	ldi  r26, 0x01
	ldi  r27, 0x80
	ldi  r28, 0x00
	ldi  r29, 0x81
	ldi  r30, 0x10
	ldi  r31, 0x00
	ldi  r20, 0x00
	ldi  r21, 0x0F
	ldi  r22, 0x7F
	ldi  r23, 0x80
	clc
	nop
	sec
	clz
	sei
	nop
	clc
	sec
	adc  r20, r21
	adc  r23, r23
	add  r20, r22
	add  r24, r20
	sub  r20, r21
	sbc  r23, r20
	cp   r20, r21
	cpc  r23, r23
	cpi  r22, 0x7F
	cpi  r22, 0x80
	subi r24, 0x01
	sbci r25, 0x00
	and  r20, r21
	andi r20, 0x0F
	or   r20, r22
	ori  r20, 0x30
	eor  r20, r20
	tst  r23
	tst  r22
	clr  r22
	com  r20
	neg  r20
	neg  r23
	inc  r22
	dec  r22
	inc  r23
	asr  r23
	asr  r20
	lsr  r20
	ror  r20
	ror  r23
	swap r20
	lsr  r20
	adiw r24, 0x01
	adiw r24, 0x1F
	adiw r26, 0x01
	sbiw r24, 0x20
	sbiw r26, 0x01
	bst  r20, 3
	bld  r20, 3
	bset 0x6
	bset 0x7
	bclr 0x6
	mov  r21, r20
	movw r28, r20
	movw r24, r26
	mul  r20, r21
	muls r22, r23
	mulsu r22, r23
	sbi  0x0B, 3
	cbi  0x0B, 1
	in   r24, 0x24
	out  0x24, r20
	in   r24, 0x3D
	in   r24, 0x3F
	out  0x3D, r21
	lds  r24, 0x0100
	sts  0x0100, r20
	lds  r24, 0x005D
	push r20
	push r21
	pop  r26
	pop  r27
	ld   r20, Y
	ldd  r21, Y+3
	std  Y+4, r21
	ld   r20, Z
	std  Z+2, r22
	ld   r24, Y+
	ldd  r25, Y+1
	st   Y+, r20
	st   Z, r21
	ldd  r26, Y+32
	std  Y+33, r26
	cpse r20, r21
	cpse r20, r20
	sbrc r20, 0
	sbrs r20, 7
	sbic 0x0B, 3
	sbis 0x0B, 3
	nop
