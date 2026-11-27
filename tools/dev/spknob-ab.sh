#!/bin/sh
# A/B the stack-pointer convention (GBUC_SP_NEXT_FREE) on 101STARS: where do the Display
# object's init bytes land - the app's .bss home 0x04E4..0x04F4, or .data at 0x01E4..?
# Watched addresses: 0x04EF (the field the display code reads as dcport) and 0x01EF
# (the same offset in the -0x300-low placement). Requires the wiped object tree the
# knob rule demands, so this script wipes before each build.
# usage: tools/dev/spknob-ab.sh [hex]
hex=${1:-tests/games/101STARS.HEX}
cd "$(dirname "$0")/.." || exit 1
for k in 0 1; do
	rm -rf build/obj tests/probe_restart
	make -j8 EXTRA_CFLAGS="-DGBUC_SP_NEXT_FREE=$k" > "build/spknob_build_$k.log" 2>&1
	echo "== GBUC_SP_NEXT_FREE=$k  build rc=$?  warnings: $(grep -c warning: "build/spknob_build_$k.log")"
	for addr in 4ef 1ef; do
		tests/probe_restart "$hex" 2 8=256 20=0 "--deep=0x$addr" \
			> "build/spknob_${addr}_$k.log" 2>&1
		rc=$?
		hits=$(grep -c "0x$addr" "build/spknob_${addr}_$k.log")
		echo "   watch 0x$addr: rc=$rc writes_logged=$hits"
		grep -m 3 "0x$addr" "build/spknob_${addr}_$k.log" | sed 's/^/     /'
	done
done
rm -rf build/obj tests/probe_restart
make -j8 > build/spknob_build_default.log 2>&1
echo "restored default build rc=$?  warnings: $(grep -c warning: build/spknob_build_default.log)"
echo DONE
