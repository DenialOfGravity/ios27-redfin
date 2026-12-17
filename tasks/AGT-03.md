# AGT-03: Agent tooling: forwarded actions keep PA_ACTOR, reboot guard for other sessions' temp state, pa27 wording in tool text

| | |
|---|---|
| State | doing |
| Owner | AGT-03/claude |
| Branch | `task/AGT-03` (worktree `~/wt27/AGT-03`) |
| Priority | - |
| Value / complexity | ?/5 / ?/5 |
| Phone use | none / light / heavy |
| Owner needed | no |
| Depends on | nothing |
| Related | - |
| Learnings | - (name the topics this task touches in backticks; `pa learnings` lists them, `pa learnings --task AGT-03` shows them) |
| Visual check | no (yes: screenshots / pixel checks are needed; AGENTS.md "Visual checks": UBWC scanout off while checking) |
| Kernel changes | commits on `task/AGT-03` in `xnu/src` |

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
- 2026-12-17 01:13 AGT-03/claude [r27-84 (FFA23322)]: Read learnings: tooling L1-L10, state L4 (forwarded actions run in main's env; extended here to PA_ACTOR). On task/AGT-03 (6d08e01): queue() #actor line + phone-agent.sh runs under it; temp overrides record actor; palock refuses reboot under another active session's temp state (PA_REBOOT_OVER_TEMP / owner warn), train stops cleanly; pa27 wording in tool text + learnings headers; AGENTS.md rules. Verified (host, sandboxed): test_agt03 8/8, test_hk05 11/11, bash -n / py_compile. Next: merge, pa27 reload when no cycle runs, verify attribution from journal.
