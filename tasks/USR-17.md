# USR-17: Boot-stability follow-ups — early query_displays race, boot widget watchdog kills, and post-KRN-15 silent-death verification

| | |
|---|---|
| State | todo |
| Owner | unassigned |
| Branch | `task/USR-17` (worktree `~/wt27/USR-17`) |
| Priority | tier 3 of 4 |
| Value / complexity | 3/5 (cleans up early-boot `chronod`/`replicatord`/`contextstored` `SIGABRT`s and widget watchdog kills so widgets load cleanly on the first try after boot, and closes the `PWR-25` <80 s silent-death question post-`KRN-15`) / 3/5 |
| Phone use | medium (repeat RAM boots to verify post-`KRN-15` boot reliability + `pa27 trace` / `klog` profiling of t=40–130 s boot CPU/thermal/backboardd startup) |
| Owner needed | no (optional visual check that widgets populate on first try after boot) |
| Depends on | KRN-15 (done), USR-12 (done), PWR-25 (done) |
| Related | USR-12, PWR-25, KRN-15, PWR-02, GPU-47 |
| Learnings | `userland`, `stability`, `display`, `power` |
| Visual check | yes (verify FindMy / Calendar / Weather widgets draw on first try after boot via `pa27 shot`) |
| Kernel changes | optional (only if live boot profiling shows a concrete kernel scheduling/thermal/backboardd-startup bottleneck; none warranted blindly offline) |

## Problem

Three deferred boot-stability follow-ups remain open from `USR-12` (`tasks/USR-12.md:25, 27, 68-71`) and `PWR-25` (`tasks/PWR-25.md:59`):

1. **`USR-12` Part F — `chronod`, `replicatord`, and `contextstored` abort at boot in QuartzCore `query_displays` (`docs/learnings/userland.md` L50):**
   - `chronod` starts ~8 s after `backboardd`, waits ~9 s inside `+[UIScreen initialize]` / `FBSDisplayMonitor` -> QuartzCore `ensure_displays` -> `query_displays`, and calls `abort()` (`SIGABRT`) when `CARenderServer` has not yet published a display list; its first respawn often aborts ~5 s later before the third succeeds.
   - **Offline source audit on `main` (`9a0dd5a`):** `xnu/src/iokit/Kernel/arm/SweetFramebuffer.cpp:1982-2295` (`AppleCLCD::start()` -> `registerService()`) already publishes `IOMobileFramebuffer` synchronously during early IOKit boot with zero artificial delay. The ~15–20 s gap is `backboardd` userland startup (loading `HakiosMetal.bundle`, shader cache/init, opening `IOMobileFramebuffer`, and starting `CARenderServer`) under heavy boot CPU load. No blind offline edit to `SweetFramebuffer.cpp` can make `CARenderServer` publish before `backboardd` initializes.

2. **`USR-12` Part D — Boot-time `ChronodWidgetExtensionWatchdog` widget kills (`docs/learnings/userland.md` L53):**
   - During `USR-12` (`r27-usr12-1`, 2026-12-24), all 8 cores stayed 100% busy from ~70 to 130 s uptime while `xnu/src/bsd/dev/sweet_thermal.c:31-35, 274` hit thermal level 2 (>80 °C, capping Gold/Prime to `1728/1766 MHz`), starving `FindMy`, `Calendar`, `Weather`, and `WorldClock` widget extensions past their ~15 s watchdog before they reached sandbox init (their relaunch at ~117 s finished in 0.3 s).
   - Note: Since `USR-12`, `PWR-02`, `KRN-15`, `KRN-16`, `GPU-47`, and `USR-13` have landed — boot load and crash storms have changed significantly, so live boot profiling on current `main` is required before designing any scheduling/throttling change.

3. **`PWR-25` — Unexplained early-boot silent deaths (<80 s) (`tasks/PWR-25.md:59`):**
   - On 2026-12-24 02:21–02:53 (`r27-pwr25-1/-6`), 3 of 5 boots died silently before 80 s with `PerfPowerServices` + `kern.sweet_batt_noauth=1` enabled and no panic log.
   - **Critical cross-check on `main` (`9a0dd5a`):** 12 hours later (2026-12-24 14:59), `KRN-15` (`docs/learnings/stability.md` L7, L8) proved that ~1 in 6 boots previously hung or reset at 48–51 s due to TrustZone SMC abandonment (`sweet_adsp.c` `scm()` 100-resume cap -> MPSS `PAS_AUTH_AND_RESET` hang), fixed it (22/22 clean boots on `r27-krn15-2`), and added persistent 1 Hz `SWEETLOG` UFS flushing for the first 120 s (`kern.sweet_prevlog` / `kern.sweet_prevlog_text`). The `PWR-25` silent deaths may already be resolved by `KRN-15`, but have not yet been explicitly re-tested with a repeat-boot soak on `main`.

## Goal

1. Confirm via a repeat-boot soak (with `kern.sweet_prevlog` / `kern.sweet_prevlog_text` check on any failure) whether `PWR-25`'s <80 s silent deaths are already resolved by `KRN-15` — or capture `kern.sweet_prevlog_text` and fix the real cause if any recur.
2. Profile current-`main` boot timeline (`t=20..130 s`) to measure `backboardd` display-list startup time, `chronod`/`replicatord`/`contextstored` `SIGABRT` counts, thermal level transitions, and widget watchdog kills; fix the highest-leverage verified bottleneck (e.g. `backboardd` cold-start latency or boot CPU starvation of interactive/UI daemons).

## Steps

1. **Baseline & `PWR-25` silent-death check (phone, current `main` image):**
   - Run 5–10 consecutive clean RAM boots (`pa27 boot` / `pa27 cycle`) on current `main` (with `PerfPowerServices` + `kern.sweet_batt_noauth=1` active as default).
   - If any boot dies silently before 120 s, immediately read `kern.sweet_prevlog` and `kern.sweet_prevlog_text` (`stability.md` L8) plus `kern.sweet_pon` on the very next boot before rebooting again, and root-cause the last logged subsystem/syscall.
   - If 10/10 pass with 0 silent deaths and 0 `TrustZone` / `SWEET TZ` stalls, record the result as resolved by `KRN-15` (`stability.md` L7).
2. **Profile `t=20..130 s` boot timeline on current `main`:**
   - From one clean boot's `netlog` + `pa27 trace` (or `sweet-cpu.py` / `kern.sweet_clpc` / `SWEET THERMAL` / `SWEET EXIT`), record:
     - Exact timestamps of `backboardd` spawn -> `IOMobileFramebuffer` open -> first `CARenderServer` swap.
     - Whether `chronod`, `replicatord`, or `contextstored` still `SIGABRT` in `query_displays`, and exact timestamps.
     - Whether `FindMy`/`Calendar`/`Weather` widget extensions still hit `ChronodWidgetExtensionWatchdog`, which processes hold CPU0–7 at 100% during `t=60..130 s`, and whether thermal level 2 (>80 °C) is still reached during boot.
3. **Implement targeted fix based on live measurements:**
   - **If `backboardd` cold startup is slow (causing `query_displays` aborts):** inspect `oslogshow backboardd` + `HakiosMetal` init timestamps to cut startup delay (e.g., cache-seed / async init / avoiding blocking I/O before first display publish) — without modifying Apple binaries/plists on disk (kernel/HakiosMetal only).
   - **If boot background daemons starve `backboardd` / widget extensions:** verify AMP QoS / `sweet_clpc.c` scheduling during boot (`t < 120 s`) so `backboardd`, `SpringBoard`, and foreground/widget extensions preempt low-QoS boot indexers/analyzers instead of burning gold/prime into an 80 °C thermal cap.
   - Never raise `sweet_thermal.c` silicon temperature trip points to "fix" boot starvation; reduce wasted boot CPU or improve QoS separation instead.

## Done when

- **verified (driver):**
  - 10/10 consecutive boots pass 120 s uptime with 0 silent deaths (or any recurring silent death is captured via `kern.sweet_prevlog_text` and fixed).
- **verified (userland):**
  - Boot `netlog` shows 0 `chronod`/`replicatord`/`contextstored` `query_displays` `SIGABRT` exits and 0 `ChronodWidgetExtensionWatchdog` kills (or exact remaining causes documented if strictly stock iOS behavior).
  - Widgets (`FindMy`, `Calendar`, `Weather`) render populated on the first Home/Today view after boot (`pa27 shot`).

## Stop and report if

- A silent death (<80 s) recurs even with `KRN-15` present — capture `kern.sweet_prevlog_text` immediately on the next boot and inspect before making guesses.
- Avoiding the `chronod` `query_displays` race would require modifying stock iOS `launchd` plists/dependencies beyond our existing `tools/ios27root/gen-launchd-plist.py` scope (ask the owner before any userland plist change).

## Result log
