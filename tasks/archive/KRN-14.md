# KRN-14: Fix sweet_fast_abstime cmn x16 vs w16 mismatch in locore.s

| | |
|---|---|
| State | done |
| Owner | KRN-14/antigravity |
| Branch | `task/KRN-14` (worktree `~/wt27/KRN-14`) |
| Priority | - |
| Value / complexity | ?/5 / ?/5 |
| Phone use | none / light / heavy |
| Owner needed | no |
| Depends on | nothing |
| Related | - |
| Learnings | - (name the topics this task touches in backticks; `pa27 learnings` lists them, `pa27 learnings --task KRN-14` shows them) |
| Visual check | no (yes: screenshots / pixel checks are needed; AGENTS.md "Visual checks": UBWC scanout off while checking) |
| Kernel changes | commits on `task/KRN-14` in `xnu/src` |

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
- 2026-12-20 18:12 KRN-14/antigravity [r27-tel05 (1AE9F287)]: read perf L46/L47/L48; confirmed libsystem_kernel mov w16, #-3/-4 zero-extends into x16 so locore.s cmn x16 always misses; committed f12e44b (cmn w16) + diff-audit pass; building kernel
- 2026-12-20 18:21 KRN-14/antigravity [r27-krn14 (4952DF20)]: merged: task/KRN-14 (f12e44b -> main): verified (driver+userland) on r27-krn14 (4952DF20, panic 0, CRASH 0, 7+ min uptime, exact wall clock 18:14:21 CET, 90 Hz, wifid/SpringBoard/backboardd healthy): mid-swipe SpringBoard _mach_absolute_time_kernel dropped from 72/500 (14.4%, 28.2% non-idle) on r27-tel05 to 12/400 (3.0%, 6.1% non-idle) on r27-krn14 (-4.7x); home-full realuse-bench 1v 92.2-92.7%, s2l p95 10.4 ms (vs 17.0-18.4 ms fa=0). Recorded perf learning (contradicts L46).
