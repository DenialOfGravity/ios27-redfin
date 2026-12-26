# AGT-05: Agent attribution & rules: MCP actor from session, start --model/--effort, read-only raw ssh rule

| | |
|---|---|
| State | done |
| Owner | AGT-05/claude |
| Branch | `task/AGT-05` (worktree `~/wt27/AGT-05`) |
| Priority | tier 3 of 4 |
| Value / complexity | 3/5 (correct per-agent attribution and model/effort stats; rule matches what the guards enforce) / 1/5 |
| Phone use | none |
| Owner needed | no |
| Depends on | nothing |
| Related | AGT-04, DSP-02 |
| Learnings | `tooling` |
| Visual check | no (yes: screenshots / pixel checks are needed; AGENTS.md "Visual checks": UBWC scanout off while checking) |
| Kernel changes | none |

## Problem

Review of Gemini's DSP-02 session over redfin27-mcp (`$PF/logs/mcp-audit.jsonl`, 2026-12-17 09:13-12:58Z):

- `pa_run(task=X)` set `PA_ACTOR=X/mcp` even though Gemini had run `pa27 start DSP-02 --agent gemini`, so 8
  checkpoints and the task's Owner field read `DSP-02/mcp`; Gemini only found the `actor=` argument at close-out.
- Nothing records which model or reasoning effort did a task, so usage stats cannot compare them.
- At 11:45Z Gemini ran raw `ssh -i ~/.ssh/redfin-claude ... sctl kern.uuid` to check the phone was up while its own
  r27-87 boot cycle made `pa27` calls take 75-86 s. AGENTS.md banned all raw ssh. The owner's call: read-only
  diagnosis is fine and blocking it would only hamper resourceful models; writes outside `pa27` are what hurt
  the other sessions sharing the phone (temp state, locks, attribution).

## Goal

MCP calls are credited to the agent the session registered; `pa27 start` can record model/effort; AGENTS.md
allows read-only raw ssh diagnosis and keeps every write inside `pa27`.

## Steps

1. `tools/mcp/server.py`: `_session_agent()` reads `$PF/state/sessions.json`; `_prepare_pa_call` uses it before
   falling back to `mcp`. Explicit `actor=` still wins. Update `redfin_guide` text.
2. `tools/agent/phonelog.py start`: optional `--model` / `--effort` (or `PA_MODEL` / `PA_EFFORT`), stored in the
   session and the `start` journal entry.
3. AGENTS.md: soften the raw ssh rule; mention `--model` / `--effort` on `pa27 start`.
4. Tests in `tools/agent/test_hk05.py` (`test_mcp_hk05_helpers`).

## Done when

(say how each item is checked: human-verified = the owner confirmed it; verified (userland) = seen working from iOS;
verified (driver) = probe/sysctl/klog only. AGENTS.md "Verification levels")

- verified (host): `test_hk05` 11/11, `test_agt03`, guard `--test` 35/35; full `server` import maps live TEL-02 to `TEL-02/gemini`.
- Takes effect for remote agents after the owner restarts `redfin27-mcp`.

## Stop and report if

- an existing caller relies on the `TASK/mcp` actor string.

## Result log
- 2026-12-17 14:56 AGT-05/claude [r27-88 (F67B3C99)]: starting: read tooling L12, L14, L16 (L16: agent shells don't keep PA_ACTOR, the local half of this fix); committed task/AGT-05 (92bca3c): MCP pa_run actor from sessions.json, pa27 start --model/--effort, AGENTS.md read-only raw ssh rule; host tests pass
- 2026-12-17 14:56 AGT-05/claude [r27-88 (F67B3C99)]: merged: task/AGT-05 (92bca3c) into main (70725cd). verified (host): test_hk05 11/11, test_agt03, guard 35/35, full server import maps TEL-02 -> TEL-02/gemini. Live for remote agents after redfin27-mcp restart (not done: TEL-02/gemini session is open).
