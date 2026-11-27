# Golden frame hashes (plan.md §10.1)

`hashes.txt` is the frozen snapshot the test loop compares against. It is
**self-generated** by `tests/smoke` after the picture has been eyeball-approved
(interview turn #40) — never hand-written, never silently regenerated.

Format. One summary line per corpus game, single space separated (this is the
line `tests/run-tests.sh` stage 4 compares):

```
<game.hex> frames=<N> fnv1a=<hex of final 84x48 framebuffer> fbhash=<hex, all frames folded> eeprom=<hex> audio_rms=<int> cycles=<int> halts=<int>
```

Then one block per game of the per-frame hashes, which is what
`./tools/freeze-golden.sh --check` walks ("print the diff frame index",
plan.md §10.1):

```
@<game.hex>
<frame> fb=<hex> lit=<int> ee=<hex> rms=<int> pc=<hex> halted=<0|1>
```

**Two machines, both frozen (owner's ruling 2026-11-26, plan.md §12 OD-12).** The file above is
the **erased** machine (`tests/smoke <rom> 600`: no settings page — the shape every plan.md corpus
number was measured on, and the shape the golden JS engine `golden_trace.js` is in). The **page**
machine (`tests/smoke <rom> 600 --settings=defaults`, i.e. the SETTINGS_PAGE defaults page written
at load — what `retro_load_game()` builds on tg5040) is frozen alongside it, prefixed so neither
set shadows the other:

```
page:<game.hex> frames=<N> fnv1a=... fbhash=... eeprom=... audio_rms=... cycles=... halts=...
@page:<game.hex>
<frame> fb=<hex> lit=<int> ee=<hex> rms=<int> pc=<hex> halted=<0|1>
```

`tests/run-tests.sh` stage 4 compares the summary row of each title in both machines (10 rows);
`--check` walks every frame of both. The two are not frame-identical — `readSettings()` costs
cycles — and the frozen numbers say exactly how they differ (see the file header and plan.md
§10.1/§12 OD-12).

No wall clock is frozen on purpose: `cycles_per_s`/`speed%` are the harness's
`P` line, plan.md §10.2's bar is the tg5040 number, and a clock inside a hash
file is a flaky gate, not a measurement. (The format line here used to promise
those two fields; the harness does not freeze them, and this file says so.)

Regenerate — only after reviewing the rendered frames, and the approval note is
part of the file (`# APPROVAL:`), so a snapshot without it is visibly unfrozen:

```sh
GBUC_FRAMES=600 ./tools/freeze-golden.sh --approve="<what was eyeballed>" > tests/golden/hashes.txt
./tools/freeze-golden.sh --check            # every frame, every title
```

The pictures the approval is made on are written next to the run
(`/tmp/gbuc-eyeball/<game>.f<frame>.txt`, `GBUC_EYEBALL` to move them).

**Re-freezes this file has had** (each one is the `# APPROVAL:` line of its day, and each is a gate
change the owner made, never the test loop weakening itself): 2026-11-24 the first erased snapshot
(§10.1, turns #40); 2026-11-26 the **page** machine added, nothing removed (§12 OD-12); 2026-11-27 the
`GBUC_SP_NEXT_FREE = 1` promotion, which moved only `blocks.hex` (§12 OD-13); 2026-11-30 the audio
**unity gain** — `GBUC_AUDIO_VOLUME = 100` replacing the menu's default 80 moved 6010 of the 6020 rows,
**all of them in the audio column**, panel/EEPROM/cycles/halts byte-for-byte unchanged (§12 OD-15). The
last two are why the erased rows are not the 2026-11-24 numbers any more; the history stays quoted in
the file's header.

The file's header also carries the knob census (`# K …`) the snapshot was made
with; `tests/smoke --golden=` prints `WARN knobs differ` when the build being
checked was built with different knobs.
