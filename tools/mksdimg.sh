#!/bin/sh
# GBUC — build the SD card IMAGE the read-only card model reads (plan2-port §4 P4b).
#
# MIT — Gamebuino Classic (GBUC) libretro core, Copyright (c) 2026 Andrii Ivushkin.
# See LICENSE (MIT), NOTICE, THIRD-PARTY.md.
#
# What this is: the host-side seed of the shape doc/sdcard.md settled — ONE shared FAT16
# image per machine, <save dir>/SDCARD.IMG (/mnt/SDCARD/Saves/GBUC/SDCARD.IMG on tg5040,
# the directory plan.md §6.6 measured and launch.sh creates). The core reads 512-byte
# blocks out of it and never writes it (plan.md §2 "no SD writes"); the GUEST owns the
# FAT16, because the console's own card driver is a guest library
# (~/Arduino/libraries/SdFat, the one the 2015 LOADER was built with:
# examples/4.Utilities/Loader/Loader.ino:2 `#include <SdFat.h>`, `:1 const int
# chipSelect = 10` = PB2 = the CS line plan.md §6.7 watches).
#
# Geometry, measured against that driver (not guessed):
#   8 MiB = 16 384 blocks of 512 B (sd.h's GBUC_SD_BLOCKS), 2 sectors per cluster,
#   2 FATs, 32 root sectors (512 entries). SdVolume::init (~/Arduino/libraries/SdFat/
#   SdVolume.cpp:528-588) computes the cluster count the SAME way and picks the FAT type
#   from it: 4085..65524 clusters is FAT16.
#     - 4 sectors/cluster (mformat's own choice) gives 3961 clusters -> FAT12 -> SdFat's
#       `if (!FAT12_SUPPORT)` REFUSES the card (SdVolume.cpp:580-584, FAT12_SUPPORT is 0
#       in SdFatConfig.h). Measured 2026-12-05, and that is why -c 2 is not optional.
#     - 2 sectors/cluster gives 8144 clusters -> FAT16, accepted.
#
# Usage:
#   tools/mksdimg.sh                       # -> Saves/GBUC/SDCARD.IMG + the seed file
#   tools/mksdimg.sh PATH.IMG              # any target path
#   tools/mksdimg.sh PATH.IMG FILE [FILE]  # image + the host files to copy in
#   tools/mksdimg.sh --add PATH.IMG FILE   # copy FILE into an EXISTING image
#   tools/mksdimg.sh --ls  PATH.IMG        # list an image (the sd-ls leg of doc/sdcard.md)
#   tools/mksdimg.sh --cat PATH.IMG NAME   # print one card file
#   tools/mksdimg.sh --fill NAME=TEXT ...  # seed lines written into the card files
#
# The mtools family (mformat/mcopy/mdir/minfo) works on a raw image via `-i IMAGE ::`
# (no loop device, no root): mtools 4.0.49 on this host.

set -e

HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/.." && pwd)
DEFAULT="$ROOT/Saves/GBUC/SDCARD.IMG"

MBLOCKS=16384            # 8 MiB, sd.h GBUC_SD_BLOCKS
MBYTES=$((MBLOCKS * 512))
SEED_NAME=HELLO.TXT
SEED_TEXT="GBUC read-only SD test $(date -u '+%Y-%m-%dT%H:%M:%SZ')"

MODE=new
IMAGE=""
FILES=""
FILLS=""
NAME=""

if [ ! -w "$ROOT" ]; then
	echo "repo root $ROOT is not writable" >&2
	exit 1
fi

# --- args ---------------------------------------------------------------------
if [ "$1" = "--ls" ]; then MODE=ls; shift; IMAGE="${1:-$DEFAULT}";
elif [ "$1" = "--cat" ]; then MODE=cat; shift; IMAGE="${1:-$DEFAULT}"; NAME="$2";
elif [ "$1" = "--add" ]; then MODE=add; shift; IMAGE="$2"; shift; FILES="$*";
elif [ "$1" = "--fill" ]; then MODE=fill; shift; IMAGE="$2"; shift; FILLS="$*";
else
	IMAGE="${1:-$DEFAULT}"
	FILES="$2"
fi

for T in mformat mcopy mdir minfo; do
	command -v "$T" >/dev/null 2>&1 || {
		echo "missing tool: $T (Debian/Ubuntu: apt install mtools, Fedora: dnf install mtools)" >&2
		exit 1
	}
done

card() { # every mtools call takes the image this way
	echo "-i $IMAGE"
}

# --- listing legs -------------------------------------------------------------
if [ "$MODE" = ls ]; then
	[ -f "$IMAGE" ] || { echo "no image: $IMAGE" >&2; exit 1; }
	echo "== $IMAGE"
	minfo $(card) :: 2>/dev/null | sed -n 's/^\(sectors per cluster\|size\|FAT count\|media status\|volume id\)/  \1/p' || true
	mdir -i "$IMAGE" ::
	exit 0
fi

if [ "$MODE" = cat ]; then
	[ -n "$NAME" ] || { echo "--cat needs a file name" >&2; exit 1; }
	mcopy -i "$IMAGE" "::$NAME" - ::/tmp/gbuc-sd-cat 2>/dev/null
	mcopy -i "$IMAGE" "::$NAME" ::/tmp/gbuc-sd-cat
	cat /tmp/gbuc-sd-cat
	rm -f /tmp/gbuc-sd-cat
	exit 0
fi

if [ "$MODE" = fill ]; then
	for PAIR in $FILLS; do
		FN=${PAIR%%=*}; TXT=${PAIR#*=}
		printf '%s\n' "$TXT" > "/tmp/gbuc-sd-$FN"
		mcopy -i "$IMAGE" -o "/tmp/gbuc-sd-$FN" "::$FN"
		rm -f "/tmp/gbuc-sd-$FN"
		echo "  wrote $FN: $TXT"
	done
	mdir -i "$IMAGE" ::
	exit 0
fi

# --- the create leg -----------------------------------------------------------
if [ "$MODE" = new ]; then
	mkdir -p "$(dirname "$IMAGE")"
	rm -f "$IMAGE"
	echo "== creating $IMAGE: $MBYTES bytes, $MBLOCKS blocks, FAT16, 2 sectors/cluster"
	dd if=/dev/zero of="$IMAGE" bs=1024 count=$((MBYTES / 1024)) status=none
	# -T 16384 = total sectors (mformat refuses -t together with -T), -h/-s the
	# 16384 = 256 tracks x 2 heads x 32 sectors geometry, -c 2 = 2 sectors per cluster
	# (the FAT16 cluster count SdFat v1 needs, header above), -r 32 = 512 root entries.
	mformat -i "$IMAGE" -T $MBLOCKS -h 2 -s 32 -c 2 -r 32 -N 12345678 -v GBUC_SD ::
	printf '%s\n' "$SEED_TEXT" > /tmp/gbuc-sd-seed
	mcopy -i "$IMAGE" -o /tmp/gbuc-sd-seed "::$SEED_NAME"
	rm -f /tmp/gbuc-sd-seed
	echo "  seeded $SEED_NAME: $SEED_TEXT"
fi

if [ ! -f "$IMAGE" ]; then
	echo "no image: $IMAGE (use the create form first)" >&2
	exit 1
fi

# --- the copy leg: host files into the card -----------------------------------
for F in $FILES; do
	[ -f "$F" ] || { echo "not a file: $F" >&2; exit 1; }
	# Card names are 8+3: SdFat v1 opens "NAME.EXT" as given, so keep the plain
	# upper-case 8.3 shape every real Gamebuino file uses (LOADER.HEX, MOUMOU.HEX).
	BN=$(basename "$F" | tr '[:lower:]' '[:upper:]' | sed 's/[^A-Z0-9._-]/_/g')
	mcopy -i "$IMAGE" -o "$F" "::$BN"
	echo "  copied $F -> :/$BN"
done

echo "== $IMAGE ($(stat -c%s "$IMAGE") bytes)"
mdir -i "$IMAGE" ::
