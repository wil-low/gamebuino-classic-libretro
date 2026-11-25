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
