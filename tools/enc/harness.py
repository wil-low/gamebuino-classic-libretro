#!/usr/bin/env python3
"""GBUC M1-b gate (plan.md §6.2, handoff §9): binutils encodes, OUR ENGINE
decodes, avr-objdump is the oracle.

Assemble a probe source with avr-as -mmcu=atmega328p, then decode every
instruction through the C engine's own decode table via tools/enc/
decode_probe.c (compiled on demand, gitignored) - zero formula drift, the
harness does not re-implement any field formula. The engine's id/mnemonic is
compared against avr-objdump's disassembly text, per instruction, mnemonic by
mnemonic, with the known context-sensitive aliases resolved both ways:

  binutils label    engine row               (same instruction)
  tst               and (Rd,Rd)              datasheet §29.1.1
  clr               eor (Rd,Rd)              datasheet §29.1.1
  brXX / breq ...   brbs/brbc                the families map them together
  spm Z+            (illegal on the 328P)    plan.md §4, engine row spm_z
  elpm / break / fmul* / xch / las / lac / lat / des / eicall / eijmp
                    (illegal)                handoff §4 legality list
  .word             any ILLEGAL-row word     binutils' own non-decode

Any other mismatch is printed; the run is green only when every line matches.

  python3 tools/enc/harness.py tools/enc/probes/core.s   one probe
  python3 tools/enc/harness.py --full                   every probe file
"""
import glob
import os
import re
import subprocess
import sys

MCU = "atmega328p"
HERE = os.path.dirname(os.path.abspath(__file__))
TMP = "/tmp/enc/probe"
DECODE_PROBE = os.path.join(HERE, "decode_probe")
ENGINE_OBJS = [os.path.join(HERE, "..", "..", "build", "obj", n)
               for n in ("cpu.o", "ctx.o", "bus.o", "timer.o", "log.o")]

# Canonical label classes: both sides (binutils label and engine row name)
# are normalised through CANON before comparing, so the context-sensitive
# aliases and the family/variant row names cannot produce label noise.
BRANCH = ("brcc brcs breq brne brge brlt brhc brhs brid brie brlt brmi brpl "
          "brtc brts brvc brvs brsh brlo brbs brbc").split()
ILLEGAL_ROWS = ("break des fmul fmuls fmulsu xch las lac lat eicall eijmp "
                "elpm elpmz elpm0 spm_z word3 word8 wordB word94 word94b").split()
CANON = {b: "br" for b in BRANCH}
for n in ILLEGAL_ROWS:
    CANON[n] = "ILLEGAL"
for n in ("ld ldd ldz ldzb ldzx ldy ldyb ldyx ldx ldxp ldxm ldx2 ldyb2").split():
    CANON[n] = "ld"
for n in ("st std stz stzb stzx sty styb styx stx stxp stxm stq").split():
    CANON[n] = "st"
for n in ("lpm lpm0 lpmz").split():
    CANON[n] = "lpm"
for n in ("spm").split():
    CANON[n] = "spm"
for n in ("tst").split():
    CANON[n] = "and"
for n in ("clr").split():
    CANON[n] = "eor"
for n in ("sec sez sen sev ses seh set sei").split():
    CANON[n] = "bset"
for n in ("clc clz cln clv cls clh clt cli").split():
    CANON[n] = "bclr"


def canon(label):
    if label in (".word",):
        return "ILLEGAL"
    return CANON.get(label, label)


def build_decode_probe():
    """Compile decode_probe.c against the current engine objects, cached by
    source mtime (handoff: never re-implement the formulas in Python)."""
    newest = max(os.path.getmtime(p) for p in
                 [os.path.join(HERE, "decode_probe.c"), os.path.join(HERE, "..", "..", "src", "cpu.c")]
                 + ENGINE_OBJS)
    if (os.path.exists(DECODE_PROBE) and
            os.path.getmtime(DECODE_PROBE) >= newest):
        return True
    objs = [o for o in ENGINE_OBJS if os.path.exists(o)]
    if not objs:
        print("harness: build the engine first (make libretro)", file=sys.stderr)
        return False
    subprocess.check_call(
        ["cc", "-std=c11", "-O2", "-g", "-D_GNU_SOURCE",
         "-I" + os.path.join(HERE, "..", "..", "src"),
         os.path.join(HERE, "decode_probe.c")] + objs +
        ["-o", DECODE_PROBE])
    return True


def engine_words(words):
    inp = "\n".join("%04x" % w for w in words) + "\n"
    out = subprocess.run([DECODE_PROBE], input=inp, capture_output=True,
                         text=True, check=True).stdout
    res = {}
    for line in out.splitlines():
        p = line.split()
        res[int(p[0], 16)] = (int(p[1]), p[2], int(p[3]), int(p[4]))
    return res


def assemble(src):
    open(TMP + ".s", "w").write(src)
    subprocess.check_call(["avr-as", "-mmcu=" + MCU, "-o", TMP + ".o", TMP + ".s"])
    out = subprocess.check_output(["avr-objdump", "-D", TMP + ".o"], text=True)
    rows = []
    for line in out.splitlines():
        m = re.match(r"^\s+([0-9a-f]+):\s((?:[0-9a-f]{2} ){1,4})\s*(.*)$", line)
        if not m:
            continue
        raw = [int(b, 16) for b in m.group(2).split()]
        ws = [raw[i] | (raw[i + 1] << 8) for i in range(0, len(raw), 2)]
        text = m.group(3).split(";")[0].strip()
        rows.append((ws, text.split()[0] if text.split() else ".word"))
    return rows


def check_probe(path):
    """Returns the number of mismatches."""
    src = open(path).read()
    rows = assemble(src)
    # engine decode of every word in the stream (including consumed seconds:
    # the engine decodes them per value, which is what the gate compares)
    words = []
    for ws, _ in rows:
        words.extend(ws)
    eng = engine_words(words)

    bad = 0
    for ws, label in rows:
        w = ws[0]
        eid, ename, esize, _ecy = eng[w]
        want = canon(label)          # binutils label, canonicalised
        got = canon(ename) if eid != 0 else "ILLEGAL"
        if got != want:
            bad += 1
            print("  MISMATCH %04x: binutils=%s engine=%s(id=%u)" %
                  (w, label, ename, eid))
    print("%-28s %3d instructions, %d mismatches" %
          (os.path.basename(path), len(rows), bad))
    return bad


def main():
    args = sys.argv[1:]
    if not args:
        print(__doc__)
        return 2
    if not build_decode_probe():
        return 2
    if args[0] == "--full":
        paths = sorted(glob.glob(os.path.join(HERE, "probes", "*.s")))
    else:
        paths = args
    total = sum(check_probe(p) for p in paths)
    if total:
        print("harness: %d MISMATCHES" % total)
        return 1
    print("harness: green")
    return 0


if __name__ == "__main__":
    sys.exit(main())
