; GBUC — our own boot-section flash write routine (plan.md §12 OD-26; doc/simulation-flaws.md §F20).
;
; SPDX-License-Identifier: MIT
;
; WHY THIS FILE EXISTS. A Gamebuino application reaches the flash self-programming routine through the
; erased jump slot at flash word 0x3FFD (byte 0x7FFA — Gamebuino.h:34 is
; `#define write_flash_page (*((void(*)(const char*,unsigned char*))(0x7ffa/2)))`). On a core that ships
; no bootloader (plan.md §12 OD-11) that slot is erased: COMMUNIT calls it from `loadSong(0)` to put a
; downloaded song into flash and the machine dies on the erased cell (§F20). The owner's ruling of
; 2026-12-05 — "full path", and no bootloader image is distributed or read — is that GBUC provides the
; routine itself: src/cpu.c models the SPM operations the data sheet defines, this file is the code those
; operations serve, and src/board.c installs it into ERASED flash words at load time.
;
; WHAT WAS MEASURED, NOT COPIED. The entry contract and the operation sequence were read out of the
; corpus bootloader with avr-objdump (read-only reference, plan.md §4; plan.md §8's host disassembly
; rule — no byte of it is reproduced here, and nothing in this build reads a .hex boot image):
;   entry slot word 0x3FFD; r25:r24 = destination BYTE address; r23:r22 = the SRAM buffer (128 bytes =
;   64 words, DS40011 Table 7-1); `sbic EECR,EEPE` first (DS40011 §7.6.5: no SPM while an EEPROM write
;   is in progress); erase (SPMCSR = SPMEN|PGERS); poll `in / sbrc r0,0 / rjmp` — the loop is "while the
;   busy bit is SET"; 64 loads (SPMCSR = SPMEN, data in the pair R1:R0, `eor r1,r1` inside the loop to
;   keep __zero_reg__ zero); commit (SPMCSR = SPMEN|PGMEN) **with Z reloaded from the destination**, so
;   the commit targets the page the caller asked for and not the page the load loop walked into; a final
;   conditional write (SPMCSR = SPMEN|CT with RAMPZ = 1) of the lock byte; `ret`.
; Two bugs of our own were measured away against that shape, both recorded in tests/spm_test.c:
;   - the poll with `sbrs` is inverted (loop-while-clear): the machine parks at the poll, csr = 0x42 with
;     the busy bit already low, panel frozen while the sound ISR keeps running;
;   - committing without reloading Z writes the NEXT page: COMMUNIT's 0x7380 page stayed erased and the
;     page above it took the bytes.
;
; WHAT WE ADD, NAMED. `cli` on entry with SREG saved on the stack and restored on exit. Measured
; 2026-12-05 without it: COMMUNIT enters here, the erase commits, the --stream=3,6 log shows
; "E VT 0016 @3E85" — a Timer1 vector is taken inside the sequence, the ISR's RETI does not come back to
; the routine, and the page is left erased with SPMCSR armed. plan.md §12 OD-11's "keep the sound ISR
; live" argument is about the ISR *budget*; it is not a reason to let a vector cut through a page write.
; The reference's own protection is the caller's `cli()`; ours is in the routine, so an application that
; forgets it is safe here.

   .equ SPMCSR, 0x37        ; I/O 0x37 (data 0x57), src/ctx.h GBUC_IO_SPMCSR
   .equ RAMPZ,  0x33        ; I/O 0x33 (data 0x53), the program-memory address high byte
   .equ SREG,   0x5F        ; data address; IN/OUT uses I/O 0x3F
   .equ EECR,   0x1F        ; I/O 0x1F (data 0x3F): EEPE is bit 1
   .equ SELFPRGEN, 0x01     ; the operation enable; hardware clears it when the operation completes
   .equ PGERS,     0x02     ; erase enable
   .equ PGMEN,     0x04     ; write (program) enable
   .equ CT,        0x10     ; conditional write: the fuse and lock bytes

   .text
   .global gbuc_wfp

; void gbuc_wfp(uint16_t page_byte_addr /* r25:r24 */, uint16_t sram_buffer /* r23:r22 */)
gbuc_wfp:
   in   r0, 0x3F            ; SREG (I/O 0x3F)
   .word 0x920F             ; PUSH r0 — hand-encoded, two words, because the assembler may not be trusted
   .word 0x0000             ;        with them: binutils 2.45.50 emits `push r0` as the single word 0x920F
                            ;        (the AVRdx short form). On avr5 PUSH/POP are two words, and a missing
                            ;        address word makes the next instruction disappear: measured 2026-12-05
                            ;        with the short form installed, the body began B60F 920F 94F8 and the
                            ;        engine read PUSH's address word as a cli, so the routine ran with
                            ;        interrupts off and never returned the caller's state. `bst`/`bld` are
                            ;        emitted the same way in this binutils, so they are out too.
   cli                      ; see the "WHAT WE ADD" note above

   out  RAMPZ, r1           ; RAMPZ = 0: the ATmega328P's 32 KB flash needs no address bit above 16

gbuc_wfp_ee_wait:
   sbic EECR, 1             ; EECR.EEPE: DS40011 §7.6.5 forbids SPM while an EEPROM write runs
   rjmp gbuc_wfp_ee_wait

   ldi  r18, SELFPRGEN | PGERS
   movw r30, r24            ; Z = the destination byte address: SPM takes its address in Z
   out  SPMCSR, r18         ; arms the 4-cycle self-timeout (src/ctx.c gbuc_io_write)
   spm                      ; erase the page containing Z: 4.6 ms of CPU standby (src/cpu.c)
gbuc_wfp_erase_poll:
   in   r0, SPMCSR
   sbrc r0, 0               ; skip the branch when the busy bit is CLEAR
   rjmp gbuc_wfp_erase_poll

   movw r26, r22            ; X = the SRAM source (LD uses Y, SPM uses Z, so the pair splits: X for the
   movw r18, r22            ; buffer, Z for the destination — X keeps r23:r22 intact for the loop bound)
   subi r18, 0x80           ; the loop stops when X has advanced 128 bytes past its start
   sbci r19, 0xFF
   movw r30, r24            ; Z = destination again: the page-buffer index runs from the page start
   ldi  r22, SELFPRGEN      ; SPMEN alone = "load page data"
gbuc_wfp_load:
   ld   r20, X+
   ld   r21, X+
   movw r0, r20             ; the page-buffer word is the register pair R1:R0
   out  SPMCSR, r22         ; re-armed for every word: the self-timeout is per operation
   spm
   eor  r1, r1              ; __zero_reg__ = 0 — the avr-libc invariant the load above dirties
   adiw r30, 2
   cp   r26, r18
   cpc  r27, r19
   brne gbuc_wfp_load

   ldi  r18, SELFPRGEN | PGMEN
   movw r30, r24            ; Z = destination: the COMMIT targets the caller's page, not the one the
                            ; load loop walked into (measured: the first draft committed to the page above)
   out  SPMCSR, r18
   spm                      ; commit the page buffer: flash[] becomes writable state here
gbuc_wfp_write_poll:
   in   r0, SPMCSR
   sbrc r0, 0
   rjmp gbuc_wfp_write_poll

   ; The conditional lock-byte write, as the reference ends (src/cpu.c records it). r25:r24 is dead by
   ; now — its last use was the movw that loaded Z — so its constants go in r24. Using r23 for them was
   ; measured 2026-12-05 and clobbered the buffer's high byte: the loads then read SRAM 0x0200 instead of
   ; 0x0300 and the caller's page took the canary bytes.
   ldi  r24, 1
   out  RAMPZ, r24          ; RAMPZ = 1 selects the lock byte (DS40011 §7.6.4)
   ldi  r24, SELFPRGEN | CT
   out  SPMCSR, r24
   spm
   ldi  r24, 0
   out  RAMPZ, r24          ; and the address high byte goes back to 0 for the caller

   .word 0x900F             ; POP r0 — hand-encoded, same reason as the PUSH above
   .word 0x0000
   out  0x3F, r0            ; SREG restored: the caller's I bit, and its other bits, exactly as they were
   ret
