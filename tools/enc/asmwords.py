#!/usr/bin/env python3
"""Assemble a probe source with binutils and emit the flash words + labels.

  python3 tools/enc/asmwords.py <file.s> > words.txt   (one hex word per line)
  python3 tools/enc/asmwords.py <file.s> --list        (address, word, objdump text)

The label column is the binutils oracle text; the engine/model compare against
it. binutils is the encoding ground truth (tools/enc/README.md).
"""
import os
import re
import subprocess
import sys

CU = "atmega328p"


def assemble(src):
    d = "/tmp/t10"
    os.makedirs(d, exist_ok=True)
    stem = src[:-2] if src.endswith(".s") else src
    out = "/tmp/t10/%s.o" % os.path.basename(stem)
    subprocess.run(["avr-as", "-mmcu=" + CU, src, "-o", out], check=True)
    return out


def main():
    src = sys.argv[1]
    obj = assemble(src)
    text = subprocess.run(["avr-objdump", "-D", obj], capture_output=True,
                          text=True, check=True).stdout
    rows = []
    for line in text.splitlines():
        m = re.match(r"\s*([0-9a-f]+):\t([0-9a-f]{2}) ([0-9a-f]{2})\s+(.*)", line)
        if not m:
            continue
        w = int(m.group(3) + m.group(2), 16)
        rows.append((int(m.group(1), 16) // 2, w, m.group(4).strip()))
    if "--list" in sys.argv:
        for addr, w, t in rows:
            print("%04X %04X  %s" % (addr, w, t))
    else:
        for addr, w, t in rows:
            print("%04X" % w)


if __name__ == "__main__":
    main()
