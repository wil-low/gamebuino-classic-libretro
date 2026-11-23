; GBUC plan2-port §4 P1 — the USART0/Serial unit program (tests/board_test stage 13).
;
; Assembled by binutils, the encoding ground truth (tools/enc/README.md):
;   python3 tools/enc/asmwords.py tools/enc/probes/usart-p1.s --list
; The words are embedded in tests/board_test.c with this file cited.
;
; What it drives:
;   - the reset vector: rjmp to main (word 0);
;   - word 0x26 = __vector_18 = USART_DATA_EMPTY (avr-libc iom328p.h), the UDRE
;     vector src/cpu.c's table row GBUC_IRQ_STCU points at (flag UCSR0A.UDRE0,
;     enable UCSR0B.UDRIE0, vector word 0x26, priority 19);
;   - word 0x28 = __vector_20 = USART_TX_COMPLETE, row GBUC_IRQ_TXC
;     (flag UCSR0A.TXC0, enable UCSR0B.TXCIE0, vector word 0x28, priority 20);
;   - main: cli (interrupts off while the setup runs), UCSR0B = UDRIE0|TXCIE0,
;     one character to UDR0, then sei.
;   - the two handlers count themselves in SRAM (0x0100 = UDRE vectors,
;     0x0101 = TXC vectors) and the UDRE handler disables both vectors before
;     reti, so the machine shows the CADENCE (one vector per transmitted
;     character) instead of the storm the datasheet §19.6.3 describes for a
;     handler that neither writes UDRn nor clears UDRIE.
;
; rjmp, not jmp: each ATmega328P vector slot is 4 bytes = 2 words, so a 3-word
; JMP at word 0x26 would overwrite the entry at 0x28 (the ground truth the cpu.c
; table comment derives from the corpus games' 4-byte vector entries).
;
; .org is BYTE-addressed in avr-as (verified: `.org 0x40` lands the label at
; objdump byte 0x40 = word 0x20), so every .org below is twice the word address
; the comment names. asmwords.py divides the objdump byte address by 2, which is
; why its word column matches ctx->pc.
	rjmp	main
	.org	0x4C		; word 0x26 = __vector_18
	rjmp	udre_h
	.org	0x50		; word 0x28 = __vector_20
	rjmp	txc_h
	.org	0x80		; word 0x40
main:	cli
	ldi	r24, 0x60		; UCSR0B: UDRIE0 (bit 5) | TXCIE0 (bit 6)
	sts	0x00C1, r24		; UCSR0B (data 0xC1, I/O 0x61)
	ldi	r24, 0x47		; 'G'
	sts	0x00C6, r24		; UDR0 (data 0xC6, I/O 0x66): transmit one character
	sei
loop:	rjmp	loop
	.org	0xC0		; word 0x60
udre_h:
	lds	r24, 0x0100
	inc	r24
	sts	0x0100, r24
	ldi	r24, 0x40		; TXCIE0 only: UDRIE0 is cleared, so the datasheet's
	sts	0x00C1, r24		; "a new interrupt will occur once the routine
					; terminates" (§19.6.3) cannot happen here, and the
					; TXC vector stays armed.
	reti
	.org	0xE0		; word 0x70
txc_h:
	lds	r24, 0x0101
	inc	r24
	sts	0x0101, r24
	reti
