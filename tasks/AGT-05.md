# AGT-05: Agent attribution & rules: MCP actor from session, start --model/--effort, read-only raw ssh rule

| | |
|---|---|
| State | doing |
| Owner | AGT-05/claude |
| Branch | `task/AGT-05` (worktree `~/wt27/AGT-05`) |
| Priority | - |
| Value / complexity | ?/5 / ?/5 |
| Phone use | none / light / heavy |
| Owner needed | no |
| Depends on | nothing |
| Related | - |
| Learnings | - (name the topics this task touches in backticks; `pa27 learnings` lists them, `pa27 learnings --task AGT-05` shows them) |
| Visual check | no (yes: screenshots / pixel checks are needed; AGENTS.md "Visual checks": UBWC scanout off while checking) |
| Kernel changes | commits on `task/AGT-05` in `xnu/src` |

## Problem

(what is wrong or missing, with the evidence)

## Goal

## Steps

1. 

## Done when

(say how each item is checked: human-verified = the owner confirmed it; verified (userland) = seen working from iOS;
verified (driver) = probe/sysctl/klog only. AGENTS.md "Verification levels")

## Stop and report if

## Result log
- 2026-12-17 14:56 AGT-05/claude [r27-88 (F67B3C99)]: starting: read tooling L12, L14, L16 (L16: agent shells don't keep PA_ACTOR, the local half of this fix); committed task/AGT-05 (92bca3c): MCP pa_run actor from sessions.json, pa27 start --model/--effort, AGENTS.md read-only raw ssh rule; host tests pass
