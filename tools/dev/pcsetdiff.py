#!/usr/bin/env python3
"""Compare the two engines' executed-PC sets (plan.md §F14 add.17).

  ours  : tests/probe_restart <hex> <frames> 8=256 20=0 --pcset=FILE,from,to
  golden: node tests/golden/golden_trace.js <hex> -1 -1 <frames> <from> <to> --pcset=FILE

Golden's PCs live app word + 15 (measured on blocks/moumou/101STARS), so subtract
OFFSET (default 15 words) from every golden PC before comparing.

A set comparison is the order-free form: golden advances 4 cycles per instruction, our
core is cycle-exact, so instruction *counts* per frame differ by ~4x and only the set of
places visited is comparable.

Usage: tools/dev/pcsetdiff.py OURS.TXT GOLD.TXT [offset_words]
"""
import sys
from collections import Counter


def load(path, off=0):
    c = Counter()
    with open(path) as f:
        for ln in f:
            ln = ln.strip()
            if not ln:
                continue
            try:
                c[(int(ln, 16) - off) & 0xFFFF] += 1
            except ValueError:
                pass
    return c


def main():
    ours_p, gold_p = sys.argv[1], sys.argv[2]
    off = int(sys.argv[3], 0) if len(sys.argv) > 3 else 15
    o = load(ours_p)
    g = load(gold_p, off)
    so, sg = set(o), set(g)
    print(f"ours: steps={sum(o.values())} distinct={len(so)}")
    print(f"golden (shifted -{off} words): steps={sum(g.values())} distinct={len(sg)}")
    print(f"shared={len(so & sg)}  ours-only={len(so - sg)}  golden-only={len(sg - so)}")

    def show(title, s, other):
        # the lowest addresses only one engine visits: the earliest split candidates
        uniq = sorted(w for w in s if w not in other)
        print(f"{title}: {len(uniq)} unique words, lowest 20: " +
              " ".join(f"0x{w:04X}" for w in uniq[:20]))
    show("ours-only", so, sg)
    show("golden-only", sg, so)

    # words both visit, with the step ratio: hot spots where one engine spins
    both = sorted(so & sg)
    hot = sorted(both, key=lambda w: -(o[w] + g[w]))[:10]
    print("hot shared: " + " ".join(f"0x{w:04X}={o[w]}/{g[w]}" for w in hot))


if __name__ == "__main__":
    main()
