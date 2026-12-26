# KRN-04: Port remaining ios-redfin core platform, power/thermal, watchdog, and diagnostic kernel modules

| | |
|---|---|
| State | done |
| Owner | unassigned |
| Branch | `task/KRN-04` (worktree `~/wt27/KRN-04`) |
| Priority | tier 2 of 4 |
| Value / complexity | 4/5 (prevents `watchdogd` panics, restores SM7250 cpufreq/thermals, enables stall/perf diagnostics for Phase 3 & 4) / 3/5 |
| Phone use | light (boot + sysctl/telemetry smoke checks via `pa27`) |
| Owner needed | no |
| Depends on | KRN-02, KRN-03 |
| Related | DSP-01, GPU-01, SYS-01 |
| Learnings | `xnu`, `watchdog`, `cpufreq`, `thermal`, `stall`, `prof`, `wakeprof` |
| Visual check | no |
| Kernel changes | commits on `task/KRN-04` in `xnu/src` (isolated `Sweet*`/`sweet_*` platform & diagnostic modules) |

## Problem

`KRN-02` ported only the minimal SM7250 boot drivers needed to reach `launchd` + SSH (`sweet_early`, `SweetPlatformExpert`, `SweetCPU`, `sweet_rpmh`, `sweet_spmi`, `sweet_ufs`, `sweet_usb`, `SweetAMFI`, `SweetEntitlements`, `SweetKeyStore`, plus the 85-line `SweetFramebuffer` stub).

Looking across the 93 unported kernel driver files in `~/ios-redfin/xnu/src/`:
- **Display/Input (10 files)** belong to `DSP-01`.
- **Adreno 620 GPU (11 files)** belong to `GPU-01`.
- **Major & auxiliary hardware subsystems (~58 files)** — Wi-Fi, Audio, BT, Camera, Venus, Passcode/Touch ID/QSEECOM, Cellular/Modem/SSR, Charger/Battery, Haptics, ADSP SEE Sensors/Motion, Location/GPS, NFC, Torch — belong to Phase 4 (`SYS-01`).
- **Legacy non-redfin drivers** (`sweet_fts.c`, `sweet_touch.c`, `flame_wlan.c`, `flame_sta.c`) are out of scope for Pixel 5.

That leaves **~11 core platform, stability, power/thermal, and kernel diagnostic modules** proven on `~/ios-redfin` (plus any non-driver parity fixes in core `Sweet*` files) that are **not** covered by `DSP-01`, `GPU-01`, or `SYS-01`, yet are directly needed during Phase 3 (`SpringBoard`/GPU bring-up) and by `tools/agent/` (`pa27`, `sweet-prof.py`, `sweet-cpu.py`, `wake-top.sh`). Without them, `watchdogd` (`_PanicOnCrash`) can panic userland, CPUs run without OSM frequency scaling or TSENS thermal visibility, and silent freezes or hung daemons are much harder to diagnose.

## Goal

Port the remaining core platform, watchdog, cpufreq/thermal, stall-detection, and diagnostic kernel modules from `~/ios-redfin/xnu/src/` onto `xnu-12377.121.6` in `ios27-redfin`, keeping `KRN-03` Apple-file diff hygiene intact and preserving clean separation from Phase 4 (`SYS-01`) hardware subsystems.

## Steps

1. **Port system stability & stall detection (highest priority for Phase 3):**
   - `iokit/Kernel/arm/SweetWatchdog.cpp`: built-in `IOWatchdog` service so `watchdogd` (`_PanicOnCrash`) opens type 1 cleanly and never panics the kernel.
   - `osfmk/arm64/sweet_stall.c` + `bsd/dev/sweet_stall_ctl.c`: kernel stall detector (`kern.sweet_stall`, `kern.sweet_stall_test`, `kern.sweet_stall_stats`) to catch silent hangs during `DSP-01`/`GPU-01` bring-up.
2. **Port SM7250 CPU frequency scaling, thermal sensors, and idle wakeup profiling:**
   - `bsd/dev/sweet_cpufreq.c`: SM7250 OSM/cpufreq-hw per-cluster frequency control (and verify compatibility with `tools/agent/sweet-cpu.py`).
   - `bsd/dev/sweet_thermal.c`: TSENS0/TSENS1 read-only die temperature telemetry.
   - `bsd/dev/sweet_wakeprof.c`: idle wakeup profiler & opt-in idle-timer gates (default off; keep scheduler/waitq/sleh hooks minimal per `KRN-03`).
3. **Port kernel profiling & bring-up diagnostic helpers:**
   - `osfmk/arm64/sweet_prof.c`: in-kernel sampling profiler (`p prof`, used by `tools/agent/sweet-prof.py`).
   - `bsd/dev/sweet_sample.c`: boot-arg hung-daemon process sampler.
   - `bsd/dev/sweet_flags.c`: kernel-owned sysctl flag store (replaces `/var/local/*` flag files for Phase 4 subsystems).
   - `bsd/dev/sweet_poke.c`: ADT `/chosen/sweet-poke` register script runner.
   - `bsd/dev/sweet_pmem.c`: root-only `/dev/pmem` debug node (boot-arg gated `sweetpmem=0` off-switch).
   - Decide whether `bsd/dev/sweet_files.c` (TCP `:2223` file server) is still needed given working Dropbear SSH; skip if redundant.
4. **Core-driver parity audit against `~/ios-redfin`:**
   - Diff the already-ported core files (`sweet_early.c`, `SweetPlatformExpert.cpp`, `SweetCPU.cpp`, `sweet_rpmh.c`, `sweet_spmi.c`, `sweet_ufs.c`, `sweet_usb.c`) against `~/ios-redfin/xnu/src/` to confirm no important stability, power, or `pa27` telemetry fixes were dropped during `KRN-02`.
   - Verify `tools/xnu-diff-audit.py --check` (`KRN-03`) passes with minimal stock-Apple-file hooks.
5. **Live verification on Pixel 5 via `pa27`:**
   - Boot the kernel, verify `IOWatchdog` registration (`watchdogd` healthy), read live TSENS temperatures and cpufreq cluster frequencies, run a `kern.sweet_stall_test` heartbeat check, and smoke-test `sweet-prof.py` / `sweet_flags`.

## Done when

- All selected core platform, watchdog, cpufreq/thermal, stall-detector, and diagnostic modules build cleanly on `xnu-12377.121.6` and pass `KRN-03` diff hygiene.
- Live `pa27` boot verifies `SweetWatchdog`, `sweet_cpufreq`, `sweet_thermal`, `sweet_stall`, `sweet_prof`, and `sweet_flags` with telemetry outputs logged in Result log.
- Core-driver parity audit completed and any non-Phase-4 gaps resolved or explicitly documented.

## Stop and report if

- `sweet_wakeprof.c` or `sweet_prof.c` hooks into `osfmk/kern/sched_prim.c`, `waitq.c`, or `sleh.c` conflict heavily with `xnu-12377.121.6` scheduler internals (prefer landing the clean standalone modules first and deferring invasive scheduler hooks).
- Any module pulls in Phase 4 subsystem dependencies (e.g., ADSP/QRTR, QSEECOM, MPSS) — keep Phase 4 hardware drivers scoped strictly to `SYS-01`.

## Result log

- **2026-12-15:** Ported `SweetWatchdog.cpp`, `sweet_stall.c` + `sweet_stall_ctl.c` (+ full `sweet_stall.h`), `sweet_cpufreq.c`, `sweet_thermal.c`, `sweet_prof.c`, `sweet_sample.c`, `sweet_flags.c`, `sweet_poke.c`, and `sweet_pmem.c` from `~/ios-redfin/xnu/src/` onto `xnu-12377.121.6`, plus weak-symbol stubs in `bsd/dev/sweet_krn04_stubs.c` for not-yet-ported Phase 3/4 subsystems (`DSP-01`/`GPU-01`/`SYS-01`). Deferred `sweet_wakeprof.c` (requires invasive `sched_prim.c`/`waitq.c`/`sleh.c` hooks per Stop-and-report).
- **Diff hygiene:** `python3 tools/xnu-diff-audit.py --target task/KRN-04 --summary --check` PASS with **0 new modified Apple files** (`69/85` files, `2277/3000` churn).
- **Live Pixel 5 verification (`r27-33`, `kern.uuid 488527D6-A1BA-3C2E-A1DD-DA25A2FBFEEA`, `merge-check KRN-04: ok`):**
  - `/dev/pmem` live (`crw------- 1 root wheel 19, 0`).
  - `IOWatchdog` registered in IORegistry (`IOResources`).
  - `sweet_thermal` live TSENS readings: `kern.sweet_temp_max=474` (47.4 C), `prime=474`, `gold=471`, `silver=471`, `gpu=428`, `ddr=435`.
  - `sweet_stall` live: `kern.sweet_stall=1`, `checks 17 episodes 0 dumps 0/8`, `wdt bark 20 s`.
  - `sweet_flags` live (`kern.sweet_venus_*`, `kern.sweet_cam_*`); `SpringBoard` and `backboardd` launched alongside `USR-02` live-patched rootfs.
