# TEL-05: Bring modem online out of mode 5 (shutting-down) when CommCenter skips DMS SetOperatingMode(0)

| | |
|---|---|
| State | done |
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
- 2026-12-20 17:40 TEL-05/antigravity [r27-tel05 (1AE9F287)]: verified (driver+userland): r27-tel05 (fe5eca6) booted clean (panic 0, CRASH 0, merge-check ok). P1 boot check transitioned DMS 5 (shutting-down) -> 0 (online) res=0 err=0x0 at 54.188s; CommCenter[93] saw kOnline from startup (zero kOffline/kLowPowerStalled/RF disabled). Wi-Fi nettest HTTP 200. SIM is kSimStateLocked with no PIN cache (cleared by earlier SIGTERM to CommCenter[93] during diagnosis). Waiting for owner SIM PIN entry to verify registration before merging task/TEL-05.
- 2026-12-20 17:42 TEL-05/antigravity [r27-tel05 (1AE9F287)]: merged: task/TEL-05 (f5a0a8e) into main on r27-tel05 (fe5eca6). Verified (driver+userland): DMS 5->0 res=0 err=0x0 at 54.188s, CommCenter[93] saw kOnline from startup (0 kOffline/kLowPowerStalled), SIM unlock -> modem srv full in 1364 ms, split 1/2+2/2 -> LTE srv full, WDS starts ok 1 err 0, 152/152 QMI resp, Wi-Fi nettest HTTP 200, panic 0 CRASH 0. Human-verified: owner confirmed 'all good'.
