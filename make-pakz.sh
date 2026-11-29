#!/bin/sh
# GBUC — assemble the NextUI pak and pack it as out/nextui.gbuc.tg5040.pakz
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
# Usage: ./make-pakz.sh [tg5040]
set -e

PLATFORM="${1:-tg5040}"
[ "$PLATFORM" = tg5040 ] || { echo "v1 ships tg5040 only (plan.md §1)" >&2; exit 1; }

HERE="$(cd "$(dirname "$0")" && pwd)"
DIST="$HERE/dist"
OUT="$HERE/out"
TAG=GBUC
EXE=gbuc
PAK="Emus/$PLATFORM/$TAG.pak"
NAME="nextui.$EXE.$PLATFORM"
CROSS="$HERE/build/cross/$PLATFORM/$EXE"_libretro.so
ROMS="Roms/Gamebuino Classic ($TAG)"
# plan.md §12 **OD-19** (owner, 2026-11-28): the pak ships **two** samples, renamed to 8+3
# (DOS) names — the device's rom names are 8+3, and the corpus sources are longer than that
# (`braverats.ino` = 13 chars, `moumou.ino` = 10). Format: <source in tests/games>:<shipped name>.
# The §10.4 gate corpus is UNCHANGED (5 titles + 101STARS stay the measuring stick); only the
# shipped sample set shrank. blocks/a2k/sndfx are not shipped (a2k's pre-R2 wiring caveat in
# README.md goes with it — see plan.md §10.4 for the fact itself).
SHIPSPECS="braverats.ino.hex:BRAVERAT.HEX moumou.ino.hex:MOUMOU.HEX"

# --- gate: the cross core must exist and pass the §8 audits
[ -f "$CROSS" ] || {
	echo "no cross core: $CROSS" >&2
	echo "run ./build-tg5040.sh $PLATFORM first (plan.md §8)" >&2
	exit 1
}
"$HERE/tools/audit-so.sh" "$CROSS" 2.17

# --- gate: sample games come from tests/games (tests/run-tests.sh copies them; they are
# third-party binaries and are not committed, plan.md §10.4), staged under their §12 OD-19 names
mkdir -p "$DIST/$ROMS"
SHIP=""
for spec in $SHIPSPECS; do
	src="${spec%%:*}"; dst="${spec##*:}"
	if [ ! -s "$HERE/tests/games/$src" ]; then
		echo "missing sample $HERE/tests/games/$src; run ./tests/run-tests.sh first" >&2
		exit 1
	fi
	cp -f "$HERE/tests/games/$src" "$DIST/$ROMS/$dst"
	SHIP="$SHIP $dst"
done

# --- stage the pak
mkdir -p "$DIST/$PAK" "$DIST/Bios/$TAG"   # plan.md §12 OD-11: the core reads NOTHING here -
# the directory is the pak's convention only, the loader file it once invited is out of scope
cp "$CROSS" "$DIST/$PAK/${EXE}_libretro.so"
chmod 755 "$DIST/$PAK/launch.sh"
chmod 644 "$DIST/$PAK/${EXE}_libretro.so" "$DIST/$PAK/default.cfg"

# pak-local README: the install section of README.md, so the caveats travel
# with the pak and are readable on the device.
sed -n '/^<!-- BEGIN INSTALL -->$/,/^<!-- END INSTALL -->$/p' "$HERE/README.md" \
	| grep -v '^<!--' > "$DIST/$PAK/README.txt"
[ -s "$DIST/$PAK/README.txt" ] || { echo "README.md install section is empty" >&2; exit 1; }

# --- gate: the pak carries exactly the plan.md §7 contract, nothing else.
# A device log copied next to the core for inspection used to ride along into the
# .pakz (2026-11-21: dist/.../GBUC.pak/GBUC.txt, 4 KB of minarch log, shipped to the
# user's SD card). Anything not on this list is deleted from the staging dir.
for f in "$DIST/$PAK"/*; do
	case "$(basename "$f")" in
		launch.sh|default.cfg|${EXE}_libretro.so|README.txt) ;;
		*) echo "removing non-contract pak file: $f" >&2; rm -rf "$f" ;;
	esac
done

# --- same rule for the rom staging dir (§12 OD-19: 8+3 names, two titles). Without this a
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
