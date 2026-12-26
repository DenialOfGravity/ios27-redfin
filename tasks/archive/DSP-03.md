# DSP-03: Investigate severe display/graphics slowdown (p95 89 ms, touch->latch 180-192 ms, 30-70 ms GPU submits) during interactive cellular/app use

| | |
|---|---|
| State | done |
| Owner | unassigned |
| Branch | `task/DSP-03` (worktree `~/wt27/DSP-03`) |
| Priority | tier 2 of 4 |
| Value / complexity | 5/5 (restores smooth 90 Hz responsiveness during interactive app/cellular use by eliminating 89 ms frame stalls and 180-192 ms touch-to-latch latency) / 3/5 |
| Phone use | heavy (live `pa27 trace` / `SWEET SCANOUT` / `SWEET GPU` / `SWEET UI` / `SWEET THERMAL` profiling during interactive use) |
| Owner needed | yes (hands-on confirmation that UI responsiveness no longer crawls under similar interactive use) |
| Depends on | DSP-02 |
| Related | GPU-07, GPU-09, GPU-11, TEL-02 |
| Learnings | `display`, `gpu`, `perf` |
| Visual check | no |
| Kernel changes | possible commits on `task/DSP-03` in `xnu/src` (or `HakiosMetal.bundle` / thermal / scheduler tuning) |

## Problem

During hands-on `TEL-02` verification on `r27-91` (`191eda2`, `kern.uuid 20A4DC9B-E5F8-394D-91A3-F4790EBD6A8A`, `human-verified` by owner), display/graphics slowed to a crawl while unlocking the SIM PIN and testing cellular/apps.

Captured `r27-91` `klog.txt` telemetry (`t=452..834 s`):
- **Severe scanout frame drops and touch latency** (`t=590..721 s`):
  - `SWEET SCANOUT` hit `p50 22.0-55.7 ms`, `p95 66.7-91.1 ms`, `max 98.2 ms` (`vsyncs 4+: 23-46` per 5 s window, `repeats>=3: 20-57`), and `touch->latch p95 176-192 ms` (`p50 68-137 ms`).
- **Long GPU submits & poster contention** (`t=591..823 s`):
  - `SWEET GPU` recorded `30-70 ms` individual submits (`longest 69990 us` at `t=817`, `58426 us` at `t=718`, `50396 us` at `t=723`, `39373 us` at `t=652`, `36826 us` at `t=672`), with `MercuryPosterExt` bursting `64 submits / 1038 ms` alongside `backboardd 46 submits / 1118 ms` (45% GPU busy, mean 19.9 ms/submit) at `t=718 s`.
- **Thermal throttling & background CPU load**:
  - `SWEET THERMAL` hit `level 1 -> 2 (hot 80.3 C)` at `t=454.8 s` (capping gold/prime to `1800 MHz`) and oscillated between `level 0` and `level 1 (75.3-78.7 C, gold 2100 / prime 2200 MHz)` through `t=674 s`.
  - Early post-boot `pa27 snap` (`t=264 s`) also showed `cpu 98.8%` (`backboardd 95%, kernel_task 63%, dasd 62%, MTLCompilerService 60%`) while `SWEET FB` was idle-swapping 448 frames/5 s (`90 Hz`) before the slowdown.

## Goal

Identify why display/graphics degraded to a crawl on `r27-91` (separating `MercuryPosterExt` single-ring contention, 30-70 ms `backboardd` Liquid Glass / WebKit submits, thermal CPU capping, `90 Hz` idle swap churn, and any cellular/PIN-sheet wake/daemon CPU contention) and fix the dominant cause(s) so interactive UI stays smooth.

## Steps

1. Reproduce the slowdown on `r27-91` (SIM unlock / Settings / Phone / Messages / Safari) while capturing `pa27 trace`, `SWEET SCANOUT`, `SWEET GPU`, `SWEET UI` (`bigcore2` / `rebal`), `SWEET THERMAL`, and per-process CPU/wakeups.
2. Isolate whether the crawl is primarily:
   - `MercuryPosterExtension` / `WidgetRenderer_Default` GPU ring saturation (`64 submits / 1038 ms` starving `backboardd`),
   - 30-70 ms `backboardd` / `WebKit` single-IB submits (`GPU-09` / `GPU-11`),
   - thermal CPU capping (`level 1/2`, `75-80 C`) or `bigcore2` fallback onto little cores under `dasd`/`MTLCompilerService` load,
   - or `DSP-02` `90 Hz` / `scangate_mode=3` / `SweetFPS.dylib` behavior under heavy load.
3. Implement targeted mitigation(s) in `xnu/src` and/or `HakiosMetal.bundle`, A/B benchmark with `transition-bench.py` and interactive trace runs, and verify no visual regression.
4. Confirm improved responsiveness with the owner (`human-verified`).

## Done when

- Root cause of the `p95 89 ms` / `touch->latch 180-192 ms` / `30-70 ms` GPU submit slowdown is identified and recorded via `pa27 learn` (`verified (driver)` + `verified (userland)`).
- Interactive traces show `touch->latch p95` and `SWEET SCANOUT` `repeats>=3` back within normal `DSP-02`/`GPU-09` bounds without thermal runaway (`verified (userland)`).
- Owner confirms display/graphics no longer slow to a crawl during interactive cellular/app use (`human-verified`).

## Stop and report if

- The root cause is purely `GPU-11` (`glass_background_sdf` shader cost) or `GPU-07` (`MercuryPosterExtension` single-ring scheduling) and should be folded into an existing GPU task rather than fixed separately.

## Result log
- 2026-12-17 17:21 DSP-03/antigravity [r27-91 (20A4DC9B)]: started DSP-03 on r27-91; read learnings display L4-L8, hmetal L11-L18, perf L5-L11; launched Hydrogen delegates for GPU-10 and GPU-11; next: inspect r27-91 live klog/sysctls and reproduce slowdown
- 2026-12-17 18:16 DSP-03/antigravity [r27-93 (F3F52735)]: verified (driver+userland) on r27-93 (9c88fa5, kern.uuid F3F52735): eliminated 78,423->547/s vtimer IRQ storm (sweet_ufs.c ufs_scsi_once 1 us yield spin), cut kernel_task wakeups 42x (35,917->850/s), let dasd finish catch-up, eliminated 80-82 C thermal level-2 throttling (max 64.4 C), restored <1 ms disk shader-cache reads, and raised sweet_bg_gpu_pace_ms default 33->66 ms (-38% MercuryPosterExt GPU contention); awaiting owner hands-on confirmation before merging task/DSP-03
- 2026-12-17 18:19 DSP-03/antigravity [r27-93 (F3F52735)]: merged: task/DSP-03 (9c88fa5) into main (ebcfc74) on r27-93; human-verified by owner ('still not fast enough, but it is an improvement so the merge is approved') [no new learnings: root cause and fix learnings already recorded in docs/learnings/perf.md before pausing for owner hands-on check]
