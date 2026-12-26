# PWR-25: Battery page: health without battery authentication (Pixel 5 has none), and PerfPowerServices for the usage graph

| | |
|---|---|
| State | done |
| Owner | unassigned |
| Branch | `task/PWR-25` (worktree `~/wt27/PWR-25`) |
| Priority | - |
| Value / complexity | ?/5 / ?/5 |
| Phone use | light |
| Owner needed | no |
| Depends on | nothing |
| Related | PWR-23 |
| Learnings | `power` (name the topics this task touches in backticks; `pa27 learnings` lists them, `pa27 learnings --task PWR-25` shows them) |
| Visual check | yes ( screenshots / pixel checks are needed; AGENTS.md "Visual checks": UBWC scanout off while checking) |
| Kernel changes | commits on `task/PWR-25` in `xnu/src` |

## Problem

Settings > Battery > Battery Health showed a spinner without end, and the usage card did too. The owner wants iOS to take
the battery as "not Apple's" and show Maximum Capacity all the same, without pretending it is authenticated.

Usage card: PerfPowerServices and powerlogHelperd were left out of our launchd plist. Health page, each hides the next:

1. powerd keeps no health record while MobileGestalt says the model authenticates its battery (true for every iPhone).
   The answer comes from slot 185 of the MobileGestalt cache file, so patching the handler alone changes nothing.
2. powerd needs a pack Serial and NominalChargeCapacity.
3. Settings shows only a spinner while the performance management state is 0 (`+[CPMSAgent isCPMSSupported]` here).
4. powerd counts D421 among the iPhone 11 models Apple recalibrates and hides the capacity meanwhile (Settings: 0 %).

## Goal

Maximum Capacity from a real measurement of this cell; no claim that it is a genuine Apple part; usage card working.

## Steps

1. `kern.sweet_batt_noauth` (boot-arg `sweetbattnoauth`, default 1; read when powerd / Settings start): in those two
   processes only, 1. and 3. above, in powerd also 4. No Apple file on the phone changes.
2. Pack service: Serial "Pixel-5-battery"; NominalChargeCapacity = our own measurement, until then what Android's gauge
   learned (4148 mAh; the stock R3 profiles say 4169..4197, so it is not a default).
3. No WeightedRa: we have no value in Apple's unit, so powerd rates the pack "unknown" (service state 5) and Settings
   says it cannot determine the battery's health. That is true, and stays.
4. PerfPowerServices + powerlogHelperd back in the launchd plist (owner approved 2026-12-24). It asks CommCenter for a modem
   trace property, which abm-helper answers; abm-helper took the modem for an Intel one and waited for ever, and CommCenter
   and Settings > Touch ID & Passcode hung with it. It now gets the same GetRadio / GetRadioVendor answers as CommCenter.

## Done when

- Maximum Capacity shows a percentage from the pack data: verified (userland), screenshot.
- PerfPowerServices: no exits, CPU settles, usage card not spinning: verified (userland).
- The kernel boots reliably with the switch on (see the log: one or two boots of the first images died).

## Stop and report if

- A step would need a battery authentication service, or a made-up value.

## Result log
- 2026-12-24 02:21 PWR-25/claude [r27-pwr25-6 (C5BC58B6)]: verified (userland): Battery Health shows Maximum Capacity 100 % and 'unable to determine battery health' on r27-pwr25-6 (screenshot). PerfPowerServices taken out again: its modem trace request hangs CommCenter and with it Touch ID & Passcode. Next: five repeat boots, because 2 of the first 3 boots with the switch on died before 80 s.
- 2026-12-24 02:53 PWR-25/claude [r27-pwr25-7 (57DA9FBB)]: merged: task/PWR-25 (13ae9d8) as b549b81; r27-pwr25-7 booted verified 3 times, 0 crashes. verified (userland): Maximum Capacity 100 %, Touch ID & Passcode opens and the usage card loads with PerfPowerServices running (about 2 % CPU while settling). Open: 3 of 5 boots died before 80 s on r27-pwr25-1/-6 with PerfPowerServices and kern.sweet_batt_noauth both on, no log, cause not proven (perhaps the abm-helper hang); the owner chose to merge without more repeat boots: run pa27 crashdump if a boot dies early. Usage data in the card not seen yet. Runtime kern.sweet_batt_noauth is a temp entry at its default 1, gone at the next boot. Not a change of Apple files on the phone except our launchd.plist.
