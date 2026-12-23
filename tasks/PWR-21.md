# PWR-21: Battery and charging: live calibrated gauge, temperature and charger state through Apple's power-source stack

| | |
|---|---|
| State | done |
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

Before this task (r27-cpu01-3, `ioreg -rc IOPMPowerSource`): the percentage was seeded from an SDAM value Android wrote
long ago (97 %, learning power L6) or a charge-only voltage curve; charge across a poll gap over 20 s was lost, so system
sleep was not counted; the temperature was a frozen 27.9 C; the cycle count showed 0 (817 in the SDAM); full stayed
pinned at 100 % down to the charger's own recharge point (4.2 V, near 82 %); warn/critical were hard-coded off; the
adapter claimed USB PD. The charger policy charged at 2 A right up to 4.45 V and at 1 A up to about 71 C, both above the
stock device tree's limits.

## Goal

iOS sees true values through its own `IOPMPowerSource` path, and charging stays inside the stock redfin limits.

## Steps

1. External power signal for PWR-20: `sweet_power_external()`, `_refresh()`, change notification.
2. Live thermistor through the PM7250B ADC5.
3. Charge policy from the stock temperature/voltage steps (`sweet_charge_model.h`).
4. Charge counted from the QG's own sums and ring, corrected by the resting voltage (`SweetBatteryModel.h`), kept over
   reboots in spare SDAM bytes.
5. Host test: `tools/tests/battery_model_test.cpp`.

Persistence, options compared: `QG_SOC_MONOTONIC` 0x48bf (one byte, no time stamp, Android uses it); DRAM (lost at power
off); a file or NVRAM (flash wear, needs the file system before the first percentage); 22 spare QG SDAM bytes at 0xb1a5
(chosen: survives reboot and power off, no wear, unused by qg-reg.h, holds an RTC time and a checksum).

## Done when

- percentage within a few % of the resting voltage and of the measured charge over a long discharge, no jump at a reboot;
  temperature follows the thermistor; charge limits read back equal to the stock table (verified, driver + `ioreg`)
- iOS shows them: status bar / Settings, plug and unplug (human-verified: needs the cable pulled)

## Stop and report if

a charger register does not read back, the battery passes 45 C in a test, or a limit has no stock source.

## Result log
- 2026-12-23 17:16 PWR-21/claude [r27-cpu01-3 (3B55405B)]: started; read power L6/L7, ios16/power index. Done: interface commit 10406d2 (sweet_power_external etc.), building. Next: PMIC ADC battery temperature, gauge
- 2026-12-23 17:19 PWR-21/claude [r27-cpu01-3 (3B55405B)]: interface commit 3b3751a on task/PWR-21 builds (weak no-op notify included): PWR-20 can cherry-pick it. Not booted yet
- 2026-12-23 18:35 PWR-21/claude [r27-pwr21-4 (12810544)]: r27-pwr21-4 (198d860) booted verified: live thermistor via ADC5, QG accumulator counting, stock charge steps, bounded discharge test, SDAM record across reboot (99 % -> 99 %) all driver-verified; ioreg shows live Temperature, percent/100, 817 cycles. Lease released for PWR-20 (30 min). Next: 100 -> ~65 % measured discharge, recharge to termination, second reboot, learnings.
- 2026-12-23 20:23 PWR-21/claude [r27-pwr21-5 (3CB13076)]: Owner asked to wrap up after a partial drain. r27-pwr21-5 (7c63a4d, kern.uuid 3CB13076), ~85 min up, no panic: 99.99 -> 62.9 % counted (1538 mAh in 78 min), loaded voltage estimate within 2.7 %; after the load the resting voltage corrected 62.9 -> 60.0 %. SpringBoard and MobileGestalt showed the kernel's value (verified userland). Charging restored: +1.3 A, FV 4200 / FCC 2000 read back, 62 % and rising. Not verified: below 60 %, empty end/critical, termination/full, software recharge, whole charge through the steps, count across AP sleep, real unplug. HEAD = booted xnu/src plus the task brief. Merge after PWR-20: both have the 3b3751a block; take PWR-21's sweet_charger.c and SweetBattery.cpp (that merge built on test/PWR-20-21, not booted). Next: owner cable test, watch one full charge.
- 2026-12-23 20:41 PWR-21/claude [r27-pwr2021-1b (9F3B189A)]: combined with PWR-20 on r27-pwr2021-1b (9F3B189A): verified (userland) live Temperature/percent/AdapterDetails in ioreg, charging +0.9..1.6 A at step 2/1 FV 4300; verified (driver) RTC tap wakes AOSS sleep, panel 369 ms, one toggle; timed override self-wakes twice; cable holds sleep off; 0 panic in 4 min. Merge waits for the owner's hands-on (taps, unplug/replug)
- 2026-12-23 21:04 PWR-21/claude [r27-pwr2021-1b (9F3B189A)]: merged: task/PWR-21 (53c4ee1) in 6a2a022. human-verified: unplug and plug-in while asleep (owner). Percentage verified 100-60 % only; full charge, recharge and below 60 % open [no new learnings: learnings were written at the paused close-out; only the merge since]
