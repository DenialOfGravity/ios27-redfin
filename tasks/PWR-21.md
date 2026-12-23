# PWR-21: Battery and charging: live calibrated gauge, temperature and charger state through Apple's power-source stack

| | |
|---|---|
| State | doing |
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
