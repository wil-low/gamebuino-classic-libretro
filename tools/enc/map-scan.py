#!/usr/bin/env python3
"""GBUC M1-b ground-truth scan (plan.md §6.2 / §9 M1, M1-a discipline).

Binutils is the encoding oracle for the ATmega328P.  This tool feeds every
16-bit word 0x0000..0xFFFF to avr-as (as .word data), disassembles the result
with avr-objdump, groups the decoded words by mnemonic, and reports for each
family:

  count  how many words binutils decoded as this mnemonic
  mask   bits that are identical across every word of the family
  pattern the value those fixed bits carry
  samples up to 4 example words with objdump's own text

The families are printed most-specific first (largest mask popcount), which is
exactly the order the C decode table must test them in (src/cpu.c, plan §6.2:
"priority-ordered bit-pattern table").  Snapshot lives in tools/enc/families.txt.

Usage: tools/enc/map-scan.py > tools/enc/families.txt
"""
import re
import subprocess
import sys
import tempfile
import os

MCU = "atmega328p"


def run_scan():
    tmp = tempfile.mkdtemp(prefix="gbuc-scan")
    src = os.path.join(tmp, "all.s")
    obj = os.path.join(tmp, "all.o")
    with open(src, "w") as f:
        f.write(".text\n")
        for w in range(0x10000):
            f.write(".word 0x%04x\n" % w)
    subprocess.check_call(["avr-as", "-mmcu=" + MCU, "-o", obj, src])
    out = subprocess.check_output(["avr-objdump", "-d", obj], text=True)
    words = []
    for line in out.splitlines():
        m = re.match(r"^\s+[0-9a-f]+:\s((?:[0-9a-f]{2} ){1,4})\s*(.*)$", line)
        if not m:
            continue
        raw = [int(b, 16) for b in m.group(1).split()]
        w = []
        for i in range(0, len(raw), 2):
            w.append(raw[i] | (raw[i + 1] << 8))
        text = m.group(2).split(";")[0].strip()
        words.append((w, text))
    return words


def main():
    words = run_scan()
    fams = {}
    for w, text in words:
        mn = text.split()[0] if text.split() else ".word"
        fams.setdefault(mn, []).append((w, text))

    ver = subprocess.check_output(["avr-objdump", "--version"], text=True).splitlines()[0]
    print("# GBUC ATmega328P opcode ground truth (plan.md §6.2)")
    print("# oracle: %s" % ver)
    print("# method: .word 0x0000..0xFFFF -> avr-as -mmcu=%s -> avr-objdump -d" % MCU)
    print("# families ordered by fixed-bit count (decode priority order)")
    print("# count mask  pattern  samples")
    print()
    rows = []
    for mn, items in fams.items():
        fixed = items[0][0][0]
        differ = 0
        for w, _ in items:
            differ |= fixed ^ w[0]
        mask = (~differ) & 0xFFFF
        pattern = fixed & mask
        rows.append((bin(mask).count("1"), mn, len(items), mask, pattern, items))
    rows.sort(key=lambda r: (-r[0], r[1]))
    for _, mn, count, mask, pattern, items in rows:
        samples = " | ".join("%04x %s" % (w[0], t) for w, t in items[:4])
        print("%-8s count=%-5d mask=%04x pattern=%04x  %s" %
              (mn, count, mask, pattern, samples))
    print()
    print("families: %d" % len(rows))
    print("decoded words: %d" % len(words))


main()
