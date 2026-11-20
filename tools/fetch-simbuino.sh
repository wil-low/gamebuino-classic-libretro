#!/bin/sh
# Fetch the pinned Myndale/Simbuino C# reference copy into vendor/simbuino/.
#
# plan.md §4 / §5 / THIRD-PARTY.md: vendor/simbuino is a READ-ONLY reference.
# It is never compiled, never linked, never shipped inside the .pakz, and is
# gitignored. The pin below is what THIRD-PARTY.md records.
#
# Usage:
#   ./tools/fetch-simbuino.sh            # fetch (or verify if already present)
#   ./tools/fetch-simbuino.sh --verify   # only verify the existing copy
set -e

PIN=6800990c07fdd745248f1b171dfe692366083cc5          # upstream HEAD, 2022-06-23
URL=https://github.com/Myndale/Simbuino.git
LICENSE_SHA256=caab91abf9d10b5afdab0b07d6b2412193d5efc69e8906bad915cacb3900d2de
SPARSE="LICENSE.TXT README.TXT SIMULATION.TXT TODO.TXT src/Simbuino.Emulator reference"

HERE="$(cd "$(dirname "$0")/.." && pwd)"
VENDOR="$HERE/vendor/simbuino"
MODE="${1:-fetch}"

sha() {
	if command -v sha256sum >/dev/null 2>&1; then sha256sum "$1" | cut -d' ' -f1;
	else shasum -a 256 "$1" | cut -d' ' -f1; fi
}

verify() {
	[ -f "$VENDOR/.pinned-commit" ] || { echo "verify: $VENDOR missing (run without --verify)" >&2; return 1; }
	[ -f "$VENDOR/LICENSE.TXT" ]   || { echo "verify: no LICENSE.TXT" >&2; return 1; }
	[ -f "$VENDOR/src/Simbuino.Emulator/AtmelProcessor.cs" ] || { echo "verify: no emulator sources" >&2; return 1; }

	GOT="$(sha "$VENDOR/LICENSE.TXT")"
	if [ "$GOT" != "$LICENSE_SHA256" ]; then
		echo "verify: LICENSE.TXT sha256 mismatch" >&2
		echo "  expected $LICENSE_SHA256" >&2
		echo "  got      $GOT" >&2
		return 1
	fi

	RECORDED="$(cat "$VENDOR/.pinned-commit")"
	if [ "$RECORDED" != "$PIN" ]; then
		echo "verify: WARNING recorded commit $RECORDED != pinned $PIN" >&2
	fi
	echo "verify: ok ($RECORDED, licence text matches, $(ls "$VENDOR/src/Simbuino.Emulator" | wc -l) emulator files)"
	return 0
}

if [ "$MODE" = "--verify" ]; then
	verify
	exit $?
fi

if [ -f "$VENDOR/.pinned-commit" ] && verify; then
	echo "fetch: already present, nothing to do"
	exit 0
fi

command -v git >/dev/null 2>&1 || { echo "git is required" >&2; exit 1; }

TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT

# Shallow + sparse: we only want the engine sources, the docs and the datasheets.
git clone --quiet --depth 1 --single-branch --branch master \
	--filter=blob:none --no-checkout "$URL" "$TMP/repo"
cd "$TMP/repo"
git sparse-checkout init --cone
git sparse-checkout set $SPARSE
git checkout --quiet master

SHA="$(git rev-parse HEAD)"
DATE="$(git log -1 --format=%cd --date=short)"
if [ "$SHA" != "$PIN" ]; then
	echo "fetch: WARNING upstream master moved to $SHA (pinned $PIN)" >&2
	echo "       licence text is checked below; update THIRD-PARTY.md if you accept the new pin." >&2
fi

LICENSE_GOT="$(sha "$TMP/repo/LICENSE.TXT")"
if [ "$LICENSE_GOT" != "$LICENSE_SHA256" ]; then
	echo "fetch: upstream LICENSE.TXT sha256 differs from the recorded MIT text; refusing." >&2
	echo "  expected $LICENSE_SHA256" >&2
	echo "  got      $LICENSE_GOT" >&2
	exit 1
fi

mkdir -p "$HERE/vendor"
rm -rf "$VENDOR"
mkdir -p "$VENDOR"
( cd "$TMP/repo" && tar cf - $SPARSE ) | ( cd "$VENDOR" && tar xf - )
echo "$SHA" > "$VENDOR/.pinned-commit"
cat > "$VENDOR/.provenance" <<EOF
url:     $URL
commit:  $SHA
date:    $DATE
fetched: $(date -u +%Y-%m-%dT%H:%M:%SZ)
licence: MIT (LICENSE.TXT, sha256 $LICENSE_GOT)
note:    reference only - never compiled, never linked, never shipped in the .pakz
EOF

echo "fetched $SHA -> $VENDOR"
verify
