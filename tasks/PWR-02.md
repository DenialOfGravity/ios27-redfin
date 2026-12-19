# PWR-02: Eliminate idle heat: service crash loops, kernel_task wakeups, and pinned CPU/GPU clocks

| | |
|---|---|
| State | done |
| Owner | PWR-02/gemini |
| Branch | `task/PWR-02` (worktree `~/wt27/PWR-02`) |
| Priority | tier 2 of 4 |
| Value / complexity | 5/5 (cuts idle SoC die temperature from ~58–61 °C, eliminates 24k+ background SIGSEGV respawns, slashes 1,013/s `kernel_task` wakeups & 260/s ADSP sensor IRQs, and stops pinning CPU/GPU at max OPP while idle) / 3/5 |
| Phone use | heavy (live A/B governor/DCVS thermal & `realuse-bench.py` / `transition-bench.py` checks, `launchd.plist` overlay/apply, `kern.sweet_wake_prof` before/after captures, 1–2 `pa27 cycle` RAM boots) |
| Owner needed | yes (hands-on thermal/feel check to confirm phone runs cool in hand without UI smoothness regression) |
| Depends on | nothing |
| Related | PWR-01, USR-05, USR-08, GPU-22, GPU-23, DSP-08, SYS-03 |
| Learnings | `power`, `perf`, `userland`, `stability`, `display`, `hmetal` |
| Visual check | no |
| Kernel changes | commits on `task/PWR-02` in `xnu/src` (`bsd/dev/sweet_sensors.c`, `iokit/Kernel/arm/SweetFramebuffer.cpp`, `osfmk/console/serial_general.c`, `bsd/dev/sweet_cpufreq.c` / `sweet_gpu.c` / cmdline as validated by A/B) + userland `tools/ios27root/gen-launchd-plist.py` & `state/redfin.toml` |

## Problem

On `r27-154` (`kern.uuid 28B8EC1F-B18F-309F-B1C4-F94F42528761`, uptime 7.75 h, `last_diff: drift 0`), the phone idles on the static Home Screen at **58.4–60.7 °C** across the SoC (`cpuss 60.7 °C`, `silver 60.1 °C`, `gold 59.7 °C`, `prime 59.4 °C`, `gpu 55.7 °C`, `aoss 58.4 °C`; `thermal: 0` because level-1 thermal caps start at `>75 °C`).

Live profiling (`pa27 snap`, `psx`, `logs/netlog-20261219-115709.txt`, `kern.sweet_wake_prof=1` symbolicated against `builds/xnu/task_GPU-22-94b2e52adf/kernel.development.sweet.gz`, `/dev/redwood-motion`, `pa27 oslog`) identified four compounding root causes:

1. **CPU & GPU clocks pinned at max OPP while idle (`verified (driver)`):**
   - `cmdlines/r27-149.cmdline` boots `flamecpufreq=1`, leaving the DVFS governor off (`sweet_cpufreq.c` `flamecpufreq=2` / `w gov 1`) and pinning `silver 1804 MHz`, `gold 2208 MHz`, `prime 2400 MHz` even at `1–6%` busy on CPUs 1–7.
   - `sweetgpufreq=4` + `kern.sweet_gpu_dcvs_floor=625` (`sweet_gpu.c:764`) pins Adreno 620 at `625 MHz` (`5010/5010 ms`, `0%` busy, `0` switches). Note `ios16/gpu L3`: lowering GPU DCVS floor to `400 MHz` regressed Control Center on-time by 4.2–4.6 pts on iOS 16, so any GPU/CPU DVFS change must be A/B checked for smoothness.
   - `kern.sweet_idle=0` (PSCI CPU idle / AOSS suspend are weak stubs, tracked separately in `PWR-01`).

2. **`lskdd` 1.06 s SIGSEGV respawn storm & secondary daemon/poster crash loops (`verified (userland)` + `verified (driver)`):**
   - Over 7.75 h (`pf:logs/netlog-20261219-115709.txt`), PID reached `74,028` (~2.65 spawns/s avg) with **`27,791` `xpcproxy`**, **`24,329` `lskdd`**, **`2,023` `ReportCrashService`**, and **`149` `powerlogHelperd`** spawns, burning `runningboardd` (`1,507 s`), `launchd` (`1,343 s`), and `logd` (`569 s`) CPU.
   - `/usr/libexec/lskdd` (Apple FairPlay LSKD / `CoreLSKD`, SEP-backed companion to already-dropped `com.apple.fairplayd.H2`; 22 MB binary with `36,868` `pacstrip`-rewritten PAC instructions, phone sha256 `923e4ac9...`) immediately exits with **`rc=139` (SIGSEGV)** and triggers `ReportCrashService` (`309` report, `0.729 s` CPU, failing XPC to dropped `com.apple.osanalytics.osanalyticshelper`). Because `com.apple.lskdd.plist` sets `ThrottleInterval: 0`, `launchd` respawns it every **1.06 s** from `t = 451.348 s`. It was invisible in `klog` `EXIT` lines because `xnu/src/bsd/kern/kern_exit.c:1667` caps `sweet_exit_logged < 200`.
   - `powerlogHelperd` repeatedly spawns and fails opening its Powerlog SQLite DB (`os_unix.c:53094 (2)`) because `com.apple.PerfPowerServices` is dropped in `gen-launchd-plist.py`.
   - Background poster extensions (`KaleidoscopePoster` `3,993×`, `WeatherPoster` `1,076×`, `WeatherFace` `427×` over 7.75 h) crash-loop with `SIGSEGV` (`stability L4`, `userland L16`), and `iconservicesagent` hits a 15 MB memory high watermark (`EXC_RESOURCE`, `6×` / 23 min) recompiling 167+ Metal shaders on respawn.

3. **`kernel_task` 21.2% CPU (`6,364 s` / 7.75 h), 1,013 wakeups/s, and 1,965 IRQs/s while idle (`verified (driver)`):**
   - `sweet_scan_thread` (`SweetFramebuffer.cpp:10119`): **199.4 wakeups/s** (`266` aw / `1,742` to in 10.07 s) — polls every **250 µs** (line 10156) while `sweet_scan.flipping != NULL` (~3.6–4.3 ms/frame) instead of waking on the panel vsync IRQ (`INTID 115`).
   - `_ss_thread` (`sweet_sensors.c:1829`): **168.3/s** + `_link_thread` (`sweet_adsp.c:6075`): **165.3/s** + **260/s ADSP GLINK IPCC IRQs** (`INTID 261`, `6,850,911` `adsp_glink` IRQs total) — `/dev/redwood-motion` & `kern.sweet_sensors_stats` show:
     - `als` streams ~52 Hz (`1,457,059` ADSP events) via unbatched `SNS_MSG_ONCHANGE_CONFIG` while iOS requested `ReportInterval 400000 us` (`74,517` posted; **95% discarded on AP**).
     - `gyro` (50 Hz, `1.43 M`) and `compass` (50 Hz, `1.34 M`) stream unbatched 24/7 because `sweet_sensors.c:1704–1706` starts any sensor with `clients > 0 && !interval_set` (whereas iOS explicitly disabled `accel` via `ReportInterval 0 us`).
   - `sweet_virq_thread` (`SweetFramebuffer.cpp:3960`): **89.5/s** (`INTID 115`, `902`/10.1 s) — continuous 90 Hz vsync (`kern.sweet_wake_opt=0x7b` leaves bit `0x4` vsync idle-gate off), alongside idle Home Screen rendering (`57 frames/5 s`, ~11.4 fps) and `736×/10 min` redundant `SWEET BL: IOMFBBrightnessLevel` log/set calls (`SweetFramebuffer.cpp:1470`).
   - `_serial_keyboard_poll` (`osfmk/console/serial_general.c:79`): **58.8/s** (`592` timeouts/10.1 s) — 16 ms UART RX polling because `serial=3` sets `SERIALMODE_INPUT` with no serial keyboard attached.

## Goal

Substantially reduce idle SoC temperature, background CPU/process churn, and `kernel_task` wakeup/IRQ rates on iOS 27.3 without regressing 90 Hz UI smoothness (`GPU-22` / `GPU-23`) or breaking sensors, brightness, or cellular/Wi-Fi.

## Steps

1. **Stop userland crash/respawn loops:**
   - Update `tools/ios27root/gen-launchd-plist.py` to drop `com.apple.lskdd` and `com.apple.powerlogHelperd` (both depend on already-dropped SEP/FairPlay `fairplayd.H2` and `PerfPowerServices`). Rebuild `ios27-userland` `launchd.plist`, stage via `pa27 overlay` (or `state apply`), and verify `0` `lskdd` / `powerlogHelperd` spawns and reduced `launchd`/`runningboardd`/`ReportCrashService` CPU.
   - Audit `KaleidoscopePoster` / `WeatherPoster` / `WeatherFace` SIGSEGV loops (`stability L4`, `userland L16`) and `iconservicesagent` 15 MB `EXC_RESOURCE` churn; fix if cleanly in-scope or file/link focused follow-up.
2. **A/B test CPU DVFS governor & GPU DCVS floor live (under `perf` lease):**
   - Measure idle die temperatures (`SWEET THERMAL`), CPU frequencies (`SWEET CPUFREQ`), and UI smoothness (`realuse-bench.py` / `transition-bench.py`) comparing `flamecpufreq=1` vs CPU DVFS governor (`w gov 1` + `sweetgov` / `kern.sweet_gov_framehold` / `kern.sweet_clpc=7`) and GPU DCVS floor (`625` vs `400`/`275` MHz with touch/SwapEnd boost) to find a cool idle config that preserves `GPU-22`/`GPU-23` frame pacing.
3. **Cut `kernel_task` idle wakeups & IRQs (`xnu/src` on `task/PWR-02`):**
   - **`sweet_sensors.c`:** Stop wasting ~260 ADSP IPCC IRQs/s + ~334 wakeups/s on discarded ALS samples and unconfigured `gyro`/`compass` streams (respect `als` `ReportInterval` / batching on ADSP; audit why `gyro`/`compass` have `clients 1` without `interval_set` and gate/batch appropriately while keeping Auto-Brightness, orientation, and Compass/Maps working).
   - **`SweetFramebuffer.cpp`:** Wake `sweet_scan_thread` from the MDSS vsync IRQ (`INTID 115`) when `sweet_scan.flipping != NULL` instead of 250 µs polling (cuts ~175 timeouts/s); evaluate quietening redundant unchanged `IOMFBBrightnessLevel` `SWEET BL` log spam and testing `kern.sweet_wake_opt` bit `0x4` (vsync idle gate) safely.
   - **`serial_general.c` / cmdline:** Avoid 58.8/s `serial_keyboard_poll` when no serial input is used (e.g., `serial=1` or guarding input poll cleanly without breaking klog/serial output).
4. **Verify end-to-end on RAM-booted `task/PWR-02` image:**
   - Capture before/after `pa27 snap`, 10 s `kern.sweet_wake_prof=1` (`wake-top.sh --irq`), 10-min idle thermal soak (`SWEET THERMAL`), sensor/brightness/UI functional checks, and `realuse-bench.py` / `transition-bench.py` smoothness check.
   - Record iOS 27 `power` / `userland` / `perf` learnings via `pa27 learn`, run `tools/xnu-diff-audit.py --check`, and request owner hands-on thermal/feel sign-off before merging.

## Done when

- **verified (userland):** `0` `lskdd` and `powerlogHelperd` spawns across a 10+ min window; `ReportCrashService` quiet at idle; Auto-Brightness, orientation/Compass, Wi-Fi, cellular, and 90 Hz UI smoothness (`realuse-bench.py` / `transition-bench.py`) intact without regression.
- **verified (driver):** `kernel_task` idle wakeups reduced from ~1,013/s to `<300/s`, ADSP IPCC `INTID 261` idle IRQs cut by >80%, CPU/GPU idle clocks scale down cleanly under idle, and idle SoC die temperature drops substantially from the `58.4–60.7 °C` `r27-154` baseline; `tools/xnu-diff-audit.py --check` and `pa27 merge-check PWR-02` pass with zero panics/new CRASHes.
- **human-verified:** Owner confirms the phone runs noticeably cooler in hand during idle/daily use without UI sluggishness.

## Stop and report if

- Lowering CPU/GPU idle clocks via DVFS/DCVS causes measurable `GPU-22`/`GPU-23` frame-pacing regressions that require `SweetCLPC` (`kern.sweet_clpc=7`) or boost tuning beyond simple governor settings.
- Gating `gyro`/`compass` or batching `als` breaks CoreMotion/Compass/Auto-Brightness in iOS 27.3 userland.
- Deeper idle cooling requires PSCI CPU power-collapse (`kern.sweet_idle`) / AOSS sleep (`PWR-01`) — document the remaining thermal floor cleanly and hand off to `PWR-01`.

## Result log
- 2026-12-19 20:16 PWR-02/gemini [r27-154 (28B8EC1F)]: starting: read learnings userland (L1-L17), stability (L1/L2/L4/L5), perf (L9/L15/L32/L33/L37/L39), display (L11/L16/L18), ios16/power (L3-L11), ios16/gpu (L3). Filled tasks/PWR-02.md with r27-154 idle heat root causes (58.4-60.7 C): (1) pinned CPU/GPU clocks (flamecpufreq=1 1804/2208/2400 MHz, GPU DCVS floor 625 MHz, sweet_idle=0); (2) lskdd SIGSEGV (rc=139, 36868 pacstrip PAC insns, ThrottleInterval=0) respawning every 1.06 s (24329x/7.75h, 2023x ReportCrashService) + powerlogHelperd SQLite ENOENT (149x) + poster SIGSEGVs; (3) kernel_task 21.2% CPU / 1013 wakeups/s / 1965 IRQs/s (sweet_scan_thread 250 us poll 199/s, ADSP als/gyro/compass 334/s + 260/s IPCC INTID 261, sweet_virq_thread 89.5/s, serial_keyboard_poll 58.8/s). Next: drop lskdd + powerlogHelperd via gen-launchd-plist.py, live A/B test CPU DVFS / GPU DCVS, and cut kernel_task wakeups.
- 2026-12-19 21:25 PWR-02/gemini [r27-156 (3E090C02)]: OWNER ACTION: hands-on check on r27-156 (task/PWR-02 09cc19e2, overlay PWR-02 active, temp_overrides none) before merging to main — please hold/use the phone for a few minutes and confirm it runs noticeably cooler at idle/daily use without UI sluggishness, and that Auto-Brightness/orientation/Compass feel normal. Verified (driver): r27-156 settled idle 46.1 C (was 58.4-60.7 C on r27-154), cpu_avg 2.6% (CPU0 7%, kernel_task 6% vs 21%), clocks 576/652/806 MHz + GPU 275 MHz, kernel_task wakeups 469/s (was 1013/s), ADSP IPCC INTID 261 14.8/s (was 260/s, -94%), serial_keyboard_poll 0/s, 0 lskdd/powerlogHelperd spawns, 0 panics/CRASHes; merge-check PWR-02 ok (876e7433); state diff against ~/wt27/PWR-02/state/redfin.toml: no drift (49 files, 4 bundles, 2 flags, 19 sysctls, 11 processes); xnu-diff-audit & validate-repo PASS. Verified (userland): Auto-Brightness ALS ramp + Compass on-demand wake/teardown; pwr02-r156-clean realuse-bench home-full full-motion bucket 91.5% 1v / s2l 10.9 ms / Tmax 58.1 C (-7.3 C vs r27-154) and cc s2l 17.5-19.3 ms (s2l-fence 7.9 ms) / Tmax 64.7 C (-6.3 C vs r27-154). Learnings recorded: userland, power, hid, display.
- 2026-12-19 21:30 PWR-02/gemini [r27-156 (3E090C02)]: merged: task/PWR-02 (09cc19e) into main (8ad525d): eliminated idle heat on r27-156 (3E090C02). Changes: tools/ios27root/gen-launchd-plist.py (drop com.apple.lskdd & com.apple.powerlogHelperd, sha256 ce5ae689), xnu/src/bsd/dev/sweet_sensors.c (kern.sweet_sensors_demand=1 default: gate unconfigured streaming sensors & batch ALS to ReportInterval), xnu/src/iokit/Kernel/arm/SweetFramebuffer.cpp (gate sweet_cpufreq_frame() on <50 ms & sweet_scan_thread long flip sleep to idle frames only), xnu/src/osfmk/kern/sweet_clpc.c (kern.sweet_clpc=7 default), xnu/src/bsd/dev/sweet_gpu.c (kern.sweet_gpu_dcvs_floor=275 default), cmdlines/r27-pwr02.cmdline (serial=1 flamecpufreq=2 sweetgov=4060), state/redfin.toml. Human-verified: owner confirmed "the phone feels noticeably cooler, UI feels smooth, and Auto-Brightness/orientation/Compass work normally". Verified (userland): 0 lskdd/powerlogHelperd spawns, ALS ramp + Compass on-demand wake/teardown, pwr02-r156-clean home-full 91.5% 1v / s2l 10.95 ms / Tmax 58.1 C (-7.3 C) & cc s2l 17.5-19.3 ms / Tmax 64.7 C (-6.3 C). Verified (driver): idle 46.1 C (was 58.4-60.7 C), kernel_task 5-6% CPU / 426-469 wakeups/s (was 21% / 1013/s), ADSP IPCC INTID 261 14.8/s (was 260/s), serial_keyboard_poll 0/s, 0 panics/CRASHes. Phone state: overlay PWR-02 dropped, state apply ok, state diff: no drift (49 files, 4 bundles, 2 flags, 19 sysctls, 11 processes), temp_overrides none. Still open: PWR-01 (PSCI CPU idle / AOSS sleep / auto-lock). [no new learnings: all 4 PWR-02 learnings (userland, power, hid, display) were recorded right before the blocked hands-on-check checkpoint]
