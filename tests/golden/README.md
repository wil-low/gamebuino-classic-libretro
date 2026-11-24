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

The file's header also carries the knob census (`# K …`) the snapshot was made
with; `tests/smoke --golden=` prints `WARN knobs differ` when the build being
checked was built with different knobs.
