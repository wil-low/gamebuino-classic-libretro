Measured your tree first, because the answer depends on the shape of *this* repo:

```
tracked total 6.7 MB   doc/ 4.39 MB (65%)   of which doc/device-logs/ 3.4 MB (50% of the whole repo)
src/ 913 KB · tests/ 1.15 MB · tools/ 122 KB · root 145 KB · .git/ 33 MB
plan.md 3511 lines/308 KB · simulation-flaws.md 3883 lines/323 KB · progress.txt 3645 lines (already gitignored)
src/*.c cite: 35 distinct "plan.md §N" + "handoff §N" + "plan2-port §N" + F-numbers
```

## The constraint that decides everything here

Your source comments cite the docs (`src/cpu.c:51 handoff §8.1`, `plan.md §6.2`, F14 in `src/cpu.c:962`). So the docs are not "extra material", they are a **referenced namespace**. A publishing branch that drops `doc/plan.md` and `doc/HANDOFF-M1b.md` turns every source header into a dead link. That rules out "tidy by hand" and "publish the slim files".

## What people actually do (in rough order of frequency)

1. **One branch, publish by export — not a publishing branch.** `.gitattributes` with `export-ignore` + `git archive`, so the release tarball is the slim tree and the git tree stays whole. Zero fork to rot, code citations keep resolving, and the tarball is what people download.
2. **Subtree/whitelist split to a public remote** (`git subtree split -P . --squash` on a file whitelist, force-push to the public `main`). This is the standard "private working repo + public mirror" for indie emulators. Needs a script + CI, never a manual copy.
3. **Big evidence out of git, into GitHub *release assets***. Logs, `.pakz`, hex artifacts. Standard for emulators; keeps the clone light and the evidence dated per release.
4. **Audience directories** (`docs/` user-facing vs `dev/` journal/ledger), and a `CHANGELOG.md` generated from the dated journal — never hand-written twice.
5. **Committing the AI workflow files.** AGENTS.md / CLAUDE.md are increasingly committed, ~10 KB is cheap, and they are the *cheapest* legibility win a repo can have. Nobody commits the journal.

Publishing *branches* are the pattern people abandon: the diff between `main` and `publish` becomes the bug factory (stale README, license files that drift, citations that die).

## What I'd classify for GBUC

**SHIP** — `README.md`, `LICENSE*`, `NOTICE`, `THIRD-PARTY.md`, `CHANGELOG.md` (new, generated from `doc/journal/2026-11.md`), `doc/plan.md` (spec, numbering frozen = fine), `doc/HANDOFF-M1b.md`, `doc/simulation-flaws.md`, `doc/port-simbuino-gaps.md`, `doc/sdcard.md`, `AGENTS.md`, `Makefile`, `src/`, `tests/` (incl. probes — they are your repro culture in executable form), `tools/`, `.gitignore`.

**DEV-only** (public-ignored, kept in your tree) — `progress.txt` (already), `doc/journal/`, `doc/GRILL-ME.md` (interview transcript), `doc/device_runs.md`, `doc/source_comparison.md`, `.pi/`, `patches/`.

**NEVER** — `doc/device-logs/` (3.4 MB → release assets), `doc/artifacts/*.hex.xz` (same), `build/ out/ dist/**/*.so vendor/ tests/games/ pi-session-*.html` (already ignored, correct).

The one real edit I'd make: `plan.md`'s append-only §13 dated record is what makes 308 KB read as a wall. Cut §13's dated rows to `CHANGELOG.md`/`doc/journal/`, keep §1-§12 with their section numbers untouched — citations survive, the body drops to something a newcomer reads.

## What NOT to filter

The F1–F9 ledger with repro commands and the "measure, then design" rule. Public libretro cores have essentially zero design documentation; your evidence trail is the differentiator and the thing reviewers of an emulator core trust. Verbosity worth cutting is *append-only session chatter*, not measurement.

Want me to write `publish.sh` (whitelist split + `export-ignore` + link check that fails on a dead `plan.md §N`) plus the `§13 → CHANGELOG.md` extraction? I'd do it as a gate-checked script, not a one-shot tidy.

---

# Part 2 — the publishing contract, measured 2026-11-28

Evidence read from the repos themselves (`git clone --depth 1` of
`LoveRetro/nextui-pak-store`, `KrutzOtrem/nextui-a800`, `amayer5125/nextui-arduboy-pak`,
`usasha/nextui-gw-mame-pak`; release assets fetched with the GitHub API + `unzip -l`).
Store code paths quoted below are from the store repo: `README.md`, `models/pak.go`,
`app/storefront_builder.go`, `utils/functions.go`, `ui/pak_info.go`,
`.github/workflows/{build_pak,process_new_pak,verify_releases,build_storefront}.yml`,
`.github/ISSUE_TEMPLATE/new-pak-submission.yml`.

Publishing: **publishing repo + release asset (the community shape)** — `/home/willow/prj/nextui/nextui-gbuc-pak`
+ `./publish.sh` (2026-11-28, plan.md §7/§13): the `.so` is always built by hand
(`./build-tg5040.sh` → `./make-pakz.sh`); `publish.sh` compiles nothing, it gates (version string in the `.so`,
§8 audit, archive freshness, §7 contract + core md5, payload == tracked sources) and copies
`pak.json`, the licence set, `pak/{launch.sh,default.cfg}` and
`GBUC.pakz` + `.sha256` (**release assets, never committed**). `README.md` is **not** in that copy list —
it belongs to the publishing repo (rule 8). The contract it enforces is measured below.

## The store's rules (the things that are *checked*, not stylistic)

1. **`pak.json` at the repo root of the default branch.** `storefront_builder.go` fetches
   `api.github.com/repos/<owner>/<repo>/contents/pak.json` with **no ref** → the default branch.
   It unmarshals the whole `Pak` struct from **our** file and only re-attaches `id`,
   `storefront_name`, `previous_names`, `previous_repo_urls`, `repo_url`, `categories`,
   `large_pak`, `disabled` from `storefront_base.json`. Consequence: **everything the device
   shows and downloads — `version`, `release_filename`, `changelog`, `screenshots`,
   `platforms`, `scripts`, `update_ignore` — is ours to maintain, live, on `main`.**
2. **Required fields** (validated in `process_new_pak.yml`): `name`, `version`, `type`,
   `author`, `release_filename` (`description`, `repo_url`, `platforms` required by the README).
   `type` ∈ {`TOOL`,`EMU`}. For an emulator, `name` **is the pak tag** — it becomes the install
   directory (`utils/functions.go`: `Emus/<platform>/<name>.pak`). For us that is `GBUC`.
3. **Version is a SemVer the store can compare**: `/^[vV]?\d+(\.\d+){2,3}(-<pre>)?(+<build>)?$/`.
   `vX.Y.Z` preferred, `vX.Y.Z.W` allowed, prerelease ranks below. A non-matching `version`
   makes our entry appear in the store's daily *Invalid Pak Versions* issue. Our core string is
   **`1.0.0`** (`src/libretro.c:54 GBUC_CORE_VERSION`, bumped from `0.1.0-m1` on 2026-11-29,
   plan.md §12 **OD-21**) and it passes the regex; `1.0.0` (no `v`) is the published shape — the
   store compares the bare form, and `publish.sh` gate 1 requires this exact string inside the
   cross `.so`.
4. **Tag ↔ version ↔ asset are one chain.** Tag must equal `version`; the asset filename must
   equal `release_filename`; the store's daily `verify_releases.yml` HEAD-checks
   `<repo>/releases/download/<version>/<release_filename>` and files a public
   *Broken Release Artifacts* issue naming us when it 404s. **A `pak.json` bump on `main` with no
   matching release breaks our store entry immediately** — so version, tag and asset are bumped
   by one script, never by hand.
5. **Archive shape is decided by the filename's extension** (`utils/functions.go:122`):
   - `*.pakz` → unzipped **at the SD root**: the archive must carry the `Emus/<platform>/<TAG>.pak/`
     path (and anything else we stage, e.g. `Roms/…`, `Bios/…`). This is exactly
     `make-pakz.sh`'s output.
   - anything else → unzipped **into** `Emus/<platform>/<name>.pak` (`Tools/…` for a TOOL), so the
     archive root must be the pak's *contents*. That is A800's shape (`A800.zip` =
     `atari800_libretro.so`, `launch.sh`, `default.cfg`, no folders).
   - **We ship `.pakz`, so `release_filename` must end in `.pakz`.** Community naming is
     `<TAG>.pakz` (`ARDENS.pakz`, `GW_MAME.pakz`); ours is `nextui.gbuc.tg5040.pakz`.
6. **`update_ignore`** (pak.json, glob list) is honoured by the updater (`ShouldIgnoreFile`) —
   patterns matched are **not** overwritten on update. Because our `.pakz` re-unzips `Roms/Gamebuino
   Classic (GBUC)/` at the SD root on every store update, that list is the only lever that keeps a
   user's own ROM folder/saves from being re-merged with our samples.
7. **`changelog` key must equal `version`** — `ui/pak_info.go` renders "What's new in X?" only if
   `changelog[version]` exists. So the changelog map is written *by the release script*.
8. **`screenshots` are repo paths on `main`**: fetched as
   `raw.githubusercontent.com/<owner>/<repo>/refs/heads/main/<path>`. They must be committed
   files (store ships `.jpg`), not release assets.
9. **Submission is an issue, not a push**: `issues/new?template=new-pak-submission.yml` asks for
   display name, repo URL, categories (we are *Emulators*), experimental yes/no, plus checkboxes
   attesting pak.json + tagged release + asset. The bot validates, dedupes against
   `storefront_base.json`, and opens the PR that adds our entry (156 paks + 6 experimental today).
10. `scripts` (`post_install`/`post_update`/`post_uninstall`, path + args) exist in the model; **no
    reference pak uses them** — not needed for us.

## The three publishing models (measured)

| | repo contents | how the `.so` is built | how the archive is published | git hygiene |
|---|---|---|---|---|
| **`nextui-a800`** (KrutzOtrem) | 7 tracked files: `atari800_libretro.so` **committed**, `launch.sh`, `default.cfg`, `pak.json`, `README.md`, `LICENSE`, FUNDING. No core source. 1 commit in the shallow clone. | elsewhere (upstream Atari800 core); the repo is the pak | `A800.zip` (3 files at zip root) attached to tag `v0.4.2` by hand | binary-in-git, human-scale; `release_filename: A800.zip` = non-pakz shape |
| **`nextui-arduboy-pak`** (amayer5125) | 6 tracked files, **no binary, no core source** — the core is upstream (`tiberiusbrown/Ardens`) cloned at a pinned tag `v0.25.11` | **CI**: `.github/workflows/release.yml`, matrix over tg5040/tg5050/my355/h700, `container: ghcr.io/loveretro/<target>-toolchain:main`, cmake, `aarch64-nextui-linux-gnu-strip` | on tag `[0-9]+.[0-9]+.[0-9]+`: CI assembles `Emus/<t>/ARDENS.pak/{launch.sh,default.cfg,ardens_libretro.so}`, `zip -r ARDENS.pakz Emus`, `softprops/action-gh-release` | nothing generated is committed; a tag is the only release trigger; README = install steps + `Roms/Arduboy (ARDENS)` + log path |
| **`nextui-gw-mame-pak`** (usasha) | full build project: `pins.env` (every version/digest/sha256), `Dockerfile`, `build.sh`, `assemble.sh`, `deploy.sh`, `package.sh`, `patches/*.py`, `pak/` payload, `media/` 56 covers, `roms/map.txt`, `CREDITS.md`; `out/` gitignored | locally in Docker, no CI; every input pinned + re-verified, `out/BUILD-INFO.txt` records toolchain + hashes | `package.sh` writes a **deterministic** `GW_MAME.pakz` (`SOURCE_DATE_EPOCH`, sorted members, dir entries for `Roms/…`, `.media/`, `.artwork/`) + `.sha256`; asset pair published on tag `v0.2.0` | explicit "Store submission (pak.json) is a separate later step"; `pak.json` shipped from day one; README documents layout, reproducibility limits, caveats |

Read of the three: **nobody publishes a publishing branch.** The artefact is a GitHub **release
asset named exactly like `release_filename`**, and the repo is either the pak payload (a800),
the CI wrapper (arduboy) or the reproducible build (gw-mame). GBUC is structurally the gw-mame
model (own source, own toolchain container, own assemble script) with a800's single-platform
scope.

## GBUC gap list (what `make-pakz.sh` already gives vs what publishing needs)

Already right: `.pakz` rooted at the SD root with the core **inside** the pak; `default.cfg`;
`launch.sh` with the standard minarch template; `Roms/Gamebuino Classic (GBUC)`; `Bios/GBUC/`;
§8 `.so` audit (`tools/audit-so.sh` DT_NEEDED/GLIBC_2.17/`retro_` exports/purity) run as a
**packaging gate** — none of the three references audits its binary; a pak-local
`README.txt` (plan.md §7); `LICENSE`/`LICENSE.TXT`/`NOTICE`/`THIRD-PARTY.md`.

Missing, in dependency order (status 2026-11-28, after `./publish.sh` landed):

1. **`pak.json`** (root) — **done, generated by `publish.sh`**: `name: "GBUC"`, `type: "EMU"`,
   `version` from `GBUC_CORE_VERSION`, `author`, `repo_url` from the publishing repo's `origin`,
   `release_filename`, `platforms: ["tg5040"]`, `description`, `changelog[version]`, `screenshots`.
   (`update_ignore` intentionally empty — see the open list at the end of plan.md §13.)
2. **A remote + a tag.** **Remotes exist** (`wil-low/nextui-gbuc-pak`, `wil-low/gamebuino-classic-libretro`);
   the first tag is not cut yet. plan.md §1 keeps Pak Store submission out of v1 scope, so submission is
   still a phase, not a fix.
3. **Asset naming** — **decided: `GBUC.pakz`** (`publish.sh` copies
   `out/nextui.gbuc.tg5040.pakz` → `GBUC.pakz`; the `.pakz` suffix is what makes the store unzip at the
   SD root). `make-pakz.sh`'s own name stays as the development artifact name.
4. **Release automation with one version source** — **done**: `GBUC_CORE_VERSION` is the source; the tag,
   `pak.json:version` and `changelog[version]` are derived from it by `publish.sh`.
5. **CI** — **open, deliberately manual now** (owner's instruction: the `.so` is built by hand).
   arduboy's job remains the template: same toolchain image, our gates, then the asset.
6. **sha256** — **done** (`GBUC.pakz.sha256`, published as a second asset per gw-mame). **Deterministic zip
   is open** (`SOURCE_DATE_EPOCH`, sorted members): it would make our md5 ritual a stable archive checksum.
7. **Screenshots committed on `main`** — **open**: `publish.sh` copies `screenshots/*.jpg|png` if the core repo
   has them, and writes the list into `pak.json`; today there are none, so the store's info page is text.
8. **README user shape** — **owned by the publishing repo** (owner ruling 2026-11-29, plan.md §12 **OD-22**):
   the publishing `README.md` is a hand-maintained file **tracked in `nextui-gbuc-pak`**, and `publish.sh`
   **validates it, never regenerates it** (gate 6). Rationale: the publishing tree is the storefront surface
   (download link, install steps, caveats, log path) while the core README is the engineering document — they
   now diverge on purpose, and a generated file in a repo with no commits is not owned by anybody.
   What gate 6 refuses on: no `[latest release](<repo_url>/releases/latest)` link; the archive name !=
   `release_filename` (or its `.sha256` unmentioned); a Licence row that does not name the holder `LICENSE`
   names, or missing `Simbuino` / `NOTICE` / `THIRD-PARTY.md`; incomplete v1 caveats (`v1 caveats`,
   `SD card emulation`, `tg5050`); no `plan.md` citation note / no source-repo pointer (rule: a slim tree
   must not create dead links); and a `README.md` that is not tracked in git. **There is no footer leg**
   (removed 2026-11-29, plan.md §13): the footer line `Published version: … · core commit … · archive …`
   was storefront noise — the version is the `pak.json` == tag == asset chain (gates 1-4 + the store's daily
   `verify_releases`), the archive name and its `.sha256` are required by leg 1 in the download paragraph, and
   the core commit is a hash of a repository a reader may not be able to open. Consequence stated plainly: a
   hand-owned README that names a stale version is **no longer caught by our gate** (measured: a README
   reading `Published version: 0.0.1 · core commit deadbee` passes gate 6 today; removing the download link
   still REFUSEs). Bootstrap/refresh is explicit: `./publish.sh --seed-readme` writes the
   file once from the core README's `BEGIN/END INSTALL` section (with an OWNED-BY-THIS-REPO marker at the
   top) and the file is hand-owned again immediately after.
9. **Not published**: `doc/device-logs/`, `doc/artifacts/`, corpus `.hex` — release **assets**
   (Part 1), never repo files.

Open (owner's call, all of it outside plan.md §1's v1 scope): ~~the version to publish first~~ —
**answered 2026-11-29: `1.0.0`** (plan.md §12 **OD-21**), the asset name, whether the shipped samples
belong in a store-updated `.pakz` at all (update-ignore vs. ship-nothing), CI on by default, and
which screenshots.

## Addendum 2026-12-04 (owner: "publish.sh should include all targets")

Gap-list item 1's `platforms: ["tg5040"]` is **superseded**: publishing is multi-target in ONE
asset — `platforms: ["tg5040","tg5050","my355","h700"]` (device names per owner: tg5040 = Trimui
Smart Pro / Brick / Brick Pro, tg5050 = Trimui Smart Pro S, my355 = Miyoo Flip, h700 = Anbernic
RG XX (H700)). The asset is the combined `out/nextui.gbuc.all.pakz` from `./make-pakz.sh cross_all`
(`Emus/<platform>/GBUC.pak/` ×4 + shared `Roms/…` + `Bios/GBUC/`), i.e. the arduboy model this
Part-2 read already measured (`zip -r ARDENS.pakz Emus`, one asset, CI matrix over the four).
`publish.sh` gates per target (audit + version string + freshness + packed-core md5 + §7 contract
+ payload == the one tracked payload pair) and refuses an `Emus/<other>` dir. plan.md §13 carries
the dated record.
Addendum 2 (2026-12-04, owner: "don't add README.txt into GBUC.pak folders"): the pak payload is
`launch.sh` + `default.cfg` + `gbuc_libretro.so` only — the pak-local `README.txt` listed as
"Already right" above is **gone**; the install text lives in the core README and the storefront
README (§12 OD-22). Both contract whitelists enforce it, so stale staged copies are deleted.
Addendum 3 (2026-12-04, owner: "Move the canonical pair out of dist/"): the tracked payload pair is
`pak/{launch.sh,default.cfg}` in the core repo, not `dist/Emus/tg5040/GBUC.pak/` — `dist/` is fully
gitignored artifacts from now on. Part 2's dist paths (and the rule-5 line's `dist/**/*.so`) read
as history.
