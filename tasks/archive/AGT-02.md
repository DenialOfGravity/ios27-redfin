# AGT-02: Agent discipline: verification levels, actor warning, bench path hygiene, iOS 16 learnings mirror, learnings quality gate

| | |
|---|---|
| State | done |
| Owner | AGT-02/claude |
| Branch | `task/AGT-02` (worktree `~/wt27/AGT-02`) |
| Priority | tier 2 of 4 |
| Value / complexity | 4/5 (every later session reads better learnings, says how it verified, and is attributed in the journal) / 2/5 |
| Phone use | none (host tooling and docs only) |
| Owner needed | no |
| Depends on | nothing |
| Related | AGT-01, SYS-01, SYS-03 |
| Learnings | `state`, `build` |
| Visual check | no |
| Kernel changes | none |

## Problem

An owner review of agent sessions across ios-redfin and ios27-redfin (2026-12-16) found:

1. "Verified" means different things per agent. SYS-01 marked haptics, camera and torch "verified live" from driver
   probes; the owner's hands-on check in SYS-03 found none of them worked from iOS.
2. 43 of 81 iOS 27 boots in `journal.jsonl` are by `local`: sessions ran without `PA_ACTOR`.
3. `tools/agent/bench/*` hard-code the iOS 16 workspace (`~/mnt/iOS_Pixel5`, `/mnt/c/ClaudeProjects/iOS_Pixel5`,
   `~/ios-redfin/tools/agent`).
4. The iOS 16 `phone-agent.sh` watcher kept running after the switch and logged iOS 27 boots as UNEXPECTED BOOT into
   the iOS 16 journal.
5. Learnings are under-used: `docs/learnings/README.md` (what is / is not a learning) never came over from ios-redfin,
   the 881 lines of iOS 16 learnings are invisible here, some entries record state/changes instead of how a system
   works, and no session is made to close out with what it learned.

## Goal

- AGENTS.md defines verification levels (`human-verified` = owner confirmed; agent `verified` with how: userland
  preferred, driver acceptable, agent decides what is good enough for the next step) and the learnings discipline.
- `pa27` warns when `PA_ACTOR` is unset.
- Bench scripts use the iOS 27 workspace via `pf-env.sh` / `$T`, no hard-coded paths.
- iOS 16 learnings mirrored read-only in `docs/learnings/ios16/`, searchable by `pa27 learnings`, flagged as less certain.
- `pa27 learn` refuses state/progress text; `pa27 checkpoint --state done|paused|blocked` requires a learning from the
  task or an explicit `--no-new-learnings WHY`.

## Done when

All of the above merged; `python3 tools/agent/secret-scan.py --staged` clean; track.py commands exercised on a scratch
copy; owner told about the iOS 16 watcher and any autostart.

## Result log
- 2026-12-16 14:30 AGT-02/claude [r27-73 (002308F4)]: started; read learnings state L1-4, build L1 (hmetal L8-10 shown by the template placeholder: not relevant); worktree ~/wt27/AGT-02
- 2026-12-16 14:51 AGT-02/claude [r27-73 (002308F4)]: merged: task/AGT-02 (3747999) into main (a980f21): AGENTS.md verification levels (human-verified / verified userland / verified driver) + learnings rules for every agent; docs/learnings/README.md + ios16/ mirror (29 topics); pa27 learn refuses state text, close-out needs a learning or --no-new-learnings; pa27 warns without PA_ACTOR; bench/prof scripts and 4 Python tools resolve the iOS 27 workspace and this checkout's pa (no ~/bin/pa, no iOS_Pixel5, no fake default actors). Verified (host): gates exercised on a scratch clone, test_hk05 11/11, validate-repo ok; bench scripts not run on the phone. iOS 16 watcher was not running and has no autostart. Learnings: tooling L-new x4, build L1 confirmed.
