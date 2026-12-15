# GPU-06: Enable AMP big-core UI scheduling, quiet hot-path console/klog traces, and benchmark frame pacing

| | |
|---|---|
| State | done |
| Owner | GPU-06/antigravity |
| Branch | `task/GPU-06` (worktree `~/wt27/GPU-06`) |
| Priority | tier 2 of 4 |
| Value / complexity | 5/5 (cuts pre-submit `hid->submit` `p95 82-195 ms` stalls and `10x-100x` wall-vs-CPU thread starvation by pinning UI/CA/defer threads to 2.2/2.4 GHz A76 cores and removing console/klog hot-path serialization) / 3/5 |
| Phone use | heavy (A/B `pa27 trace` / swipe benchmarks, sysctl & kernel/plugin tuning, and cold/warm verification on `r27-55`) |
| Owner needed | no (sysctl / overlay / RAM-boot testing via `pa27`) |
| Depends on | GPU-04, KRN-04 |
| Related | GPU-03, GPU-04, GPU-07 |
| Learnings | `perf`, `hmetal`, `display` |
| Visual check | no (pure scheduling, logging, and frame-pacing optimization; keep `kern.sweet_ubwc_disp=1` enabled for all benchmarks) |
| Kernel changes | optional/small defaults in `xnu/src/bsd/dev/` (`sweet_cpufreq.c`, `sweet_gpu.c`, `sweet_fb_sysctl.c`) if promoting verified sysctl defaults into kernel baseline |

## Problem

Post-`GPU-04` hitch analysis of `pf:logs/netlog-20261215-223245.txt` (`L17929-19000` live finger swipes + live `sctl` readouts) identified two major CPU-side frame-pacing bottlenecks still active on `r27-55`:

1. **AMP big-core UI scheduling sysctls are all `0`:**
   - `kern.sweet_ui_bigcore = 0`, `kern.sweet_ui_rebal = 0`, `kern.sweet_ui_pbind = 0`, and `kern.sweet_defer_pbind = 0`.
   - `backboardd`'s `com.apple.coreanimation.display*`, `render-server*`, and `hakios.metal.defer*` threads plus `SpringBoard` and foreground app main threads frequently run on 1.8 GHz Cortex-A55 Silver cores while background daemons occupy CPU6/CPU7 (2.2/2.4 GHz Cortex-A76).
   - Measured impact: `SWEET TOUCH` `hid->submit` reaches `p50 14-63 ms` / `p95 82-195 ms`, `SWEET HID: real` shows `33-144 ms` main-thread dispatch gaps, and `HakiosMetal` logs `10x-100x` wall-vs-CPU inflation (`5 ms` CPU link taking `27.8 s` wall; `24 ms` compile taking `21.4 s` wall).
2. **Synchronous `/dev/console` & klog/UDP `netlog` spam on interactive hot paths:**
   - `kern.sweet_bl_trace` defaults to `3` (`sweet_fb_sysctl.c:231`), logging every `IOMFB` / `AppleCLCD` property read and user-client call.
   - `sweet_gpu_pool_free()` / alloc logs `SWEET GPU: pool: N MB in use` on every 32 MB boundary crossing (`577` klog lines during 90 s of touch swiping).
   - `HakiosMetal` (`HMPluginTelemetry.m`, `HMPluginSpec.m`, `HMPluginResources.m`) unconditionally writes 3-4 lines per linked pipeline and cached `HM_SPEC_ASYNC` specialization to `/dev/console` even when `HM_TRACE=0`.

## Goal

Pin interactive UI, CoreAnimation, and `hakios.metal.defer` threads onto SM7250's big Cortex-A76 cores (`CPU6`/`CPU7`), silence hot-path `/dev/console` and klog trace spam when `HM_TRACE=0`, quantify the `touch->latch` and `vsyncs 1:` improvement via repeatable `pa27` swipe/trace benchmarks, and persist the winning defaults with zero state drift.

## Steps

1. Capture a repeatable baseline swipe benchmark on `r27-55` (`kern.sweet_ubwc_disp=1`, warm stage cache) recording `SWEET TOUCH` (`hid->submit`, `swapend->latch`, `total`), `SWEET SCANOUT` (`vsyncs 1: / 2: / 3: / 4+`, `p50/p95`), and `SWEET UI` counters.
2. A/B test `kern.sweet_ui_bigcore` (`1 | 2 | 4 | 16 | 32 | 64` = `119` / `103` / `99`), `kern.sweet_ui_rebal=3`, `kern.sweet_defer_pbind=1`, and `kern.sweet_ui_pbind`, plus `kern.sweet_gov_framehold` if needed, watching for priority-inversion or big-core oversubscription between `display`, `render-server`, `defer`, and `SpringBoard` main thread.
3. Quiet default logging on interactive paths: set `kern.sweet_bl_trace` default to `0`, rate-limit or debug-gate 32 MB `SWEET GPU: pool:` boundary chatter and `SWEET MTL: v2 ... holds` prints, and gate verbose per-pipeline / cached-specialisation `hm_print()` lines behind `HM_TRACE` / `HM_COMPILE_LOG` while preserving all error/refusal/init/60s-summary logs.
4. Re-run the swipe/trace benchmark to verify measurable `hid->submit` and `touch->latch` p50/p95 reductions, promote verified defaults (in `state/redfin.toml` or kernel + `hmetal-mesa` build, booting & verifying any `xnu/src` commit per merge rule 1), and merge with zero state drift.

## Done when

- `backboardd` CA display/render-server/defer threads and `SpringBoard`/foreground main threads schedule preferentially on Cortex-A76 big cores without starvation or deadlocks.
- Hot-path `SWEET BLT`, 32 MB GPU pool chatter, and per-pipeline `/dev/console` prints are quiet by default during normal UI gestures.
- Repeatable swipe benchmarks show clear reduction in `hid->submit` p95 and `4+` vsync frame hitches with `0` GPU hangs/faults and `pa27 state diff` at zero drift.

## Stop and report if

- Enabling `kern.sweet_ui_pbind` or specific `sweet_ui_bigcore` bits triggers scheduler lock contention, watchdog timeouts, or thermal throttling above safe limits.

## Result log
- 2026-12-16 00:27 GPU-06/antigravity [r27-55 (B371D859)]: starting: read learnings perf L1-L2, hmetal L7-L9, display L2-L3; inspecting ios-redfin sched_prim.c hooks (currently weak stubs in sweet_krn04_stubs.c) and capturing baseline swipe telemetry
- 2026-12-16 00:46 GPU-06/antigravity [r27-56 (7D94AF52)]: merged: task/GPU-06 (5a6f409): ported big-core UI scheduler hooks from ios-redfin into SWEET-owned osfmk/kern/sweet_ui_sched.c (default kern.sweet_ui_bigcore=127: CA display, render-server, hakios.metal.defer, SpringBoard & foreground app main threads pinned to CPU6/7 with minimal sweet-guarded callouts, xnu-diff-audit PASS); quieted hot-path logs (kern.sweet_bl_trace=0, kern.sweet_gpu_pool_log=0, HakiosMetal per-pipeline linked/CA pipeline logs gated behind HM_TRACE); verified on r27-56 (kern.uuid 7D94AF52): hid->submit dropped from p50 24.8-52.4 / p95 126.6-154.8 ms to p50 3.8-16.8 / p95 48.8-112.4 ms, touch->latch p50 113-159 -> 85-122 ms, BLT/GPU_POOL/HM_LINKED/HM_CA_PIPE spam all 0, 0 faults/hangs, state diff zero drift
