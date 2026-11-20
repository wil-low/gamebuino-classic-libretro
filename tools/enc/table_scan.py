#!/usr/bin/env python3
"""GBUC M1-b T7 decode-table generator + census (plan.md §6.2, handoff §8.1).

Inputs
  tools/enc/families.txt    avr-as/avr-objdump -mmcu=atmega328p family ground truth
                            (mask = bits objdump treats as fixed across a family)
  tools/enc/table-rules.txt engine extension rows (canonical pointer/stack forms,
                            LDS16/STS16, 32-bit q halves, SPM / SPM Z+, LPM exact)

Decode model (identical to the C engine, src/cpu.c)
  * family rows sorted by mask popcount DESCENDING; first match wins;
  * a row carries (id, size_words, cycles); two-word rows consume the next word;
  * words matched by NO row fall through to the leftover set, emitted as the
    sorted range list GBUC_WORDS (binutils ".word" = not executable) which the
    engine consults after the family table: ILLEGAL, size 1.
    Mask rules cannot carry these: the undecodable words are scattered inside
    0x9000..0x93FF / 0x9400..0x95FF / 0xF800..0xFFFF, and a mask specific
    enough to isolate them has a popcount above the legal families it overlaps,
    so it would swallow them. The leftover list is exact and zero-collateral.

Census
  1. popcount monotonicity of the emitted family table;
  2. full-map decode simulation: every word 0x0000..0xFFFF is classified, the
     leftover ranges cover exactly the words no family row claims;
  3. per-word diff against the binutils family masks (first-match on the same
     words, no stream effects) -> every divergence named and counted;
  4. linear-stream diff against avr-objdump -d (includes stream-alignment
     artefacts; quoted for completeness).

Usage
  tools/enc/table_scan.py            # census
  tools/enc/table_scan.py --emit     # C rows + the GBUC_WORDS range table
  tools/enc/table_scan.py --order    # popcount monotonicity only
"""
import collections
import json
import os
import re
import subprocess
import sys
import tempfile

FAM_FILE = "tools/enc/families.txt"
RULE_FILE = "tools/enc/table-rules.txt"
STREAM_CACHE = "/tmp/t7-stream.json"
WORDMAP_CACHE = "/tmp/t7-wordmap.json"

# families.txt mnemonic -> (enum id, size_words, cycles); cycles from handoff §2
# (the Simbuino golden reference). ".word" is the binutils non-decode bucket.
FAM_IDS = {
    "adc": ("GBUC_OP_ADC", 1, 1), "add": ("GBUC_OP_ADD", 1, 1),
    "adiw": ("GBUC_OP_ADIW", 1, 2), "and": ("GBUC_OP_AND", 1, 1),
    "andi": ("GBUC_OP_ANDI", 1, 1), "asr": ("GBUC_OP_ASR", 1, 1),
    "brcc": ("GBUC_OP_BRBC", 1, 2), "brcs": ("GBUC_OP_BRBS", 1, 2),
    "breq": ("GBUC_OP_BRBS", 1, 2), "brge": ("GBUC_OP_BRBC", 1, 2),
    "brhc": ("GBUC_OP_BRBC", 1, 2), "brhs": ("GBUC_OP_BRBS", 1, 2),
    "brid": ("GBUC_OP_BRBC", 1, 2), "brie": ("GBUC_OP_BRBS", 1, 2),
    "brlt": ("GBUC_OP_BRBS", 1, 2), "brmi": ("GBUC_OP_BRBS", 1, 2),
    "brne": ("GBUC_OP_BRBC", 1, 2), "brpl": ("GBUC_OP_BRBC", 1, 2),
    "brtc": ("GBUC_OP_BRBC", 1, 2), "brts": ("GBUC_OP_BRBS", 1, 2),
    "brvc": ("GBUC_OP_BRBC", 1, 2), "brvs": ("GBUC_OP_BRBS", 1, 2),
    "bld": ("GBUC_OP_BLD", 1, 1), "bst": ("GBUC_OP_BST", 1, 1),
    "call": ("GBUC_OP_CALL", 2, 4), "cbi": ("GBUC_OP_CBI", 1, 1),
    "clc": ("GBUC_OP_BCLR", 1, 1), "clh": ("GBUC_OP_BCLR", 1, 1),
    "cli": ("GBUC_OP_BCLR", 1, 1), "cln": ("GBUC_OP_BCLR", 1, 1),
    "cls": ("GBUC_OP_BCLR", 1, 1), "clt": ("GBUC_OP_BCLR", 1, 1),
    "clv": ("GBUC_OP_BCLR", 1, 1), "clz": ("GBUC_OP_BCLR", 1, 1),
    "com": ("GBUC_OP_COM", 1, 1), "cp": ("GBUC_OP_CP", 1, 1),
    "cpc": ("GBUC_OP_CPC", 1, 1), "cpi": ("GBUC_OP_CPI", 1, 1),
    "cpse": ("GBUC_OP_CPSE", 1, 2), "dec": ("GBUC_OP_DEC", 1, 1),
    "eor": ("GBUC_OP_EOR", 1, 1), "icall": ("GBUC_OP_ICALL", 1, 3),
    "ijmp": ("GBUC_OP_IJMP", 1, 2), "in": ("GBUC_OP_IN", 1, 1),
    "inc": ("GBUC_OP_INC", 1, 1), "jmp": ("GBUC_OP_JMP", 2, 3),
    "ld": ("GBUC_OP_LDR", 1, 2), "ldd": ("GBUC_OP_LDR", 1, 2),
    "ldi": ("GBUC_OP_LDI", 1, 1), "lds": ("GBUC_OP_LDS", 2, 2),
    "lpm": ("GBUC_OP_LPM", 1, 3), "lsr": ("GBUC_OP_LSR", 1, 1),
    "mov": ("GBUC_OP_MOV", 1, 1), "movw": ("GBUC_OP_MOVW", 1, 1),
    "mul": ("GBUC_OP_MUL", 1, 2), "muls": ("GBUC_OP_MULS", 1, 2),
    "mulsu": ("GBUC_OP_MULSU", 1, 2), "neg": ("GBUC_OP_NEG", 1, 1),
    "nop": ("GBUC_OP_NOP", 1, 1), "or": ("GBUC_OP_OR", 1, 1),
    "ori": ("GBUC_OP_ORI", 1, 1), "out": ("GBUC_OP_OUT", 1, 1),
    "pop": ("GBUC_OP_POP", 1, 2), "push": ("GBUC_OP_PUSH", 1, 2),
    "rcall": ("GBUC_OP_RCALL", 1, 3), "ret": ("GBUC_OP_RET", 1, 4),
    "reti": ("GBUC_OP_RETI", 1, 4), "rjmp": ("GBUC_OP_RJMP", 1, 2),
    "ror": ("GBUC_OP_ROR", 1, 1), "sbc": ("GBUC_OP_SBC", 1, 1),
    "sbci": ("GBUC_OP_SBCI", 1, 1), "sbi": ("GBUC_OP_SBI", 1, 1),
    "sbic": ("GBUC_OP_SBIC", 1, 2), "sbiw": ("GBUC_OP_SBIW", 1, 2),
    "sbis": ("GBUC_OP_SBIS", 1, 2), "sbrc": ("GBUC_OP_SBRC", 1, 2),
    "sbrs": ("GBUC_OP_SBRS", 1, 1), "sec": ("GBUC_OP_BSET", 1, 1),
    "seh": ("GBUC_OP_BSET", 1, 1), "sei": ("GBUC_OP_BSET", 1, 1),
    "sen": ("GBUC_OP_BSET", 1, 1), "ses": ("GBUC_OP_BSET", 1, 1),
    "set": ("GBUC_OP_BSET", 1, 1), "sev": ("GBUC_OP_BSET", 1, 1),
    "sez": ("GBUC_OP_BSET", 1, 1), "sleep": ("GBUC_OP_SLEEP", 1, 1),
    "spm": ("GBUC_OP_SPM", 1, 1), "st": ("GBUC_OP_STR", 1, 2),
    "std": ("GBUC_OP_STR", 1, 2), "sts": ("GBUC_OP_STS", 2, 2),
    "sub": ("GBUC_OP_SUB", 1, 1), "subi": ("GBUC_OP_SUBI", 1, 1),
    "swap": ("GBUC_OP_SWAP", 1, 1), "wdr": ("GBUC_OP_WDR", 1, 1),
    # handoff §4: binutils decodes them, the ATmega328P does not execute them.
    "break": ("GBUC_OP_ILLEGAL", 1, 1), "des": ("GBUC_OP_ILLEGAL", 2, 1),
    "eicall": ("GBUC_OP_ILLEGAL", 1, 1), "eijmp": ("GBUC_OP_ILLEGAL", 1, 1),
    "elpm": ("GBUC_OP_ILLEGAL", 1, 3), "fmul": ("GBUC_OP_ILLEGAL", 1, 1),
    "fmuls": ("GBUC_OP_ILLEGAL", 1, 1), "fmulsu": ("GBUC_OP_ILLEGAL", 1, 1),
    "lac": ("GBUC_OP_ILLEGAL", 1, 1), "las": ("GBUC_OP_ILLEGAL", 1, 1),
    "lat": ("GBUC_OP_ILLEGAL", 1, 1), "xch": ("GBUC_OP_ILLEGAL", 1, 1),
}


def popcount(v):
    return bin(v).count("1")


def load_families():
    rows = []
    for ln in open(FAM_FILE):
        p = ln.split()
        if len(p) < 4 or not p[1].startswith("count="):
            continue
        name, mask, pattern = p[0], int(p[2][5:], 16), int(p[3][8:], 16)
        if name in ("spm", ".word"):
            continue          # table-rules.txt owns the SPM split; .word is leftover
        mid, sz, cy = FAM_IDS[name]
        rows.append([mask, pattern, name, mid, sz, cy, "families.txt"])
    return rows


def load_rules():
    rows = []
    for ln in open(RULE_FILE):
        ln = ln.strip()
        if not ln or ln.startswith("#"):
            continue
        p = ln.split(None, 6)
        mask, pattern = int(p[0], 16), int(p[1], 16)
        name, mid, sz, cy = p[2], p[3], int(p[4]), int(p[5])
        note = p[6] if len(p) > 6 else ""
        rows.append([mask, pattern, name, mid, sz, cy, note])
    return rows


def build_rows():
    rows = load_families() + load_rules()
    # priority order == mask popcount descending; ties by mask desc then pattern asc
    rows.sort(key=lambda r: (-popcount(r[0]), -r[0], r[1]))
    return rows


def decode_word(rows, w):
    for mask, pattern, name, mid, sz, cy, _ in rows:
        if (w & mask) == pattern:
            return name, mid, sz, cy
    return None


def leftover_ranges(rows):
    """Words claimed by no family row -> the GBUC_WORDS illegal set."""
    left = [w for w in range(0x10000) if decode_word(rows, w) is None]
    out = []
    s = p = left[0]
    for w in left[1:]:
        if w == p + 1:
            p = w
            continue
        out.append((s, p))
        s = p = w
    out.append((s, p))
    return left, out


WORDORACLE_CACHE = "/tmp/t10-wordoracle.json"


def build_wordoracle():
    """Per-word binutils decode with NO stream contamination.

    Every candidate word is emitted as its own decode start: a known 1-word
    LPM (0x95C8) filler precedes it, so nothing before it can consume it and
    no 2-word instruction of ours swallows it. One assemble + one objdump for
    all 65536 words, cached in /tmp. This is the primary per-word oracle for
    the census (the families.txt masks are a coarser map-scan generalisation
    that overclaims e.g. 0x9001 as lpm where binutils decodes ld r0,Z+).
    """
    if os.path.exists(WORDORACLE_CACHE):
        return {int(k): v for k, v in json.load(open(WORDORACLE_CACHE)).items()}
    tmp = tempfile.mkdtemp(prefix="gbuc-wo")
    src, obj = os.path.join(tmp, "all.s"), os.path.join(tmp, "all.o")
    with open(src, "w") as f:
        f.write(".text\n")
        for w in range(0x10000):
            f.write(".word 0x95c8\n.word 0x%04x\n" % w)
    subprocess.check_call(["avr-as", "-mmcu=atmega328p", "-o", obj, src])
    out = subprocess.check_output(["avr-objdump", "-d", obj], text=True)
    # A word value can appear BOTH as a decode start (its own pair) and as
    # consumed data (a 2-word instruction's second word). The START decode is
    # what this oracle is for; a bare value->label dict let data appearances
    # overwrite starts (0x95C8 was masked as "(second)" and the census never
    # validated plain LPM). Keep the two apart; starts win.
    starts, seconds = {}, {}
    for line in out.splitlines():
        m = re.match(r"^\s+([0-9a-f]+):\s((?:[0-9a-f]{2} ){1,4})\s*(.*)$", line)
        if not m:
            continue
        raw = [int(b, 16) for b in m.group(2).split()]
        text = m.group(3).split(";")[0].strip()
        label = text.split()[0] if text.split() else ".word"
        byte_addr = int(m.group(1), 16)
        if label == "lpm" and len(raw) == 2 and byte_addr % 4 == 0:
            continue                      # the filler, not the candidate
        starts[raw[0] | (raw[1] << 8)] = label
        if len(raw) == 4:                 # 2-word instruction: second consumed
            seconds.setdefault(raw[2] | (raw[3] << 8), "(second)")
    mn = dict(seconds)
    mn.update(starts)
    json.dump({str(k): v for k, v in mn.items()}, open(WORDORACLE_CACHE, "w"))
    return mn


def build_wordmap():
    """Per-word binutils mnemonic from the avr-objdump linear scan."""
    if os.path.exists(WORDMAP_CACHE):
        return {int(k): v for k, v in json.load(open(WORDMAP_CACHE)).items()}
    tmp = tempfile.mkdtemp(prefix="gbuc-wm")
    src, obj = os.path.join(tmp, "all.s"), os.path.join(tmp, "all.o")
    with open(src, "w") as f:
        f.write(".text\n")
        for w in range(0x10000):
            f.write(".word 0x%04x\n" % w)
    subprocess.check_call(["avr-as", "-mmcu=atmega328p", "-o", obj, src])
    out = subprocess.check_output(["avr-objdump", "-d", obj], text=True)
    mn, addr = {}, 0
    for line in out.splitlines():
        m = re.match(r"^\s+([0-9a-f]+):\s((?:[0-9a-f]{2} ){1,4})\s*(.*)$", line)
        if not m:
            continue
        raw = [int(b, 16) for b in m.group(2).split()]
        words = [raw[i] | (raw[i + 1] << 8) for i in range(0, len(raw), 2)]
        text = m.group(3).split(";")[0].strip()
        mn[addr] = text.split()[0] if text.split() else ".word"
        for w in words[1:]:
            mn[w] = "(second)"
        addr += len(words)
    json.dump({str(k): v for k, v in mn.items()}, open(WORDMAP_CACHE, "w"))
    return mn


def main():
    mode = sys.argv[1] if len(sys.argv) > 1 else "census"
    rows = build_rows()
    left, ranges = leftover_ranges(rows)
    nmid = {r[2]: r[3] for r in reversed(rows)}

    mono = all(popcount(rows[i][0]) >= popcount(rows[i + 1][0]) for i in range(len(rows) - 1))

    if mode == "--order":
        prev = 17
        bad = 0
        for i, r in enumerate(rows):
            pc = popcount(r[0])
            if pc > prev:
                print("INCREASE at row %d: popcount %d mask %04x (%s)" % (i, pc, r[0], r[2]))
                bad = 1
            prev = pc
        print("rows: %d  monotonic-descending: %s" % (len(rows), "yes" if not bad else "NO"))
        return

    if mode == "--emit":
        out = []
        last = None
        for mask, pattern, name, mid, sz, cy, note in rows:
            pc = popcount(mask)
            if pc != last:
                out.append("\t/* ===== mask popcount %d ===== */" % pc)
                last = pc
            out.append("\t{ 0x%04x, 0x%04x, \"%s\", %s, %d, %d },  /* %s */"
                       % (mask, pattern, name, mid, sz, cy, note))
        print("\n".join(out))
        print()
        print("/* binutils \".word\": words no family row claims. Sorted, first-match-wins")
        print(" * ILLEGAL after the family table. %d words in %d ranges. */" % (len(left), len(ranges)))
        print("#define GBUC_WORD_RANGES %d" % len(ranges))
        out = []
        for a, b in ranges:
            out.append("\t{ 0x%04x, 0x%04x }," % (a, b))
        print("static const struct gbuc_word_range gbuc_word_ranges[GBUC_WORD_RANGES] = {")
        print("\n".join(out))
        print("};")
        return

    counts = collections.Counter()
    id_counts = collections.Counter()
    addr = 0
    while addr < 0x10000:
        d = decode_word(rows, addr)
        if d is None:
            counts["<leftover>"] += 1
            id_counts["GBUC_OP_ILLEGAL"] += 1
            addr += 1
            continue
        name, mid, sz, cy = d
        counts[name] += 1
        id_counts[mid] += 1
        addr += sz

    print("family rows: %d  popcount monotonic descending: %s" % (len(rows), mono))
    print("leftover (.word) words: %d in %d ranges" % (len(left), len(ranges)))
    print("legal decode starts: %d" % sum(v for k, v in counts.items()
                                          if k != "<leftover>" and nmid[k] != "GBUC_OP_ILLEGAL"))
    print("illegal decode starts: %d (incl. %d leftover)"
          % (sum(v for k, v in counts.items()
                 if k == "<leftover>" or nmid[k] == "GBUC_OP_ILLEGAL"), len(left)))

    # per-word diff, primary gate: the binutils ISOLATED-WORD decode
    # (build_wordoracle: every word is a decode start, no stream effects).
    # This replaces the old families-mask diff, which (a) was dead code (its
    # diffs += sat after a continue, so it always printed 0) and (b) compared
    # against the coarser families.txt mask generalisation, which overclaims
    # e.g. 0x9001 (ld r0,Z+) as lpm. Documented engine overrides:
    #   spm/spm_z: 0x95F8 is SPM Z+, illegal per plan.md §4, binutils labels
    #   it plain "spm".
    wo = build_wordoracle()
    diffs, ex = collections.Counter(), {}
    for w in range(0x10000):
        a = wo.get(w)
        if a is None or a == "(second)":
            continue                      # only decode starts are comparable
        d = decode_word(rows, w)
        b = d[0] if d else ".word"
        if a == ".word" or FAM_IDS.get(a, ("x",))[0] == "GBUC_OP_ILLEGAL":
            aid = "GBUC_OP_ILLEGAL"
        else:
            aid = FAM_IDS.get(a, ("?",))[0]
        if a == "spm" and b == "spm_z":
            continue                      # documented override (plan.md §4)
        bid = nmid.get(b, "GBUC_OP_ILLEGAL") if d else "GBUC_OP_ILLEGAL"
        if aid == bid:
            continue
        if aid == "GBUC_OP_ILLEGAL" and bid == "GBUC_OP_ILLEGAL":
            continue
        diffs[(a, b)] += 1
        ex.setdefault((a, b), w)
    same = collections.Counter()
    for (a, b), n in diffs.items():
        if FAM_IDS.get(a, ("x",))[0] == FAM_IDS.get(b, ("x",))[0] and a != ".word":
            same[(a, b)] = n
    print("label-only divergences (same id, different family name): %d" % sum(same.values()))
    for (a, b), n in sorted(same.items(), key=lambda x: -x[1]):
        print("  binutils=%-9s engine=%-9s n=%-5d e.g. 0x%04x" % (a, b, n, ex[(a, b)]))
    real = {k: v for k, v in diffs.items() if k not in same}
    print("per-word divergences vs the binutils isolated-word decode: %d" % sum(real.values()))
    for (a, b), n in sorted(real.items(), key=lambda x: -x[1]):
        print("  binutils=%-9s engine=%-9s n=%-5d e.g. 0x%04x" % (a, b, n, ex[(a, b)]))

    # linear stream diff (secondary): binutils decode at the stream level,
    # which includes LDS/STS 2-word stream-alignment artefacts.
    mn = build_wordmap()
    sdiffs = collections.Counter()
    addr = 0
    while addr < 0x10000:
        d = decode_word(rows, addr)
        a = mn.get(addr, ".word")
        if d is None:
            b = ".word"
            sz = 1
        else:
            b, sz = d[0], d[2]
        if a != b:
            sdiffs[(a, b)] += 1
        addr += max(sz, 1)
    tot = sum(v for k, v in sdiffs.items() if not (k[0] == k[1] or (k[0], k[1]) == (".word", "leftover")))
    print("word-level divergences vs the binutils linear decode (includes stream-alignment artefacts): %d" % tot)
    for (a, b), n in sorted(sdiffs.items(), key=lambda x: -x[1])[:12]:
        if a == b:
            continue
        print("  binutils=%-9s engine=%-9s n=%-5d" % (a, b, n))

    print("\nid census (decode starts per id):")
    for k, v in sorted(id_counts.items()):
        print("  %-22s %d" % (k, v))


if __name__ == "__main__":
    main()
