#!/usr/bin/env python3
"""Device-class census over the corpus .hex files (plan.md S4 corpus).

Why: 101STARS.HEX renders an empty screen. §F14 traced the chain to the Display
object's base register (0x01E4 here, 0x04E4 in Simbuino4Web golden). This census
answers the next question: is this ROM an ATmega328P program at all?

Facts used (ATmega328P):
  - flash 32768 bytes = 16384 words, so a call/jmp target word k <= 0x3FFF;
    the 2-word opcode words are 1001 0100 111s kkkk (s=0 jmp, s=1 call), and the
    next word holds k[15:4] => word1 > 0x3FF cannot be executed on a 328P.
  - 26 interrupt vectors = flash words 0x00..0x32. Non-empty entries past 0x32
    belong to a bigger vector table (ATmega1280/2560: 76 vectors, etc.).
  - SRAM 0x0100..0x08FF; SRAM-adjacent `lds/sts` addresses above 0x08FF are not
    RAM on a 328P.

Usage: tools/dev/hexdev.py [file.hex ...]   (default: tests/games/*.hex)
Output: one line per file, flushed immediately, plus a per-file elapsed time.
"""
import glob
import os
import sys
import time

VEC328_END = 0x32          # last 328P vector word
RAMEND328 = 0x08FF
FLASH_WORDS328 = 16384


def ihex_bytes(path):
    """Return {addr: byte} for an Intel HEX file (types 0/1/2/4/5 tolerated)."""
    d = {}
    base = 0
    with open(path, "r", errors="replace") as f:
        for ln, line in enumerate(f):
            line = line.strip()
            if not line.startswith(":"):
                continue
            if len(line) < 11:
                continue
            try:
                n = int(line[1:3], 16)
                off = int(line[3:7], 16)
                typ = int(line[7:9], 16)
                if len(line) < 9 + 2 * n:
                    continue
                data = [int(line[9 + 2 * i:11 + 2 * i], 16) for i in range(n)]
            except ValueError:
                continue
            if typ == 0:
                for i, b in enumerate(data):
                    d[base + off + i] = b
            elif typ == 2:
                base = (data[0] << 8 | data[1]) << 4
            elif typ == 4:
                base = (data[0] << 8 | data[1]) << 16
    return d


FLASH_CAP = 0x20000      # analyse at most 128 KB; .hex files with extended
#                        linear-address records (tests/games/overflash.hex) push the
#                        record base to >1 MB and the image array explodes.


def census(path):
    t0 = time.time()
    print(f"-- parsing {os.path.basename(path)}", flush=True)
    d = ihex_bytes(path)
    if not d:
        print(f"{os.path.basename(path):22} EMPTY/UNPARSED", flush=True)
        return
    hi_raw = max(d)
    hi = min(hi_raw, FLASH_CAP - 1)
    capped = " (CAPPED at 0x%X: record base 0x%X)" % (FLASH_CAP, hi_raw) if hi_raw > FLASH_CAP - 1 else ""
    print(f"   records={len(d)} hiaddr=0x{hi_raw:X}{capped}", flush=True)
    words = [d.get(2 * i, 0) | d.get(2 * i + 1, 0) << 8 for i in range((hi + 2) // 2)]
    n = len(words)
    print(f"   words={n}, scanning", flush=True)
    illegal = []
    for i in range(n - 1):
        w0 = words[i]
        # Legal ATmega328P 2-word jump group: bits 15..4 = 1001 0100 111s
        #   0x94E0..0x94EF = call, 0x94F0..0x94FF = jmp; low nibble = k[3:0],
        #   next word = k[15:4]; the datasheet target word = k + 1.
        grp = w0 & 0xFFF0
        if grp == 0x94E0 or grp == 0x94F0:
            w1 = words[i + 1]
            if w1 > 0x3FF:
                illegal.append((i, w0, w1))
    vec_extra = sum(1 for i in range(VEC328_END + 1, 0x61)
                    if i < n and words[i] not in (0, 0xC309))
    mx = 0
    for i in range(n - 1):
        op = words[i]
        if (op & 0xFE00) in (0x9000, 0x9200):      # lds / sts, 16-bit addr follows
            a = words[i + 1]
            if a > mx:
                mx = a
    cls = "328P-legal" if (not illegal and vec_extra == 0) else "NOT 328P-shaped"
    print(f"{os.path.basename(path):22} words={n:6} hiaddr=0x{hi_raw:05X} "
          f"illegal-k_calljmp={len(illegal):5}  vectors_past_0x32={vec_extra:3}  "
          f"max_lds_sts_addr=0x{mx:04X}  -> {cls}  [{time.time()-t0:.2f}s]", flush=True)
    for i, w0, w1 in illegal[:5]:
        if (w0 & 0xFFF0) == 0x94E0:
            kind = 'call'
        elif (w0 & 0xFFF0) == 0x94F0:
            kind = 'jmp '
        else:
            continue
        k = (w1 << 4) | ((w0 >> 4) & 0xF)
        print(f"    word 0x{i:04X} (byte 0x{2*i:04X}) {kind}: word1=0x{w1:04X} "
              f"k=0x{k:X} -> target word k+1=0x{k+1:X} (byte 0x{2*k+2:04X})", flush=True)


def main():
    args = sys.argv[1:]
    files = args if args else sorted(glob.glob("tests/games/*.hex"))
    print(f"hexdev census on {len(files)} file(s), cwd={os.getcwd()}", flush=True)
    for p in files:
        census(p)
    print("done", flush=True)


if __name__ == "__main__":
    main()
