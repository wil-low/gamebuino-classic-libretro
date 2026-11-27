#!/bin/sh
# Run both engines over the same frame range and diff their executed-PC sets.
# usage: tools/dev/run-pcset.sh HEX TAG FRAMES FROM TO [GOLD_FRAMES]
# FRAMES/`a..b` drive our core; GOLD_FRAMES (default = FRAMES) is golden's frame count,
# traced over the same a..b. Golden runs only ~3 300 CPU steps per traced frame against our
# ~178 000 per frame (§F14 add.17), so a cycle-fair comparison gives golden ~100 frames per
# frame of ours.
# Outputs (under build/): pc_TAG_ours.txt, pc_TAG_gold.txt, pc_TAG_diff.txt, run_TAG.log
hex=$1; tag=$2; fr=$3; a=$4; b=$5; gfr=${6:-$fr}
cd "$(dirname "$0")/../.." || exit 1        # repo root (script lives in tools/dev/)
echo "== $tag: $hex ours frames $a..$b (arg $fr), golden traced $a..$b (arg $gfr)"
tests/probe_restart "$hex" "$fr" 8=256 20=0 "--pcset=build/pc_${tag}_ours.txt,$a,$b" \
	> "build/pc_${tag}_ours.stdout" 2>&1
echo "probe rc=$?"
node tests/golden/golden_trace.js "$hex" -1 -1 "$gfr" "$a" "$((gfr - 1))" \
	"--pcset=build/pc_${tag}_gold.txt" > "build/pc_${tag}_gold.stdout" 2>&1
echo "golden rc=$?"
python3 tools/dev/pcsetdiff.py "build/pc_${tag}_ours.txt" "build/pc_${tag}_gold.txt" \
	> "build/pc_${tag}_diff.txt" 2>&1
cat "build/pc_${tag}_diff.txt"
echo "DONE $tag"
