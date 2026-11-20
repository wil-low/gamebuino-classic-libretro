; T11 handler-probe program: group 2 (branches, calls/returns, LPM, SPM,
; SLEEP/WDR, RJMP). Word 0x0011/0x0012 hold LPM data bytes. Termination: the
; last real instruction is a forward RJMP into a HALT region we never reach -
; the probe stops when PC passes the program (both sides agree).
	ldi  r30, 0x11
	ldi  r31, 0x00
	ldi  r20, 0xAA
	ldi  r21, 0x55
	lpm
	lpm  r22, Z
	lpm  r23, Z+
	lpm  r24, Z
	spm
	sleep
	wdr
	ldi  r26, 0x03
loop1:
	subi r26, 0x01
	brne loop1
	breq loop1
	brcs loop1
	brcc loop1
	brbs 6, loop1
	brbc 6, loop1
	brlt loop1
	brge loop1
	rjmp fwd1
	nop
fwd1:
	rcall sub1
	ldi  r30, 0x14
	ldi  r31, 0x00
	icall
	nop
	rjmp done
sub1:
	ret
done:
	ldi  r30, 0x03
	ldi  r31, 0x00
	ijmp
	nop
	.word 0x940c
	.word 0x0016
	nop
