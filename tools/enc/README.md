# tools/enc — ATmega328P encoding ground truth (plan.md §6.2, M1-a discipline)

Binutils (`avr-as`/`avr-objdump`, `-mmcu=atmega328p`) is the encoding oracle for the
CPU port. Nothing here is built, shipped, linked into `gbuc_libretro.so`, or packed
into `nextui.gbuc.tg5040.pakz` — it is host-side verification tooling only, and it is
not a licence exception: no binutils code is copied into `src/`.

| File | What it is |
|---|---|
| `map-scan.py` | Assembles every word `0x0000..0xFFFF` as `.word`, disassembles, groups by mnemonic, prints `count/mask/pattern` most-specific-first = the decode priority order plan.md §6.2 asks for. |
| `families.txt` | Snapshot of `map-scan.py` output: 107 families, 65 408 decoded words, Binutils 2.45.50.20251209. Regenerate with `python3 tools/enc/map-scan.py > tools/enc/families.txt` (a snapshot change is a reviewed gate change — say so in the commit message). |
| `harness.py` | Encode/decode harness scaffold: assembles a probe source, disassembles it, prints one line per instruction word. Its M1-b job is to add the engine's own field formulas and diff them against objdump's text (plan.md §9 M1). Currently prints, does not compare. |
| `probes/*.s` | The targeted probes behind every field formula in `doc/HANDOFF-M1b.md` §3: pointer LD/ST nibbles, LDD/STD q bits (Y and Z, q 0..63), LDS/STS 16-bit, ADIW/SBIW K6 + pair, MOVW pairs, MUL/MULS/MULSU, IN/OUT A field, the 0x8200 ST-family raw words (`st-family-words.s`), the ALU/bit-op family, the immediate families, and the SP register data addresses (`sp-regs.s`, raw `lds/sts` 0x5C..0x5F — the *address* authority is the datasheet §6.5.1 rows SPL 0x5D / SPH 0x5E, not a mnemonic; objdump only shows the address). Run one with `avr-as -mmcu=atmega328p -o p.o probes/x.s && avr-objdump -d p.o`. |

`doc/HANDOFF-M1b.md` §3 is the fitted formula table; §4 lists the families binutils
decodes that a real ATmega328P does not implement (those go down the illegal-opcode
path in `src/cpu.c`).
