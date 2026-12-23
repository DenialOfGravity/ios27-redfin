# PWR-20: Sleep/wake: power key wakes instantly, no AP system sleep on external power

| | |
|---|---|
| State | todo |
| Owner | unassigned |
| Branch | `task/PWR-20` (worktree `~/wt27/PWR-20`) |
| Priority | - |
| Value / complexity | ?/5 / ?/5 |
| Phone use | none / light / heavy |
| Owner needed | no |
| Depends on | nothing |
| Related | - |
| Learnings | - (name the topics this task touches in backticks; `pa27 learnings` lists them, `pa27 learnings --task PWR-20` shows them) |
| Visual check | no (yes: screenshots / pixel checks are needed; AGENTS.md "Visual checks": UBWC scanout off while checking) |
| Kernel changes | commits on `task/PWR-20` in `xnu/src` |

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
- 2026-12-23 17:55 PWR-20/claude [r27-pwr20-1a (F3F93BAC)]: Read power L2-L7, ios16/power L3-L8 L11, perf L47. Cause: key polled every 250 ms in AOSS sleep (200 ms in 24 MHz ticks on a 19.2 MHz timer). PMIC interrupt (KPDPWR, USBIN) via SPMI arbiter, PDC pin 1, INTID 513 works: verified (userland) on r27-pwr20-1a (F3F93BAC), KPDPWR's own latch fired awake and an RTC-alarm tap woke the sleeping phone (WFI, AOSS unproven) and lit the display in 306 ms. Next: r27-pwr20-3 after PWR-21's lease: AOSS wake, AC hold, override
