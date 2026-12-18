#!/bin/sh
# GBUC — assemble the NextUI pak and pack it as out/nextui.gbuc.<platform>.pakz
#
# MIT — Gamebuino Classic (GBUC) libretro core, Copyright (c) 2026 Andrii Ivushkin.
# See LICENSE, NOTICE, THIRD-PARTY.md.
#
# plan.md §7 packaging contract. The .pakz is an SD-root zip NextUI's boot script
# unzips onto /mnt/SDCARD: Emus/tg5040/GBUC.pak/{launch.sh,gbuc_libretro.so,
# default.cfg} + Roms/Gamebuino Classic (GBUC)/*.hex + Bios/GBUC/ (empty by design,
# plan.md §12 OD-11: the core reads no bootloader file).
# The core lives INSIDE the pak: .system/cores is wiped on every NextUI update,
# pak-local cores survive (plan.md §7, turns #4/#17).
#
# Usage: ./make-pakz.sh [tg5040|tg5050|h700|my355|cross_all]
#   cross_all = every supported platform: one .pakz per platform (nextui.gbuc.<platform>.pakz)
#   PLUS the combined multi-platform archive out/nextui.gbuc.all.pakz that publish.sh ships
#   (build each core first: make cross_all).
set -e

PLATFORM="${1:-tg5040}"
CROSS_PLATFORMS="tg5040 tg5050 my355 h700"
HERE="$(cd "$(dirname "$0")" && pwd)"
case " $CROSS_PLATFORMS cross_all " in
	*" $PLATFORM "*) ;;
	*) echo "unknown platform '$PLATFORM' (use: $CROSS_PLATFORMS cross_all)" >&2; exit 1 ;;
esac
DIST="$HERE/dist"
OUT="$HERE/out"
TAG=GBUC
EXE=gbuc
PAK="Emus/$PLATFORM/$TAG.pak"
NAME="nextui.$EXE.$PLATFORM"
CROSS="$HERE/build/cross/$PLATFORM/$EXE"_libretro.so
ROMS="Roms/Gamebuino Classic ($TAG)"
# plan.md §12 **OD-19** (owner, 2026-11-28) + **OD-29** (owner, 2026-12-18): the pak ships samples,
# renamed to 8+3 (DOS) names — the device's rom names are 8+3, and the corpus sources are longer than
# that (`braverats.ino` = 13 chars, `moumou.ino` = 10). Format: <source>:<shipped name>; a source
# containing '/' is a path (`~` expanded), any other source is read from tests/games/ — the §10.4
# corpus dir. TOP_CAP.HEX (OD-29) is the third sample: the owner's own Gamebuino port of Top Cap,
# read from its build output (the same outside-the-repo sourcing as the corpus pair), with
# GBUC_TOPCAP_HEX as the override.
# The §10.4 gate corpus is UNCHANGED (5 titles + 101STARS stay the measuring stick) — samples are
# not gate subjects. blocks/a2k/sndfx are not shipped (a2k's pre-R2 wiring caveat in
# README.md goes with it — see plan.md §10.4 for the fact itself).
TOPCAP_HEX="${GBUC_TOPCAP_HEX:-$HOME/prj/top_cap/src/gamebuino/bin/TOP_CAP.HEX}"
SHIPSPECS="braverats.ino.hex:BRAVERAT.HEX moumou.ino.hex:MOUMOU.HEX $TOPCAP_HEX:TOP_CAP.HEX"

if [ "$PLATFORM" = cross_all ]; then
	for p in $CROSS_PLATFORMS; do "$HERE/make-pakz.sh" "$p" || exit 1; done
	# Combined multi-platform archive — the publishing shape (plan.md §13, 2026-12-04; the arduboy
	# model in doc/publishing.md Part 2: ONE release asset, platforms list, Emus/<platform>/GBUC.pak
	# for every target). A .pakz unzips at the SD root, so each device picks up its own Emus dir.
	# The per-platform staging above is what gets zipped; nothing new is built here.
	PAKS=""
	for p in $CROSS_PLATFORMS; do PAKS="$PAKS Emus/$p/$TAG.pak"; done
	cd "$DIST"
	rm -f "$OUT/nextui.gbuc.all.pakz"
	# shellcheck disable=SC2086  # PAKS is a word-separated list of relative paths, by design
	zip -rX -q "$OUT/nextui.gbuc.all.pakz" $PAKS "$ROMS" "Bios/$TAG"
	echo
	echo "wrote $OUT/nextui.gbuc.all.pakz (all platforms in one archive)"
	unzip -Z -l "$OUT/nextui.gbuc.all.pakz"
	exit 0
fi

# --- gate: the cross core must exist and pass the §8 audits
[ -f "$CROSS" ] || {
	echo "no cross core: $CROSS" >&2
	echo "run ./build.sh $PLATFORM first (plan.md §8)" >&2
	exit 1
}
"$HERE/tools/audit-so.sh" "$CROSS" 2.17

# --- gate: sample games come from tests/games (tests/run-tests.sh copies them; they are
# third-party binaries and are not committed, plan.md §10.4), staged under their §12 OD-19 names
mkdir -p "$DIST/$ROMS"
SHIP=""
for spec in $SHIPSPECS; do
	src="${spec%%:*}"; dst="${spec##*:}"
	case "$src" in
		*/*)   # a path (OD-29: the TOP_CAP build output); ~ expands
			case "$src" in "~"*) src="$HOME${src#\~}" ;; esac
			;;
		*)     src="$HERE/tests/games/$src" ;;   # the §10.4 corpus dir
	esac
	if [ ! -s "$src" ]; then
		echo "missing sample $src; run ./tests/run-tests.sh first (GBUC_TOPCAP_HEX for TOP_CAP.HEX)" >&2
		exit 1
	fi
	cp -f "$src" "$DIST/$ROMS/$dst"
	SHIP="$SHIP $dst"
done

# --- stage the pak
mkdir -p "$DIST/$PAK" "$DIST/Bios/$TAG"   # plan.md §12 OD-11: the core reads NOTHING here -
# the directory is the pak's convention only, the loader file it once invited is out of scope
# plan.md §7 contract files: the tracked payload pair pak/{launch.sh,default.cfg} (moved out of the
# staging tree on 2026-12-04 so dist/ is 100 % artifacts; publish.sh gate 5 diffs the payload
# against exactly those). Every platform's pak — tg5040 included — is staged from this ONE source.
PAK_SRC="$HERE/pak"
cp -f "$PAK_SRC/launch.sh" "$PAK_SRC/default.cfg" "$DIST/$PAK/"
cp "$CROSS" "$DIST/$PAK/${EXE}_libretro.so"
chmod 755 "$DIST/$PAK/launch.sh"
chmod 644 "$DIST/$PAK/${EXE}_libretro.so" "$DIST/$PAK/default.cfg"

# NO README.txt in the pak (owner ruling 2026-12-04): the install text lives in the core README
# and in the storefront README of the publishing repo; nothing is staged next to the core. The
# cleanup loop below deletes any README.txt left over from the older staging shape.

# --- gate: the pak carries exactly the plan.md §7 contract, nothing else.
# A device log copied next to the core for inspection used to ride along into the
# .pakz (2026-11-21: dist/.../GBUC.pak/GBUC.txt, 4 KB of minarch log, shipped to the
# user's SD card). Anything not on this list is deleted from the staging dir.
for f in "$DIST/$PAK"/*; do
	case "$(basename "$f")" in
		launch.sh|default.cfg|${EXE}_libretro.so) ;;
		*) echo "removing non-contract pak file: $f" >&2; rm -rf "$f" ;;
	esac
done

# --- same rule for the rom staging dir (§12 OD-19 + OD-29: 8+3 names, three titles). Without this a
# previously staged sample (blocks.hex, a2k.hex, sndfx.ino.hex, braverats.ino.hex,
# moumou.ino.hex) rides along in the next .pakz forever.
for f in "$DIST/$ROMS"/*; do
	case " $SHIP " in
		*" $(basename "$f") "*) ;;   # in the §12 OD-19 ship list
		*) echo "removing non-contract rom: $f" >&2; rm -f "$f" ;;
	esac
done

# --- pack (zip keeps the unix exec bit; -X drops extra attributes)
mkdir -p "$OUT"
rm -f "$OUT/$NAME.pakz"
cd "$DIST"
zip -rX -q "$OUT/$NAME.pakz" \
	"$PAK" \
	"$ROMS" \
	"Bios/$TAG"

echo
echo "wrote $OUT/$NAME.pakz"
unzip -Z -l "$OUT/$NAME.pakz"
echo
echo "install: copy the .pakz to the SD card root and reboot (plan.md §7)."
