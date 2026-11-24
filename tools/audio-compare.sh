#!/usr/bin/env bash
# GBUC — per-frame audio compare: our model (src/audio.c) vs the golden engine's own
# AudioPlayer.js, frame by frame (plan.md §10.4 "compare the golden behaviour",
# plan2-port §4 P3 unit 3, AGENTS.md "engines compared per FRAME, never per
# instruction").
#
# Both sides print one `AF` line per frame with the same column names:
#   ours   tests/probe_audio  <hex> <frames> <keys> --perframe  (735 samples/frame)
#   golden tests/golden/golden_trace.js <hex> <press> <release> <frames> --audio
#          (instantiates AudioPlayer.js — Simulation.js:41 — and flushes its own
#           4096-sample window at every frame boundary: 736 samples/frame)
#
# The columns `mean` and `rms` are compared with a tolerance and reported as a delta,
# because the two sample clocks differ (362.81 cycles/sample = 44 100 Hz against the
# engine's fixed 362 = 44 199 Hz, plan2-port §2 D17): 735 samples vs 736 per frame is
# a 0.14 % axis difference on any statistic. Everything else (first, last, min, max,
# peak, chg) is compared for exact equality.
#
# Unit 5 (2026-11-26, the tg5040 braverats buzz) added the AUDIBLE axis, because rms
# alone does not separate a tone from a DC offset: golden's idea of the library's
# silence is a flat -8192 frame, rms 8192, inaudible on a piezo.
#   ac   = sqrt(rms^2 - mean^2): the frame's energy with its DC term removed (ACTOL,
#          default 300 int16 units).
#   tone = 44100*chg/(2n) in Hz, the baseband the transitions describe (TONETOL,
#          default 10 Hz, which absorbs the 0.22 % sample-clock axis).
#   chg  is compared exactly, and the summary prints each side's max: the golden
#          engine never exceeds 17 on any corpus title at 120 frames (measured 2026-11-26,
#          all five), so a bigger number on our side is the model moving the level itself.
#
# Knob side: run it on the build you want to compare. The parity side is
#   -DGBUC_AUDIO_GOLDEN=1 -DGBUC_AUDIO_DCBLOCK=0 -DGBUC_AUDIO_MODE=0 -DGBUC_AUDIO_RC=0
# (AudioPlayer.js's own mapping, timing and no DC block), the shipped side is the
# default build. Remember `rm -f tests/probe_audio` before a knob rebuild
# (progress.txt 2026-11-25: board_test/probe_audio are shared target names).
#
# Usage: tools/audio-compare.sh <game.hex> [frames] [pressFrame] [releaseFrame]
# Keys: the golden side presses Buttons.A() at pressFrame and releases it at
# releaseFrame (Simulation.js:97); our side takes the probe mask (frame=bitmask), and
# AGENTS.md's encoding is joypad BIT ids, so A is bit 8 = mask 256, not 8 — passing 8
# presses nothing, which is how this script's first run came out with five identical
# idle-stream titles.
set -e
export LC_ALL=C

HERE="$(cd "$(dirname "$0")/.." && pwd)"
HEX="${1:?usage: tools/audio-compare.sh <game.hex> [frames] [press] [release]}"
FRAMES="${2:-120}"
PRESS="${3:-30}"
RELEASE="${4:-42}"
PRESS_MASK=$((1 << 8))   # GBUC_PAD_A == 8 -> the probe wants the bitmask 1<<8 = 256

[ -x "$HERE/tests/probe_audio" ] || { echo "tests/probe_audio not built (make tests/probe_audio)" >&2; exit 2; }
command -v node >/dev/null || { echo "node not found" >&2; exit 2; }

TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT

"$HERE/tests/probe_audio" "$HEX" "$FRAMES" "$PRESS=$PRESS_MASK" "$RELEASE=0" --perframe \
	>"$TMP/ours.txt" 2>&1 || true
node "$HERE/tests/golden/golden_trace.js" "$HEX" "$PRESS" "$RELEASE" "$FRAMES" --audio \
	>"$TMP/golden.txt" 2>"$TMP/golden.err" || true

grep '^AF ' "$TMP/ours.txt"   > "$TMP/ours.af"
grep '^AF ' "$TMP/golden.txt" > "$TMP/golden.af"
echo "audio-compare $HEX frames=$FRAMES keys=$PRESS/$RELEASE"
echo "  ours   $(wc -l < "$TMP/ours.af") AF lines (probe_audio, build knobs: $(grep -o 'GBUC_AUDIO_[A-Z]*=[0-9]*' "$TMP/ours.txt" | head -4 | tr '\n' ' '))"
echo "  golden $(wc -l < "$TMP/golden.af") AF lines + $(grep -c '^audio census' "$TMP/golden.txt") census line"
grep -E '^(decode|model stream|  model census|audio census)' "$TMP/ours.txt" "$TMP/golden.txt" | sed 's/^/  ref: /'

awk -v MEANTOL="${MEANTOL:-40}" -v RMSTOL="${RMSTOL:-60}" -v ACTOL="${ACTOL:-300}" -v TONETOL="${TONETOL:-10}" -v SHOW="${SHOW:-4}" '
function col(line, name,   _n, _i, _p, _a) {
	_n = split(line, _a, " ")
	for (_i = 1; _i <= _n; _i++) {
		_p = index(_a[_i], "=")
		if (_p && substr(_a[_i], 1, _p - 1) == name) return substr(_a[_i], _p + 1)
	}
	return ""
}
FNR == NR { if ($1 == "AF") ours[substr($2, 3)] = $0; next }
$1 == "AF" {
	f = substr($2, 3)
	if (!(f in ours)) next
	o = ours[f]; g = $0
	n++
	dm = col(o, "mean") - col(g, "mean"); if (dm < 0) dm = -dm
	dr = col(o, "rms")  - col(g, "rms");  if (dr < 0) dr = -dr
	da = col(o, "ac")   - col(g, "ac");   if (da < 0) da = -da
	dt = col(o, "tone") - col(g, "tone"); if (dt < 0) dt = -dt
	sumdm += dm; sumdr += dr; sumda += da; sumdt += dt
	if (dm > maxdm) { maxdm = dm; maxdmf = f }
	if (dr > maxdr) { maxdr = dr; maxdrf = f }
	if (da > maxda) { maxda = da; maxdaf = f }
	if (dt > maxdt) { maxdt = dt; maxdtf = f }
	oc = col(o, "chg") + 0; gc = col(g, "chg") + 0
	if (oc > ochgmax) { ochgmax = oc; ochgmaxf = f }
	if (gc > gchgmax) { gchgmax = gc; gchgmaxf = f }
	if (dm <= MEANTOL && dr <= RMSTOL && da <= ACTOL && dt <= TONETOL) near++
	same = 1
	split("first last min max peak chg", cs, " ")
	for (k in cs) {
		v1 = col(o, cs[k]); v2 = col(g, cs[k])
		if (v1 != v2) { miss[cs[k]]++; same = 0 }
	}
	tr1 = col(o, "tr"); tr2 = col(g, "tr")
	if (tr1 != tr2) { miss["tr"]++; same = 0 }
	if (same) { exactsame++; if (!firstsame) firstsame = f }
	else if (shown < SHOW) {
		shown++
		printf "  DIFF f=%s\n    ours   %s\n    golden %s\n", f, o, g
	}
}
END {
	printf "  frames joined=%d  exact on first/last/min/max/peak/chg/tr=%d (first f=%s)\n",
		n, exactsame, (firstsame ? firstsame : "-")
	printf "  chg (sample transitions/frame): ours max %d (f=%s) | golden max %d (f=%s)\n",
		ochgmax, ochgmaxf, gchgmax, gchgmaxf
	printf "  within tolerance (|mean|<=%d |rms|<=%d |ac|<=%d |tone|<=%d): %d/%d\n",
		MEANTOL, RMSTOL, ACTOL, TONETOL, near, n
	printf "  mean delta: max %.1f (f=%s) mean %.1f | rms delta: max %.1f (f=%s) mean %.1f\n",
		maxdm, maxdmf, n ? sumdm / n : 0, maxdr, maxdrf, n ? sumdr / n : 0
	printf "  ac delta:   max %.1f (f=%s) mean %.1f | tone delta: max %.2f (f=%s) mean %.2f (Hz)\n",
		maxda, maxdaf, n ? sumda / n : 0, maxdt, maxdtf, n ? sumdt / n : 0
	printf "  column mismatches:"
	for (c in miss) printf " %s=%d", c, miss[c]
	printf "\n"
}' "$TMP/ours.af" "$TMP/golden.af"
