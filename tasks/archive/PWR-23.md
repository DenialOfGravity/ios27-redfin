# PWR-23: Battery health and history: present Apple's battery-pack service from the kernel

| | |
|---|---|
| State | done |
| Owner | PWR-23/claude |
| Branch | `task/PWR-23` (worktree `~/wt27/PWR-23`) |
| Priority | - |
| Value / complexity | ?/5 / ?/5 |
| Phone use | light |
| Owner needed | no |
| Depends on | nothing |
| Related | - |
| Learnings | `power` (name the topics this task touches in backticks; `pa27 learnings` lists them, `pa27 learnings --task PWR-23` shows them) |
| Visual check | yes (yes: screenshots / pixel checks are needed; AGENTS.md "Visual checks": UBWC scanout off while checking) |
| Kernel changes | commits on `task/PWR-23` in `xnu/src` |

## Problem

SweetBattery is a bare IOPMPowerSource. iOS's battery clients also look for the services behind it
(`AppleSmartBatteryPack`, `AppleSmartBatteryBank`): powerd logs "Failed to find battery pack with ID 0" and has no
battery-health record, and Settings > Battery Health has no data.

## Goal

The stock clients find the services they look for, with real values from SweetBattery only. No serial number,
manufacturer data or authentication result is made up, and battery authentication is not bypassed. Writes from iOS (charge
limits and the like) are logged and refused.

## Steps

1. Clients and what they read: `~/redfin27-work/re/powerd/ANALYSIS.md`, `re/batteryui/ANALYSIS.md`.
2. `SweetBatteryPack.cpp`: pack (ID 0) and bank below the source, `BatteryPackCount` 1, `BatteryData`.
   `sweetbattpack=0` leaves them out.
3. Cycles counted on from Android's 817 (charge taken in) and a measured capacity, in the same 22 SDAM bytes: the record
   format was packed tighter (one byte was free outside it). An older kernel ignores the new record and starts from Android's value or voltage.
4. Gauge: no correction from a voltage that is still settling (owner's trace, host test `recorded()`).

## Done when

- verified (userland): powerd reads the pack, still sees one battery; percentage, charging state and adapter as before
- verified (userland): what Settings > Battery and Battery Health show (screenshot); no client crash-loops
- a list of the property writes iOS attempted

## Stop and report if

- something needs a value we do not have (serial, authentication): leave it absent

## Result log
- 2026-12-23 22:02 PWR-23/claude [r27-pwr22-2 (9F3B189A)]: Learnings read: power topic (all of PWR-21's entries), userland L43. Done: reverse engineering of powerd's battery health path and of Settings' BatteryUsageUI (ANALYSIS.md in ~/redfin27-work/re/powerd and re/batteryui). Settings gets health only from powerd; powerd creates it only for a pack whose AppleAuthCPRelay relay reports trusted, and iPhone models always require that, so Maximum Capacity cannot come from the kernel without faking authentication (which we do not do). main (6a2a022) merged. Next: powerlogd and PowerUI clients, then an AppleSmartBatteryPack service fed by SweetBattery, build; phone only when PWR-22 hands it over
- 2026-12-23 22:08 PWR-23/claude [r27-pwr22-2 (F9E0DADB)]: Code on task/PWR-23 (1f05014, builds clean, host test ok, xnu-diff-audit structural pass): AppleSmartBatteryPack/Bank below SweetBattery, cycles and measured capacity in the SDAM record, property writes refused, and the gauge fix for the owner's trace (cause: corrections taken seconds after a current change; capacity 4148 is consistent). Not booted: nothing here is verified on the phone. Next: phone slot, then powerd/powerlogd logs and Settings screenshots
- 2026-12-23 23:15 PWR-23/claude [r27-next-1 (99FD252F)]: Checked on r27-next-1 (99FD252F, test/next 3abd2f1). verified (userland): Settings shows 95 %, charging, one power source, powerd finds the pack, no crash or restart of powerd/thermalmonitord/PowerUIAgent. Not available: Maximum Capacity (powerd auth gate, not spoofed; page spins) and usage graph (PerfPowerServices is dropped from our launchd plist). Fix d6962e8 (accept charge rate index 0, 1..7 still refused, no charger register touched) builds (task_PWR-23-d6962e863f) but is NOT booted. Learnings read: display L3, userland L16. next: boot d6962e8 and expect one 'charge rate limit index 0 (none) accepted' line; owner/coordinator decide on PerfPowerServices
- 2026-12-24 01:13 PWR-23/claude [r27-next-4 (125081D5)]: merged: task/PWR-23 (d6962e8) as d2df507; booted verified in r27-next-4 (125081D5). verified (userland) on r27-next-1: Settings battery page, powerd finds the pack. Not available: Maximum Capacity (authentication gate, not faked), usage graph (PerfPowerServices is off; owner's decision open)
