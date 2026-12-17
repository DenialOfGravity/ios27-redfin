# AGT-03: Agent tooling: forwarded actions keep PA_ACTOR, reboot guard for other sessions' temp state, pa27 wording in tool text

| | |
|---|---|
| State | done |
| Owner | AGT-03/claude |
| Branch | `task/AGT-03` (worktree `~/wt27/AGT-03`) |
| Priority | tier 2 of 4 |
| Value / complexity | 4/5 (stops concurrent sessions contaminating each other's experiments; every phone action attributed; no copy-paste route to the iOS 16 tool) / 2/5 |
| Phone use | none (host tooling and docs; tested in /tmp sandboxes) |
| Owner needed | no |
| Depends on | nothing |
| Related | AGT-02, GPU-09, TEL-01 |
| Learnings | `tooling`, `state` |
| Visual check | no |
| Kernel changes | none |

## Problem

A self-audit of Claude vs Gemini/Antigravity sessions (2026-12-17) found:

1. **Concurrent sessions collide on the phone.** GPU-09/claude set 14 `--temp` HakiosMetal trace overrides at 00:37
   on rtr-0007; TEL-01/antigravity then rebooted into r27-83 (00:42) and r27-84 (00:54). GPU-09 went on to push a
   Metal bundle and trace on TEL-01's kernel; TEL-01's boots ran with GPU-09's HM_TRACE flags (flag files persist).
   palock only makes a reboot wait for held flocks and leases, and GPU-09 held neither. Temp overrides did not record
   which session owned them (`by` was `''`, `pa` or `pa-perf`).
2. **Forwarded actions are journaled as `local`.** `pa`'s `queue()` wrote only `"$*"` into the agent inbox, so
   `cycle`/`exp`/... ran in phone-agent.sh's own environment without the caller's PA_ACTOR: cycles r27-71/72/74/75/76
   (SYS-03/claude, GPU-09/claude, both with PA_ACTOR exported) were logged as `local`. `palock.infer_task`'s cwd
   fallback looked for `/wt/ID`, but worktrees live in `~/wt27/ID`.
3. **The tools teach a bare `pa`.** pa27's help (49 lines), track.py/phonelog.py messages and every learnings header
   say `pa X`; Claude copies that into checkpoints and learnings (15 bare `pa` vs 12 `pa27`), Gemini follows AGENTS.md
   (`pa27`). Claude never ran `~/bin/pa` against iOS 27 (iOS 16 journal: no agent actions since TEL-08 on 12-14), but
   `~/bin/pa` has no OS guard, so a copied `pa sh ...` would use the iOS 16 tool on the iOS 27 phone.

## Goal

- A forwarded action runs and is journaled as the session that asked.
- A reboot under another active session's temp overrides is refused (override: `PA_REBOOT_OVER_TEMP='why'`;
  `PA_ACTOR=owner` warns only); a train boot that hits it stops cleanly without evicting patches.
- Tool text, learnings headers and AGENTS.md say `pa27`.

## Steps

1. `pa` queue(): line 2 `#actor $PA_ACTOR`, written atomically (.req.tmp then mv); phone-agent.sh runs the request
   under it (inline and concurrent branches). palock.infer_task matches `/wt27/ID`.
2. state.py: temp overrides record `actor` (PA_ACTOR).
3. palock: `check_reboot_over_temp` after the reboot class holds train:EX; train.py checks first with every train task
   as owner and returns a hardware_abort (no bisect).
4. `pa X` -> `pa27 X` in tool text and learnings headers (entries untouched); help parsers follow; AGENTS.md rules.
5. tests: tools/agent/test_agt03.py (8, sandboxed) + test_hk05.py (11).

## Done when

- test_agt03.py and test_hk05.py pass (host, sandboxed).
- After merge + `pa27 reload`, the next forwarded action by a session is journaled under its PA_ACTOR (verified from
  journal.jsonl), and a new `state set --temp` entry carries `actor`.

## Stop and report if

- the reload would interrupt a running cycle (cycle-status) — wait for it.

## Result log
- 2026-12-17 01:13 AGT-03/claude [r27-84 (FFA23322)]: Read learnings: tooling L1-L10, state L4 (forwarded actions run in main's env; extended here to PA_ACTOR). On task/AGT-03 (6d08e01): queue() #actor line + phone-agent.sh runs under it; temp overrides record actor; palock refuses reboot under another active session's temp state (PA_REBOOT_OVER_TEMP / owner warn), train stops cleanly; pa27 wording in tool text + learnings headers; AGENTS.md rules. Verified (host, sandboxed): test_agt03 8/8, test_hk05 11/11, bash -n / py_compile. Next: merge, pa27 reload when no cycle runs, verify attribution from journal.
- 2026-12-17 01:18 AGT-03/claude [r27-84 (FFA23322)]: merged: task/AGT-03 (6d08e01, 9acb3bb) into main (a50186a, bf72439). Forwarded actions carry PA_ACTOR (#actor line); temp overrides record actor; palock refuses reboots under another active session's temp state (PA_REBOOT_OVER_TEMP / owner warn; train stops cleanly); infer_task matches ~/wt27; pa reload no longer deadlocks the inbox (bare wait); pa27 wording in tool text, learnings headers, AGENTS.md (+ phone-sharing rule). Verified (host): test_agt03 8/8, test_hk05 11/11; live agent: reload x2 completes, collector/netlog reused, pa27 q round trip 1 s. Not yet seen live: a forwarded cycle journaled under its PA_ACTOR and a cross-session reboot refusal (next cycle / next --temp by a session). Learnings tooling L12, L13, L14; state L4 confirmed. Collision GPU-09 vs TEL-01 resolved by the sessions (GPU-09 revert all 01:12, TEL-01 hands-off).
