; jmp-landing.s — which word does a `jmp k` land on? (flaws F15)
;
; Reset is a `jmp` (the corpus reset word is 0C 94 <lo> <hi> = 0x940C, family
; { 0xfe0f, 0x940c, "jmp" } in src/cpu.c:230). The target is the SECOND word read as a
; WORD address; Binutils prints it as a byte address: `.word 0x940C / .word 0x0100`
; disassembles as `jmp 0x200` = word 0x100.
;
; From word 0x100 the program is 24 x `adiw r24, 1` then `rjmp .+0`, so a single clean
; pass runs 0x100..0x118 and the FIRST watched word that reports an entry names the
; landing. (`avr-as` emits the label-relative `rjmp loop` below as `00 c0` = `rjmp .+0`, so
; PC walks on into erased flash: our core reports `illegal opcode 0xffff at PC=0x0119`.)
; Registers are 0 at reset, so nothing here depends on any init code.
;
; Build:  avr-as -mmcu=atmega328p -o jmp-landing.o tools/enc/probes/jmp-landing.s
;         avr-objcopy -O ihex -j .text jmp-landing.o build/jprobe.hex
; Run:    tests/probe_restart build/jprobe.hex 2 --watchpc=0x100,0x101,...,0x118
;         node tests/golden/golden_trace.js build/jprobe.hex 30 42 2 0 2 100,101,...,118
; Measured 2026-11-30: ours 0x0100 (= Binutils' target), golden's own trace line
; `E JMP 013F @0000` — 63 words late; on the six corpus ROMs golden is +15 words late.
; The offset is not constant, so it is a decode bug in the k formula, not a
; word/byte convention slip. F15 has the corpus table.

	.org 0
	.word 0x940C
	.word 0x0100			; target = word 0x100 (Binutils prints 0x200 = byte address)
	.byte 0				; end the section so .org pads with 0x00 bytes, not 0xFF
	.org 512			; byte 512 = word 0x100

loop:
	adiw r24, 1
	adiw r24, 1
	adiw r24, 1
	adiw r24, 1
	adiw r24, 1
	adiw r24, 1
	adiw r24, 1
	adiw r24, 1
	adiw r24, 1
	adiw r24, 1
	adiw r24, 1
	adiw r24, 1
	adiw r24, 1
	adiw r24, 1
	adiw r24, 1
	adiw r24, 1
	adiw r24, 1
	adiw r24, 1
	adiw r24, 1
	adiw r24, 1
	adiw r24, 1
	adiw r24, 1
	adiw r24, 1
	adiw r24, 1
	rjmp loop
