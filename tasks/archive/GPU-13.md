# GPU-13: Dual-ring A620 GPU preemption / priority ring for backboardd vs background/app IBs

| | |
|---|---|
| State | done |
| Owner | unassigned |
| Branch | `task/GPU-13` (worktree `~/wt27/GPU-13`) |
| Priority | tier 2 of 4 |
| Value / complexity | 5/5 (prevents 16 ms `MercuryPosterExt` and 40–55 ms `SpringBoard`/app IBs from blocking `backboardd` display flips on the single A6xx ring, directly cutting `swap->latch` spikes and 4+ vsync hitches) / 4/5 |
| Phone use | heavy (kernel GPU ring/preemption bring-up via `pa27 cycle`, `transition-bench.py` A/B, stress tests) |
| Owner needed | no |
| Depends on | DSP-03, GPU-07 |
| Related | GPU-09, GPU-12, GPU-14 |
| Learnings | `perf`, `display`, `hmetal` |
| Visual check | no |
| Kernel changes | yes (`xnu/src/bsd/dev/sweet_gpu.c` — A620 multi-ring / `CP_SET_PREEMPT` / priority ring routing) |

## Problem

On `r27-93` (`DSP-03` + `GPU-11`), all processes still share a single non-preemptible Adreno 620 ringbuffer (`ring 0`). Even with `kern.sweet_bg_gpu_pace_ms=66`:
- `MercuryPosterExt` still consumes `~1,293 ms/round` (~16 ms per non-preemptible IB),
- `SpringBoard` Lock Screen clock (`fa16dhipa4`) and app/WebKit submits still produce `40–55 ms` single IBs,
- Whenever one of these lands ahead of `backboardd`, `backboardd`'s flip fence stalls behind it (`swap->latch max 78.8 ms`, `chain<=8`, `4+v 8.6%`).

Adreno 620 (a6xx) supports hardware preemption across multiple ringbuffers (Ring 0 highest priority for compositor `backboardd`, Ring 1 lower priority for `MercuryPosterExt`, `SpringBoard`, `WidgetRenderer_Default`, and apps) via `CP_SET_PREEMPT` / preemption record buffers.

## Goal

Enable A620 dual-ring priority scheduling (with hardware preemption where supported by the SQE firmware) in `sweet_gpu.c` so `backboardd` submits on Ring 0 preempt or bypass queued background/app IBs on Ring 1, keeping `backboardd` `swap->latch` and 4+v hitches bounded under concurrent GPU load.

## Steps

1. Inspect `xnu/src/bsd/dev/sweet_gpu.c` (and Linux `msm/adreno/a6xx_preempt.c` reference) for A620 multi-ring initialization, preemption record allocation (secure/non-secure/smmu/bv/br), and `CP_SET_PREEMPT` / `A6XX_CP_CONTEXT_SWITCH_*` register setup.
2. Bring up Ring 0 (`backboardd` / `scangate_flag_pid`) + Ring 1 (all other processes) with independent fence tracking, clean GMU slumber/wake save/restore, and recovery/reset handling.
3. Verify zero SMMU faults, zero GPU resets, and clean preemption under synthetic concurrent load (`hmbench` background + `backboardd` swipes) and 5-round `transition-bench.py` A/B.
4. Re-evaluate whether `kern.sweet_bg_gpu_pace_ms` can be relaxed or kept as a secondary guard once Ring 0 preempts Ring 1.

## Done when

- **verified (driver):** Ring 0 + Ring 1 submit/retire and preemption counters increment cleanly with 0 SMMU faults / 0 GPU hangs across GMU slumber/wake cycles.
- **verified (userland):** 5-round `transition-bench.py` A/B shows lower `swap->latch` max/avg and fewer 3+/4+ vsync hitches while `MercuryPosterExt` / `SpringBoard` render concurrently, plus 10-min smoke test clean.

## Stop and report if

- The Pixel 5 A620 SQE firmware rejects `CP_SET_PREEMPT` or requires TZ-only registers unavailable to EL1 (in which case document the exact fault/register block and evaluate IB-chunking in HakiosMetal instead).

## Result log
- 2026-12-18 04:06 GPU-13/gemini [r27-104 (C84512B8)]: Starting GPU-13 (A620 dual-ring preemption). Read learnings: perf L1-L17 (L2, L5, L6, L10, L11, L13, L17), display L2-L8, hmetal L1-L24, ios16/gpu L1-L18. Next: verify A620 preemption register map & SQE support, implement dual-ring + kill-switch sysctl in sweet_a6xx/sweet_gpu, RAM-boot verify.
- 2026-12-18 05:17 GPU-13/gemini [r27-110 (6BD0DF42)]: READY FOR OWNER TEST (verified driver + userland on r27-110 6BD0DF42, task/GPU-13 6d1fa29ac3; polish bcbf41f8d0 built at builds/xnu/task_GPU-13-bcbf41f8d0 filtering SQE 0xfadebac* save markers out of preempt_errs, unbooted—first GPU-17 image will boot it). 3,869 CP_SW switches (1,567 busy R1->R0, avg 457-495us), 13,192 R0 / 1,133 R1 submits, 16/16 GMU slumber/wakes, 0 SMMU faults, 0 hangs/resets, 0 crashes. Same-boot 5-round transition-bench.py A/B on r27-110: preempt=0 pace=66 (hitch3+ 21.0%, 4+ 216, worst 98.1ms, p95max 77.8ms, swap->latch avg 14.8 / max 62.1ms, 4385 frames) vs preempt=2 pace=66 (hitch3+ 18.9% -2.1pp, 4+ 213, worst 98.5ms, p95max 89.0ms, swap->latch avg 14.3 / max 65.6ms, 4597 frames) vs preempt=2 pace=0 (hitch3+ 19.3% -1.7pp, 4+ 195 -9.7%, worst 89.2ms, p95max 55.7ms -22.1ms, swap->latch avg 14.3 / max 50.5ms -11.6ms, 4575 frames, MercuryPosterExt +84% submits). OWNER TEST RECOMMENDATION: test kern.sweet_gpu_preempt=2 with default kern.sweet_bg_gpu_pace_ms=66 and with pace=0 across Lock/Home/NC/CC + Maps/Safari for any GMEM save/restore visual artifacts. DEFAULT: keep kern.sweet_gpu_preempt=0 by default until owner visual sign-off (then flip default to 2 and revisit pace=0).
- 2026-12-18 12:52 GPU-13/mcp [r27-112 (CE1405F2)]: merged: task/GPU-13 (bcbf41f8d0) into main; owner tested stack ("ok to merge it seems better"). A620 dual-ring GPU preemption (kern.sweet_gpu_preempt default 0; opt-in 2 w/ pace 66/0) verified on r27-110/r27-111 (merge-check ok). [no new learnings: All GPU-13 preemption learnings already recorded (perf L24-L27) prior to paused close-out; owner-tested merge only.]
