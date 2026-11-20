.global v
v:
	movw	r24, r22
	push	r20
	pop	r20
	in	r20, 0x3d
	out	0x3d, r20
	jmp	1000
	call	1000
	jmp	5000
	call	5000
	rcall	+10
	rjmp	-10
	lds	r20, 0x600
	lds	r20, 0x8ff
	sts	0x600, r20
	sts	0x8ff, r20
	lpm
	lpm	r20, z
	lpm	r20, z+
	icall
	ijmp
	ret
	reti
	wdr
	sleep
	break
	nop
	adiw	r24, 1
	sbiw	r24, 1
	subi	r20, 1
	cpi	r20, 1
	andi	r20, 1
	ori	r20, 1
	sbci	r20, 1
	breq	+2
	brbs	2, +2
	brbc	2, +2
	bst	r20, 2
	bld	r20, 2
	sec
	sei
	bset	2
	bclr	2
	sbi	0x15, 2
	cbi	0x15, 2
	sbic	0x15, 2
	sbis	0x15, 2
	sbrc	r20, 2
	sbrs	r20, 2
	cpse	r20, r10
	mov	r20, r10
	add	r20, r10
	adc	r20, r10
	sub	r20, r10
	sbc	r20, r10
	cp	r20, r10
	cpc	r20, r10
	and	r20, r10
	or	r20, r10
	eor	r20, r10
	ld	r20, x
	ld	r20, x+
	ld	r20, -x
	ld	r20, y
	ld	r20, y+
	ld	r20, -y
	ld	r20, z
	ld	r20, z+
	ld	r20, -z
	std	y+7, r20
	std	y+63, r20
	ldd	r20, y+7
	ldd	r20, y+63
	std	z+31, r20
	ldd	r20, z+31
	ldi	r20, 0x5a
	neg	r20
	com	r20
	mul	r20, r10
	muls	r20, r17
	mulsu	r20, r17
	fmul	r16, r17
	fmuls	r16, r17
	asr	r20
	lsr	r20
	ror	r20
	rol	r20
	inc	r20
	dec	r20
	neg	r20
