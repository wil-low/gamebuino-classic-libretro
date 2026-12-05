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
# Usage — every parameter is a FLAG; the image is `--output`, never a bare positional
# (owner's rule of 2026-12-05: "add --output param with resulting image filename",
# "don't use free param IMAGE or IMG"):
#
#   tools/mksdimg.sh                                   # -> Saves/GBUC/SDCARD.IMG + HELLO.TXT
#   tools/mksdimg.sh --output PATH.IMG                 # the same image at any path
#   tools/mksdimg.sh --output PATH.IMG --files A B     # create + copy A and B in
#   tools/mksdimg.sh --output PATH.IMG --add --files A # copy A into an EXISTING image
#   tools/mksdimg.sh --output PATH.IMG --import DIR    # every regular file of DIR into the
#                                                      # image (created first if missing);
#                                                      # --overwrite replaces a card file that
#                                                      # exists, without it it is SKIPPED
#   tools/mksdimg.sh --output PATH.IMG --new           # REBUILD an existing image (wipe +
#                                                      # format + seed); without --new an
#                                                      # existing image is never reformatted
#   tools/mksdimg.sh --output PATH.IMG --ls            # list an image (the sd-ls leg)
#   tools/mksdimg.sh --output PATH.IMG --cat NAME      # print one card file
#   tools/mksdimg.sh --output PATH.IMG --fill NAME=TEXT ...   # seed lines into card files
#                                                      # one word per TEXT (a pair with a
#                                                      # space is refused: the shell split it)
#
# The mtools family (mformat/mcopy/mdir/minfo) works on a raw image via `-i IMAGE ::`
# (no loop device, no root): mtools 4.0.49 on this host.

set -e

HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/.." && pwd)
DEFAULT="$ROOT/Saves/GBUC/SDCARD.IMG"

MBLOCKS=16384            # 8 MiB, sd.h GBUC_SD_BLOCKS
MBYTES=$((MBLOCKS * 512))
CLUSTER=$((2 * 512))     # 2 sectors/cluster, the FAT16 geometry the header explains
SEED_NAME=HELLO.TXT
SEED_TEXT="GBUC read-only SD test $(date -u '+%Y-%m-%dT%H:%M:%SZ')"

MODE=create
NEW=0
OUT=""
FILES=""
FILLS=""
IMPORT=""
NAME=""
OVERWRITE=0

if [ ! -w "$ROOT" ]; then
	echo "repo root $ROOT is not writable" >&2
	exit 1
fi

# --- args ---------------------------------------------------------------------
# Flags consume their own value; --files/--fill/--add take a LIST and stop at the next
# flag, so a list can sit anywhere in the command line.
while [ $# -gt 0 ]; do
	case "$1" in
	--output)
		[ $# -ge 2 ] || { echo "--output needs a filename" >&2; exit 1; }
		OUT="$2"; shift 2 ;;
	--import)
		[ $# -ge 2 ] || { echo "--import needs a folder" >&2; exit 1; }
		IMPORT="$2"; shift 2 ;;
	--files)
		shift
		while [ $# -gt 0 ] && [ "${1#-}" = "$1" ]; do FILES="$FILES $1"; shift; done ;;
	--fill)
		MODE=fill; shift
		while [ $# -gt 0 ] && [ "${1#-}" = "$1" ]; do FILLS="$FILLS $1"; shift; done ;;
	--add)
		MODE=copy; shift ;;
	--new)
		NEW=1; shift ;;
	--ls)
		MODE=ls; shift ;;
	--cat)
		[ $# -ge 2 ] || { echo "--cat needs a card file name" >&2; exit 1; }
		MODE=cat; NAME="$2"; shift 2 ;;
	--overwrite)
		OVERWRITE=1; shift ;;
	-)
		echo "unknown flag: $1 (see the usage block in this file)" >&2; exit 1 ;;
	*)
		echo "no bare positional arguments (the image is --output): stray '$1'" >&2
		exit 1 ;;
	esac
done

IMAGE=${OUT:-$DEFAULT}

for T in mformat mcopy mdir minfo; do
	command -v "$T" >/dev/null 2>&1 || {
		echo "missing tool: $T (Debian/Ubuntu: apt install mtools, Fedora: dnf install mtools)" >&2
		exit 1
	}
done

# --- listing legs -------------------------------------------------------------
if [ "$MODE" = ls ]; then
	[ -f "$IMAGE" ] || { echo "no image: $IMAGE" >&2; exit 1; }
	echo "== $IMAGE"
	minfo -i "$IMAGE" :: 2>/dev/null |
		sed -n 's/^\(sectors per track\|heads\|cylinders\|cluster size\|fats\|max available root directory slots\): */  \1: /p' || true
	mdir -i "$IMAGE" -f ::
	exit 0
fi

if [ "$MODE" = cat ]; then
	[ -f "$IMAGE" ] || { echo "no image: $IMAGE" >&2; exit 1; }
	rm -f /tmp/gbuc-sd-cat
	# Target with no `::` prefix = the HOST file: mtools decides direction by the prefix,
	# so `::$NAME` is the card side and /tmp/... is the host side (one copy, no round trip).
	mcopy -i "$IMAGE" "::$NAME" /tmp/gbuc-sd-cat
	cat /tmp/gbuc-sd-cat
	rm -f /tmp/gbuc-sd-cat
	exit 0
fi

if [ "$MODE" = fill ]; then
	[ -f "$IMAGE" ] || { echo "no image: $IMAGE" >&2; exit 1; }
	for PAIR in $FILLS; do
		case "$PAIR" in
		*=*) : ;;
		*) echo "--fill takes NAME=TEXT pairs (got: $PAIR)" >&2; exit 1 ;;
		esac
		FN=${PAIR%%=*}; TXT=${PAIR#*=}
		printf '%s\n' "$TXT" > "/tmp/gbuc-sd-$FN"
		mcopy -i "$IMAGE" -o "/tmp/gbuc-sd-$FN" "::$FN"
		rm -f "/tmp/gbuc-sd-$FN"
		echo "  wrote $FN: $TXT"
	done
	mdir -i "$IMAGE" -f ::
	exit 0
fi

# --- the card name of a host file (8+3, the device's own limit, plan.md §12 OD-19) ---
# Upper case; '-', '_' and '!' are KEPT, every other character outside [A-Z0-9] folds to
# '_'; the stem is cut to 8, the extension to 3 (the extension is what follows the LAST
# dot). Nothing is ever *dropped*: a dropped character silently renames the game, and the
# LOADER opens cards by name (plan.md §12 OD-19). Measured on the corpus of
# ~/Arduino/hex: B-RALLY.DAT stays B-RALLY.DAT; the old fold dropped the '-' and the card
# got BRALLY.DAT, which no name on the host matches.
#   B-RALLY.DAT                  -> B-RALLY.DAT
#   B-Rally_SimbuinoVersion.hex  -> B-RALLY_.HEX
#   AttoTracker-binary.zip       -> ATTOTRAC.ZIP
#   my game (v2).hex             -> MY_GAME_.HEX
card_name() {
	BN=$(basename "$1" | tr '[:lower:]' '[:upper:]')
	BN=$(printf '%s' "$BN" | sed 's|[^A-Z0-9._!-]|_|g')
	if [ "$BN" = "${BN%.*}" ]; then
		STEM="$BN"; EXT=""
	else
		STEM="${BN%.*}"; EXT="${BN##*.}"
	fi
	STEM=$(printf '%s' "$STEM" | sed 's|[^A-Z0-9_!-]||g' | cut -c1-8)
	EXT=$(printf '%s' "$EXT"  | sed 's|[^A-Z0-9_!-]||g' | cut -c1-3)
	[ -n "$STEM" ] || STEM="FILE"
	if [ -n "$EXT" ]; then printf '%s.%s' "$STEM" "$EXT"; else printf '%s' "$STEM"; fi
}

# A FAT16 8+3 name is 1-8 characters from [A-Z0-9-_!] starting with a letter or digit, plus a
# 1-3 character extension of the same shape. name_ok is checked on every card name this tool
# writes; a name that cannot be expressed is a refusal, never a silent rename.
name_ok() {
	case "$1" in
	*.*) NAME_STEM=${1%.*}; NAME_EXT=${1##*.} ;;
	*)   NAME_STEM=$1; NAME_EXT="" ;;
	esac
	printf '%s' "$NAME_STEM" | grep -Eq '^[A-Z0-9][A-Z0-9_!-]{0,7}$' || return 1
	[ -z "$NAME_EXT" ] && return 0
	printf '%s' "$NAME_EXT" | grep -Eq '^[A-Z0-9][A-Z0-9_!-]{0,2}$'
}

# Is NAME already a card entry? (mdir exits non-zero on a missing file; the count is the answer)
card_exists() {
	if mdir -i "$IMAGE" -f "::/$1" >/dev/null 2>&1; then printf '1'; else printf '0'; fi
}

card_free() {
	mdir -i "$IMAGE" :: 2>/dev/null | grep 'bytes free' | tr -dc '0-9' | tail -1
}

# --- the create leg -----------------------------------------------------------
# The rule that protects a card someone already filled in: an image is created when it does
# NOT exist, and only `--new` rebuilds one that does. `--add` never creates (it refuses
# instead), so there is no way to wipe a card by accident. (Measured the hard way: the first
# version of --import inherited MODE=create and reformatted the image on every import, which
# is why the exists/skip leg reported nothing to skip.)
if [ "$MODE" != copy ] && { [ ! -f "$IMAGE" ] || [ "$NEW" = 1 ]; }; then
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
	echo "no image: $IMAGE (--add needs an existing image; drop it to create one)" >&2
	exit 1
fi

# --- the copy leg: named host files into the card -----------------------------
for F in $FILES; do
	[ -f "$F" ] || { echo "not a file: $F" >&2; exit 1; }
	CN=$(card_name "$F")
	name_ok "$CN" || { echo "not a FAT16 8+3 card name: $F -> $CN (rename it on the host)" >&2; exit 1; }
	EXISTS=$(card_exists "$CN")
	if [ "$EXISTS" = 1 ] && [ "$OVERWRITE" -ne 1 ]; then
		echo "  skip (exists) :/$CN  <- $F   # --overwrite replaces it"
		continue
	fi
	mcopy -i "$IMAGE" -o "$F" "::$CN"
	echo "  copied $F -> :/$CN"
done

# --- the import leg: a folder of host files into the card --------------------
# Three ways this can go wrong, and all three are measured BEFORE any write, because a
# half-imported card is worse than a refused import:
#   names:  the card speaks 8+3 (plan.md §12 OD-19 is the same limit on the device side), so
#           two host files can map to ONE card name (LONGNAME-ONE.TXT and LONGNAME-TWO.TXT
#           are both LONGNAM.TXT). That is a REFUSAL naming the pair, never a silent
#           overwrite: the core never writes the card and neither does this tool by default.
#   slots:  the root directory has 512 entries (minfo's "max available root directory slots").
#   space:  8 MiB minus the FAT/root overhead; the number is mdir's own "bytes free", and
#           each file is rounded UP to a cluster (1024 B), because that is what FAT16 charges.
if [ -n "$IMPORT" ]; then
	[ -d "$IMPORT" ] || { echo "not a folder: $IMPORT" >&2; exit 1; }

	FREE=$(card_free)
	SLOTS=$(minfo -i "$IMAGE" :: 2>/dev/null |
		sed -n 's/^max available root directory slots: *\([0-9]*\).*/\1/p')
	USED=$(mdir -i "$IMAGE" -f :: 2>/dev/null | sed -n 's/^ *[0-9]* *file *//p' |
		sed -n 's/^\([0-9]*\).*/\1/p' | head -1)
	SLOTS=${SLOTS:-512}; USED=${USED:-0}

	NEED=0; COUNT=0
	MAP=$(mktemp); TMPMAP=$(mktemp); BAD=$(mktemp)
	for F in "$IMPORT"/*; do
		[ -f "$F" ] || continue
		FSZ=$(stat -c%s "$F")
		NEED=$((NEED + ((FSZ + CLUSTER - 1) / CLUSTER) * CLUSTER))
		COUNT=$((COUNT + 1))
		CN=$(card_name "$F")
		name_ok "$CN" || printf '%s -> %s\n' "$F" "$CN" >> "$BAD"
		printf '%s\t%s\t%s\n' "$F" "$CN" "$(card_exists "$CN")" >> "$MAP"
	done

	[ "$COUNT" -gt 0 ] || { echo "no regular file in $IMPORT: nothing to import" >&2;
		rm -f "$MAP" "$TMPMAP" "$BAD"; exit 1; }

	if [ -s "$BAD" ]; then
		echo "--import REFUSED: these host files have no FAT16 8+3 name on the card" >&2
		sed 's/^/  /' "$BAD" >&2
		echo "  (stem 1-8 of [A-Z0-9-_!] starting with a letter or digit, extension 1-3 of the" >&2
		echo "   same shape; see the header). Rename on the host and run again." >&2
		rm -f "$MAP" "$TMPMAP" "$BAD"; exit 1
	fi

	DUPES=$(cut -f2 "$MAP" | sort | uniq -d)
	if [ -n "$DUPES" ]; then
		echo "--import REFUSED: these card names are claimed by more than one host file" >&2
		for D in $DUPES; do
			awk -F'\t' -v n="$D" '$2==n {print "  " $1 " -> " $2}' "$MAP" >&2
		done
		echo "  rename the host files (the card speaks 8+3, see the header) and run again" >&2
		rm -f "$MAP" "$TMPMAP" "$BAD"
		exit 1
	fi

	if [ $((USED + COUNT)) -gt "$SLOTS" ]; then
		echo "--import REFUSED: $USED card entries + $COUNT to import > $SLOTS root slots" >&2
		rm -f "$MAP" "$TMPMAP" "$BAD"; exit 1
	fi
	if [ -n "$FREE" ] && [ "$NEED" -gt "$FREE" ]; then
		echo "--import REFUSED: $COUNT files need $NEED bytes (cluster-rounded), the card has $FREE free" >&2
		rm -f "$MAP" "$TMPMAP" "$BAD"; exit 1
	fi

	echo "== importing $COUNT file(s), $NEED bytes cluster-rounded (free was ${FREE:-?}), into $IMAGE"
	while IFS='	' read -r F CN EXISTS; do
		if [ "$EXISTS" = 1 ]; then
			if [ "$OVERWRITE" = 1 ]; then
				echo "  overwrite :/$CN  <- $(basename "$F")"
			else
				echo "  skip (exists) :/$CN  <- $(basename "$F")   # --overwrite replaces it"
				continue
			fi
		fi
		mcopy -i "$IMAGE" -o "$F" "::$CN"
		echo "  $(basename "$F") -> :/$CN"
	done < "$MAP"
	rm -f "$MAP" "$TMPMAP" "$BAD"

	echo "  free now: $(mdir -i "$IMAGE" :: 2>/dev/null | grep 'bytes free' | sed 's/^ *//')"
	mdir -i "$IMAGE" -f ::
	exit 0
fi

echo "== $IMAGE ($(stat -c%s "$IMAGE") bytes, $(card_free) bytes free)"
mdir -i "$IMAGE" -f ::
