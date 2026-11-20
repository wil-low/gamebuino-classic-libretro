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
mkdir -p "$SAVES_PATH/$EMU_TAG"
mkdir -p "$CHEATS_PATH/$EMU_TAG"
# EEPROM files land in $SAVES_PATH/$EMU_TAG/GBUC/<rom>.eeprom (plan.md §6.6);
# minarch reports $BIOS_PATH/$EMU_TAG as the core's system directory.
mkdir -p "$SAVES_PATH/$EMU_TAG/GBUC"

HOME="$USERDATA_PATH"
cd "$HOME"
minarch.elf "$CORES_PATH/${EMU_EXE}_libretro.so" "$ROM" > "$LOGS_PATH/$EMU_TAG.txt" 2>&1
