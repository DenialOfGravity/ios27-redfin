# TEL-05: Bring modem online out of mode 5 (shutting-down) when CommCenter skips DMS SetOperatingMode(0)

| | |
|---|---|
| State | doing |
| Owner | TEL-05/antigravity |
| Branch | `task/TEL-05` (worktree `~/wt27/TEL-05`) |
| Priority | - |
| Value / complexity | ?/5 / ?/5 |
| Phone use | none / light / heavy |
| Owner needed | no |
| Depends on | nothing |
| Related | - |
| Learnings | - (name the topics this task touches in backticks; `pa27 learnings` lists them, `pa27 learnings --task TEL-05` shows them) |
| Visual check | no (yes: screenshots / pixel checks are needed; AGENTS.md "Visual checks": UBWC scanout off while checking) |
| Kernel changes | commits on `task/TEL-05` in `xnu/src` |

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
- 2026-12-20 17:35 TEL-05/antigravity [r27-usr08 (F5A46A18)]: read cellular L1-L12; confirmed root cause on r27-usr08 (CommCenter[93] & [2627] stalled in kLowPowerStalled on dms_mode=5 shutting-down, owner verified Airplane Mode ON/OFF recovered LTE). Committed sweet_qmux.c fix on task/TEL-05; next: build xnu and RAM-boot r27-tel05
