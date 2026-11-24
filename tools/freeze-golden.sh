#!/usr/bin/env bash
# GBUC — freeze the golden frame hashes (plan.md §10.1, turn #40: "snapshots frozen
# after eyeball approval"; tests/golden/README.md is the format contract).
#
# MIT — Gamebuino Classic (GBUC) libretro core contributors, 2026.
#
# What this does and why it is written this way:
#   * It runs tests/smoke (plan.md §10.1's harness) over the plan.md §10.4 corpus with
#     the harness's own fixed input script, and prints the file: one SUMMARY line per
#     title (the line tests/run-tests.sh compares) and one per-frame block per title
#     (the lines plan.md §10.1's "print the diff frame index" compares).
#   * It writes NOTHING to tests/golden/ itself. The operator redirects, exactly as
#     tests/golden/README.md documents:
#         GBUC_FRAMES=600 ./tools/freeze-golden.sh --approve="..." > tests/golden/hashes.txt
#   * A snapshot is only valid after EYEBALL APPROVAL (turn #40), so the approval note
#     is required for a file you may commit: without --approve the header says
#     NOT APPROVED, which is how an accidental `> tests/golden/hashes.txt` stays visibly
#     unfrozen. The approval material is the ASCII picture of the panel (--artfile),
#     written next to the run into the eyeball directory.
#   * --check is the per-frame re-check (plan.md §10.1's diff-frame-index leg):
#     tests/run-tests.sh compares each title's summary line, --check compares every frame.
#
# Usage:
#   ./tools/freeze-golden.sh [--approve="<what was eyeballed>"] [--frames=N] [--check]
#   GBUC_FRAMES=600 ./tools/freeze-golden.sh --approve="..." > tests/golden/hashes.txt
#   ./tools/freeze-golden.sh --check
set -e
export LC_ALL=C

HERE="$(cd "$(dirname "$0")/.." && pwd)"
cd "$HERE"

GAMES="blocks.hex a2k.hex braverats.ino.hex moumou.ino.hex sndfx.ino.hex"
FRAMES="${GBUC_FRAMES:-600}"
GOLDEN="${GBUC_GOLDEN:-$HERE/tests/golden/hashes.txt}"
ARTDIR="${GBUC_EYEBALL:-/tmp/gbuc-eyeball}"
ART_FRAMES="${GBUC_EYEBALL_FRAMES:-1 30}"
SMOKE="$HERE/tests/smoke"
RUNS="$(mktemp -d)"
APPROVE=""
CHECK=0

die() { echo "freeze-golden: $*" >&2; exit 1; }

for a in "$@"; do
	case "$a" in
		--check) CHECK=1 ;;
		--approve=*) APPROVE="${a#--approve=}" ;;
		--frames=*) FRAMES="${a#--frames=}" ;;
		--help|-h) sed -n '1,32p' "$0"; exit 0 ;;
		*) die "unknown argument '$a' (see --help)" ;;
	esac
done

[ -x "$SMOKE" ] || die "tests/smoke not built — run make (plan.md §10.1)"
for g in $GAMES; do
	[ -s "$HERE/tests/games/$g" ] || die "tests/games/$g missing — run tests/run-tests.sh stage 1 first"
done

# ------------------------------------------------------------------ --check mode
if [ "$CHECK" = 1 ]; then
	[ -s "$GOLDEN" ] || die "no frozen file at $GOLDEN"
	rc=0
	for g in $GAMES; do
		echo "== check $g ($FRAMES frames)"
		"$SMOKE" "$HERE/tests/games/$g" "$FRAMES" --frames-out=0 --golden="$GOLDEN" || rc=1
	done
	[ "$rc" = 0 ] && echo "check: all titles match $GOLDEN frame for frame"
	exit "$rc"
fi

# ------------------------------------------------------------- generate a snapshot
mkdir -p "$ARTDIR"
for g in $GAMES; do
	out="$RUNS/$g.out"
	# No masks: the harness's own fixed script, which is what tests/run-tests.sh runs.
	"$SMOKE" "$HERE/tests/games/$g" "$FRAMES" --artfile="$ARTDIR/$g.fLast.txt" > "$out" \
		|| die "tests/smoke failed on $g"
	for f in $ART_FRAMES; do
		[ "$f" -lt "$FRAMES" ] || continue
		"$SMOKE" "$HERE/tests/games/$g" "$FRAMES" --frames-out=0 --artframe="$f" \
			--artfile="$ARTDIR/$g.f$f.txt" > /dev/null \
			|| die "tests/smoke --artframe=$f failed on $g"
	done
done

FIRST="${GAMES%% *}"
K="$(sed -n '1p' "$RUNS/$FIRST.out")"
case "$K" in K\ *) ;; *) die "no knob census line in tests/smoke output" ;; esac
for g in $GAMES; do
	l="$(sed -n '1p' "$RUNS/$g.out")"
	[ "$l" = "$K" ] || die "knob census differs between titles ($g): the tree changed mid-run"
done

echo "# GBUC golden frame hashes (plan.md §10.1) — self-generated, never hand-written."
echo "# Generated: $(date -u '+%Y-%m-%d %H:%M:%S UTC')   frames=$FRAMES   host=$(uname -s -m)"
echo "# Generator: tools/freeze-golden.sh (its stdout, redirected by the operator)"
echo "# Harness: tests/smoke.c — FNV-1a/32 over the composed 84x48 framebuffer, FNV-1a/32 over"
echo "#          the 1 KB EEPROM array, and the integer rms of the frame's 735 audio samples."
echo "# Input script: the harness's fixed one (joypad A at frame 30, released at 42): no masks,"
echo "#          which is exactly what tests/run-tests.sh does."
echo "# Compared by: tests/run-tests.sh stage 4 (the summary line of each title) and"
echo "#          ./tools/freeze-golden.sh --check (every frame, printing the diff frame index)."
echo "# Not frozen on purpose: the P line (cycles/s, speed%) — plan.md §10.2's bar is the tg5040"
echo "#          number, and a wall clock inside a hash file is a flaky gate, not a measurement."
echo "# Eyeball art (the pictures this snapshot is approved on): $ARTDIR/<game>.f<frame>.txt"
if [ -n "$APPROVE" ]; then
	echo "# APPROVAL: $APPROVE"
else
	echo "# APPROVAL: NOT APPROVED — regenerate with --approve=\"<what was eyeballed>\" before committing"
fi
echo "#"
echo "# $K"
echo "#"
for g in $GAMES; do
	sed -n '2p' "$RUNS/$g.out" | sed 's/^/# /'
done
echo "#"
# The summary lines: tests/run-tests.sh greps '^<game> ' and compares fields 2+.
for g in $GAMES; do
	tail -1 "$RUNS/$g.out"
done
echo "#"
# The per-frame blocks: plan.md §10.1's per-frame hashes, grouped by title.
for g in $GAMES; do
	echo "@$g"
	sed -n 's/^F //p' "$RUNS/$g.out"
done

{
	echo ""
	echo "== eyeball material: $ARTDIR"
	for g in $GAMES; do
		printf '   %-18s %s\n' "$g" "$(tail -1 "$RUNS/$g.out")"
		for f in $ART_FRAMES last; do
			[ -f "$ARTDIR/$g.f$f.txt" ] || continue
			printf '       art %s\n' "$ARTDIR/$g.f$f.txt"
		done
	done
	if [ -z "$APPROVE" ]; then
		echo "   NOT frozen: no --approve=..., stdout is a candidate only"
	fi
} >&2
