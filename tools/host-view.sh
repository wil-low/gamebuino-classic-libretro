#!/bin/sh
# GBUC — host preview (dev tool)
#
# MIT — Gamebuino Classic (GBUC) libretro core, Copyright (c) 2026 Andrii Ivushkin.
# See LICENSE, NOTICE, THIRD-PARTY.md.
#
# Renders the M0 test card on the *host* by driving build/gbuc_libretro.so
# through tests/hostview (dlopen), then encodes the frames with ffmpeg.
# This is the pre-device eyeball for plan.md §9 M0 acceptance: the 84x48 card,
# the frame counter, the sweep bar, the key indicators, the 1 s progress strip
# and the core-options switch. It ships nothing and gates nothing.
#
# usage: tools/host-view.sh [-n frames] [-r rom.hex] [-s scale] [--gif] [--play]
#                           [--opts k=v;k=v] [--opts2 k=v;k=v] [--switch-frame N]
#                           [--core-options 2|1|0]
set -eu
export LC_ALL=C

cd "$(dirname "$0")/.."

FRAMES=240
ROM=tests/games/blocks.hex
SCALE=8
GIF=0
PLAY=0
OPTS1=""
OPTS2=""
SWITCH=""
COREOPTS=""

while [ $# -gt 0 ]; do
	case "$1" in
	-n) FRAMES="$2"; shift 2 ;;
	-r) ROM="$2"; shift 2 ;;
	-s) SCALE="$2"; shift 2 ;;
	--gif) GIF=1; shift ;;
	--play) PLAY=1; shift ;;
	--opts) OPTS1="$2"; shift 2 ;;
	--opts2) OPTS2="$2"; shift 2 ;;
	--switch-frame) SWITCH="$2"; shift 2 ;;
	--core-options) COREOPTS="$2"; shift 2 ;;
	-h|--help)
		cat <<'EOF'
usage: tools/host-view.sh [-n frames] [-r rom.hex] [-s scale] [--gif] [--play]
                          [--opts k=v;k=v] [--opts2 k=v;k=v] [--switch-frame N]
                          [--core-options 2|1|0]
  -n  frames to render (default 240)      -r  ROM (default tests/games/blocks.hex)
  -s  pixel scale for the output (default 8)
  --gif  also write out/hostview/gbuc.gif  --play  open the MP4 with ffplay
  --opts/--opts2  core option sets; --opts2 is applied at --switch-frame N, which
                  exercises the SET_CORE_OPTIONS / GET_VARIABLE(_UPDATE) path
  --core-options  core options API version the frontend reports (default 2).
                  Use 1 and 0 to exercise the SET_CORE_OPTIONS / SET_VARIABLES
                  registration paths a real frontend picks; hostview prints the
                  option list and complains when the core registers none

The card's 7 key indicators are driven by a scripted sequence of 12 frames (0.2 s) per
key (A first, to start the game, then UP DOWN LEFT RIGHT A B C), so a full cycle is
120 frames = 2 s at the core's 60 fps: -n 240 covers it twice, and a shorter clip
only shows the first few boxes - that is the clip length, not a core bug. Your player's control bar also
sits exactly on the indicator row - move the mouse off the picture to read it.
EOF
		exit 0 ;;
	*) echo "host-view: unknown argument: $1" >&2; exit 2 ;;
	esac
done

command -v ffmpeg >/dev/null 2>&1 || { echo "host-view: ffmpeg not installed" >&2; exit 1; }

[ -f "$ROM" ] || { echo "host-view: $ROM missing; running tests/run-tests.sh to stage the corpus"; ./tests/run-tests.sh >/dev/null; }
[ -f build/gbuc_libretro.so ] || make -j"$(nproc)"
make -s hostview

OUT=out/hostview
rm -rf "$OUT"
mkdir -p "$OUT/frames"

ARGS=""
[ -n "$OPTS1" ] && ARGS="--opts $OPTS1"
[ -n "$OPTS2" ] && ARGS="$ARGS --opts2 $OPTS2"
[ -n "$SWITCH" ] && ARGS="$ARGS --switch-frame $SWITCH"
[ -n "$COREOPTS" ] && ARGS="$ARGS --core-options $COREOPTS"

# shellcheck disable=SC2086
./tests/hostview build/gbuc_libretro.so "$ROM" "$FRAMES" "$OUT/frames" "$SCALE" $ARGS

ffmpeg -hide_banner -loglevel error -y -framerate 60 -i "$OUT/frames/f%04d.ppm" \
	-vf "scale=trunc(iw/2)*2:trunc(ih/2)*2:flags=neighbor" -pix_fmt yuv420p \
	"$OUT/gbuc.mp4"
echo "video: $OUT/gbuc.mp4"

if [ "$GIF" = 1 ]; then
	ffmpeg -hide_banner -loglevel error -y -framerate 60 -i "$OUT/frames/f%04d.ppm" \
		-vf "fps=15,scale=trunc(iw/2)*2:trunc(ih/2)*2:flags=neighbor,split[a][b];[a]palettegen[p];[b][p]paletteuse" \
		"$OUT/gbuc.gif"
	echo "gif:   $OUT/gbuc.gif"
fi

if [ "$PLAY" = 1 ]; then
	if [ -z "${DISPLAY:-}" ]; then
		echo "host-view: no DISPLAY; play the video yourself: $OUT/gbuc.mp4"
	else
		echo "playing (q to quit)"
		ffplay -hide_banner -loglevel quiet -autoexit -window_title "GBUC M0 test card" "$OUT/gbuc.mp4"
	fi
fi
