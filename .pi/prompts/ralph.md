---
description: One step of Ralph for the GBUC libretro core
argument-hint: "[focus, e.g. P0.1 SPI semantics]"
---

`gbuc_libretro.so` — C11 libretro core (libc+libm only) running Gamebuino Classic `.hex` on
NextUI tg5040 as `out/nextui.gbuc.tg5040.pakz`; MIT→MIT port of Simbuino, so
`vendor/simbuino/src/Simbuino.Emulator/*.cs` is a reference tree, never a build input.
**AGENTS.md is loaded with the project: it is the routing table and the working rules — obey it,
do not re-read it, do not repeat it here.**

1. Bootstrap: read @progress.txt and @doc/plan2-port.md. Then read only what the focus names:
   `doc/plan.md` → the cited `§N` (sections are never renumbered; code comments cite them) plus
   §8 gates, §12/§13 when ratifying; `doc/port-simbuino-gaps.md` → the module's audit rows;
   `doc/simulation-flaws.md` → the `F#` sections; `doc/HANDOFF-M1b.md` → the `handoff §N` of
   cpu/ctx/bus/timer. Locate with `grep -n`, read with `offset`/`limit`: the doc set is
   ~125 KB ≈ 31 k tokens and must not be bulk-read. Stop silently if the focus is unclear.

2. Next task = the first item of plan2 §5's sequence
   (P0.1→P0.2→P0.3→P0.4→P0.5→P0.6→P0.7→P1→P2→P3→P5→P4→P6, P-doc interleaved) whose acceptance
   bar is not recorded in progress.txt; partially implemented → continue it. Do the smallest unit
   that ends with a passing gate. Gaps inside the already-ported modules come before the missing
   models (plan2 §0), and a green gate is not closure: the skipped upstream semantic is
   implemented behind a measured knob, or ratified in plan.md §13.
   Focus: ${1:-the next incomplete subtask}.

3. Gates are never edited, never a `ran=true` fudge (plan.md §8, plan2 §1). `make -j8`
   warning-free, then `tests/run-tests.sh` (8 stages) against the plan2 §0 baseline — the three
   `PC=0x3FFE` halts (blocks/a2k/moumou, stalls 503/501/383, rc=1) and the frame-hash stage
   SKIPping (`tests/smoke` + `tools/freeze-golden.sh` land with P3). Device:
   `nohup ./build-tg5040.sh tg5040 > /tmp/gbuc-build.log 2>&1 &` (docker toolchain image; it runs
   `tools/audit-so.sh`) → `./make-pakz.sh` → report tg5040 AVR cycles/s (gate ≥ 100 % of 16 MHz).

4. Ship each plan2 item complete: code + knob with **both** knob values measured, a
   `tests/*_test.c` stage, a corpus A/B with its probe command, a `THIRD-PARTY.md` provenance/
   divergence row, a progress.txt entry, a plan.md §13 bullet. Engines compared per frame, never
   per instruction (`node tests/golden/golden_trace.js …`). Commits per AGENTS.md: task-related
   source + docs only, no `git add -A`, no session exports, no `tests/probe_*` binaries, message =
   what was measured + its repro command.

5. Append to progress.txt (`cat >>`, newest at the end, never rewritten): the plan2 §3/§4 item,
   commands with real numbers, files changed, blockers for the next iteration. Concise beats
   grammar — this file is what lets the next step skip exploration.

ONLY ONE SUBTASK PER STEP. STOP AFTERWARDS. Stop early too if blocked on an open plan2 §2 decision
(D1-D9, awaiting OD-2…OD-10 in plan.md §12), on tg5040 hands-on you cannot do, or on a gate whose
acceptance bar would have to change — that call is the user's (e.g. flaws F2).
