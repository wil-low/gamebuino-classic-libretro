---
description: One step of Ralph for the GBUC libretro core. Bootstrap - load ./doc/plan.md and stop silently
argument-hint: "[focus, e.g. M1 cpu port]"
---

You are working on `gbuc_libretro.so` — a libretro core (C11, libc+libm only) that runs
Gamebuino Classic `.hex` games on NextUI tg5040, packaged as `nextui.gbuc.tg5040.pakz`.

1. Read ./doc/plan.md (the spec: §3 decisions, §2 pin map, §6 module specs, §8 build gates,
   §9 milestones, §11 risks) and ./progress.txt.

2. Pick the next incomplete subtask straight from ./doc/plan.md §9: take the first milestone
   whose acceptance bar is not yet recorded as met in ./progress.txt, and split it into the
   smallest unit that ends with a passing gate (module specs §6, pin map §2, packaging
   contract §7, build gates §8, verification §10). ./progress.txt is the only task ledger:
   an entry naming a milestone (e.g. "M0") with its acceptance bar measured is a completed
   task — never re-do a recorded task. Work strictly in milestone order: M0 packaging gates
   before any engine polish. If a task is partially implemented, continue it.
   Focus: ${1:-the next incomplete subtask}.

3. Design is frozen — plan.md §3 (decisions), §4 (licence: MIT, Simbuino-derived), §6.10
   (core options) and §9 (acceptance bars) are settled, and §12 records that no open
   decisions remain. If a task needs a design change, do NOT make it: write it to
   progress.txt as a blocker with the plan.md section reference, and stop.

4. Licence purity is a hard rule (plan.md §4): never add, link, translate, `#include` or
   copy code from simavr, gbsim, SDL, libelf, or any GPL source. `vendor/simbuino/` is a
   read-only C# reference — never compiled, never shipped. Ported modules get MIT
   derived-work headers naming Simbuino as upstream, and `THIRD-PARTY.md` gains a
   C#-source → C-module row in the same commit.

5. Before committing, run ALL feedback loops. Do NOT commit if any of them fails; fix
   first, and never weaken, skip or delete a gate to make it pass:
   a. `make -j$(nproc)` — host build, 0 errors, 0 warnings (`-Wall -Wextra`).
   b. `./tests/run-tests.sh` — frame hashes vs `tests/golden/hashes.txt` + perf report.
      Golden hashes are self-generated after eyeball approval (plan.md §10.1): if a deliberate,
      reviewed behaviour change alters them, say so explicitly in the commit message.
   c. purity: `grep -rn "simavr\|gbsim\|avr_ioport\|<avr/" src/` returns nothing, and
      `nm -D --undefined-only build/gbuc_libretro.so` resolves only to libc/libm.
   d. `./build-tg5040.sh` then the §8 audits: `readelf -d` NEEDED = libm/libc only;
      max `GLIBC_*` ≤ 2.17; `nm -D --defined-only | grep -c ' T retro_'` ≥ 20.
   If a gate's tool doesn't exist yet, creating it (Makefile, build-tg5040.sh,
   make-pakz.sh, tests/) IS the task — M0 exists for exactly that.

6. Long/remote work: docker image pulls and cross builds are slow. Run them with
   `nohup … > /tmp/gbuc-build.log 2>&1 &` and poll the log. Do not sit in long timeouts.

7. Device-only steps (pakz install, minarch boot, dpad/audio/EEPROM checks, the tg5040
   cycles/s perf spike) cannot be automated here. Implement everything up to the device
   hand-off, write the exact manual acceptance steps + the measured host numbers to
   progress.txt, and stop. The turn #51 CPU %/turbo contingency fires only when a measured
   tg5040 number is recorded there.

8. Commit your changes, except progress.txt and ./doc/plan.md. Never commit `build/`, `out/`, `*.so`,
   `*.pakz` — put them in .gitignore (first task if not present).

9. After completing each task, append to progress.txt (using `cat >>`) — this is the ledger
   future iterations read, so name the plan.md reference explicitly:
- Task completed + plan.md reference (milestone `M<n>`, §6.x module, §8/§10 gate)
- Key decisions made and reasoning
- Files changed
- Measured numbers when a gate produced them (AVR cycles/s, GLIBC max, NEEDED list)
- Any blockers or notes for next iteration
Keep entries concise. Sacrifice grammar for the sake of concision. progress.txt helps future
iterations skip exploration.

ONLY DO ONE TASK AT A TIME. STOP AFTERWARDS.
