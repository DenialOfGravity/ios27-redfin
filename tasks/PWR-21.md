# PWR-21: Battery and charging: live calibrated gauge, temperature and charger state through Apple's power-source stack

| | |
|---|---|
| State | paused |
| Owner | PWR-21/claude |
| Branch | `task/PWR-21` (worktree `~/wt27/PWR-21`) |
| Priority | - |
| Value / complexity | ?/5 / ?/5 |
| Phone use | none / light / heavy |
| Owner needed | no |
| Depends on | nothing |
| Related | - |
| Learnings | - (name the topics this task touches in backticks; `pa27 learnings` lists them, `pa27 learnings --task PWR-21` shows them) |
| Visual check | no (yes: screenshots / pixel checks are needed; AGENTS.md "Visual checks": UBWC scanout off while checking) |
| Kernel changes | commits on `task/PWR-21` in `xnu/src` |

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
- 2026-12-23 17:16 PWR-21/claude [r27-cpu01-3 (3B55405B)]: started; read power L6/L7, ios16/power index. Done: interface commit 10406d2 (sweet_power_external etc.), building. Next: PMIC ADC battery temperature, gauge
- 2026-12-23 17:19 PWR-21/claude [r27-cpu01-3 (3B55405B)]: interface commit 3b3751a on task/PWR-21 builds (weak no-op notify included): PWR-20 can cherry-pick it. Not booted yet
- 2026-12-23 18:35 PWR-21/claude [r27-pwr21-4 (12810544)]: r27-pwr21-4 (198d860) booted verified: live thermistor via ADC5, QG accumulator counting, stock charge steps, bounded discharge test, SDAM record across reboot (99 % -> 99 %) all driver-verified; ioreg shows live Temperature, percent/100, 817 cycles. Lease released for PWR-20 (30 min). Next: 100 -> ~65 % measured discharge, recharge to termination, second reboot, learnings.
- 2026-12-23 20:23 PWR-21/claude [r27-pwr21-5 (3CB13076)]: Owner asked to wrap up after a partial drain. r27-pwr21-5 (7c63a4d, kern.uuid 3CB13076), ~85 min up, no panic: 99.99 -> 62.9 % counted (1538 mAh in 78 min), loaded voltage estimate within 2.7 %; after the load the resting voltage corrected 62.9 -> 60.0 %. SpringBoard and MobileGestalt showed the kernel's value (verified userland). Charging restored: +1.3 A, FV 4200 / FCC 2000 read back, 62 % and rising. Not verified: below 60 %, empty end/critical, termination/full, software recharge, whole charge through the steps, count across AP sleep, real unplug. HEAD = booted xnu/src plus the task brief. Merge after PWR-20: both have the 3b3751a block; take PWR-21's sweet_charger.c and SweetBattery.cpp (that merge built on test/PWR-20-21, not booted). Next: owner cable test, watch one full charge.
- 2026-12-23 20:41 PWR-21/claude [r27-pwr2021-1b (9F3B189A)]: combined with PWR-20 on r27-pwr2021-1b (9F3B189A): verified (userland) live Temperature/percent/AdapterDetails in ioreg, charging +0.9..1.6 A at step 2/1 FV 4300; verified (driver) RTC tap wakes AOSS sleep, panel 369 ms, one toggle; timed override self-wakes twice; cable holds sleep off; 0 panic in 4 min. Merge waits for the owner's hands-on (taps, unplug/replug)
