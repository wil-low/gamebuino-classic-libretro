; GBUC plan2-port §4 P2 — the EEPROM unit program (tests/board_test stage 14 part B).
;
; Assembled by binutils, the encoding ground truth (tools/enc/README.md):
;   python3 tools/enc/asmwords.py tools/enc/probes/eeprom-p2.s --list
; The words are embedded in tests/board_test.c with this file cited.
;
; The write sequence is copied from the corpus, not invented: tests/games/
; moumou.ino.hex words 0x222E-0x2243 (avr-objdump), which is avr-libc's
; eeprom_write_byte for the ATmega328P - `sbic EECR,EEPE` poll, `out EECR,r1`,
; EEARH/EEARL/EEDR, `in r0,SREG`, `cli`, `sbi EECR,EEMPE`, `sbi EECR,EEPE`,
; `out SREG,r0`. The read sequence is the same file's words 0x222E.. (EEARH,
; EEARL, `sbi EECR,EERE`, `in r24,EEDR`, ret) with no poll at all, which is why
; src/eeprom.c loads eeprom[EEAR] INTO the EEDR register byte at the strobe.
;
; What it drives, and what stage 14 asserts in SRAM:
;   0x0100 = the byte read from an erased EEPROM slot (0xFF with the shipped
;            GBUC_EE_RESET_ZERO = 0 fill, 0x00 with the knob at 1),
;   0x0101 = the read-BACK of the byte the write sequence stored (the proof the
;            EEMPE/EEPE handshake landed on the array),
;   0x0102 = how many times the EEPROM Ready handler ran (word 0x2C =
;            __vector_22, src/cpu.c's GBUC_IRQ_EEREADY row): the measurement of
;            the two pairings behind GBUC_EE_EERIE.
;
; word 0x2C is the vector src/cpu.c's table gives this source (datasheet Table
; 12-1 #23 "EE READY", vector 0x002C, enable EERIE = EECR bit 3, no flag bit).
;
; rjmp, not jmp: each ATmega328P vector slot is 4 bytes = 2 words (the cpu.c
; table comment's corpus ground truth), so a 3-word JMP at word 0x2C would
; overwrite the neighbouring entry.
;
; .org is BYTE-addressed in avr-as (verified: `.org 0x40` lands the label at
; objdump byte 0x40 = word 0x20), so every .org below is twice the word address
; the comment names.
	rjmp	main
	.org	0x58		; word 0x2C = __vector_22 = EEPROM READY
	rjmp	ee_h
	.org	0x80		; word 0x40
main:	cli
	ldi	r25, 0x00		; EEARH
	ldi	r24, 9			; EEARL: slot 9
	out	0x22, r25		; EEARH (I/O 0x22, data 0x42)
	out	0x21, r24		; EEARL (I/O 0x21, data 0x41)
	sbi	0x1f, 0			; EERE: the read strobe, no poll after it
	in	r24, 0x20		; EEDR (I/O 0x20, data 0x40)
	sts	0x0100, r24		; what an erased slot reads as
	ldi	r18, 0x5A		; the data to write
	ldi	r24, 9
	ldi	r25, 0
wloop:	sbic	0x1f, 1		; EEPE: the busy bit the guest polls
	rjmp	wloop
	out	0x1f, r1		; avr-libc's "one": EERE set, EEPE/EEMPE clear
	out	0x22, r25
	out	0x21, r24
	out	0x20, r18		; EEDR = 0x5A
	in	r0, 0x3f		; SREG
	cli				; the datasheet's Caution: an interrupt between
					; EEMPE and EEPE makes the write cycle fail
	sbi	0x1f, 2		; EEMPE
	sbi	0x1f, 1		; EEPE, within the four-cycle window
	out	0x3f, r0		; SREG back
	ldi	r24, 9
	ldi	r25, 0
	out	0x22, r25
	out	0x21, r24
	sbi	0x1f, 0		; read it back
	in	r24, 0x20
	sts	0x0101, r24
	in	r24, 0x1f		; arm the EEPROM Ready vector: EERIE (bit 3)
	ori	r24, 0x08
	out	0x1f, r24
	sei
loop:	rjmp	loop
	.org	0x110		; word 0x88
ee_h:
	lds	r24, 0x0102
	inc	r24
	sts	0x0102, r24
	ldi	r24, 0x00		; EERIE off: the datasheet's EERIE row says this
	out	0x1f, r24		; interrupt "generates a constant interrupt when
					; EEPE is cleared", so a handler that does not
					; disable it is a storm by design
	reti
