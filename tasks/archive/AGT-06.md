# AGT-06: Gemini skill for redfin27-mcp (tools/mcp/gemini-skill.md)

| | |
|---|---|
| State | done |
| Owner | AGT-06/claude |
| Branch | `task/AGT-06` (worktree `~/wt27/AGT-06`) |
| Priority | tier 3 of 4 |
| Value / complexity | 3/5 (cheaper, safer Gemini MCP sessions) / 1/5 |
| Phone use | none |
| Owner needed | no |
| Depends on | nothing |
| Related | AGT-04, AGT-05, DSP-02, TEL-02 |
| Learnings | `tooling` |
| Visual check | no (yes: screenshots / pixel checks are needed; AGENTS.md "Visual checks": UBWC scanout off while checking) |
| Kernel changes | none |

## Problem

The `redfin-mcp-workflow` skill lives only inside Gemini and predates AGT-04/05. The DSP-02 review
(mcp-audit.jsonl 2026-12-17) showed invented task IDs, `/mcp` credit, 39 batches over the 48K cap, per-turn
re-orientation, bundled approval suggestions and a raw ssh call.

## Goal

A tracked `tools/mcp/gemini-skill.md` the owner pastes into Gemini, matching the server and AGENTS.md as of AGT-05.

## Steps

1. Write `tools/mcp/gemini-skill.md`; link it from `tools/mcp/README.md`.

## Done when

(say how each item is checked: human-verified = the owner confirmed it; verified (userland) = seen working from iOS;
verified (driver) = probe/sysctl/klog only. AGENTS.md "Verification levels")

## Stop and report if

## Result log
- 2026-12-17 16:05 AGT-06/claude [r27-90 (B62F9F6F)]: starting: read tooling L16-L19 (AGT-05 actor/test/batch-cap entries, the basis of sections 2-3); committed f339387: tools/mcp/gemini-skill.md + README link
- 2026-12-17 16:05 AGT-06/claude [r27-90 (B62F9F6F)]: merged: task/AGT-06 (f339387) into main (85b39fe): tools/mcp/gemini-skill.md for the owner to paste into Gemini [no new learnings: docs-only: the skill restates AGENTS.md, the server and the AGT-05 learnings (tooling L17-L19)]
