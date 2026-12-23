# PWR-23: Battery health and history: present Apple's battery-pack service from the kernel

| | |
|---|---|
| State | todo |
| Owner | unassigned |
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

