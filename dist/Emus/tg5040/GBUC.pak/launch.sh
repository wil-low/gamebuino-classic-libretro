#!/bin/sh

# Gamebuino Classic (GBUC) pak — libretro core, plan.md §7
#
# The core is bundled INSIDE the pak on purpose: NextUI wipes .system/cores on
# every update, and pak-local cores survive (turns #4/#17).
#
# NextUI calls this as: launch.sh "<rom path>"
EMU_EXE=gbuc
CORES_PATH=$(dirname "$0")

###############################

EMU_TAG=$(basename "$(dirname "$0")" .pak)
ROM="$1"

mkdir -p "$BIOS_PATH/$EMU_TAG"
mkdir -p "$CHEATS_PATH/$EMU_TAG"
# The core writes its EEPROM file into the save directory minarch reports, as
# <save dir>/<rom basename>.eeprom (plan.md §6.6). On tg5040 minarch reports the save
# directory as $SAVES_PATH/$EMU_TAG (measured: "save dir: /mnt/SDCARD/Saves/GBUC") and the
# system directory as $BIOS_PATH/$EMU_TAG — so NO extra subdirectory belongs here.
mkdir -p "$SAVES_PATH/$EMU_TAG"

HOME="$USERDATA_PATH"
cd "$HOME"
minarch.elf "$CORES_PATH/${EMU_EXE}_libretro.so" "$ROM" > "$LOGS_PATH/$EMU_TAG.txt" 2>&1
EXIT_CODE=$?

# plan.md §12 OD-10: the Gamebuino LOADER is the user's own file - GBUC ships no byte of
# the GPL-2.0+ image. The CORE decides per ROM (measured 2026-11-28: blocks (byte 0x1CD0),
# a2k (0x1774) and 101STARS (0x471A) carry the ldi/ldi/icall to flash word 0x3FFE;
# braverats and sndfx do not), so there is deliberately NO pre-launch BIOS check here:
# for braverats it would be pure noise. The core's log line is the evidence, so the
# sentence goes on the panel only after the run, only when the core proved it needed the
# file and did not get it, and only if show.elf exists (its argument shape has never been
# measured on a device - plan.md §9 M4).
if grep -q "GBUC: loader: missing" "$LOGS_PATH/$EMU_TAG.txt" 2>/dev/null; then
	if command -v show.elf >/dev/null 2>&1; then
		show.elf "GBUC: this game calls the Gamebuino LOADER; put gamebuino_boot.hex in Bios/GBUC" 2
	fi
fi

exit $EXIT_CODE
