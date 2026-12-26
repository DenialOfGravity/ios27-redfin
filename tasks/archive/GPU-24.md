# GPU-24: Fix CPU DVFS boost regression, test pmap refmod batching, close five UI trace blind spots, and capture real hand-swipe trace

| | |
|---|---|
| State | done |
| Owner | GPU-24/antigravity |
| Branch | `task/GPU-24` (worktree `~/wt27/GPU-24`) |
| Priority | tier 1 of 4 |
| Value / complexity | 5/5 (fixes live PWR-02 CPU DVFS boost suppression causing 652/806 MHz big cores mid-swipe, validates pmap TLB-shootdown batching for SpringBoard's ~15% madvise overhead, eliminates five trace/benchmark blind spots, and captures real owner hand-swipe telemetry) / 4/5 |
| Phone use | heavy (RAM-boot kernel via `pa27 cycle`, live DVFS/pmap A/B, bursty `realuse-bench.py`, and owner-driven interactive hand-swipe kdebug trace) |
| Owner needed | yes (interactive start/stop real hand-swipe trace and hands-on smoothness confirmation) |
| Depends on | GPU-23, PWR-02, PWR-01 |
| Related | GPU-23, USR-08, DSP-18, PWR-02 |
| Learnings | `perf`, `power`, `display`, `hmetal`, `tooling`, `stability` |
| Visual check | no |
| Kernel changes | commits on `task/GPU-24` in `xnu/src` (`osfmk/kern/sweet_clpc.c`, `osfmk/arm/pmap/pmap.c`, `bsd/kern/kern_sysctl.c`, `iokit/Kernel/arm/hid/SweetHID.cpp`, `iokit/Kernel/arm/SweetFramebuffer.cpp`) |

## Problem

After `GPU-23`, `PWR-02`, and `PWR-01` merged (`r27-159`), the owner still sees substantial UI stutter during homescreen swipes and reports that existing traces do not capture what they feel. Inspection of live `r27-159` telemetry (`netlog-20261219-230549.txt`) and kernel/tooling code uncovered:

1. **Live CPU DVFS boost regression from `PWR-02` (`8ad525d`):** `PWR-02` enabled `flamecpufreq=2 sweetgov=4060` and raised `kern.sweet_clpc` default from `3` to `7` (`CLPC_FREQ`). In `bsd/dev/sweet_cpufreq.c`, `sweet_clpc_freq_active()` unconditionally disables both CPU touch boost (`1800 MHz / 200 ms`) and SwapEnd framehold (`65% / 300 ms`). Because iOS 27.3 CoreAnimation never calls `WORK_INTERVAL_OPERATION_NOTIFY` (`perf L32`), `SWEET CLPC` permanently reports `notify 0 frames 0 need 0 MHz`, and Gold/Prime drop to `652/806 MHz` mid-swipe at 50–64% load (`1v` 72–79%, `hid->submit p95` 60–119 ms).
2. **Untested `pmap_clear_refmod_range_options` batching patch (`tasks/GPU-23-pmap-refmod-range.patch`):** `SpringBoard` spends ~15% of its main thread in `_posix_madvise(MADV_FREE_REUSABLE)` doing per-16KB 8-core synchronous TLB shootdowns (`perf L38`); the batching patch was saved untested when `GPU-23` closed.
3. **Five trace & benchmark blind spots hiding real homescreen swipe stutter:**
   - **BS1 — Active gaps ≥ 100 ms dropped into `pauses`:** `SweetFramebuffer.cpp` excludes all latch gaps `>= 100 ms` from `1v/2v/3v/4+v`/`p95`/`max` even while a finger is down, and `sweet-trace.py` drops `dn > 30` gaps as idle.
   - **BS2 — Heavy `2v` (45 Hz) judder hidden by `hitch3+`:** active swipes hit 20–65% `2v` frames with alternating `1v↔2v` cadence flips while `hitch3+` looks low (1.8–4.9%).
   - **BS3 — Latches measured instead of `SpringBoard`/app content updates:** `backboardd` can latch at 90 Hz while `SpringBoard` misses commits (duplicate/stale latches or coalesced commits during active drag).
   - **BS4 — Continuous synthetic drags mask bursty human flicks & lift-off deceleration:** `realuse-bench.py` runs 12 s continuous triangle drags on warmed clocks, hiding cold-from-idle flick DVFS/GPU ramp penalties and spring deceleration.
   - **BS5 — Single-slot `SWEET TOUCH` decimation + CA phase drift + no interactive start/stop hand-swipe trace:** `sweet_tt` has only 1 in-flight slot (dropping ~80% of 180 Hz drag samples), CA-to-VSYNC phase drift isn't summarized, and `pa27 trace` requires a fixed duration and holds a blocking flow instead of interactive start/stop recording.

## Goal

1. Restore CPU touch boost and SwapEnd framehold (`kern.sweet_clpc=3` default + guard `sweet_clpc_freq_active()` on real CLPC notifications) without regressing idle cooling.
2. Boot, stability-test, and A/B-benchmark `tasks/GPU-23-pmap-refmod-range.patch` (`kern.sweet_pmap_refmod_range`).
3. Close all five trace/benchmark blind spots across kernel telemetry (`SweetHID.cpp`, `SweetFramebuffer.cpp`) and host analysis tools (`sweet-trace.py`, `realuse-bench.py`).
4. Ship an interactive start/stop real hand-swipe trace workflow (`tools/agent/hand-trace.py` + `pa27 handtrace start|stop`) and capture + analyze a live owner hand-swipe trace.

## Steps

1. Restore CPU touch boost & SwapEnd framehold (`sweet_clpc.c`, `state/redfin.toml`) and apply `tasks/GPU-23-pmap-refmod-range.patch` (`pmap.c`, `kern_sysctl.c`) on `task/GPU-24`.
2. Implement kernel telemetry upgrades (`SweetHID.cpp` finger-down state, `SweetFramebuffer.cpp` active `stalls>=100ms` + `judder` cadence flips + 8-slot `sweet_tt` touch ring).
3. Implement host blind-spot fixes in `tools/agent/sweet-trace.py` (active stalls ≥100 ms, `2v%`/`late>=2v%`/`judder`, app-commit vs latch cadence + stale-latch & coalesced-commit detection, CA phase-drift summary) and `tools/agent/realuse-bench.py` (`home-flicks` bursty flick-pause-flick case, `stalls>=100ms`/`2v%`/`judder`, and `DVFS_LOW` big-core frequency reporting).
4. Add interactive `tools/agent/hand-trace.py` + `pa27 handtrace start|stop|status` workflow.
5. Build, RAM-boot via `pa27 cycle`, verify stability (0 panics/CRASHes), verify CPU touch boost & idle temps, same-boot A/B test `kern.sweet_pmap_refmod_range` (0 vs 1), and run `realuse-bench.py` (including `home-flicks`).
6. Notify owner that real hand-swipe trace is ready, record owner's start/stop homescreen swipe session, analyze the root causes of any remaining stutter, and iterate or close out cleanly.

## Done when

- **verified (driver):** `kern.sweet_clpc=3` active by default, `SWEET GOV: 5s` confirms touch boost & SwapEnd framehold fire during swipes while idle settles back to 300/652/806 MHz; `kern.sweet_pmap_refmod_range=1` RAM-boots cleanly with 0 panics/faults and same-boot A/B results recorded; `SWEET SCANOUT` reports `stalls>=100ms` and `judder`, and 8-slot `SWEET TOUCH` captures drag samples without single-slot decimation; `tools/xnu-diff-audit.py --check` and `pa27 merge-check GPU-24` pass.
- **verified (userland):** All 5 blind spots verified on live traces (`sweet-trace.py`, `realuse-bench.py --cases home-flicks,home-full,home-today`, and `pa27 handtrace start|stop`); real owner hand-swipe trace captured and analyzed.
- **human-verified:** Owner confirms real hand-swipe trace captures their felt stutter and confirms smoothness after fixes.

## Stop and report if

- `pmap_clear_refmod_range_options` causes any kernel panic, data corruption, or APFS/VM fault (revert or disable `kern.sweet_pmap_refmod_range` immediately and record learning).
- Restoring `kern.sweet_clpc=3` breaks idle cooling (`>50 °C` settled idle).

## Result log
- 2026-12-19 23:33 GPU-24/antigravity [r27-159 (3A74D2B3)]: starting: filled brief and created task/GPU-24 worktree; read learnings perf (L25, L30-L34, L37-L39), power (L1-L4), display (L6-L19), hmetal (L32-L37), tooling (L11, L24-L33), ios16/gpu (L3). Next: fix CLPC_FREQ boost suppression, apply pmap refmod batching patch, and implement five trace blind-spot fixes + interactive handtrace.
- 2026-12-19 23:48 GPU-24/antigravity [r27-160 (B47FE3A9)]: booted r27-160 (B47FE3A9) verified (0 panics/CRASHes, 9 min uptime): kern.sweet_clpc=3 default + clpc_have_frames guard restored CPU touch boost & SwapEnd framehold (SWEET GOV 2-13 boosts/50-168 holds, clk=1900-2208/2188-2400 MHz during drags while idle stays 1.4% CPU / 50 C); kern.sweet_pmap_refmod_range=1 stable in 3-arm same-boot A/B (home-full hitch3+ 3.5-4.0% vs 7.3-8.4%, home-today 1v 68.5-70.5% vs 65.4-67.4%); all 5 trace/bench blind spots implemented & live (BS1 already caught 4-18 mid-drag stalls of 243-523 ms on home-full that old max=44-67 ms hid; BS5 16-slot SWEET TOUCH jumped to 1,373-1,570 tracked touches/10s). Ready for owner interactive hand-swipe trace via hand-trace.py start/stop.
- 2026-12-19 23:53 GPU-24/antigravity [r27-160 (B47FE3A9)]: verified (userland + driver) on r27-160 (B47FE3A9): captured & sliced 78.8s real owner hand-swipe trace owner-home-1-1219-234903 (6.35M events, 0 crashes, 0 left_out, 0 cold compiles, CLEAN 70.4C, gov 44 boosts/837 holds). Per-scene swipe results: Home 7-32s 1v 75.4% 2v 14.8% 3+v 9.9% stalls100=32(535ms) judder 32.3% stale-drag 17.1% (#1 app_rate 91, #2 gpu_long 53, #3 flip 44, #4 gpu_late 25); Settings 35-49.5s 1v 87.2% 2v 9.0% 3+v 3.8% stalls100=6(379ms) judder 15.5% stale-drag 32.8% (#1 app_rate 35, #2 gpu_long 21, #3 flip 18); Switcher 50-59s 1v 52.4% 2v 28.4% 3+v 19.2% stalls100=14(512ms) judder 34.7% (#1 gpu_long 65 at 16.5-23.1ms/frame, #2 app_rate 26); CC 59-72.5s 1v 43.8% 2v 48.4% 3+v 7.8% stalls100=7(278ms) judder 64.6% (#1 gpu_long 66 at 9.1-10.5ms, #2 gpu_late 59, #3 flip 32). Next: review findings with owner and decide whether to fix top causes on task/GPU-24 or merge current fixes first.
- 2026-12-20 00:28 GPU-24/antigravity [r27-160 (B47FE3A9)]: done: verified SpringBoard kprof (pmap_clear_refmod_range=1 eliminated 14.9% _posix_madvise), found SweetCLPC uitypes=148 excluded ca-cl leaving SpringBoard/Preferences on A55s (ABAB uitypes=156: home-flicks touch p95 153.7->79.9ms -48%, home-full 1v 81.9->85.5% hitch3+ 7.9->5.65%, home-today hitch3+ 8.55->6.1%), found CC downsample_4 99.91% TP miss missing from HM_FS_WAVE64 and Switcher 4.5ms Irrg shadow overdraw behind opaque cards; committed f9e6815 (SweetCLPC uitypes=156 + HM_CULL_SPLIT + downsample_4 wave64 + defer spin throttle, 463/18/230 A620 host tests + 11/11 repo checks pass) / next: finish builds, deploy HakiosMetal + boot new XNU, verify UBWC-off visuals + paired Switcher/CC framecaps + realuse-bench A/B
- 2026-12-20 00:51 GPU-24/antigravity [r27-161 (ADCE4FE3)]: done: r27-161 (ADCE4FE3) verified 18+ min uptime (panic 0, CRASH 0, idle 46.8C / 1.2% CPU), HakiosMetal 53399f54fa (8-strip HM_CULL_SPLIT + defer spin throttle) deployed and UBWC-off visually verified on Home/Switcher/CC (0 artifacts), Switcher GPU cut -28.5% (10.40->7.44ms, -6.59M px), 5-case realuse-bench clean, 5 learnings recorded, state/redfin.toml updated (7933050), agent-check 11/11 and merge-check GPU-24 ok / next: owner hands-on swipe check (optional pa27 handtrace before/after) then merge task/GPU-24 into main and close GPU-24
- 2026-12-20 01:03 GPU-24/antigravity [r27-161 (ADCE4FE3)]: merged: task/GPU-24 (203d8c9) on r27-161 (ADCE4FE3) + HakiosMetal 53399f54fa; verified (userland) across framecaps, UBWC-off shots, 18+ min uptime (panic 0, CRASH 0), ABAB benchmarks, and human-verified (owner confirmed 'its better than it was')
