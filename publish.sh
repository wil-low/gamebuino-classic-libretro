#!/bin/sh
# GBUC — publish: copy a measured, audited artifact set into the publishing repo.
#
# MIT — Gamebuino Classic (GBUC) libretro core, Copyright (c) 2026 Andrii Ivushkin.
# See LICENSE, NOTICE, THIRD-PARTY.md.
#
# What this is: the core repo builds (./build-tg5040.sh, ./make-pakz.sh — **by hand, always**),
# and the publishing repo (nextui-gbuc-pak) carries only what the Pak Store reads:
# pak.json, README.md, the licence set, the pak payload sources, and the screenshots.
# The .pakz is a GitHub **release asset**, never a committed file (measured:
# LoveRetro/nextui-pak-store README + amayer5125/nextui-arduboy-pak + usasha/nextui-gw-mame-pak
# all publish a tag + an asset named exactly `release_filename`; nobody commits the archive
# except nextui-a800, which is a binary-only repo). Contract + evidence: doc/publishing.md Part 2.
#
# This script never builds a .so. It REFUSES to publish anything it cannot prove:
#   1. the version published == `GBUC_CORE_VERSION` in src/libretro.c, and that string is
#      present in the cross .so (so the artifact is the version we announce);
#   2. the cross .so passes the plan.md §8 audits (tools/audit-so.sh);
#   3. out/*.pakz is newer than that .so (a stale archive cannot ship a new core);
#   4. the .so INSIDE the .pakz is the audited .so (md5), and the pak carries exactly the
#      plan.md §7 contract;
#   5. launch.sh / default.cfg in the publishing repo are byte-identical to the payload
#      INSIDE the .pakz (the publishing repo's copies must never drift);
#   6. the publishing repo's own `README.md` (owned there, **not generated here** — owner ruling
#      2026-11-29, plan.md §12 **OD-22**) carries the store contract: the `releases/latest` download
#      link named exactly `release_filename`, the v1 caveats, the licence row naming the holder
#      `LICENSE` names, a source-repo pointer for the `plan.md §N` citations. There is no footer
#      requirement: the version is the tag == asset == pak.json chain, checked by the gates below. `--seed-readme` regenerates it from the core
#      README's INSTALL section once; the file is then hand-maintained in the publishing repo.
#
# Publishing-repo hygiene it enforces: version/tag/asset are one chain (the store's daily
# verify_releases HEAD-checks <repo>/releases/download/<version>/<release_filename>), the
# changelog gains an entry keyed by that version, and `repo_url` comes from the publishing
# repo's own `origin` remote (ssh normalised to https, the shape the store's API calls want).
#
# Usage (from the core repo):
#   ./publish.sh                          stage only (default: nothing is committed)
#   ./publish.sh --dry-run                run every gate, copy nothing
#   ./publish.sh --make-pakz              run ./make-pakz.sh first (the .so stays a hand build)
#   ./publish.sh --changes "text"         changelog line for this version (pak.json)
#   ./publish.sh --version v0.2.0         publish a version other than GBUC_CORE_VERSION
#   ./publish.sh --commit                 git add (explicit list) + commit in the publishing repo
#   ./publish.sh --tag                    --commit + git tag <version> there
#   ./publish.sh --release                --tag + push main + push tag + gh release create
#                                         (needs gh **authenticated**: checked before any push)
#   ./publish.sh --pakrepo PATH           publishing repo (env GBUC_PAKREPO)
#   ./publish.sh --name GBUC.pakz         release_filename (env GBUC_PUBLISH_NAME)
#   ./publish.sh --no-audit               skip the §8 audit (development only, says so loudly)
#   ./publish.sh --seed-readme            (re)generate the publishing README.md from the core
#                                         README's INSTALL section; from then on it is hand-owned
#
# Modes are cumulative (stage ⊂ commit ⊂ tag ⊂ release) and `say_next` prints only what the current
# mode has NOT done. **stage commits nothing and creates no tag; --commit creates no tag.** Measured
# 2026-11-30 on 1.0.0: `git push origin 1.0.0` in a tagless publishing repo dies with
# "source ref 1.0.0 does not match any ref" — a push cannot invent a tag, it only publishes one.
set -eu

# --- paths ---------------------------------------------------------------------
CORE="$(cd "$(dirname "$0")" && pwd)"
PAKREPO="${GBUC_PAKREPO:-/home/willow/prj/nextui/nextui-gbuc-pak}"
PLATFORM=tg5040
TAG=GBUC
EXE=gbuc
NAME="${GBUC_PUBLISH_NAME:-GBUC.pakz}"
PAK_SUB="Emus/$PLATFORM/$TAG.pak"
ROMS_SUB="Roms/Gamebuino Classic ($TAG)"
SO="$CORE/build/cross/$PLATFORM/${EXE}_libretro.so"
PAKZ="$CORE/out/nextui.gbuc.$PLATFORM.pakz"
SRC_LAUNCH="$CORE/dist/$PAK_SUB/launch.sh"
SRC_CFG="$CORE/dist/$PAK_SUB/default.cfg"
SRC_SHOTS="$CORE/screenshots"

MODE=stage
DRY=0
AUDIT=1
MAKE_PAKZ=0
SEED_README=0
CHANGES=""
VERSION_OVERRIDE=""
prev=""
for a in "$@"; do
	case "$prev" in
		--changes|--version|--pakrepo|--name) prev="$a"; continue ;;
	esac
	case "$a" in
		--dry-run) DRY=1 ;;
		--no-audit) AUDIT=0 ;;
		--seed-readme) SEED_README=1 ;;
		--make-pakz) MAKE_PAKZ=1 ;;
		--commit) MODE=commit ;;
		--tag) MODE=tag ;;
		--release) MODE=release ;;
		--changes) : ;;   # value consumed in the loop below
		--changes=*) CHANGES="${a#--changes=}" ;;
		--version) : ;;
		--version=*) VERSION_OVERRIDE="${a#--version=}" ;;
		--pakrepo) : ;;
		--pakrepo=*) PAKREPO="${a#--pakrepo=}" ;;
		--name) : ;;
		--name=*) NAME="${a#--name=}" ;;
		-h|--help) sed -n '2,40p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
		*) echo "publish: unknown argument '$a' (see --help)" >&2; exit 2 ;;
	esac
	prev="$a"
done
# space-separated spellings: ./publish.sh --changes "text"
prev=""
for a in "$@"; do
	case "$prev" in
		--changes) CHANGES="$a" ;;
		--version) VERSION_OVERRIDE="$a" ;;
		--pakrepo) PAKREPO="$a" ;;
		--name) NAME="$a" ;;
	esac
	prev="$a"
done

log() { echo "[publish] $*"; }
die() { echo "[publish REFUSE] $*" >&2; exit 1; }

# --- gate 0: both repos exist and are clean ------------------------------------
[ -d "$CORE/src" ] || die "run from the core repo (no src/ here)"
[ -d "$PAKREPO/.git" ] || die "publishing repo not found: $PAKREPO (git clone it, or --pakrepo PATH / GBUC_PAKREPO)"
for f in "$CORE/src/libretro.c" "$CORE/README.md" "$CORE/LICENSE" "$CORE/LICENSE.TXT" \
	"$CORE/NOTICE" "$CORE/THIRD-PARTY.md" "$SRC_LAUNCH" "$SRC_CFG"; do
	[ -f "$f" ] || die "core repo is missing $f"
done
[ "$PLATFORM" = tg5040 ] || die "v1 publishes tg5040 only (plan.md §1)"

git -C "$PAKREPO" rev-parse --git-dir >/dev/null 2>&1 || die "$PAKREPO is not a git repo"
DIRTY="clean"
if [ -n "$(git -C "$PAKREPO" status --porcelain 2>/dev/null | grep -v '^??' || true)" ]; then
	DIRTY="dirty (tracked files modified: commit or revert them in $PAKREPO)"
fi

CORE_SHA="$(git -C "$CORE" rev-parse --short HEAD)"
# tracked modifications under the shipped tree only; untracked dev tools and doc edits do not
# make an artifact unpublished (measured: tools/dev/hexdev.py is untracked and irrelevant)
CORE_DELTA="$(git -C "$CORE" status --porcelain --untracked-files=no -- src tests tools Makefile 2>/dev/null || true)"
if [ -n "$CORE_DELTA" ]; then
	[ "${GBUC_PUBLISH_FORCE:-0}" = 1 ] || die "core repo has uncommitted TRACKED changes under src/tests/tools/Makefile — commit the thing you publish (GBUC_PUBLISH_FORCE=1 to override)"
	log "core repo has uncommitted tracked changes: $(printf '%s' "$CORE_DELTA" | tr '\n' ' ')"
fi

# --- gate 1: the version, and the artifact that carries it ---------------------
VER="$(sed -n 's/^#define GBUC_CORE_VERSION[[:space:]]*"\([^"]*\)".*/\1/p' "$CORE/src/libretro.c" | head -1)"
[ -n "$VER" ] || die "no GBUC_CORE_VERSION string in src/libretro.c"
[ -n "$VERSION_OVERRIDE" ] && { log "version override: $VER -> $VERSION_OVERRIDE"; VER="$VERSION_OVERRIDE"; }
# Tag naming is v-prefixed: GBUC_CORE_VERSION "1.0.0" -> version == tag "v1.0.0" (measured 2026-11-30:
# the published release IS v1.0.0, so the store's daily HEAD-check path is
# <repo>/releases/download/v1.0.0/GBUC.pakz; an un-prefixed tag breaks that chain).
VERSION="v$(printf '%s' "$VER" | sed 's/^[vV]//')"
BARE="$(printf '%s' "$VER" | sed 's/^[vV]//')"
python3 - "$VERSION" <<'EOF' || exit 1
import re, sys
v = sys.argv[1]
ok = re.fullmatch(r"[vV]?\d+(\.\d+){2,3}(-[0-9A-Za-z-]+(\.[0-9A-Za-z-]+)*)?(\+[0-9A-Za-z-]+(\.[0-9A-Za-z-]+)*)?", v)
if not ok:
    print("[publish REFUSE] version %r is not comparable by the Pak Store; use vMAJOR.MINOR.PATCH "
          "with an optional -alpha.1 / +build suffix (LoveRetro/nextui-pak-store process_new_pak.yml)" % v)
    sys.exit(1)
print("[publish] version %s passes the Pak Store version pattern" % v)
EOF
log "version source: src/libretro.c GBUC_CORE_VERSION = \"$VER\" (one chain: version == tag == asset)"

# --- gate 2/3: the cross core and the archive exist, and the archive is fresh --
if [ "$MAKE_PAKZ" = 1 ]; then
	log "running ./make-pakz.sh $PLATFORM (it re-audits and re-stages; the .so stays a hand build)"
	[ -f "$SO" ] || die "no cross core: $SO — run ./build-tg5040.sh $PLATFORM first"
	( cd "$CORE" && ./make-pakz.sh "$PLATFORM" >"/tmp/gbuc-make-pakz.log" 2>&1 ) \
		|| { tail -30 "/tmp/gbuc-make-pakz.log" >&2; die "./make-pakz.sh failed"; }
	log "./make-pakz.sh ok (log /tmp/gbuc-make-pakz.log)"
fi
[ -f "$SO" ]  || die "no cross core: $SO — run ./build-tg5040.sh $PLATFORM (by hand, by design)"
[ -f "$PAKZ" ] || die "no archive: $PAKZ — run ./make-pakz.sh $PLATFORM (by hand, by design)"

if [ "$AUDIT" = 1 ]; then
	log "plan.md §8 audit: tools/audit-so.sh $(basename "$SO") 2.17"
	"$CORE/tools/audit-so.sh" "$SO" 2.17 || die "§8 audit failed — this .so may not ship"
else
	log "§8 audit SKIPPED by --no-audit: the published core is unaudited (development only)"
fi

strings "$SO" | grep -qF "$BARE" \
	|| die "the version string \"$BARE\" is not in $SO — the cross core predates the version you are publishing; rebuild"
log "the cross .so carries version \"$BARE\""

[ "$PAKZ" -nt "$SO" ] || die "$PAKZ is older than $SO — re-run ./make-pakz.sh $PLATFORM (an archive cannot ship a core built after it)"

# --- gate 4/5: what is INSIDE the archive --------------------------------------
STAGE="$(mktemp -d /tmp/gbuc-publish.XXXXXX)"
trap 'rm -rf "$STAGE"' EXIT
unzip -q "$PAKZ" -d "$STAGE" || die "cannot unzip $PAKZ"

MD5_SO="$(md5sum "$SO" | awk '{print $1}')"
MD5_PACKED="$(md5sum "$STAGE/$PAK_SUB/${EXE}_libretro.so" 2>/dev/null | awk '{print $1}')"
[ -n "$MD5_PACKED" ] || die "no ${EXE}_libretro.so inside $PAKZ"
[ "$MD5_SO" = "$MD5_PACKED" ] || die "md5 mismatch: .so in $PAKZ is $MD5_PACKED, the audited .so is $MD5_SO"
log "core in the archive == audited core (md5 $MD5_SO)"

for f in launch.sh default.cfg ${EXE}_libretro.so README.txt; do
	[ -f "$STAGE/$PAK_SUB/$f" ] || die "plan.md §7 contract: $PAK_SUB/$f missing from $PAKZ"
done
for f in "$STAGE/$PAK_SUB"/*; do
	case "$(basename "$f")" in
		launch.sh|default.cfg|${EXE}_libretro.so|README.txt) ;;
		*) die "non-contract pak file inside $PAKZ: $(basename "$f")" ;;
	esac
done
[ -d "$STAGE/$ROMS_SUB" ] || die "$ROMS_SUB missing from $PAKZ (the system entry is how the game list appears)"
for f in "$STAGE/$ROMS_SUB"/*; do
	[ -f "$f" ] || continue
	case "$(basename "$f")" in
		BRAVERAT.HEX|MOUMOU.HEX) ;;
		*) die "non-contract rom inside $PAKZ: $(basename "$f") (plan.md §12 OD-19 ship list)" ;;
	esac
done
[ -d "$STAGE/Bios/$TAG" ] || log "note: $PAKZ has no Bios/$TAG entry (plan.md §12 OD-11: nothing is read there)"
for pair in "launch.sh:$SRC_LAUNCH" "default.cfg:$SRC_CFG"; do
	f="${pair%%:*}"; src="${pair##*:}"
	cmp -s "$STAGE/$PAK_SUB/$f" "$src" \
		|| die "$f inside $PAKZ differs from the tracked source $src — payload drift, re-run ./make-pakz.sh"
done
log "payload == tracked sources (launch.sh, default.cfg); archive = $(unzip -Z1 "$PAKZ" | wc -l) entries"

SHA="$(cd "$CORE/out" && sha256sum "$(basename "$PAKZ")" | awk '{print $1}')"

# --- the publishing repo's origin, in the shape the store wants ----------------
ORIGIN="$(git -C "$PAKREPO" remote get-url origin 2>/dev/null || true)"
[ -n "$ORIGIN" ] || die "$PAKREPO has no origin remote; the store needs repo_url (git remote add origin ...)"
REPO_URL="$(printf '%s' "$ORIGIN" \
	| sed -e 's|^git@github.com:|https://github.com/|' -e 's|^ssh://git@github.com/|https://github.com/|' -e 's|\.git$||' -e 's|/$||')"
case "$REPO_URL" in https://github.com/*/*) ;; *) die "origin '$ORIGIN' is not a github repo url" ;; esac
log "repo_url = $REPO_URL (from $PAKREPO origin)"

AUTHOR="${GBUC_PUBLISH_AUTHOR:-$(git -C "$PAKREPO" config user.name 2>/dev/null || git config --global user.name 2>/dev/null || echo unknown)}"
DESC="${GBUC_PUBLISH_DESC:-Gamebuino Classic (ATmega328P, Nokia 5110 84x48) libretro core: plays .hex game images at full speed with mono audio. No SD-card emulation in v1.}"
UPDATE_IGNORE="${GBUC_PUBLISH_UPDATE_IGNORE:-}"

# README.md: OWNED BY THE PUBLISHING REPO (owner ruling 2026-11-29, plan.md §12 **OD-22**).
# publish.sh does NOT regenerate it on every stage: the publishing tree is the storefront surface
# (download link, install steps, caveats) and the core README is the engineering document; they
# diverge on purpose now. Gate 6 checks the contract the storefront needs and REFUSES on drift.
# `--seed-readme` runs the generator once — to bootstrap a fresh publishing repo, or to re-pull the
# core INSTALL text deliberately — and then the file is hand-owned again.
CORE_ORIGIN="$(git -C "$CORE" remote get-url origin 2>/dev/null || true)"
CORE_ORIGIN_HTTPS="$(printf '%s' "$CORE_ORIGIN" \
	| sed -e 's|^git@github.com:|https://github.com/|' -e 's|^ssh://git@github.com/|https://github.com/|' -e 's|\.git$||')"
SRC_REPO="${GBUC_CORE_REPO:-$CORE_ORIGIN_HTTPS}"
if [ "$SEED_README" = 1 ]; then
	[ "$DRY" = 1 ] && log "README.md --seed-readme: would seed from README.md's INSTALL section (dry run writes nothing)" && SEED_DRY=1 || SEED_DRY=0
	if [ "$SEED_DRY" = 0 ]; then python3 - "$CORE/README.md" "$PAKREPO/README.md" "$REPO_URL" "$NAME" "$VERSION" "$CORE_SHA" "$SRC_REPO" <<'EOF'
import sys, pathlib
core_md, out_md, repo_url, name, version, sha, src_repo = sys.argv[1:8]
text = pathlib.Path(core_md).read_text()
begin, end = "<!-- BEGIN INSTALL -->", "<!-- END INSTALL -->"
if begin not in text or end not in text:
    sys.exit("[publish REFUSE] core README.md has no BEGIN/END INSTALL markers")
install = text.split(begin, 1)[1].split(end, 1)[0].strip()
install = install.replace("nextui.gbuc.tg5040.pakz", name)
src_line = f" [{src_repo}]({src_repo})" if src_repo.startswith("http") else " (not published on GitHub yet)"
header = f"""# Gamebuino Classic (GBUC) — NextUI pak

<!-- OWNED BY THIS REPOSITORY. plan.md §12 OD-22: ./publish.sh validates this file (gate 6), it
     does not regenerate it. Re-pull the core INSTALL text on purpose with ./publish.sh --seed-readme. -->

`GBUC.pak` runs Gamebuino Classic game images (`.hex`, ATmega328P + Nokia 5110 /
PCD8544 84x48) on NextUI **tg5040** (Trimui Smart Pro / Trimui Brick) through
`gbuc_libretro.so`, a C11 libretro core (libc + libm only, no SDL, no threads).

**Download `{name}` from the [latest release]({repo_url}/releases/latest)** and unzip it at the
**root** of the SD card. `{name}.sha256` is the checksum of that archive.

The core, its spec and its evidence live in the source repository{src_line}. This repository is
the publishing surface: `pak.json` (what the Pak Store reads), the pak payload sources in `pak/`,
and the licence set. Citations in the text below (`plan.md §N`, `§12 OD-N`, `doc/…`, `handoff §N`)
point into that source repository.

| | |
|---|---|
| System / tag | [Gamebuino Classic](http://legacy.gamebuino.com/Main_Page.html) / `GBUC` |
| Platform | tg5040 |
| Content | `Roms/Gamebuino Classic (GBUC)/` — `.hex`, 8+3 (DOS) names |
| Ships | `{name}` (release asset), `Emus/tg5040/GBUC.pak/`, two samples |
| Debug log | `.userdata/tg5040/logs/GBUC.txt` |
| Licence | MIT, Copyright (c) 2026 Andrii Ivushkin, derived from Simbuino (MIT) — see `NOTICE`, `THIRD-PARTY.md` |

{install}
"""
pathlib.Path(out_md).write_text(header)
EOF
	fi
	log "README.md SEEDED into $PAKREPO from README.md's INSTALL section (one shot; it is hand-owned from now on)"
else
	[ -f "$PAKREPO/README.md" ] || die "the publishing repo has no README.md: seed it once with ./publish.sh --seed-readme (gate 6, plan.md §12 OD-22)"
	git -C "$PAKREPO" ls-files --error-unmatch README.md >/dev/null 2>&1 \
		|| die "README.md is not tracked in $PAKREPO — a hand-owned README must be committed there (git add README.md)"
	python3 - "$PAKREPO/README.md" "$REPO_URL" "$NAME" "$VERSION" "$CORE_SHA" "$SRC_REPO" "$CORE/LICENSE" <<'EOF'
import pathlib, re, sys
md, repo_url, name, version, sha, src_repo, lic_md = sys.argv[1:8]
t = pathlib.Path(md).read_text()

def die(what, fix):
    sys.exit("[publish REFUSE] README.md (gate 6): %s\n  expected: %s" % (what, fix))
# 1. the download story, named exactly release_filename (the store HEAD-checks that path daily)
if f"{repo_url}/releases/latest" not in t:
    die("no [latest release](%s/releases/latest) download link" % repo_url,
        "a link to %s/releases/latest" % repo_url)
for probe in ("`%s`" % name, "`%s.sha256`" % name):
    if probe not in t:
        die("%s is not mentioned" % probe,
            "the archive name `%s` (== pak.json release_filename) and its checksum file named there")
# 2. the licence row names the holder LICENSE names (the README and the licence set cannot disagree)
lic = pathlib.Path(lic_md).read_text()
m = re.search(r"^Copyright \(c\) (.+)$", lic, re.M)
if not m:
    die("cannot read a copyright holder out of LICENSE", "a `Copyright (c) <year> <holder>` line in LICENSE")
line = re.sub(r"\s*\(.*\)\s*$", "", m.group(1).strip())   # drop the scope marker
holder = re.sub(r"^\d{4}[\s,\-\d]*", "", line).strip()    # drop the leading year(s)
if holder not in t:
    die("the Licence row does not name the holder LICENSE names: %r" % holder,
        "the same holder string in the Licence row")
for probe in ("Simbuino", "NOTICE", "THIRD-PARTY.md"):
    if probe not in t:
        die("the licence attribution is incomplete: %s missing" % probe,
            "derived-from-Simbuino + `NOTICE` + `THIRD-PARTY.md` in the Licence row")
# 3. the v1 caveats plan.md §7 requires a README to state (the storefront must not oversell)
for probe in ("v1 caveats", "sd card emulation", "tg5050"):
    if probe not in t.lower():
        die("the v1 caveats are incomplete: %r missing" % probe,
            "a `v1 caveats` section naming no-SD-card and tg5040-only")
# 4. the citations in the text point into the core repo (a slim tree must not create dead links)
if "plan.md" not in t:
    die("no `plan.md` citation note", "a sentence saying where plan.md §N citations live")
if src_repo.startswith("http") and src_repo not in t:
    die("no pointer to the source repository %s" % src_repo, "a link to %s" % src_repo)
# 5. no footer leg (plan.md §13, 2026-11-29): the version is the tag == asset == pak.json chain,
#    proven by gates 1-4 and by the store's own verify_releases; a README line repeating it is
#    storefront noise, and the archive name + its .sha256 are already required by leg 1.
print("[publish] README.md validated as the publishing repo's own file: holder %r, caveats, licence set"
      % holder)
EOF
	log "README.md validated as owned by $PAKREPO (gate 6, plan.md §12 OD-22; --seed-readme to re-pull the core text)"
fi

if [ "$DRY" = 1 ]; then
	echo
	log "dry run: every gate passed"
	log "  version    $VERSION   (from src/libretro.c GBUC_CORE_VERSION)"
	log "  asset      $NAME  (sha256 $SHA)  ->  $REPO_URL/releases/tag/$VERSION"
	log "  archive    $PAKZ"
	log "  core       $SO  md5 $MD5_SO  built from core@$CORE_SHA"
	log "  stage dir  $PAKREPO: pak.json, LICENSE, LICENSE.TXT, NOTICE, THIRD-PARTY.md, pak/{launch.sh,default.cfg}, $NAME, $NAME.sha256, .gitignore"
	log "  README.md  validated as $PAKREPO's own file (gate 6, plan.md §12 OD-22 — not copied, not regenerated)"
	log "  mode       stage only (--commit / --tag / --release to act)"
	exit 0
fi

# --- copy ----------------------------------------------------------------------
log "staging $PAKREPO ($DIRTY)"
mkdir -p "$PAKREPO/pak"
cp "$CORE/LICENSE" "$CORE/LICENSE.TXT" "$CORE/NOTICE" "$CORE/THIRD-PARTY.md" "$PAKREPO/"
cp "$SRC_LAUNCH" "$SRC_CFG" "$PAKREPO/pak/"
cp "$PAKZ" "$PAKREPO/$NAME"
printf '%s  %s\n' "$SHA" "$NAME" > "$PAKREPO/$NAME.sha256"

if [ -d "$SRC_SHOTS" ]; then
	mkdir -p "$PAKREPO/screenshots"
	for s in "$SRC_SHOTS"/*.jpg "$SRC_SHOTS"/*.jpeg "$SRC_SHOTS"/*.png; do
		[ -f "$s" ] || continue
		cp "$s" "$PAKREPO/screenshots/"
	done
fi

cat > "$PAKREPO/.gitignore" <<'EOF'
# the .pakz and its checksum are GitHub release assets, not repo files
# (measured: ARDENS.pakz / GW_MAME.pakz / A800.zip are release assets)
*.pakz
*.pakz.sha256
*.so
.DS_Store
EOF


# pak.json: the store reads this from the DEFAULT BRANCH, live, every storefront rebuild.
# version == tag == asset name; changelog[version] must exist (the "What's new" panel).
python3 - "$PAKREPO" "$NAME" "$VERSION" "$REPO_URL" "$AUTHOR" "$DESC" "$CHANGES" "$UPDATE_IGNORE" <<'EOF'
import json, pathlib, re, sys
repo, name, version, url, author, desc, changes, ignore = sys.argv[1:9]
pj = pathlib.Path(repo) / "pak.json"
old = {}
if pj.exists():
    try:
        old = json.loads(pj.read_text())
    except Exception as e:
        sys.exit("[publish REFUSE] existing pak.json does not parse: %s" % e)

def key(v):   # newest-first ordering for the changelog map (display only)
    m = re.match(r"[vV]?(\d+(?:\.\d+){2,3})", v)
    nums = tuple(int(x) for x in m.group(1).split(".")) if m else (0, 0, 0)
    return (nums, v)

changelog = dict(old.get("changelog") or {})
entry = changes or (changelog.get(version) if version in changelog else "")
if not entry:
    print("[publish WARN] no --changes text for %s: the store's \"What's new in %s?\" panel will be "
          "empty. Re-run with --changes \"...\" to write it." % (version, version))
changelog[version] = entry

shots = []
sdir = pathlib.Path(repo) / "screenshots"
if sdir.is_dir():
    shots = sorted("screenshots/" + p.name for p in sdir.iterdir()
                   if p.suffix.lower() in (".jpg", ".jpeg", ".png"))

pak = {
    "name": "GBUC",                       # == the pak tag: the store installs Emus/<platform>/GBUC.pak
    "version": version,
    "type": "EMU",
    "description": desc,
    "author": author,
    "repo_url": url,
    "release_filename": name,             # a .pakz extension means "unzip at the SD card root"
    "changelog": {k: changelog[k] for k in sorted(changelog, key=key, reverse=True)},
    "screenshots": shots,                 # fetched from raw.githubusercontent main/<path>
    "platforms": ["tg5040"],
}
if ignore:
    pak["update_ignore"] = [p.strip() for p in ignore.split(":") if p.strip()]

pj.write_text(json.dumps(pak, indent=2, ensure_ascii=False) + "\n")
print("[publish] pak.json written: %s %s, asset %s, screenshots %d, changelog %d entries"
      % (pak["name"], version, name, len(shots), len(pak["changelog"])))
EOF

git -C "$PAKREPO" add -- pak.json README.md LICENSE LICENSE.TXT NOTICE THIRD-PARTY.md \
	".gitignore" "pak/launch.sh" "pak/default.cfg" 2>/dev/null \
	|| die "git add failed in $PAKREPO"
if [ -d "$PAKREPO/screenshots" ]; then
	git -C "$PAKREPO" add -- screenshots >/dev/null
fi
log "staged in $PAKREPO: pak.json README.md LICENSE LICENSE.TXT NOTICE THIRD-PARTY.md .gitignore pak/launch.sh pak/default.cfg$(ls "$PAKREPO/screenshots" >/dev/null 2>&1 && echo ' screenshots')"

# --- commit / tag / release ----------------------------------------------------
# The printed list is mode-aware: every line is a step this run did NOT do.
# Measured 2026-11-30 with 1.0.0: `git push origin 1.0.0` right after a stage run died with
# "source ref 1.0.0 does not match any ref" — stage/commit modes create **no tag**, and a push
# cannot invent one. Stage mode also commits nothing, so the push line is preceded by the commit
# it needs. And gh is authenticated independently of git: an SSH remote does not log gh in.
say_next() {
	echo
	log "next steps (mode: $MODE — steps this run already did are not listed):"
	echo "  cd $PAKREPO"
	if [ "$MODE" = stage ]; then
		echo "  git commit -m \"GBUC $VERSION: publish $NAME\"    # stage mode stages, it never commits"
	fi
	case "$MODE" in
		stage|commit)
			echo "  git tag -a $VERSION -m \"GBUC $VERSION\"      # tag == version; push <tag> needs an EXISTING tag"
			;;
	esac
	echo "  git push origin main && git push origin $VERSION"
	if ! command -v gh >/dev/null 2>&1; then
		echo "  # gh is not installed: install it, or create the release in the web UI"
	elif ! gh auth status >/dev/null 2>&1; then
		echo "  gh auth login        # gh needs its own API token; the git remote's SSH key is not enough"
	fi
	echo "  gh release create $VERSION $NAME $NAME.sha256 --generate-notes -t \"$VERSION\""
	echo "  # asset name must equal release_filename; tag must equal version"
	echo "  # verify the store's daily HEAD-check: curl -I $REPO_URL/releases/download/$VERSION/$NAME"
	echo "  # store submission: https://github.com/LoveRetro/nextui-pak-store/issues/new?template=new-pak-submission.yml"
}

if [ "$MODE" = stage ]; then
	say_next
	exit 0
fi

CHANGES_MSG="${CHANGES:-$VERSION}"
git -C "$PAKREPO" commit -q -m "GBUC $VERSION: publish $NAME

core: gamebuino-classic-libretro @ $CORE_SHA
core md5: $MD5_SO
archive sha256: $SHA
changelog: $CHANGES_MSG
Generated by ./publish.sh (gates: src/libretro.c version string in the .so, plan.md §8 audit,
archive freshness, pak contract + md5, payload == tracked sources)."
log "committed in $PAKREPO"
[ "$MODE" = commit ] && { say_next; exit 0; }

git -C "$PAKREPO" tag -f "$VERSION" -m "GBUC $VERSION"
log "tagged $VERSION in $PAKREPO"
[ "$MODE" = tag ] && { say_next; exit 0; }

command -v gh >/dev/null || die "--release needs gh (install it, or run the printed commands by hand)"
gh auth status >/dev/null 2>&1 \
	|| die "--release needs an authenticated gh (gh auth login): refusing to push main + $VERSION and leave a tag with no release behind"
git -C "$PAKREPO" push origin main
git -C "$PAKREPO" push origin "$VERSION"
( cd "$PAKREPO" && gh release create "$VERSION" "$NAME" "$NAME.sha256" \
	--generate-notes -t "$VERSION" -n "$CHANGES_MSG" ) \
	|| die "gh release create failed (a release for $VERSION may already exist: gh release upload $VERSION $NAME $NAME.sha256 --clobber)"
log "released: $REPO_URL/releases/tag/$VERSION (asset $NAME + $NAME.sha256)"
log "verify from the store's side: curl -I $REPO_URL/releases/download/$VERSION/$NAME"
