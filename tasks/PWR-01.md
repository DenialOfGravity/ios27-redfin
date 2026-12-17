# PWR-01: Port SM7250 CPU idle (PSCI), AOSS system sleep, and normal display auto-lock to iOS 27.3

| | |
|---|---|
| State | todo |
| Owner | unassigned |
| Branch | `task/PWR-01` (worktree `~/wt27/PWR-01`) |
| Priority | tier 2 of 4 |
| Value / complexity | 5/5 (replaces 13 silent weak power/sleep stubs with working PSCI CPU idle, AOSS suspend, and normal auto-lock; cuts idle heat and enables real unplugged battery life) / 4/5 |
| Phone use | heavy (iterative RAM-boot sleep/wake cycles, `SWEET THERMAL` / `SWEET BATTERY` unplugged drain checks, rotation-after-sleep visual check via `pa27`) |
| Owner needed | yes (hands-on unplugged battery soak and sleep/wake check) |
| Depends on | KRN-04, DSP-02 |
| Related | DSP-03, KRN-05, SYS-03 |
| Learnings | `power`, `stability`, `display`, `perf` |
| Visual check | yes (verify Lock Screen / rotation render cleanly after sleep/wake with UBWC off only for shots) |
| Kernel changes | commits on `task/PWR-01` in `xnu/src` (`osfmk/arm64/cpu.c`, `osfmk/arm64/start.s`, `iokit/Kernel/IOPMrootDomain.cpp`, `bsd/dev/sweet_krn04_stubs.c`) |

## Problem

`docs/devices/redfin.md` lists `power` as `works`, but 13 power/sleep symbols referenced by `bsd/dev/sweet_cpufreq.c` and `iokit/Kernel/arm/SweetFramebuffer.cpp` (`sweet_idle_mode_get`, `sweet_idle_mode_set`, `sweet_idle_stats`, `sweet_syssleep_mode_get`, `sweet_syssleep_mode_set`, `sweet_syssleep_wake_get`, `sweet_syssleep_wake_set`, `sweet_syssleep_poll_ms_get`, `sweet_syssleep_poll_ms_set`, `sweet_syssleep_alarm_rel_get`, `sweet_syssleep_stats`, `sweet_pm_request_sleep`, `sweet_pm_notify_display_changed`) still resolve to silent no-op weak stubs in `bsd/dev/sweet_krn04_stubs.c`. In addition, `phone/ios27-shims/sweet_backlight_shim.c` extends `SBBacklightIdleTimer` by 24 hours by default (`sb_idle_normal=1` is not set in `cmdlines/r27-70.cmdline`). As a result, SM7250 never enters PSCI CPU idle or AOSS system sleep, display-off never notifies `IOPMrootDomain`, and iOS 27 has zero verified `power` or `stability` learnings (compared to 15 in `docs/learnings/ios16/`).

## Goal

Port `ios-redfin`'s proven SM7250 CPU idle (PSCI) and AOSS system sleep stack onto `xnu-12377.121.6`, restore normal SpringBoard auto-lock (`sb_idle_normal=1`), remove the 13 power/sleep weak stubs from `sweet_krn04_stubs.c`, and verify sleep/wake stability, rotation, and unplugged battery drain on iOS 27.3.

## Steps

1. Review `ios16/power` L3–L11 and `ios16/stability` L1–L4 (`pa27 learnings power --ios16`, `pa27 learnings stability --ios16`), then port the minimal `cpu.c` idle/PSCI paths, `start.s` `reset_vector` resume whitelist, GICv3 wake-SPI routing, and `IOPMrootDomain.cpp` idle-sleep + `sweet_display_off` guard while staying within `tools/xnu-diff-audit.py --check` headroom.
2. Delete the 13 `sweet_idle_*` / `sweet_syssleep_*` / `sweet_pm_*` weak stubs from `bsd/dev/sweet_krn04_stubs.c` and confirm clean linkage with zero weak fallbacks.
3. Verify `kern.sweet_idle_mode` and `kern.sweet_syssleep` Modes 1–3 on RAM-booted iOS 27.3 (confirming zero stuck CPUs, zero clock drift, Wi-Fi/modem/display/touch intact, and clean post-sleep rotation per `ios16/stability L3`).
4. Enable `sb_idle_normal=1` (or remove the +24 h timeout hack from `sweet_backlight_shim.c`), verify display auto-lock + idle sleep end-to-end, and record iOS 27 `power` learnings via `pa27 learn` citing `ios16/power`.
5. Run an unplugged battery/thermal soak test with owner hands-on confirmation (`human-verified`) and update `devices/redfin/device.conf` + `state/redfin.toml`.

## Done when

- Zero `sweet_idle_*` / `sweet_syssleep_*` / `sweet_pm_*` stubs remain in `sweet_krn04_stubs.c` and `tools/xnu-diff-audit.py --check` passes (`verified (driver)`).
- 10+ consecutive sleep/wake cycles pass with display, touch, rotation, Wi-Fi, and modem intact and normal auto-lock functioning (`verified (userland)`).
- Owner confirms unplugged idle battery/thermal behavior and sleep/wake usability (`human-verified`).

## Stop and report if

- `IOPMrootDomain.cpp` or `cpu.c` changes push `xnu-diff-audit.py` past structural limits or trigger `xnu-12377` scheduler/timer panics on resume.
- System sleep causes persistent CPU wedges (`ios16/stability L2`) or breaks USB/Wi-Fi recovery.

## Result log
