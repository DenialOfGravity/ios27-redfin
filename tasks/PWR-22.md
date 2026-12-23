# PWR-22: Unplugged sleep: stop the modem ending AP sleep every 1-15 s, and the Wi-Fi scan stall after wake

| | |
|---|---|
| State | todo |
| Owner | unassigned |
| Branch | `task/PWR-22` (worktree `~/wt27/PWR-22`) |
| Priority | - |
| Value / complexity | ?/5 / ?/5 |
| Phone use | none / light / heavy |
| Owner needed | no |
| Depends on | nothing |
| Related | - |
| Learnings | - (name the topics this task touches in backticks; `pa27 learnings` lists them, `pa27 learnings --task PWR-22` shows them) |
| Visual check | no (yes: screenshots / pixel checks are needed; AGENTS.md "Visual checks": UBWC scanout off while checking) |
| Kernel changes | commits on `task/PWR-22` in `xnu/src` |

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
- 2026-12-23 20:24 PWR-22/claude [r27-pwr21-5 (3CB13076)]: start: read power L3 L5 L7 L11-L18, cellular L7 L10, wifi L5, ios16/power L5 L11. Cause found by reading: CommCenter's QMI power save lists (CTL 0x0029/0x002a) are answered and ignored by our router. Image: psave in the router, Wi-Fi scan stop at sleep, cellular data wake (GSI), message counters. next: boot, before/after on one image
- 2026-12-23 20:35 PWR-22/claude [r27-pwr2021-1 (9F3B189A)]: done: cause found on r27-pwr22-1 (uuid 5ACEBDB9): 170 of 178 modem wakes are NAS SigInfo 0x0051, which CommCenter's QMI power save list excludes; router now obeys the lists (u16 fix f413b76, built, not booted). Wi-Fi scan is stopped before sleep (2 scans, no stall seen; old stall not reproduced deliberately). No before/after number yet; NAS switch-off untested. Mistake: my 'state revert all' rolled back GPU-33's installed HakiosMetal and env on the phone, main told, not repaired. next: wait for main's go, merge main, boot, measure psave 0 vs 1
