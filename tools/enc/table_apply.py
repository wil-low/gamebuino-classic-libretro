#!/usr/bin/env python3
"""Splice the generated decode table into src/cpu.c (M1-b T7).

tools/enc/table_scan.py --emit prints the family rows and the binutils
".word" ranges. This applies them to src/cpu.c verbatim, in place, between the
array anchors, and fixes GBUC_FAM_ROWS / GBUC_WORD_RANGES. src/cpu.c table
blocks are generated output: edit tools/enc/families.txt +
tools/enc/table-rules.txt, then re-run this file. Never hand-edit the arrays
(handoff §8.1, task T7's "the table is GENERATED, not hand-typed" rule).

Host-side tool only: never built, never shipped, never linked (tools/enc/README.md).
"""
import re
import subprocess
import sys

CPU = "src/cpu.c"
SCAN = "tools/enc/table_scan.py"

FAM_ANCHOR = "static const struct gbuc_family gbuc_families[GBUC_FAM_ROWS] = {"
RANGE_ANCHOR = "static const struct gbuc_word_range gbuc_word_ranges[GBUC_WORD_RANGES] = {"
FAM_ROW = re.compile(r'^\t\{ 0x[0-9a-fA-F]{4}, 0x[0-9a-fA-F]{4}, "')
RANGE_ROW = re.compile(r"^\t\{ 0x[0-9a-fA-F]{4}, 0x[0-9a-fA-F]{4} \},")


def emit():
    out = subprocess.run([sys.executable, SCAN, "--emit"], capture_output=True,
                         text=True, check=True)
    return out.stdout


def split_emit(text):
    fam, rng = [], []
    for line in text.splitlines():
        if FAM_ROW.match(line):
            fam.append(line)
        elif RANGE_ROW.match(line):
            rng.append(line)
    return fam, rng


def splice(src, anchor, body, row_re, what):
    """Replace the line block between `anchor` and its closing `};` line.

    Strict: every replaced line must be a table row (blank lines allowed). Any
    other line in the region means the layout is not canonical, and silently
    swallowing it is the exact bug class a generated table must not have.
    """
    lines = src.split("\n")
    try:
        start = lines.index(anchor)
    except ValueError:
        sys.exit("%s: anchor line not found in %s" % (what, CPU))
    end = None
    for i in range(start + 1, len(lines)):
        if lines[i].rstrip() == "};":
            end = i
            break
    if end is None:
        sys.exit("%s: no closing '};' line after the anchor" % what)
    stray = [lines[i] for i in range(start + 1, end)
             if lines[i].strip() and not row_re.match(lines[i])]
    if stray:
        sys.exit("%s: region between anchor and '};' holds %d non-row line(s), "
                 "first: %r\nRefusing to overwrite (fix the %s layout first)."
                 % (what, len(stray), stray[0], CPU))
    lines[start + 1:end] = body
    return "\n".join(lines)


def main():
    fam, rng = split_emit(emit())
    if not fam or not rng:
        sys.exit("emit parse failure: %d family rows, %d word ranges" % (len(fam), len(rng)))

    src = open(CPU).read()
    src = splice(src, FAM_ANCHOR, fam, FAM_ROW, "family rows")
    src = splice(src, RANGE_ANCHOR, rng, RANGE_ROW, "word ranges")
    src = re.sub(r"#define GBUC_FAM_ROWS \d+",
                 "#define GBUC_FAM_ROWS %d" % len(fam), src, count=1)
    src = re.sub(r"#define GBUC_WORD_RANGES \d+",
                 "#define GBUC_WORD_RANGES %d" % len(rng), src, count=1)
    open(CPU, "w").write(src)
    print("spliced %d family rows, %d word ranges into %s" % (len(fam), len(rng), CPU))


if __name__ == "__main__":
    main()
