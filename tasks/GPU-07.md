# GPU-07: Mitigate single-ring MercuryPosterExtension GPU contention, IOSurfaceLock waits, and GMU wake hitches

| | |
|---|---|
| State | todo |
| Owner | unassigned |
| Branch | `task/GPU-07` (worktree `~/wt27/GPU-07`) |
| Priority | tier 2 of 4 |
| Value / complexity | 4/5 (eliminates 75% GPU ring saturation from background poster rendering during transitions, cuts 27 ms `SpringBoard` `IOSurfaceLock` stalls, and smooths 283 ms GMU slumber wake hitches) / 3/5 |
| Phone use | heavy (live Lock/Home/NC/CC transition benchmarks, GPU submit & `surf_coh` telemetry, and GMU slumber/wake profiling on `r27-55`) |
| Owner needed | no (RAM-boot / `HakiosMetal.bundle` / sysctl testing via `pa27`) |
| Depends on | GPU-04 |
| Related | GPU-04, GPU-06, USR-04 |
| Learnings | `perf`, `hmetal`, `display`, `surface` |
| Visual check | yes (verify 3D Celosia Lock/Home wallpaper still renders and animates smoothly when visible while not starving `backboardd` transitions) |
| Kernel changes | possible small tuning in `xnu/src/bsd/dev/sweet_gpu.c` / `sweet_mem.c` (`sweet_app_gpu_gate`, GMU slumber idle delay/wake pre-kick) if kernel-side gating outperforms plugin pacing |

## Problem

Live telemetry from `pf:logs/netlog-20261215-223245.txt` and `sctl` counters on `r27-55` exposed three GPU/compositor contention sources during interactive transitions:

1. **Single-ring GPU contention from `MercuryPosterExtension` (3D Celosia wallpaper):**
   - Adreno 620 currently runs a single non-preemptible ring (`a GPU priority of 0 was asked for; this plug-in has one ring and one priority`).
   - During Lock/Home/NC swipes (`netlog` L18972), `MercuryPosterExtension` submitted **71 IBs (`1,204 ms` GPU time, ~17 ms each)** in a single 5 s window alongside `backboardd` (`97 IBs / 2,518 ms`), driving 5 s GPU busy to **75.9% (`3,798 ms / 5 s`)**, max single-IB latency to **`75.5 ms`**, and swap-chain depth to `2-7` frames.
   - Even while idle on Home/Settings (`netlog` L28012-28441), `MercuryPosterExtension` continuously allocates/renders `1125x2436` surfaces every ~1.5-2.5 s and holds ~45 MB of the GPU pool.
2. **Synchronous `SpringBoard` `IOSurfaceLock` waits on in-flight GPU work:**
   - `kern.sweet_surf_coh_stats` (`mode 2`) recorded **21 blocking CPU-on-GPU locks totaling `217.3 ms`**, led by `SpringBoard` locking `1125x2436` surfaces (`W27021 us`, `W11440 us`, `W10331 us`, `W7580 us`) while GPU jobs referencing those surfaces were still queued on the ring.
3. **283 ms GMU slumber cold-wake hitch:**
   - `kern.sweet_gpu_slumber_stats` recorded `36` GX/CX slumbers and `36` wakes with `last_wake_ms = 283 ms`. Whenever GMU enters slumber during display-on idle or wakes lazily on the first touch submit rather than immediately on display-wake / first touch-down IRQ, the first frame pays a ~283 ms stall.

## Goal

Prevent non-compositor Metal clients (`MercuryPosterExtension`, `WidgetRenderer_Default`) from queueing multi-frame bursts ahead of `backboardd` on the single Adreno 620 ring, reduce `SpringBoard` `IOSurfaceLock` wait stalls, and hide or eliminate the ~283 ms GMU slumber wake latency during active screen-on sessions.

## Steps

1. Profile `kern.sweet_app_gpu_gate` (currently `3 = adaptive`) and `MercuryPosterExtension` submission cadence during Lock-to-Home, NC, and CC transitions to see why 71 poster IBs (`17 ms` each) queue concurrently with `backboardd` and whether tighter app gating / compositor-active frame pacing in `sweet_gpu.c` or `HakiosMetal` caps poster queue depth to 1 in-flight IB (or 20-30 Hz while occluded/transitioning).
2. Inspect `SpringBoard`'s `1125x2436` `IOSurfaceLock` callers (`kern.sweet_surf_coh_stats`) to determine whether `SpringBoard` is locking read-only snapshots (`kIOSurfaceLockReadOnly`) on surfaces only *read* by the GPU (where waiting for GPU write fences can be skipped) or waiting behind `MercuryPosterExtension` ring backlog.
3. Audit `kern.sweet_gpu_slumber` (`sweet_gpu.c:3496`) trigger conditions: ensure GMU slumber engages **only** when the display is off (not during screen-on idle pauses) and pre-wake the GMU asynchronously on touch/power-key wake IRQ before `backboardd` encodes its first frame.
4. Benchmark Lock/Home/NC/CC transitions and screen wake latency on `r27-55`, verify Celosia wallpaper visual quality (`pa27 shot` with `kern.sweet_ubwc_disp=0`, then restore `1`), boot-verify any kernel commits, and merge with zero state drift.

## Done when

- `MercuryPosterExtension` no longer queues multi-IB bursts that push `backboardd` swap-to-latch above 2 vsyncs during Home/NC/CC gestures, while Lock/Home Celosia wallpaper remains smooth.
- `SpringBoard` `IOSurfaceLock` wait spikes and screen-on GMU slumber wake hitches (`283 ms`) are eliminated or hidden behind display wake.
- Zero SMMU faults/GPU resets and zero `pa27 state diff` drift.

## Stop and report if

- Hardware multi-ring preemption (A6xx ring 0 vs ring 1/2) is required to isolate 17 ms single-IB poster draws and proves too invasive for a small `sweet_gpu.c` change without splitting into a dedicated kernel ring-preemption task.

## Result log
- 2026-12-16 04:33 GPU-07/claude [r27-70 (376FC232)]: read learnings perf L2-4, hmetal, display, surface. Done: prewake+lock-free opp sync+bg pacing, A/B on r27-70, visual ok, UBWC restored. Next: merge
