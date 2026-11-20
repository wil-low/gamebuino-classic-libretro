# Golden frame hashes (plan.md §10.1)

`hashes.txt` is the frozen snapshot the test loop compares against. It is
**self-generated** by `tests/smoke` after the picture has been eyeball-approved
(interview turn #40) — never hand-written, never silently regenerated.

Format, one line per corpus game, single space separated:

```
<game.hex> frames=<N> fnv1a=<hex of final 84x48 framebuffer> fbhash=<hex, all frames folded> eeprom=<hex> audio_rms=<float> cycles_per_s=<int> speed%=<float>
```

Regenerate (only after reviewing the rendered frames, and say so in the commit message):

```sh
GBUC_FRAMES=600 ./tools/freeze-golden.sh > tests/golden/hashes.txt
```

Empty here on purpose: the smoke harness (`tests/smoke.c`) lands with milestone M1.
