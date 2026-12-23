# PWR-23: Battery health and history: present Apple's battery-pack service from the kernel

| | |
|---|---|
| State | paused |
| Owner | PWR-23/claude |
| Branch | `task/PWR-23` (worktree `~/wt27/PWR-23`) |
| Priority | - |
| Value / complexity | ?/5 / ?/5 |
| Phone use | none / light / heavy |
| Owner needed | no |
| Depends on | nothing |
| Related | - |
| Learnings | - (name the topics this task touches in backticks; `pa27 learnings` lists them, `pa27 learnings --task PWR-23` shows them) |
| Visual check | no (yes: screenshots / pixel checks are needed; AGENTS.md "Visual checks": UBWC scanout off while checking) |
| Kernel changes | commits on `task/PWR-23` in `xnu/src` |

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
- 2026-12-23 22:02 PWR-23/claude [r27-pwr22-2 (9F3B189A)]: Learnings read: power topic (all of PWR-21's entries), userland L43. Done: reverse engineering of powerd's battery health path and of Settings' BatteryUsageUI (ANALYSIS.md in ~/redfin27-work/re/powerd and re/batteryui). Settings gets health only from powerd; powerd creates it only for a pack whose AppleAuthCPRelay relay reports trusted, and iPhone models always require that, so Maximum Capacity cannot come from the kernel without faking authentication (which we do not do). main (6a2a022) merged. Next: powerlogd and PowerUI clients, then an AppleSmartBatteryPack service fed by SweetBattery, build; phone only when PWR-22 hands it over
- 2026-12-23 22:08 PWR-23/claude [r27-pwr22-2 (F9E0DADB)]: Code on task/PWR-23 (1f05014, builds clean, host test ok, xnu-diff-audit structural pass): AppleSmartBatteryPack/Bank below SweetBattery, cycles and measured capacity in the SDAM record, property writes refused, and the gauge fix for the owner's trace (cause: corrections taken seconds after a current change; capacity 4148 is consistent). Not booted: nothing here is verified on the phone. Next: phone slot, then powerd/powerlogd logs and Settings screenshots
- 2026-12-23 23:15 PWR-23/claude [r27-next-1 (99FD252F)]: Checked on r27-next-1 (99FD252F, test/next 3abd2f1). verified (userland): Settings shows 95 %, charging, one power source, powerd finds the pack, no crash or restart of powerd/thermalmonitord/PowerUIAgent. Not available: Maximum Capacity (powerd auth gate, not spoofed; page spins) and usage graph (PerfPowerServices is dropped from our launchd plist). Fix d6962e8 (accept charge rate index 0, 1..7 still refused, no charger register touched) builds (task_PWR-23-d6962e863f) but is NOT booted. Learnings read: display L3, userland L16. next: boot d6962e8 and expect one 'charge rate limit index 0 (none) accepted' line; owner/coordinator decide on PerfPowerServices
