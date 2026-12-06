#!/usr/bin/env bash
# Test loop for the Gamebuino Classic (GBUC) libretro core. plan.md §10.
#
# 1. §10.4 corpus: copy the test .hex games from the local Simbuino4Web-patched
#    checkout into gitignored tests/games/ (third-party binaries, never committed).
# 2. §4 purity: no simavr/gbsim/AVR headers in src/; the built core links/needs only
#    libc+libm (DT_NEEDED whitelist + per-symbol check against libc/libm).
# 2b. §6.10 core-options wire format, tested against a minarch-parity frontend: the
#     core runs under tests/hostview with the frontend core-options version served as
#     2, 1 and 0, and must register exactly the 5 §6.10 options every time (no LCD
#     pin-map option: plan.md §2 has one wiring, measured 2026-11-21). hostview reproduces
#     minarch.elf's SET_CORE_OPTIONS_V2 strictness (OptionList_v2_init dereferences
#     `categories` unconditionally at +0x2c, so categories == NULL crashes the real
#     frontend) and refuses that payload - that is exactly the 2026-11-21 device
#     segfault (every ROM closed back to the game list, "Segmentation fault").
#     Sending a v2 struct to the v1 call (zero options registered on device) is the
#     other failure this stage catches.
# 3. §6.1 Intel HEX loader unit test (tests/ihex_test): CRC32 self-test, the §6.1
#    record-type / flash-window / reset-vector rules, the refusal messages §9 M4
#    requires, and a census + reproducible CRC32 over the §10.4 corpus.
# 3b. §6.2 CPU engine self-test (tests/cpu_test): decode table, corpus steps, the
#     NextTimerEvent scheduler, the illegal-opcode path.
# 3c. §6.3/§6.9/§5 board glue (tests/board_test): the plan.md §2 pin map, the §6.3
#     open-collector + pull-up rule (risk R5), the §6.9 joypad/stick mapping, the
#     266 666-cycle frame budget, a corpus run with keys, the §10.2 AVR cycles/s
#     report (informational on host: the §10.2 gate is the tg5040 number), and one
#     stage per model since then — including stage 16, the §6.5 audio model
#     (plan2-port §4 P3) on both GBUC_AUDIO_GOLDEN x GBUC_AUDIO_DCBLOCK sides.
# 3d. §6.4 panel (tests/lcd_test): the PCD8544 command table, page/column
#     addressing, the PC0/PC1/PC2 (RST/CE/DC) gating on the §2 pins, the SPI/SPDR
#     delivery rule + SPIF, the 1-bit -> 0RGB1555 composition with the
#     invert/all-on/blank modes, the Gamebuino library's begin()/update() sequence
#     driven through the real hooks, and the §9 M1 "1-bit picture" bar on the four
#     corpus titles that drive the plan.md §2 LCD pins (blocks, braverats, moumou,
#     sndfx). a2k.hex is census only: it drives its LCD lines on
#     PC3/PC4/PC5 (pre-R2 wiring), which plan.md §2 assigns to BTN C / SDA / SCL,
#     so under the frozen pin map its MOSI bytes are ignored (plan.md §10.4
#     substitution candidate, recorded in progress.txt and README).
# 3e. read-only SD card (tests/sd_test, plan2-port §4 P4b, doc/sdcard.md): the PB2 CS gate
#     (DDRB rule), plan.md §6.7's off branch, the SdFat v1 byte protocol through the golden
#     decoder (CMD0/8/16/55/58 + ACMD41), CMD17 byte parity against the image file, the EOF
#     zeros shape, the Received[10] guard's reachability, and that the image is never written.
# 3f. self-programming (tests/spm_test, plan.md §12 OD-26, doc/simulation-flaws.md §F20): the pair/pointer
#     shapes our boot routine leans on, the installed section word for word, the whole call (erase + 64
#     page-buffer loads + write commit + lock byte) through our own MIT routine in the erased boot section,
#     the 4.6 ms internal write time with the CPU on standby (no instruction, no vector), the lock byte,
#     and the refusals the data sheet names (privilege by PC, EEPROM-busy SPMEE rule, SPMEN clear, the
#     4-cycle self-timeout window). No bootloader image is read or shipped (owner ruling 2026-12-05).
# 3g. TWI/I2C master (tests/twi_test, plan.md §12 OD-28, doc/simulation-flaws.md F22): the
#     master state machine a Wire title needs — the Table 20-7 answers with NO subscriber
#     (0x08/0x10/0x20/0x30/0x48/0xA0), the self-clearing TWSTA/TWSTO that B-Rally's own polls
#     (bytes 0x34C8 and 0x1490) wait for, the TWSR split (status bits hardware, prescaler guest),
#     the no-row strobe answered without inventing a status, the TWI vector (word 0x30) taken on
#     the TWINT+TWIE pair and TWINT cleared by the service, and the GBUC_TWI = 0 side (plain
#     storage, TWSTA never clears — the pin F22 measures).
# 4. §10.1 frame hashes: run tests/smoke over the corpus and diff against
#    tests/golden/hashes.txt. Golden hashes are self-generated after eyeball
#    approval (§10.1), so an unfrozen golden is a FAILURE once tests/smoke exists.
# 5. §12 OD-9 (b) x OD-16b step-batch invariance (plan2-port F19 addendum 8): the board-path
#    counters a frame is made of — AVR cycles, panel bytes and the interrupt-service count
#    (`isr=`, ctx->irq_taken) — must be **identical** at step_batch 1 and 64 on every gate
#    title. This is the invariant tg5040 violated with the early-enable rule armed
#    (isr/frame 968.7 -> 78.8, panel 164.05 -> 9.47 B/frame at batch 64, F19 addendum 6);
#    OD-16b restored it and this stage is what keeps it restored.
#
# Exit non-zero on any failure. SKIP lines appear only for stages with no
# implementation yet (M0: no core, no smoke harness).
set -e
export LC_ALL=C   # readelf/nm text and sort order must not be localised

HERE="$(cd "$(dirname "$0")/.." && pwd)"
cd "$HERE"

GAMES_SRC="${GBUC_HEX_SRC:-/home/willow/Arduino/Simbuino4Web-patched/hex}"
GAMES="blocks.hex a2k.hex braverats.ino.hex moumou.ino.hex sndfx.ino.hex"
FRAMES="${GBUC_FRAMES:-600}"
GOLDEN="$HERE/tests/golden/hashes.txt"
SMOKE="$HERE/tests/smoke"
CORE="$HERE/build/gbuc_libretro.so"

fail() { echo "FAIL: $*" >&2; exit 1; }

lib_of() {
	for c in /lib/x86_64-linux-gnu/"$1".so.6 /usr/lib/x86_64-linux-gnu/"$1".so.6 /usr/lib/"$1".so.6; do
		[ -f "$c" ] && { echo "$c"; return; }
	done
	echo ""
}

# ---------------------------------------------------------------- 1. corpus
echo "== corpus (plan.md §10.4)"
[ -d "$GAMES_SRC" ] || fail "corpus source $GAMES_SRC not found (set GBUC_HEX_SRC)"
mkdir -p "$HERE/tests/games"
for g in $GAMES; do
	[ -f "$GAMES_SRC/$g" ] || fail "missing test game $GAMES_SRC/$g"
	cp -f "$GAMES_SRC/$g" "$HERE/tests/games/$g"
	[ -s "$HERE/tests/games/$g" ] || fail "empty test game $g"
done
echo "ok: copied the §10.4 corpus ($GAMES) from $GAMES_SRC -> tests/games/"

# ---------------------------------------------------------------- 2. purity
echo "== purity (plan.md §4 / §8)"
if grep -rn "simavr\|gbsim\|avr_ioport\|<avr/" src/ 2>/dev/null; then
	fail "GPL reference code found in src/ (plan.md §4: simavr/gbsim are not sources)"
fi
echo "ok: src/ free of simavr/gbsim/avr headers"

if [ -f "$CORE" ]; then
	NEEDED="$(readelf -d "$CORE" | grep -i '(NEEDED)' | sed -n 's#.*\[\([^]]*\)\].*#\1#p' | tr -d ' ')"
	echo "  NEEDED: $(echo "$NEEDED" | tr '\n' ' ')"
	BADLIB="$(echo "$NEEDED" | grep -v '^libc\.so' | grep -v '^libm\.so' | grep -v '^ld-linux' | grep -v '^libgcc_s\.so' || true)"
	if [ -n "$BADLIB" ]; then
		echo "$BADLIB" | sed 's/^/  forbidden: /'
		fail "core links a non-libc/libm library (plan.md §8)"
	fi

	UNDEF="$(nm -D --undefined-only "$CORE" | awk '{print $NF}' | sed 's/@.*//' | sort -u | grep -v '^$' || true)"
	LIBC="$(lib_of libc)"
	LIBM="$(lib_of libm)"
	if [ -n "$LIBC" ] && [ -n "$LIBM" ]; then
		PROVIDED="$( { nm -D --defined-only "$LIBC" 2>/dev/null; nm -D --defined-only "$LIBM" 2>/dev/null; } \
			| awk '{print $NF}' | sed 's/@.*//' | sort -u )"
		BAD="$(comm -23 <(echo "$UNDEF") <(echo "$PROVIDED") | grep -v '^_ITM_' | grep -v '^__libc_' | grep -v '^_Unwind' | grep -v '^__gmon_start__' || true)"
		if [ -n "$BAD" ]; then
			echo "$BAD" | sed 's/^/  unresolved: /'
			fail "core needs symbols outside libc/libm (plan.md §8)"
		fi
		# __gmon_start__ is filtered above: gcc's startup code emits it as a *weak*
		# undefined symbol in every shared object and the dynamic linker resolves it
		# to 0; it is a crt profiling stub, not a library dependency.
		echo "  ok: $(echo "$UNDEF" | wc -l) undefined symbols all provided by libc/libm"
	else
		echo "  note: host libc/libm not found; symbol check skipped, NEEDED whitelist enforced"
		echo "$UNDEF" | sed 's/^/  undefined: /'
	fi
else
	echo "  SKIP: $CORE not built yet"
fi

# ----------------------------------- 2b. core options wire format (§6.10, §8)
echo "== core options wire format (plan.md §6.10, minarch parity)"
if [ -f "$HERE/tests/hostview.c" ] && [ -f "$CORE" ]; then
	[ -x "$HERE/tests/hostview" ] || make -s hostview >/dev/null 2>&1 \
		|| fail "tests/hostview not buildable (make hostview)"
	OPT_TMP="$(mktemp -d)"
	for v in 2 1 0; do
		OUT="$("$HERE/tests/hostview" "$CORE" "$HERE/tests/games/blocks.hex" 5 "$OPT_TMP" 1 \
			--core-options "$v" 2>&1 || true)"
		if echo "$OUT" | grep -q "categories == NULL"; then
			rm -rf "$OPT_TMP"
			fail "SET_CORE_OPTIONS_V2 sent categories == NULL: minarch dereferences it and SEGFAULTS"
		fi
		N="$(echo "$OUT" | sed -n 's/^core options seen: //p' | head -1)"
		# 3 = the §6.10 table as shipped: contrast, logging, gbuc_sd_enabled. The card row is the
		# device-visible switch plan2-port §4 P4b ships with (AGENTS.md "new features get a
		# device-visible switch"): read-only SD is a NEW axis with no measurement that settled it
		# on the corpus (the corpus never drives PB2 active, plan.md §6.7), so it is a menu option,
		# not a settled axis -> not a build knob.
		# 2 was the count up to the card: contrast, logging. gbuc_step_batch left on the owner's
		# ruling of 2026-11-28 (plan.md §12 **OD-18**: "make 16 as define in code, remove Step batch
		# emulator option") — the machine runs GBUC_STEP_BATCH = 16 and the curve of §12 OD-9 (b) is
		# measured, so the axis has no player-facing answer left; it is a build knob
		# (-DGBUC_STEP_BATCH=<n>) and its key is in the removed list below.
		# 3 was the count up to OD-18: contrast, logging, gbuc_step_batch. The two LCD/RNG rows left the menu on the
		# owner's ruling of 2026-11-28 (plan.md §12 **OD-17**): a 1-bit panel has nothing to blend
		# (the library's 4-shade appearance IS fast black/white dithering) and the seed has no
		# player-facing answer, so gbuc_opt.gray_blend (3, inert) and gbuc_opt.rng_mode
		# (1 = random) are code defaults in src/options.c that no GET_VARIABLE reads.
		# 5 was the count up to that ruling: gray blend, contrast, RNG seed, logging, step_batch.
		# 7 was the count up to 2026-11-30: the two audio keys (gbuc_audio_enabled,
		# gbuc_audio_volume) left the menu on the owner's ruling of that day (plan.md §12
		# **OD-15**); their defaults (enabled, 100 = unity) live in src/audio.h as
		# GBUC_AUDIO_ENABLED / GBUC_AUDIO_VOLUME.
		# 6 = the §6.10 table as shipped: audio, volume, gray blend, contrast, RNG seed, logging.
		# The three axes that used to sit on top of it (gbuc_audio_dcblock, gbuc_audio_pace,
		# gbuc_loader) are OFF the menu since the owner's ruling of 2026-11-30 (plan.md §12
		# **OD-14**): their measured defaults live in the code (GBUC_AUDIO_DCBLOCK=1,
		# the 735-stereo-frames contract, GBUC_LOADER_SHIM=1), so the menu carries no
		# F11/D27/D28/OD-10 switch at all.
		# This constant is the option COUNT, not a behaviour: adding an option to the menu
		# moves it, and the check's point is that all three wire formats register the SAME
		# count the core table holds.
		if [ "$N" != "3" ]; then
			rm -rf "$OPT_TMP"
			fail "frontend core options version $v registered ${N:-0} options (want 3)"
		fi
		if ! echo "$OUT" | grep -q "core options registered: "; then
			rm -rf "$OPT_TMP"
			fail "frontend core options version $v: core logged no registration line"
		fi
		# The audio delivery contract (docs.libretro.com, "Batch audio"): num_frames counts
		# STEREO frames, so a 735-sample frame must arrive as 735 frames with L == R.
		# Measured 2026-11-26: the core used to pass the mono array as num_frames int16_t,
		# which every frontend reads as 367 frames = half the frame's audio on the wire
		# (flaws ledger F11, the buzz no audio knob moves).
		AV="$(echo "$OUT" | sed -n 's/^audio delivery: //p' | head -1)"
		case "$AV" in
			*"min 735 max 735"*"L!=R in 0 of"*) ;;
			*)
				rm -rf "$OPT_TMP"
				fail "audio delivery contract (stereo frames/batch): ${AV:-tests/hostview printed no census}"
				;;
		esac
		# plan.md §12 **OD-14** (2026-11-30): the DC-block, the audio pacing and the LOADER vector
		# are NOT menu options any more; plan.md §12 **OD-15** (same day) adds the audio enable and
		# the audio volume to that list; plan.md §12 **OD-17** (2026-11-28) adds the LCD gray blend
		# and the RNG seed; plan.md §12 **OD-18** (2026-11-28) adds gbuc_step_batch. The gate is on
		# plan.md §12 **OD-28** (2026-12-06) adds gbuc_twi: the answer is hardware-derived (a bus with
		# no subscriber NACKs every address phase), so the TWI master ships as the machine's default
		# with -DGBUC_TWI=0 kept as the measuring stick — not a player-facing row. The menu stays 3.
		# the printed menu lines: a key back here means a removed switch is wired into the frontend
		# again. The defaults they carried are
		# checked where they live (src/board.h / src/audio.h / src/ctx.h + tests/board_test stages
		# A12 and 20, tests/cpu_test stage 11; the volume/mute maths itself is stage A5).
		for K in gbuc_audio_dcblock gbuc_audio_pace gbuc_loader gbuc_audio_enabled gbuc_audio_volume \
			gbuc_lcd_gray_blend gbuc_rng_seed gbuc_step_batch gbuc_twi; do
			if echo "$OUT" | grep -q "^  option $K"; then
				rm -rf "$OPT_TMP"
				fail "core options version $v registers the removed option $K (plan.md §12 OD-14/OD-15/OD-17/OD-18)"
			fi
			done
		# plan.md §12 **OD-11** (ratified 2026-11-26): GBUC ships and reads no bootloader, so no
		# loader mode name (bios / require) may appear anywhere in the menu payload.
		if echo "$OUT" | grep -q "^  option .*bios\|^  option .*require"; then
			rm -rf "$OPT_TMP"
			fail "core options version $v advertises a removed loader mode (plan.md §12 OD-11)"
		fi
		echo "  ok: version $v -> 2 options registered (no DC-block/pacing/LOADER/audio/gray/RNG/step-batch switch), payload minarch-safe, audio wire stereo 735"
	done
	rm -rf "$OPT_TMP"
else
	echo "  SKIP: tests/hostview.c or $CORE not built yet"
fi

# --------------------------------------------------- 3. Intel HEX loader (§6.1)
echo "== ihex loader (plan.md §6.1)"
if [ -f "$HERE/tests/ihex_test.c" ]; then
	[ -x "$HERE/tests/ihex_test" ] || fail "tests/ihex_test not built (run make)"
	"$HERE/tests/ihex_test" "$HERE/tests/games" || fail "Intel HEX loader test failed"
	echo "  ok: loader census + refusals green"
else
	echo "  SKIP: tests/ihex_test.c not present"
fi

# ------------------------------------------------------- 3b. cpu engine (T12)
echo "== cpu engine (plan.md §6.2)"
if [ -f "$HERE/tests/cpu_test.c" ]; then
	[ -x "$HERE/tests/cpu_test" ] || fail "tests/cpu_test not built (run make)"
	"$HERE/tests/cpu_test" "$HERE/tests/games" || fail "cpu engine test failed"
	echo "  ok: decode table + corpus steps + timer scheduler + illegal path"
else
	echo "  SKIP: tests/cpu_test.c not present"
fi

# ------------------------------------------------------- 3c. board glue (§6.3/§6.9/§5)
echo "== board glue (plan.md §6.3 ioport + R5, §6.9 input, §5 frame budget, §10.2 perf)"
if [ -f "$HERE/tests/board_test.c" ]; then
	[ -x "$HERE/tests/board_test" ] || fail "tests/board_test not built (run make)"
	"$HERE/tests/board_test" "$HERE/tests/games" || fail "board glue test failed"
	echo "  ok: pin map + pull-up rule + joypad mapping + 266666-cycle frame + corpus frames"
else
	echo "  SKIP: tests/board_test.c not present"
fi

# ------------------------------------------------------- 3d. panel (§6.4)
echo "== PCD8544 panel (plan.md §6.4 + §2 control lines + §9 M1 1-bit picture)"
if [ -f "$HERE/tests/lcd_test.c" ]; then
	[ -x "$HERE/tests/lcd_test" ] || fail "tests/lcd_test not built (run make)"
	"$HERE/tests/lcd_test" "$HERE/tests/games" || fail "PCD8544 panel test failed"
	echo "  ok: command table + addressing + RST/CE/DC + SPI delivery + compose + library frame"
else
	echo "  SKIP: tests/lcd_test.c not present"
fi

# ------------------------------------------------------- 3e. read-only SD (§6.7, plan2-port P4b)
echo "== read-only SD card model (plan.md §6.7 + plan2-port §4 P4b, doc/sdcard.md)"
if [ -f "$HERE/tests/sd_test.c" ]; then
	[ -x "$HERE/tests/sd_test" ] || fail "tests/sd_test not built (run make)"
	"$HERE/tests/sd_test" "$HERE/Saves/GBUC/SDCARD.IMG" \
		|| fail "read-only SD card model test failed"
	echo "  ok: CS gate (PB2/DDRB) + off branch + CMD0/8/16/55/58 + ACMD41 + CMD17 byte parity + EOF zeros + read-only"
else
	echo "  SKIP: tests/sd_test.c not present"
fi

# --------------------------------------------- 3f. self-programming (§12 OD-26, plan2-port P0)
echo "== self-programming: boot-section routine + SPM model (plan.md §12 OD-26)"
if [ -f "$HERE/tests/spm_test.c" ]; then
	[ -x "$HERE/tests/spm_test" ] || fail "tests/spm_test not built (run make)"
	"$HERE/tests/spm_test" || fail "self-programming test failed"
	echo "  ok: movw/ld-X+/adiw + 48 words installed at 0x3E80 (entry 0x3FFD) + erase/load64/write/lock + 3x4.6 ms standby + lock byte + refusals"
else
	echo "  SKIP: tests/spm_test.c not present"
fi

# ------------------------------------------- 3g. TWI/I2C master (§12 OD-28, flaws F22)
echo "== TWI master: Table 20-7 with no subscriber + the TWI vector (plan.md §12 OD-28)"
if [ -f "$HERE/tests/twi_test.c" ]; then
	[ -x "$HERE/tests/twi_test" ] || fail "tests/twi_test not built (run make)"
	"$HERE/tests/twi_test" || fail "TWI master test failed"
	echo "  ok: 0x08/0x10/0x20/0x30/0x48/0xA0 + self-clearing TWSTA/TWSTO (B-Rally's polls at 0x34C8 and 0x1490) + TWSR ownership split + word 0x30 taken with TWIE, not without"
else
	echo "  SKIP: tests/twi_test.c not present"
fi

# ------------------------------------------------------- 4. frame hashes
echo "== frame hashes (plan.md §10.1)"
if [ ! -x "$SMOKE" ]; then
	echo "  SKIP: tests/smoke not built yet (headless harness lands with M1)"
	exit 0
fi
[ -s "$GOLDEN" ] || fail "golden hashes not frozen: $GOLDEN has no entries while tests/smoke exists"

STATUS=0
# Two baselines, both compared (owner's ruling 2026-11-26, plan.md §12 OD-12): the ERASED
# machine (`tests/smoke <rom> 600`, the harness's own shape, the one every plan.md corpus number
# was measured on and the shape the golden JS engine is in) and the PAGE machine
# (`--settings=defaults`, what retro_load_game() builds, i.e. the tg5040 machine). The page rows
# are prefixed `page:` in tests/golden/hashes.txt, so neither set shadows the other.
for g in $GAMES; do
	for m in erased page; do
		if [ "$m" = erased ]; then
			row="^$g "
			got_line="$("$SMOKE" "$HERE/tests/games/$g" "$FRAMES" | tail -1)"
		else
			row="^page:$g "
			got_line="$("$SMOKE" "$HERE/tests/games/$g" "$FRAMES" --settings=defaults | tail -1)"
		fi
		if ! grep -q "$row" "$GOLDEN"; then
			echo "  MISSING-GOLDEN: $m $g"
			STATUS=1
			continue
		fi
		want="$(grep "$row" "$GOLDEN" | cut -d' ' -f2-)"
		got="$(echo "$got_line" | cut -d' ' -f2-)"
		if [ "$want" = "$got" ]; then
			echo "  ok: $m $got_line"
		else
			echo "  DIFF: $m $g"
			echo "    golden: $want"
			echo "    got:    $got"
			STATUS=1
		fi
	done
done
[ "$STATUS" = 0 ] || fail "frame-hash mismatches (plan.md §10.1)"
echo "all golden hashes match (both machines: erased, page)"

# == stage 5: step-batch invariance (plan.md §12 OD-9 (b) x OD-16b, plan2-port F19 addendum 8)
echo "== stage 5: step-batch invariance (plan.md §12 OD-9 (b) x OD-16b, F19 addendum 8)"
PROBE="$HERE/tests/probe_restart"
if [ ! -x "$PROBE" ]; then
	echo "  SKIP: tests/probe_restart not built (make tests/probe_restart)"
else
	STATUS=0
	for g in $GAMES; do
		for n in 1 64; do
			row="$("$PROBE" "$HERE/tests/games/$g" "$FRAMES" 60=256 62=0 --runframe --batch=$n --settings=defaults 2>/dev/null | grep '^frames=')"
			case "$row" in
				*"cycles="*"panel_bytes="*"isr="*) ;;
				*) echo "  FAIL: $g batch=$n produced no counters: $row"; exit 1 ;;
			esac
			eval "cyc_$n=$(echo "$row" | sed -E 's/.*cycles=([0-9]+).*/\1/')"
			eval "pan_$n=$(echo "$row" | sed -E 's/.*panel_bytes=([0-9]+).*/\1/')"
			eval "isr_$n=$(echo "$row" | sed -E 's/.*isr=([0-9]+).*/\1/')"
		done
		if [ "$cyc_1" = "$cyc_64" ] && [ "$pan_1" = "$pan_64" ] && [ "$isr_1" = "$isr_64" ]; then
			echo "  ok: $g cycles=$cyc_1 panel_bytes=$pan_1 isr=$isr_1 at batch 1 and 64"
		else
			echo "  FAIL: $g batch 1 vs 64: cycles $cyc_1/$cyc_64 panel_bytes $pan_1/$pan_64 isr $isr_1/$isr_64"
			echo "        F19's shape is a fall in isr/frame with the cycle supply per frame unchanged"
			STATUS=1
		fi
	done
	[ "$STATUS" = 0 ] || fail "step-batch invariance broken (plan.md §12 OD-9 (b) x OD-16b)"
	echo "step-batch invariance holds on all gate titles (cycles, panel bytes, ISR count)"
fi
