# AGT-08: Faster, optional verification and enforced guardrails: verify skill, Stop-hook host check, destructive-git and guardrail-edit guards, AGENTS.md trims

| | |
|---|---|
| State | done |
| Owner | unassigned |
| Branch | `task/AGT-08` (worktree `~/wt27/AGT-08`) |
| Priority | tier 2 of 4 |
| Value / complexity | 4/5 (shorter edit-test loops: fast tiered verification instead of a 10-min soak per iteration; host checks run automatically; destructive git commands and guardrail edits enforced in code, not prose) / 2/5 |
| Phone use | none (host-only: hooks, skill, docs) |
| Owner needed | no |
| Depends on | nothing |
| Related | AGT-04, AGT-05 |
| Learnings | `tooling` |
| Visual check | no |
| Kernel changes | none |

## Problem

Reviewed against "Rethinking Claude Code best practices" (claude.dev, 2026-12-16) and a prompt audit of AGENTS.md:

1. Iteration is slow: the only written smoke test is a 10-minute soak (AGENTS.md merge rule 2; `tools/agent/prof/smoke.sh`
   is ~12 min and runs fpsbench), and nothing says which cheaper check is enough between iterations.
2. Destructive git commands (`reset --hard`, `checkout -- .`, `clean -f`, `stash drop`, `worktree remove --force`,
   `branch -D`, deleting the `xnu-12377.121.6-base` tag) are gated only by prose, while several sessions share
   `~/ios27-redfin` and `~/wt27/*`.
3. Any agent can edit `tools/hooks/*`, `.claude/settings*.json` or `secret-scan.py` and switch its own guardrails off.
4. Host checks (bash-guard cases, `xnu-diff-audit.py --check`, `test_*.py`, `validate-repo.py`) run only when someone remembers.
5. Prompt audit: small stale or over-broad lines in AGENTS.md (warning claim, pinned model ID, task-ID narrative,
   "deletes" approval scope, manual secret-scan line).

## Goal

Fast, optional, tiered verification (`.claude/skills/verify/SKILL.md`), host checks on Stop, and the irreversible actions
enforced by hooks; AGENTS.md trimmed to match.

## Steps

1. `agent-bash-guard.py`: destructive git / data-dir `rm -r` rules and guardrail-file writes (owner unlock
   `REDFIN_GUARD_EDIT=1`), plus an Edit/Write path check; test cases.
2. `tools/hooks/agent-check.py`: PostToolUse records edited checkouts, Stop runs the host checks for what changed
   (exit 2 on failure, 3 tries, skips an unchanged tree).
3. `.claude/skills/verify/SKILL.md`: cheapest-check-first tiers, merge smoke, faster A/B benchmarking.
4. AGENTS.md + tools/hooks/README.md updates.

## Done when

- `agent-bash-guard.py --test` and `agent-check.py --test` pass; hooks fire in a new Claude Code session (host-verified).
- Owner reviews the policy changes in AGENTS.md and the skill.

## Stop and report if

- A guard blocks a command the pa27 workflow needs (false positive) and cannot be narrowed.

## Result log
- 2026-12-18 02:58 AGT-08/claude [r27-101 (A27BE585)]: paused: committed task/AGT-08 22b1a6b (not merged; for owner review): agent-bash-guard.py destructive-git / base-tag / data rm -r / guardrail-file rules + Edit path check (119/119 cases), agent-check.py PostToolUse record + Stop host checks (self-test ok; ~7 s, 0.06 s on an unchanged tree), .claude/settings.json wiring, .claude/skills/verify/SKILL.md, AGENTS.md audit fixes + named destructive steps + merge smoke counted as uptime, hooks README. Verified (host): --test suites and hook JSON simulated on stdin (edit guarded rc=2, unlocked rc=0, stash drop rc=2, stop rc=0); NOT yet seen firing in a live Claude Code session (settings load at session start, needs merge to main). Read learnings tooling L14-L21, perf (bench timings), ios16/fpsbench L2; recorded tooling L22, perf L16. Next: owner review; merge = host-only (no xnu/src), then open a new session to confirm the hooks fire; REDFIN_GUARD_EDIT=1 for future guardrail edits
- 2026-12-18 02:58 AGT-08/claude [r27-101 (A27BE585)]: correction: the timing learning is perf L17 (not L16)
- 2026-12-18 03:11 AGT-08/claude [r27-101 (A27BE585)]: owner direction: smoke is never a dedicated wait; agents watch klog panic/CRASH while working, failure in the first ~5 min of uptime = smoke failed, shorter look OK when iterating (task/AGT-08 a80b503: AGENTS.md merge rule 2 + verify skill tier 3). Still awaiting owner review / merge
- 2026-12-18 03:15 AGT-08/claude [r27-101 (A27BE585)]: merged: task/AGT-08 (a80b503) into main (e372540) on the owner's request: agent-bash-guard destructive-git/base-tag/data rm -r/guardrail-file rules (119/119), agent-check.py Stop-hook host checks (self-test ok, 9 checks pass on main), .claude/settings.json wiring, verify skill (tiers, no-wait smoke, faster A/B), AGENTS.md audit fixes. Host-only (no xnu/src, no phone). Hooks verified with simulated hook input only; first live firing will be in the next Claude Code session started in ~/ios27-redfin [no new learnings: tooling L22 and perf L17 were recorded at the paused close-out; the later change was the owner's smoke-rule wording]
