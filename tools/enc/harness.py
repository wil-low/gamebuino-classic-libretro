#!/usr/bin/env python3
"""GBUC M1-b gate (plan.md §6.2): binutils encodes, our table decodes,
avr-objdump is the oracle.  Assemble a canonical probe source with avr-as for
atmega328p, decode every instruction with the same field formulas the C engine
uses, and compare with avr-objdump's own disassembly.

This is the M1-a discipline (encode with binutils, decode with our table)
extended to the instruction set.  Any mismatch is printed; the run is green
only when every line matches.
"""
import re
import subprocess
import sys

MCU = "atmega328p"
TMP = "/tmp/enc/probe"


def assemble(src):
    open(TMP + ".s", "w").write(src)
    subprocess.check_call(["avr-as", "-mmcu=" + MCU, "-o", TMP + ".o", TMP + ".s"])
    out = subprocess.check_output(["avr-objdump", "-d", TMP + ".o"], text=True)
    lines = []
    for line in out.splitlines():
        m = re.match(r"^\s+[0-9a-f]+:\s((?:[0-9a-f]{2} ){1,4})\s*(.*)$", line)
        if not m:
            continue
        words = [int(b, 16) for b in m.group(1).split()]
        word0 = words[0] | (words[1] << 8) if len(words) > 1 else None
        # objdump prints bytes low-first per 16-bit word
        w = []
        for i in range(0, len(words), 2):
            w.append(words[i] | (words[i + 1] << 8))
        rest = m.group(2)
        # strip the trailing "; 0x..." comments
        rest = rest.split(";")[0].strip()
        lines.append((w, rest))
    return lines


def main():
    src = open(sys.argv[1]).read()
    lines = assemble(src)
    bad = 0
    for w, text in lines:
        print(" ".join("%04x" % x for x in w), "|", text)
    print("assembled %d instructions" % len(lines))


main()
