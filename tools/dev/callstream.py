#!/usr/bin/env python3
"""Align the ordered call/return event streams of our core and the golden engine.

Why (§F14 add.16): the 101STARS chain ends at four bytes of stack depth golden has
and we do not (golden runs the app's digitalWrite prologue at SP=0x8E8, we at
0x8EC), and the two engines are one word out of phase at the call pair 0x25A6/0x25A7.
Both engines already print the same event line format, so the streams can be aligned
as-is:

  golden : node tests/golden/golden_trace.js <hex> -1 -1 <frames> <traceFrom> <traceTo>
  ours   : tests/probe_restart <hex> <frames> 8=256 20=0 --stream=<traceFrom>,<traceTo>

  line types (identical in both): E VT <vec> @<site> SP=..., E CALL <tgt> @<site> SP=...,
  E JMP <tgt> @<site> SP=..., E RET @<site> SP=..., E RETI @<site> SP=...,
  E ICALL @<site> SP=... target=..., E IJMP @<site> SP=... target=...

Output: the alignment position of the first mismatch, the surrounding events, and the
first event where the SP values differ (that is the stack-depth question).

Usage: tools/dev/callstream.py [hex] [frames] [traceFrom] [traceTo]
"""
import os
import re
import subprocess
import sys

REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
LINE = re.compile(r"^E (\S+)(?: ([0-9A-Fa-f]{4}))? @([0-9A-Fa-f]{4}) SP=([0-9A-Fa-f]{4})(.*)$")

# §F14 add.17, measured 2026-11-27: golden's reset jump lands 15 words above ours on every
# title tried (blocks 0x0282 vs 0x0273, moumou 0x02A4 vs 0x0295, 101STARS 0x06DB vs 0x06CC),
# with identical flash images (golden's own --flashdump prints 940C 06CC at word 0). Golden
# decodes the app image into flash offset by GOLDEN_OFFSET words, so golden's PC space must be
# shifted back by that amount before any PC comparison. Override with GOLDEN_OFFSET env.
GOLDEN_OFFSET = int(os.environ.get("GOLDEN_OFFSET", "15"), 0)


def events(cmd):
    p = subprocess.run(cmd, cwd=REPO, capture_output=True, text=True, timeout=600)
    out = []
    for ln in p.stdout.splitlines():
        m = LINE.match(ln.strip())
        if m:
            kind, tgt, site, sp, rest = m.groups()
            out.append((kind, tgt, site, sp, rest.strip()))
    if not out:
        print("no event lines from:", " ".join(cmd))
        print(p.stdout[:800])
        print("STDERR:", p.stderr[:800])
    return out


def main():
    hexf = sys.argv[1] if len(sys.argv) > 1 else "tests/games/101STARS.HEX"
    frames = sys.argv[2] if len(sys.argv) > 2 else "2"
    tf = sys.argv[3] if len(sys.argv) > 3 else "0"
    tt = sys.argv[4] if len(sys.argv) > 4 else "1"

    g = events(["node", "tests/golden/golden_trace.js", hexf, "-1", "-1",
                frames, tf, tt])
    g = [(k, ("%04X" % ((int(t, 16) - GOLDEN_OFFSET) & 0xFFFF)) if t else t,
           "%04X" % ((int(s, 16) - GOLDEN_OFFSET) & 0xFFFF), sp, rest)
         for (k, t, s, sp, rest) in g]
    o = events(["tests/probe_restart", hexf, frames, "8=256", "20=0",
                "--stream=%s,%s" % (tf, tt)])
    print(f"golden events={len(g)}  ours events={len(o)}  (golden PCs shifted by -{GOLDEN_OFFSET} words)")
    n = min(len(g), len(o))
    first = None
    first_sp = None
    for i in range(n):
        if g[i][:4] != o[i][:4]:
            if first is None:
                first = i
            break
        if g[i][3] != o[i][3] and first_sp is None:
            first_sp = i
    if first is None and first_sp is None:
        print("streams agree on kind/target/site/SP for the first", n, "events")
        return
    if first_sp is not None and (first is None or first_sp < first):
        print(f"first SP-only divergence at event {first_sp}")
        for j in range(max(0, first_sp - 4), min(n, first_sp + 3)):
            mark = "  <== " if j == first_sp else "     "
            print(f"{mark}#{j:5} golden {g[j][0]:5} {g[j][1] or '':>4} @{g[j][2]} SP={g[j][3]} | "
                  f"ours {o[j][0]:5} {o[j][1] or '':>4} @{o[j][2]} SP={o[j][3]}")
    if first is not None:
        print(f"first structural divergence at event {first}")
        for j in range(max(0, first - 6), min(n, first + 6)):
            mark = "  <== " if j == first else "     "
            print(f"{mark}#{j:5} golden {g[j][0]:5} {g[j][1] or '':>4} @{g[j][2]} SP={g[j][3]} | "
                  f"ours {o[j][0]:5} {o[j][1] or '':>4} @{o[j][2]} SP={o[j][3]}")


if __name__ == "__main__":
    main()
