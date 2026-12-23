# PWR-20: Sleep/wake: power key wakes instantly, no AP system sleep on external power

| | |
|---|---|
| State | paused |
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
- 2026-12-23 18:35 PWR-20/claude [r27-pwr21-4 (12810544)]: human-verified for ONE tap on r27-pwr20-1a (F3F93BAC), owner: 'it works good'. Matches the log: asleep 1681 s, ended by INTID 513 (pwrkey, KPDPWR latch, no test alarm armed) with 2.77 s left on the 4 s loop timer, key held 166 ms, key event 2.4 ms and panel lit 299 ms after the wake, one toggle; three more presses followed, awake, each one toggle. That sleep was in WFI (USB pending), not AOSS. Repeated taps on the final image are still to check. Next: r27-pwr20-3, all sleep tests with the timed override
- 2026-12-23 18:58 PWR-20/claude [r27-pwr20-3b (7FB713C7)]: done: power key wakes AP sleep by PMIC interrupt (INTID 513), no system sleep on external power, sleep timers in the right clock, kern.sweet_sleep_on_ac override. r27-pwr20-3b (7FB713C7): 5/5 simulated taps (RTC alarm, not the key's own source) ended AOSS sleep within ~1 ms, one toggle each; panel lit 331-347 ms after wake in 4, 534 ms in 1. Cable, display off 4 min: 0 sleeps, CPU idle kept working. Human-verified: ONE physical tap on r27-pwr20-1a in WFI sleep (owner: 'it works good'). NOT verified: repeated physical taps, physical tap out of AOSS, unplug->sleep, plug-in wake, touch after wake, associated Wi-Fi after wake (no network joined today). Seen, not fixed: modem INTID 261 ends sleep every 1-15 s; a Wi-Fi scan in flight at sleep entry stalls 20 s (inferred); an already past alarm gives one 0 ms sleep. No userland changes. 5bf1037 is comment only and is not in a booted image. next: coordinator merges with PWR-21 and boots one image; then OWNER ACTION unplugged: 5-10 quick taps after a few minutes asleep, plug in while asleep, unplug with display off.
