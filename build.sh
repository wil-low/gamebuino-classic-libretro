#!/bin/sh
# GBUC — cross-compile gbuc_libretro.so for selected platform and run the plan.md §8 audits.
#
# MIT — Gamebuino Classic (GBUC) libretro core, Copyright (c) 2026 Andrii Ivushkin.
# See LICENSE, NOTICE, THIRD-PARTY.md.
#
# Toolchain: NextUI's own image (aarch64-nextui-linux-gnu-gcc, glibc 2.28 sysroot,
# gcc 8.3, symbol versions <= GLIBC_2.17), so the result matches the cores NextUI
# ships. Same shape as /home/willow/prj/nextui/zxspectrum/build-fuse-tg5040.sh.
#
# Usage: ./build.sh [tg5040|tg5050|h700|my355] [--no-audit]
# Image pulls are slow: run it in the background and poll the log, e.g.
#   nohup ./build.sh tg5040 > /tmp/gbuc-build.log 2>&1 &
set -e

PLATFORM="${1:-tg5040}"
AUDIT=1
for a in "$@"; do [ "$a" = "--no-audit" ] && AUDIT=0; done
# [ "$PLATFORM" = tg5040 ] || { echo "v1 ships tg5040 only (plan.md §1)" >&2; exit 1; }

IMAGE="ghcr.io/loveretro/$PLATFORM-toolchain:latest"
HERE="$(cd "$(dirname "$0")" && pwd)"
OUT="$HERE/build/cross/$PLATFORM"
SO="$OUT/gbuc_libretro.so"

mkdir -p "$OUT"

echo "== docker: $IMAGE"
# Compile-time knobs (plan2-port §0): echoed so a build log says what it compiled.
# GBUC_EXTRA_CFLAGS='a b' must survive the docker/bash -lc nesting: the inner assignment is quoted
# ('$GBUC_EXTRA_CFLAGS' below), which is what a multi-flag value needs (2026-11-27: with "..." only the
# first -D reached make, so -DGBUC_SEED_T1=1 -DGBUC_SEED_F1=1 compiled the first knob alone).
echo "== GBUC_EXTRA_CFLAGS: ${GBUC_EXTRA_CFLAGS:-<none>}"
# A compile-time knob is not a knob if the objects survive it (AGENTS.md: "compile-time knobs
# need a wiped object tree"). The cross tree is build/cross/$PLATFORM/obj - NOT build/obj, which
# is the host tree, so `rm -rf build/obj` does not touch it. Measured 2026-11-28: the
# -DGBUC_IRQ_EARLY_ENABLE=0 build reused the shipped objects and produced a .so with the same
# md5 (412f51a566a027480836489aa603be6e) as the rule-ON side, so the device A/B compared one
# machine against itself. Wipe whenever a knob is set, and with GBUC_WIPE=1 for a knob-free rebuild
# that must reproduce a known side (2026-11-28: the rule-ON rebuild after a knobbed build reused
# the knobbed objects and came out byte-identical to the rule-OFF .so).
if [ -n "${GBUC_EXTRA_CFLAGS:-}" ] || [ "${GBUC_WIPE:-0}" = 1 ]; then
	echo "== knob/wipe: wiping $OUT/obj"
	rm -rf "$OUT/obj"; rm -f "$SO"
fi
docker image inspect "$IMAGE" >/dev/null 2>&1 \
	|| echo "   image not local; docker pulls it (~2.4 GB)"

# Repo mounted at /src/gbuc; the Makefile writes build/cross/$PLATFORM/.
docker run --rm \
	-e HUID="$(id -u)" -e HGID="$(id -g)" \
	-e GBUC_EXTRA_CFLAGS="${GBUC_EXTRA_CFLAGS:-}" \
	-v "$HERE":/src/gbuc -w /src/gbuc "$IMAGE" /bin/bash -lc "
	set -e
	make -j\$(nproc) \
		BUILDDIR=build/cross/$PLATFORM \
		CC=aarch64-nextui-linux-gnu-gcc \
		EXTRA_CFLAGS='-march=armv8-a+crc -mtune=cortex-a53 -fno-plt -fomit-frame-pointer' \
		GBUC_EXTRA_CFLAGS='$GBUC_EXTRA_CFLAGS' \
		LDFLAGS='-shared -Wl,--no-undefined -Wl,-O1 -static-libgcc' \
		libretro
	aarch64-nextui-linux-gnu-strip /src/gbuc/build/cross/$PLATFORM/gbuc_libretro.so
	aarch64-nextui-linux-gnu-gcc --version | head -1
	chown -R \$HUID:\$HGID /src/gbuc/build
"

[ -f "$SO" ] || { echo "FAIL: cross build produced no $SO" >&2; exit 1; }

echo
echo "== built: $SO"
ls -l "$SO"

if [ "$AUDIT" = 1 ]; then
	echo
	"$HERE/tools/audit-so.sh" "$SO" 2.17
fi

echo
echo "next: ./make-pakz.sh $PLATFORM   (uses build/cross/$PLATFORM/gbuc_libretro.so)"
