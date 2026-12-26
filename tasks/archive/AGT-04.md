# AGT-04: Agent guardrails audit: MCP flash guard, secret-scan hooks, PA_ACTOR inference, restored AGENTS.md rules, Claude Bash guard

| | |
|---|---|
| State | done |
| Owner | AGT-04/claude |
| Branch | `task/AGT-04` (worktree `~/wt27/AGT-04`) |
| Priority | tier 2 of 4 |
| Value / complexity | 4/5 (closes the firmware-flash hole in redfin27-mcp run_shell, puts "keep out of git" into hooks, attributes every pa27 call, restores the merge/boot-slot rules agents were missing) / 2/5 |
| Phone use | none (host tooling and docs only) |
| Owner needed | no |
| Depends on | nothing |
| Related | - |
| Learnings | `tooling` |
| Visual check | no (yes: screenshots / pixel checks are needed; AGENTS.md "Visual checks": UBWC scanout off while checking) |
| Kernel changes | commits on `task/AGT-04` in `xnu/src` |

## Problem

Adversarial audit of the agent setup (2026-12-17, owner-requested) found:
1. redfin27-mcp `_FORBIDDEN_FLASH_RE` misses A/B partition names (`modem_b`, `abl_a`), `--slot=all`, raw `flash boot`, `erase`.
2. `secret-scan` is not run on commit, and pre-push skips it for new remote refs; no path rule for Qualcomm firmware / rmtfs images (TEL-02 stages `549_38_0.mbn`, backs up `rmtfs/*.img`).
3. `PA_ACTOR` only comes from the environment, but agent shells do not keep `export` between tool calls.
4. AGENTS.md lost the iOS 16 merge rule (1)-(3), "Visual checks" and boot-slot fallback wording that hooks/track.py cite; a session told the owner the slot held an image it never held (r27-66).
5. Hard rules (no `~/bin/pa`, no raw fastboot, no `--no-verify`) are prompt-only for local Claude sessions (bypass mode).

## Goal

Make those rules deterministic where a regex or hook can decide them, and write down the rules tools already cite.

## Steps

1. MCP flash regex: slot suffixes, flags, boot, erase/format; same simple command only.
2. pre-commit runs `secret-scan --staged`; pre-push scans new refs against `<remote>/main`; firmware/rmtfs path rule.
3. `pa27` infers `PA_ACTOR` from `~/wt27/<ID>` + `$PF/state/sessions.json`; AGENTS.md start rule updated.
4. AGENTS.md: boot-slot fallback, relayed approvals, merge rule (1)-(3), visual checks.
5. `.claude/settings.json` PreToolUse Bash guard (`tools/hooks/agent-bash-guard.py`).

## Done when

Each change checked on the host (verified (host)): regex cases, hooks refusing a planted file in a scratch clone,
actor inference from a worktree, guard blocking/allowing sample commands. No phone use.

## Stop and report if

A hook change would block the owner's normal commit/push flow or `pa27 checkpoint`/`learn` commits on main.

## Result log
- 2026-12-17 12:55 AGT-04/claude [r27-87 (AB4556AB)]: starting: read learnings tooling L2, L8, L12-L14 (L8: bare pa in a script resolves to ~/bin/pa; L2: track.py commits to REPO_MAIN, test with a scratch clone). Plan: 5 patches from the 2026-12-17 setup audit (brief).
- 2026-12-17 12:59 AGT-04/claude [r27-87 (AB4556AB)]: merged: task/AGT-04 (9dd7317) into main (ad404ab, 9c370b1). MCP flash regex catches A/B names, --slot, boot slot, erase/format; run_shell also applies tools/hooks/agent-bash-guard.py (also a Claude PreToolUse hook via .claude/settings.json; blocks ~/bin/pa, bare pa, git --no-verify / -c core.hooksPath, raw fastboot flash/erase/lock, anchored at command position). pre-commit runs secret-scan --staged; pre-push scans new refs from <remote>/main; .mbn/.mdt/.bNN and rmtfs/EFS images forbidden. pa27 infers PA_ACTOR in ~/wt27/<ID>. AGENTS.md: boot-slot fallback, relayed approvals, merge rule (1)-(3), visual checks. Verified (host): guard --test 35/35; server._check_safe_shell 12/12 + 7/7 (isolated import, scratch state); scratch clone: .mbn and personal email refused at commit, planted secret on a new branch refused at push, clean new branch pushed; actor inferred in worktree (no warning, lease touched), warning outside; test_agt03 8/8, test_hk05 11/11; full secret-scan clean. Not done: redfin27-mcp NOT restarted (DSP-02 is live), so its changes apply at next restart; MCP e2e not run (it submits phone tests). Phone: untouched, nothing left on it. Nothing pushed.
