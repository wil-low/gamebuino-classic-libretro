#!/bin/sh
# GBUC — freeze (and check) the golden frame hashes of plan.md §10.1. MIT; see LICENSE.
#
# Two baselines, both frozen (owner's ruling 2026-11-26, plan.md §12 OD-12):
#   machine=erased  the harness's own shape: `tests/smoke <rom> 600`, no settings page.
#                   That is the machine every corpus number in plan.md was measured on and
#                   the machine the golden JS engine (`tests/golden/golden_trace.js`, which
#                   decodes the app .hex and nothing else) is in.
#   machine=page    the DEVICE shape: `tests/smoke <rom> 600 --settings=defaults`, i.e. the
#                   SETTINGS_PAGE defaults page written at load, which is what
#                   retro_load_game() builds on tg5040 (plan.md §12 OD-12).
# The page rows are prefixed `page:` so the erased rows keep their exact meaning, and its
# per-frame blocks are tagged `@page:<game>`. The two machines are NOT frame-identical
# (readSettings() costs cycles): measured 2026-11-26, four of the five titles hash
# identically and sndfx.ino.hex moves. Both are frozen, so both are guarded.
#
# Usage:
#   tools/freeze-golden.sh > tests/golden/hashes.txt   # print a candidate to stdout
#   tools/freeze-golden.sh --approve="what was eyeballed" > tests/golden/hashes.txt
#   tools/freeze-golden.sh --check                       # run-tests.sh stage 4, per frame
#
# The plan.md §10.1 rule is: snapshots are generated, never hand-written, and they carry the
# eyeball approval. `--approve=...` is how that enters the file.
set -e

die() { echo "freeze-golden: $*" >&2; exit 2; }

HERE=$(cd "$(dirname "$0")/.." && pwd)
GOLDEN="$HERE/tests/golden/hashes.txt"
RUNS="${TMPDIR:-/tmp}/gbuc-freeze"
ARTDIR="${TMPDIR:-/tmp}/gbuc-eyeball"
SMOKE="$HERE/tests/smoke"
FRAMES=600
CHECK=0
APPROVE=""
ART_FRAMES="1 30"
GAMES="blocks.hex a2k.hex braverats.ino.hex moumou.ino.hex sndfx.ino.hex"
FIRST=blocks.hex
PAGE_TAG="page:"

for a in "$@"; do
	case "$a" in
	--frames=*)   FRAMES=${a#--frames=} ;;
	--approve=*)  APPROVE=${a#--approve=} ;;
	--artdir=*)   ARTDIR=${a#--artdir=} ;;
	--check)      CHECK=1 ;;
	*) die "unknown argument $a" ;;
	esac
done

[ -x "$SMOKE" ] || die "tests/smoke not built — run make (plan.md §10.1)"

# The two machine runs of one title. $2 is the machine: erased (no flag) or page.
run_smoke() {                                  # run_smoke <game> <machine> <extra...>
	g=$1; m=$2; shift 2
	case "$m" in
	erased) "$SMOKE" "$HERE/tests/games/$g" "$FRAMES" "$@" ;;
	page)   "$SMOKE" "$HERE/tests/games/$g" "$FRAMES" --settings=defaults "$@" ;;
	*) die "machine name is erased or page, got $m" ;;
	esac
}

if [ "$CHECK" = 1 ]; then
	[ -s "$GOLDEN" ] || die "$GOLDEN is empty (freeze it first)"
	rc=0
	for m in erased page; do
		for g in $GAMES; do
			if [ "$m" = erased ]; then
				gold_file="$GOLDEN"
			else
				# The page block, retagged to the plain game name for --golden=.
				gold_file="$RUNS/$g.page.golden"
				mkdir -p "$RUNS"
				awk -v g="$g" -v pfx="$PAGE_TAG" '
					$0 == "@" pfx g { print "@" g; inb = 1; next }
					$0 == "@" g      { inb = 0 }
					inb && substr($0, 1, 1) != "#" { print }
					substr($0, 1, length(pfx) + length(g)) == pfx g " " {
						print substr($0, length(pfx) + 1); inb = 0
					}
				' "$GOLDEN" > "$gold_file"
				[ -s "$gold_file" ] || die "$GOLDEN has no @${PAGE_TAG}$g block (freeze it first)"
			fi
			run_smoke "$g" "$m" --frames-out=0 --golden="$gold_file" || rc=1
		done
	done
	echo "golden check: both machines (erased, page) match $GOLDEN"
	exit $rc
fi

mkdir -p "$RUNS" "$ARTDIR"
for g in $GAMES; do
	[ -f "$HERE/tests/games/$g" ] || die "no game $g (tests/run-tests.sh copies the corpus)"
done

# --check needs no capture; the generating pass runs the harness twice per title.
for g in $GAMES; do
	for m in erased page; do
		out="$RUNS/$g.$m.out"
		run_smoke "$g" "$m" --artfile="$ARTDIR/$g.$m.fLast.txt" > "$out" \
			|| die "smoke run failed for $g ($m)"
		for f in $ART_FRAMES; do
			run_smoke "$g" "$m" --frames-out=0 --artframe="$f" \
				--artfile="$ARTDIR/$g.$m.f$f.txt" > /dev/null || die "art @$f for $g ($m) failed"
		done
	done
done

# The knob census line: a snapshot is only comparable under the knobs it was built with.
K="$(sed -n '1p' "$RUNS/$FIRST.erased.out")"
case "$K" in K\ *) ;; *) die "no knob census line in tests/smoke output" ;; esac

echo "# GBUC golden frame hashes (plan.md §10.1) — self-generated, never hand-written."
echo "# Generated: $(date -u '+%Y-%m-%d %H:%M:%S UTC')   frames=$FRAMES   host=$(uname -s -m)"
echo "# Generator: tools/freeze-golden.sh (its stdout, redirected by the operator)"
echo "# Harness: tests/smoke.c — FNV-1a/32 over the composed 84x48 framebuffer, FNV-1a/32 over"
echo "#          the 1 KB EEPROM array, and the integer rms of the frame's 735 audio samples."
echo "# Two machines, both frozen (owner's ruling 2026-11-26, plan.md §12 OD-12):"
echo "#   machine=erased  tests/smoke <rom> $FRAMES  — no settings page; the machine every plan.md"
echo "#                   corpus number was measured on and the machine the golden JS engine is in."
echo "#                   These are the unprefixed summary rows and the @<game> blocks below."
echo "#   machine=page    tests/smoke <rom> $FRAMES --settings=defaults — the page written at load,"
echo "#                   what retro_load_game() builds, so this IS the tg5040 machine. Prefixed"
echo "#                   rows (page:<game>) and blocks (@page:<game>)."
echo "# The two are NOT frame-identical: readSettings() costs cycles (its LPM/store path vs the"
echo "# erased page's rjmp to the compiled-fallback block). Measured 2026-11-26: four of the five"
echo "# titles hash identically. sndfx.ino.hex moves its summary hash because it reaches the same"
echo "# picture ONE FRAME EARLIER (its page site is inside the boot): the lit panel (lit=465,"
echo "# fb=CC32F84F) appears at frame 3 erased and frame 2 with the page, and every fb= after it is"
echo "# the same value - the running hash folds the frame order, so the summary moves while the"
echo "# pictures do not. That is why both baselines are frozen."
echo "# Input script: the harness's fixed one (joypad A at frame 30, released at 42): no masks,"
echo "#          which is exactly what tests/run-tests.sh does."
echo "# Compared by: tests/run-tests.sh stage 4 (the summary line of each title, both machines) and"
echo "#          ./tools/freeze-golden.sh --check (every frame, printing the diff frame index)."
echo "# Not frozen on purpose: the P line (cycles/s, speed%) — plan.md §10.2's bar is the tg5040"
echo "#          number, and a wall clock inside a hash file is a flaky gate, not a measurement."
echo "# Eyeball art (the pictures this snapshot is approved on): $ARTDIR/<game>.<machine>.f<frame>.txt"
echo "# Erased-machine history (kept verbatim, plan.md §10.1 turns #40): generated 2026-11-24"
echo "#   09:54:39 UTC by tools/freeze-golden.sh; APPROVAL then: eyeballed 2026-11-24 in chat:"
echo "#   /tmp/gbuc-eyeball/<game>.f1.txt .f30.txt .fLast.txt (84x48 ASCII, white 31) - GAMEBUINO"
echo "#   splash on all five titles, blocks its press-any-key text + field, a2k its maze panel,"
echo "#   braverats/moumou their menu frame, sndfx its text screens; user: 'pictures look correct'"
if [ -n "$APPROVE" ]; then
	echo "# APPROVAL: $APPROVE"
else
	echo "# APPROVAL: NOT APPROVED — regenerate with --approve=\"<what was eyeballed>\" before committing"
fi
echo "#"
echo "# $K"
echo "#"
for g in $GAMES; do
	sed -n '2p' "$RUNS/$g.erased.out" | sed 's/^/# /'
done
for g in $GAMES; do
	sed -n '2p' "$RUNS/$g.page.out" | sed 's/^/# L(page) /'
done
echo "#"
# The summary lines: tests/run-tests.sh greps '^<game> ' (erased) and '^page:<game> ' (page).
for g in $GAMES; do
	tail -1 "$RUNS/$g.erased.out"
done
for g in $GAMES; do
	tail -1 "$RUNS/$g.page.out" | sed "s|^|$PAGE_TAG|"
done
echo "#"
# The per-frame blocks: plan.md §10.1's per-frame hashes, grouped by title.
for g in $GAMES; do
	echo "@$g"
	sed -n 's/^F //p' "$RUNS/$g.erased.out"
done
for g in $GAMES; do
	echo "@$PAGE_TAG$g"
	sed -n 's/^F //p' "$RUNS/$g.page.out"
done

{
	echo ""
	echo "== eyeball material: $ARTDIR"
	for g in $GAMES; do
		for m in erased page; do
			printf '   %-18s %s %s\n' "$g" "$m" "$(tail -1 "$RUNS/$g.$m.out")"
			for f in $ART_FRAMES last; do
				[ -f "$ARTDIR/$g.$m.f$f.txt" ] || continue
				printf '       art %s\n' "$ARTDIR/$g.$m.f$f.txt"
			done
		done
	done
	if [ -z "$APPROVE" ]; then
		echo "   NOT frozen: no --approve=..., stdout is a candidate only"
	fi
} >&2
