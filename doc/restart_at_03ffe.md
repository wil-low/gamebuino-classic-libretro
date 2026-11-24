# Why a title "restarts at 0x3FFE" (measured 2026-11-25)

Read with `doc/simulation-flaws.md §F1` (erased-flash tail) and `§F7` (reset vectors). Probes print
**word** addresses (`PC=0x…(word)`, `PC=0x3FFE (word)` = byte `0x7FFC`); `avr-objdump` prints **byte**
addresses. Sources cited by file:line are quoted from the tree that is actually in the build
(`src/cpu.c`, `src/ctx.c`, `~/Arduino/Simbuino4Web-patched/Index_files/AtmelProcessor.js`).

## 1. The landing points a run ends at (blocks.hex, 120 frames, keys differ)

| run | final state (`tests/probe_restart`) |
|---|---|
| `30=256 42=0` (joypad UP + SELECT held) | `PC=0x0000(word) SP=0x0496 SREG=0x94 cycles=9183701 illegal=0 halted=0` |
| `10=0 20=0` (no keys) | `PC=0x0194(word) SP=0x08FF SREG=0x00 halted=0` |

* `PC=0x0000(word)` **is the reset vector**, and it is not a crash: `halted=0 illegal=0` — the machine
  runs normally, back at the start of flash. `SREG=0x94` = I+T+H (global interrupt enable, Timer0
  overflow flag, pending interrupt), `SP=0x0496` = deep in an ISR chain.
* The other run ends with `SP=0x08FF` = RAMEND and `SREG=0x00`: a **fresh reset** (reset sets SP last).
* `--watchpc=<words 0..63>`: `reset-area landings=0` for blocks/a2k/braverats/sndfx; `moumou.ino.hex`
  lands on `0x0005 (f1)`, `0x000A (f2)`, `0x000A (f54)` — a 2-cycle pass through the vector area.
  **With no keys, no corpus title takes a reset vector.**

## 2. Geometry: the top of every corpus image is erased flash

```
avr-objcopy -I ihex -O binary tests/games/blocks.hex /tmp/b.bin     # 32768 bytes = 16384 words
  last non-FF byte 0x7FAE = 9f 97 (wdr); words 0x3FD8..0x3FFF are ff ff  (80 bytes)
  word 0x0000 = c3 42 = jmp 0x2212  → byte 0x4424 (the app init: ldi r18,0x1D; ldi r19,0xF3;
                                       call 0x450c; movw r8,r18; …)
avr-objcopy -I ihex -O binary tests/games/moumou.ino.hex /tmp/m.bin  # 17960 bytes
  last non-FF byte 0x4627 = 00 00 (nop); the erased tail is words 0x2314..0x3FFF
```

Our core fills the unloaded part of flash with `0xFFFF` deliberately — `src/ctx.c:311-312`
(`for (i = words; i < GBUC_FLASH_WORDS; i++) ctx->flash[i] = 0xFFFFu;`), `GBUC_FLASH_WORDS = 16384u`
(`src/ctx.h:31`) = the ATmega328P's 32 KiB in words. So `PC=0x3FFE` is **erased flash**, not code.
`0x3FFE` for moumou's neighbour `0x3958` is the same class: inside *its* erased tail.

## 3. What each engine does at erased flash (both sides read from source)

| | erased word `0xFFFF` | past the last word |
|---|---|---|
| **our core** | value `0xFFFF` is in the non-decodable `.word` range `{0xfff8, 0xffff}` (`src/cpu.c:453`), and `gbuc_cpu_init()` maps a `.word` to `GBUC_OP_ILLEGAL` (`src/cpu.c:652-656`) → the illegal/halt path | `gbuc_fetch_word` is `ctx->flash[ctx->pc % GBUC_FLASH_WORDS]` (`src/ctx.h:429`) and every PC advance is `% GBUC_FLASH_WORDS` (`src/cpu.c:1009` step, `:1403/:1418` jmp/call, `:1432` ijmp, `:1448` Z) → **the PC wraps to word 0 = the reset vector**, i.e. the app's `jmp 0x2212` chain runs again = "the game restarts" |
| **golden** (`AtmelProcessor.js`) | `InitInstrTable()` gives every PC whose opcode has no `OpCodeAttribs` row the handler `Skip`, and `Skip: Clock++; PC++;` (`:85-101`) → an undecodable word is a **1-cycle NOP** | `FlashSize = 32*1024/2` (`:13`), `PC++` with **no wrap** (`:100`), dispatch `this.InstrTable[AtmelContext.PC]()` (`:191`) → at `PC == 16384` the table entry is `undefined` and the JS run dies there |
| **real hardware** | DS40011: `0xFFFF` is a **reserved opcode** (Reserved row: `EEDIV` → `BSTD`, `SBTC`, reserved, `LDS rd,0x1200`), not `SLEEP`; the PC is 16 bits and a fetch past the flash end returns `$FF`, wrapping to 0 | the wrap is what makes "run off the end" look like a restart |

So the *difference* at the tail is: NOP-and-crash (golden) vs ILLEGAL-and-halt plus PC-wrap (ours).
The `SLEEP` reading of `0xFFFF` comes from the opcode table in `Index_files/MCU.js:20` — and the
engine our harness loads is `AtmelProcessor.js` + `AtmelContext.js` (`doc/simulation-flaws.md §F8`,
re-dated 2026-11-24), whose table has no `0xFFFF` row (`grep -n "0xffff" AtmelProcessor.js` finds only
`& 0xffff` masks), so golden's behaviour at the tail is `Skip`, i.e. a NOP.

## 4. Today the tail is not reached (gate audit)

`tests/smoke <hex> <frames>` with no keys:

| title | frames | stalls | halts |
|---|---|---|---|
| blocks.hex | 600 / 1800 | 0 / 0 | 0 / 0 |
| a2k.hex | 600 / 1800 | 0 / 0 | 0 / 0 |
| moumou.ino.hex | 600 / 1800 / 4000 | 0 / 0 / 0 | 0 / 0 / 0 |
| braverats.ino.hex, sndfx.ino.hex | 600 | 0 | 0 |

`tests/golden/hashes.txt` asserts `halts=0` for all five, which is what `tests/run-tests.sh` compares
(`run-tests.sh:205-233`, the frame-hash stage), and the stage is green.

`AGENTS.md` ("the only expected failures are the three `PC=0x3FFE` halts") and
`doc/simulation-flaws.md §F1` (recorded 2026-11-19: blocks `0x3FFE`, a2k `0x3FFE`, moumou `0x3958`,
14 stall log lines, frame ~501/503) describe a state the current gate does not exercise: with today's
model the tail is not reached in 4000 frames. Changing what the gate accepts is the owner's call; this
file only records the measurement.

## 5. Not pinned

* **Why the held keys change the landing** (§1). What is measured is the fact (UP+SELECT held → ends
  at the reset vector; no keys → ends at word 0x0194 with a fresh-reset SP) and the existence of an
  input-sensitive chain in the image: at byte `0x346` `cpi r24,0x4B` ('K') → `brne → 0x35a`; at
  `0x34a` `cpi r24,0x1B` → `brne → 0x34e`; `0x34e: wdr`; `0x350: rjmp .+52 → 0x3a6`.
* **What word 0x0194 is.** Byte `0x328` is itself an `rcall`, so 0x0194 is not the return site of the
  preceding instruction; the only hard reading is "fresh reset" (`SP=0x08FF`, `SREG=0x00`).
* Earlier drafts of this note claimed a call chain `0x274 → 0x1122 → 0x17AC → 0x2236 → 0x442`. It is
  **void**: byte `0x274` is table/string material (`ori r29,0xC8 / rjmp .+460 / in r6,0x01 / adc
  r13,r27 / cbi 0x03,1 / rjmp .+3288 / …`), not code. The measured census imbalance in a 20-frame
  blocks run (`computed transfers: JMP=19035 CALL=48285 RET=0 RETI=0`) stands, its attribution does not.

## 6. Repro

```sh
./tests/probe_restart tests/games/blocks.hex 120 30=256 42=0    # PC=0x0000(word) SP=0x0496 SREG=0x94 halted=0
./tests/probe_restart tests/games/blocks.hex 120 10=0 20=0      # PC=0x0194(word) SP=0x08FF SREG=0x00 halted=0
for hex in blocks a2k moumou.ino braverats.ino sndfx.ino; do    # does any title take a reset vector?
  ./tests/probe_restart tests/games/$hex.hex 120 30=256 42=0 --watchpc=$(seq -s, 0 63) | grep reset-area
done                                                            # moumou 0x0005/0x000A/0x000A, rest 0
avr-objcopy -I ihex -O binary tests/games/blocks.hex /tmp/b.bin
avr-objdump -b binary -m avr5 -D --start-address=0x7FB0 --stop-address=0x8000 /tmp/b.bin  # 40 words ff ff
avr-objdump -b binary -m avr5 -D --start-address=0x0000 --stop-address=0x0010 /tmp/b.bin  # c3 42 = jmp 0x2212
avr-objdump -b binary -m avr5 -D --start-address=0x4424 --stop-address=0x4440 /tmp/b.bin  # the app init
avr-objdump -b binary -m avr5 -D --start-address=0x270  --stop-address=0x2b0 /tmp/b.bin   # NOT code
./tests/smoke tests/games/blocks.hex  1800 | tail -1            # halts=0 stalls=0
./tests/smoke tests/games/moumou.ino.hex 4000 | tail -1         # halts=0 stalls=0 (speed 363.8%)
```
