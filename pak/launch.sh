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
# <save dir>/<rom basename>.SAV (plan.md §6.6 — the extension is the legacy loader's own
# convention, legacy.gamebuino.com/Memory, adopted 2026-11-29). On tg5040 minarch reports the save
# directory as $SAVES_PATH/$EMU_TAG (measured: "save dir: /mnt/SDCARD/Saves/GBUC") and the
# system directory as $BIOS_PATH/$EMU_TAG — so NO extra subdirectory belongs here.
mkdir -p "$SAVES_PATH/$EMU_TAG"

HOME="$USERDATA_PATH"
cd "$HOME"
minarch.elf "$CORES_PATH/${EMU_EXE}_libretro.so" "$ROM" > "$LOGS_PATH/$EMU_TAG.txt" 2>&1
EXIT_CODE=$?

# plan.md §12 OD-11 (ratified 2026-11-26): GBUC ships and reads **no** bootloader, so there is
# no LOADER file to ask the user for and no pre-launch BIOS check here. The core answers the
# library's loader call at flash word 0x3FFE with its own ret (the machine's own default,
# GBUC_LOADER_SHIM=1 in src/board.h - not a core option since §12 OD-14, 2026-11-30; the library's
# own "no SD card / no LOADER.HEX" case), it is decided per ROM inside the core, and the core
# never logs "GBUC: loader: missing" - so the post-run show.elf sentence this script used to
# print is gone with it. Game switching is the frontend's job: pick another .hex from the
# frontend's own file list.

exit $EXIT_CODE
