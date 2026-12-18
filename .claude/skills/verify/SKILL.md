---
name: verify
description: How to check a change in ios27-redfin quickly - picking the cheapest check that proves it, from host checks through one targeted look on the phone to the merge smoke test, and how to run A/B benchmarks in fewer minutes. Use when deciding whether a change works, before writing "verified" in a checkpoint, when benchmarking, and before merging a task.
---

# Verifying a change, fast

The owner wants short edit-test loops. Each iteration needs one check that would fail if the change were wrong, not
every check there is. Pick the cheapest tier that can show it, stop there, and say in the checkpoint which level you
reached (AGENTS.md "Verification levels"): "driver-verified, iOS side unchecked" is a fine place to iterate from, as
long as it is written that way. The longer checks belong at the merge, once.

Any agent can read this file; Claude Code also loads it as the `verify` skill.

## Tiers, cheapest first

**0. Host (seconds, automatic).** In Claude Code the Stop hook runs `tools/hooks/agent-check.py` on every checkout you
edited: syntax of changed Python/shell/JSON, the guard and agent test suites when `tools/` changed,
`xnu-diff-audit.py --check` when `xnu/src/` changed, `validate-repo.py`. ~6 s, skipped when nothing changed since the
last pass. Other agents run it by hand: `python3 -I tools/hooks/agent-check.py` from the worktree (`--all` for all).
A kernel change also has to build; nothing on the phone is worth doing before that.

**1. Boot (one `pa27 cycle`, ~1-2 min).** `pa27 cycle` / `pa27 boot` already check `kern.uuid` against the image, so a
`boot-seen ... verified` line is the boot check: do not add `pa27 snap` just to see the uuid again. Read
`pa27 snap --short` when you need the sysctls it lists, and before trusting a measurement if another session may have
booted since (`pa27 holder`, `pa27 log 5`).

**2. One targeted proof (seconds to a minute).** Show the one thing the change was for, from the highest level that
is cheap: the userland result when it is (preferred), else the driver. Examples:
- a daemon or framework: `pa27 oslog PROC 10 --grep RE` or the process up in `pa27 sh '/var/local/bin/psx'`;
- UI: `pa27 ui --find TEXT` (text, no image), `pa27 shot` only when pixels matter (read the `.thumb.jpg`);
- kernel: the sysctl, `pa27 klog --grep RE --last 60`, or `pa27 digest klog --last 120`;
- a crash or panic fix: reproduce the trigger once and `pa27 klog --count 'panic|CRASH'` before and after.
Reuse what the cycle already printed (klog lines, settle output) instead of fetching it again.

**3. Merge smoke (once per merge, mostly passive).** AGENTS.md merge rule 2: on the image you will merge, no panic and
no new CRASH lines over 10 minutes of uptime, with display/touch, Wi-Fi and what the task touched still working.
- The 10 minutes are uptime, not a wait you sit through: time spent on tiers 1-2 and benchmarks on that same boot
  counts. Note the boot time, keep working (host-side, or the next task), then check once:
  `pa27 klog --count 'panic|CRASH'` (compare with the count right after boot) and `pa27 digest klog --last 600`.
- Display/touch: one `pa27 wake` plus one swipe and `pa27 ui --find` on the screen you land on. Wi-Fi: the `nettest`
  line, e.g. `pa27 sh '/var/local/bin/nettest 2>&1 | tail -2'`. No screenshot unless the task changed pixels.
- `tools/agent/prof/smoke.sh` (~12 min, runs fpsbench) is the heavy graphics smoke: only for a graphics change that
  could regress apps, and not on kernels where fpsbench v4 panics (`pa27 learnings --grep fpsbench`).

## Benchmarks in fewer minutes

Measured costs (logs/transition-bench.tsv): `transition-bench.py LABEL --rounds 3` ~110 s, `--rounds 5` ~3 min, a
warm-up round ~40 s; `pa27 fpsbench` ~4-5 min.

- **A/B inside one boot when you can.** A runtime switch (sysctl, `/var/local/hmetal/env`, `pa27 perf on|off`) needs
  no reboot and compares like with like; runs on different boots drift (`pa27 learnings --grep 'one boot'`). When the
  change needs a reboot, run the baseline on its own boot right before, not from an old row.
- **Start small, add rounds only when the answer is unclear.** Run 2-3 rounds of each side. If the difference is
  bigger than the spread between the rounds, you have the answer. Add rounds only when it is within that spread.
- **Warm up only after a cache reset.** A warm-up run is needed after a shader-key change (HM_* env, a new
  HakiosMetal build: hmetal L18, about 6 transitions to recompile) or right after a boot; not between two runs on a
  warm phone.
- **Re-read instead of re-running.** `transition-bench.py LABEL --no-run --from T0 --to T1` re-analyses a window you
  already recorded; a `pa27 trace` folder can be re-read by `session-analyse.py` and `sweet-cpu.py` as often as needed.
- **Use the cheapest bench that sees the effect**: transition-bench for transition hitches and GPU time; fpsbench only
  for what transition-bench cannot see; `pa27 trace` (holds the screen lock: drive gestures from the same shell,
  tooling L11) for CPU/scheduling causes.
- **Don't benchmark with UBWC scanout off** (AGENTS.md "Visual checks"), and take the lease first
  (`pa27 lease acquire ID --class perf`) so nobody boots under you.

## What not to repeat each iteration

The 10-minute soak, fpsbench, a fresh baseline on an unchanged boot, `pa27 snap` after a cycle that already verified
the uuid, screenshots for non-visual changes, and the full host test run (the hook already did it).
