#!/bin/sh
# GBUC §8 audit — hard gates a .so must pass before it may ship in a pakz.
#
# MIT — Gamebuino Classic (GBUC) libretro core, Copyright (c) 2026 Andrii Ivushkin.
# See LICENSE, NOTICE, THIRD-PARTY.md.
#
# plan.md §8 gates:
#   1. DT_NEEDED  : libc.so* / libm.so* only          (no SDL, no libelf, no libgcc_s)
#   2. GLIBC_*    : highest versioned symbol <= 2.17  (tg5040 runs a stock glibc; the
#                  core must not require a newer symbol than the toolchain's floor)
#   3. exports    : >= 20 defined 'T retro_' symbols  (the libretro API surface)
#   4. purity     : no GPL AVR-emulator symbols in the binary (plan.md §4)
#
# Usage: ./tools/audit-so.sh path/to/file.so [max-glibc|host]
#   max-glibc: version ceiling, default 2.17 (use for the tg5040 artifact)
#   host     : report the host's symbol versions without the 2.17 comparison —
#              the host .so is a development artifact and never ships
set -e

SO="${1:-build/gbuc_libretro.so}"
MAX_GLIBC="${2:-2.17}"

export LC_ALL=C
[ -f "$SO" ] || { echo "FAIL: $SO not found (build it first)" >&2; exit 1; }
command -v readelf >/dev/null || { echo "FAIL: readelf missing" >&2; exit 1; }
command -v nm >/dev/null || { echo "FAIL: nm missing" >&2; exit 1; }

fail() { echo "FAIL: $*" >&2; exit 1; }
ok()   { echo "  ok: $*"; }

echo "== §8 audit: $SO"
file "$SO" 2>/dev/null | sed 's/^/  /'

# --- 1. NEEDED whitelist
NEEDED="$(readelf -d "$SO" | grep -i '(NEEDED)' | sed -n 's#.*\[\([^]]*\)\].*#\1#p' \
	| sed 's/ *$//' | sort -u)"
[ -n "$NEEDED" ] || fail "no DT_NEEDED entries read (is this a shared object?)"
BAD="$(echo "$NEEDED" | grep -v '^libc\.so' | grep -v '^libm\.so' || true)"
if [ -n "$BAD" ]; then
	echo "$BAD" | sed 's/^/  forbidden: /'
	fail "core links a library outside libc/libm (plan.md §8)"
fi
ok "NEEDED = $(echo "$NEEDED" | tr '\n' ' ')"

# --- 2. max GLIBC symbol version
VER="$(readelf -V "$SO" 2>/dev/null | grep -o 'GLIBC_[0-9.]*' | sed 's/GLIBC_//;s/\.$//' | sort -V | tail -1)"
if [ -z "$VER" ]; then
	ok "no GLIBC_* versioned symbol references"
elif [ "$MAX_GLIBC" = host ]; then
	echo "  note: host build, max GLIBC symbol version = $VER (2.17 gate applies to the tg5040 artifact)"
else
	if [ "$VER" != "$MAX_GLIBC" ] && \
	   [ "$(printf '%s\n%s\n' "$VER" "$MAX_GLIBC" | sort -V | tail -1)" = "$VER" ]; then
		fail "highest GLIBC symbol is $VER, max allowed $MAX_GLIBC (plan.md §8)"
	fi
	ok "max GLIBC symbol version = $VER (<= $MAX_GLIBC)"
fi

# --- 3. libretro exports
NEXPORTS="$(nm -D --defined-only "$SO" | grep -c ' T retro_' || true)"
if [ "$NEXPORTS" -lt 20 ]; then
	fail "only $NEXPORTS ' T retro_' exports, need >= 20 (plan.md §8)"
fi
ok "retro_* exports = $NEXPORTS (>= 20)"
nm -D --defined-only "$SO" | awk '$2=="T" && $3 ~ /^retro_/ {print "    " $3}'

# --- 4. licence purity of the binary (§4: no simavr/gbsim-derived symbols)
if nm -D "$SO" 2>/dev/null | grep -qi 'simavr\|avr_\|gbsim'; then
	nm -D "$SO" | grep -i 'simavr\|avr_\|gbsim' | sed 's/^/  found: /'
	fail "GPL-derived AVR emulator symbols present in the binary (plan.md §4)"
fi
ok "no simavr/gbsim/avr_* symbols"

echo "AUDIT PASS: $SO"
