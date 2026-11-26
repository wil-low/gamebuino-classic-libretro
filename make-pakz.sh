#!/bin/sh
# GBUC — assemble the NextUI pak and pack it as out/nextui.gbuc.tg5040.pakz
#
# MIT — Gamebuino Classic (GBUC) libretro core contributors, 2026.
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
# plan.md §7: the sample set IS the corpus (plan.md §10.4, minus the title that is
# not a working app). a2k.hex ships with a caveat the README states: it drives its LCD
# lines on PC3/PC4/PC5 (pre-R2 wiring), so on the frozen plan.md §2 pin map it runs
# without a picture.
SAMPLES="blocks.hex a2k.hex braverats.ino.hex moumou.ino.hex sndfx.ino.hex"

# --- gate: the cross core must exist and pass the §8 audits
[ -f "$CROSS" ] || {
	echo "no cross core: $CROSS" >&2
	echo "run ./build-tg5040.sh $PLATFORM first (plan.md §8)" >&2
	exit 1
}
"$HERE/tools/audit-so.sh" "$CROSS" 2.17

# --- gate: sample games come from tests/games (tests/run-tests.sh copies them;
# they are third-party binaries and are not committed, plan.md §10.4)
mkdir -p "$DIST/$ROMS"
for g in $SAMPLES; do
	if [ ! -s "$HERE/tests/games/$g" ]; then
		echo "missing sample $HERE/tests/games/$g; run ./tests/run-tests.sh first" >&2
		exit 1
	fi
	cp -f "$HERE/tests/games/$g" "$DIST/$ROMS/$g"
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
