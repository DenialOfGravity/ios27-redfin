# PWR-21: Battery and charging: live calibrated gauge, temperature and charger state through Apple's power-source stack

| | |
|---|---|
| State | todo |
| Owner | unassigned |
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

