# DSP-19: Fix iOS 27.3 display brightness slider and Auto-Brightness (CoreBrightness 16.16 nits properties & retire sweetblmin=512)

| | |
|---|---|
| State | done |
| Owner | DSP-19/gemini |
| Branch | `task/DSP-19` (worktree `~/wt27/DSP-19`) |
| Priority | tier 2 of 4 |
| Value / complexity | 4/5 / 1/5 |
| Phone use | light (one boot + brightness/ALS test) |
| Owner needed | yes (visual check of brightness slider + Auto-Brightness) |
| Depends on | nothing |
| Related | USR-03, SYS-01, DSP-02, ios16 SEN-01 |
| Learnings | `display`, `ios16/display` |
| Visual check | yes (owner visual check of OLED brightness ramp and slider) |
| Kernel changes | commits on `task/DSP-19` in `xnu/src` |

## Problem

On iOS 27.3 (`24C69`, `D421AP`), manual brightness (Control Center / Settings slider) and Auto-Brightness did not change OLED brightness. Live `backboardd` oslog showed TCS3701 ALS samples (`52 lux`) reaching `CoreBrightness` (`kAABStateAutoBrightness`), but `CoreBrightness` (`_DisplayCreateWithCapabilitiesAndID` `0x230eb4ea0..0x230eb4ed8` -> `CBIORegistryParser::loadFixedFloat:withScaler:toDestination:` `0x230e72a20`, multiplying by `2^-16`) read `AppleARMBacklight`'s plain-integer `user-accessible-max-nits=500` and `digital-dimming-min-nits=2` as `0.007629` and `0.000031` nits, clamping both slider and Auto-Brightness to DBV 8 (masked by the `USR-03` bring-up floor `sweetblmin=512`).

## Goal

Manual brightness slider and Auto-Brightness smoothly drive the Pixel 5 S6E3HC2 OLED panel across `2..500` nits (`DBV 0x4..0x3ff`) with `kern.sweet_bl_min=4` (`sweetblmin=512` retired).

## Steps

1. Publish `user-accessible-max-nits` (`500 << 16`) and `digital-dimming-min-nits` (`2 << 16`) as 16.16 fixed-point in `AppleARMBacklight::publishNits()` (`xnu/src/iokit/Kernel/arm/SweetFramebuffer.cpp`).
2. Build `xnu`, RAM-boot `r27-149` without `sweetblmin=512` (`cmdlines/r27-149.cmdline`), and verify `CoreBrightness` `maxPanel=500 / minRestriction=2`, cold-boot ramp, and live ALS ramps (`poke m fake als`).
3. Retire `sweetblmin=512` in `state/redfin.toml` and `devices/redfin/device.conf`, record the `display` learning, and merge `task/DSP-19` into `main`.

## Done when

- `verified (driver)`: `AppleARMBacklight` publishes `user-accessible-max-nits = 32768000` and `digital-dimming-min-nits = 131072`; `kern.sweet_bl_min = 4`; `state/redfin.toml` zero drift.
- `verified (userland)`: `backboardd` `CoreBrightness` logs `maxPanel=500.000000 minRestriction=2.000000` and ramps smoothly on `poke m fake als`.
- `human-verified`: owner confirms manual slider, Auto-Brightness, and sleep/wake work cleanly on the Pixel 5.

## Stop and report if

- `backboardd` crashes or digital dimming darkens the panel unexpectedly.

## Result log
- 2026-12-19 03:11 DSP-19/gemini [r27-148 (5B97438C)]: starting: read learnings display L2, ios16/display L27 (plus ios-redfin SEN-01); verified CoreBrightness _DisplayCreateWithCapabilitiesAndID loads user-accessible-max-nits and digital-dimming-min-nits via CBIORegistryParser::loadFixedFloat (16.16 fixed-point), collapsing 500/2 to 0.007629/0.000031 nits; patched SweetFramebuffer.cpp on task/DSP-19 and started xnu build; next: RAM-boot r27-149 and test slider + Auto-Brightness with kern.sweet_bl_min=4
- 2026-12-19 03:23 DSP-19/gemini [r27-149 (047D6C0A)]: merged: task/DSP-19 (6c4c92b, de98826, merge 9785e68) on r27-149 (047D6C0A, cmdlines/r27-149.cmdline, 323 s uptime, panic 0, CRASH 0, drift 0): published user-accessible-max-nits (500<<16=32768000) and digital-dimming-min-nits (2<<16=131072) as 16.16 fixed-point in AppleARMBacklight::publishNits() (SweetFramebuffer.cpp); retired sweetblmin=512 from state/redfin.toml (promoted r27-149, kern.sweet_bl_min=4) and devices/redfin/device.conf; recorded display learning. Verified (driver+userland): backboardd CoreBrightness maxPanel=500.000000 minRestriction=2.000000, smooth cold-boot DCS 0x51 ramp 154.34 nits (0x13e)->ambient, poke m fake als 1000 5500 ramped 7->300 nits (value 16->615), state diff drift 0. Human-verified: owner confirmed manual brightness slider, Auto-Brightness, and sleep/wake all work cleanly on r27-149. Leftovers on phone: none.
