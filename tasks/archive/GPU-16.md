# GPU-16: UBWC GMEM ceiling test: GMEM-compatible cull/DCE and memoryless color1 isolation

| | |
|---|---|
| State | done |
| Owner | unassigned |
| Branch | `task/GPU-16` (worktree `~/wt27/GPU-16`) |
| Priority | tier 2 of 4 |
| Value / complexity | 3/5 (definitive ceiling test for whether 24-tile binned UBWC GMEM can beat the 7.2 ms post-cull sysmem Control Centre 80-draw / 27-fbRead pass once culling and color1 inflation are removed) / 3/5 |
| Phone use | medium (`pa27 framecap` A/B on Control Centre, UBWC-off `pa27 shot`, and 5-round `transition-bench.py` if GMEM wins) |
| Owner needed | no |
| Depends on | GPU-12 |
| Related | GPU-10, GPU-14, GPU-15 |
| Learnings | `hmetal`, `perf`, `state` |
| Visual check | yes (Control Centre / Home visual check via `pa27 shot` with `kern.sweet_ubwc_disp=0` during capture, restored to `1` after) |
| Kernel changes | none expected (`phone/hmetal/upstream/src/render.cpp`, `render_encode.cpp` + `HakiosMetal.bundle`) |

## Problem

In `GPU-12`, forcing binned UBWC GMEM on `r27-94` (`backboardd:HM_GMEM=24,64` + `HM_GMEM_UBWC=2`, `logs/framecap/gpu12-forced-ubwc24-1218-001311` vs `gpu12-ab-sysmem-1218-000127`) ran cleanly (`150` UBWC GMEM passes, `0` GPU/SMMU faults, `0` VSC binning overflows, clean UBWC-off visuals), but lost heavily to post-cull sysmem on Control Centre's main 80-draw (`27`-`fbRead`) pass (`11.50–11.58 ms` vs `7.18–7.25 ms` sysmem, `+60%`; `70–71`-draw pass `8.90–10.13 ms` vs `3.53–3.54 ms`, `2.5–2.9×`).

Two confounding factors prevented a true 24-tile post-cull UBWC GMEM ceiling measurement (`hmetal` L24):
1. **GMEM currently disables `HM_CULL`, `HM_DEADFILL`, and `HM_CLEAR_DCE`:** `phone/hmetal/upstream/src/render.cpp` gates `open_->cullOk` (`:2313`) and `mlDceMask` (`:2009`) on `!gmem && !dual`, so switching the 80-draw pass to GMEM un-culled the full-screen `VfxXh+A3Xhfs` dead fills and doubled rasterized pixels (`LRZ:17` `9.88M` → `21.30M` px).
2. **Memoryless `color1` (`RGBA16Float`) bloats the GMEM tile count from 24 to 78–102 tiles:** A handful (~4) of draws in the 80-draw Control Centre pass touch the memoryless `RGBA16Float` `color1` attachment alongside `BGRA8Unorm` `color0` (`12 Bpp` combined vs `4 Bpp`), shrinking A620's `512 KiB` GMEM bins by >3× and multiplying VSC binning, tile replay, and UBWC load/store overhead.

## Goal

Determine the true performance ceiling of 24-tile binned UBWC GMEM on Adreno 620 by enabling `HM_CULL`/`HM_DEADFILL`/`HM_CLEAR_DCE` under GMEM binning, keeping the memoryless `color1` attachment out of the main pass's GMEM tile budget (or splitting its ~4 draws into their own pass), and benchmarking the forced 80-draw `27`-`fbRead` Control Centre pass directly against the `7.2 ms` (`6.84–7.25 ms`) post-cull sysmem baseline.

## Steps

1. **Audit GMEM vs `HM_CULL` / `HM_DEADFILL` / `HM_CLEAR_DCE` (`render.cpp`):**
   - Understand why `open_->cullOk` (`render.cpp:2313`), `dfMode` rollback (`render.cpp:1934`), and `mlDceMask` (`render.cpp:2009`) currently require `!gmem && !dual` (e.g., `open_->bodies` stream vs `stream_`, `cullResolve()` CP_NOP patching offsets, GMEM `plan.area` / `written` / `read` / `clears` tracking, `dual` stream consistency, and `gmemShare` / `open_->cull` invalidation).
   - Enable `HM_CULL`, `HM_DEADFILL`, and `HM_CLEAR_DCE` cleanly on GMEM-recorded `open_->bodies` with host `FakeGpu` / `render_test.cpp` coverage verifying culled draws become `CP_NOP` inside the GMEM IB2 body without corrupting `open_->area`, `load`/`store` masks, or visibility binning.
2. **Keep memoryless `color1` out of the 80-draw pass's GMEM tile budget:**
   - Inspect the ~4 draws that touch memoryless `color1` in `gpu12-ab-sysmem-1218-000127` / `gpu12-forced-ubwc24-1218-001311` (why `plan.skip` did not exclude `color1` or why `a draw into a memoryless attachment the pass's bins left out` triggered splits).
   - Either keep memoryless `color1` excluded from the main `BGRA8` 24-tile GMEM plan or split its ~4 draws into their own pass so the main 80-draw pass plans cleanly at **`24` tiles** (`1125×2436` `BGRA8Unorm` UBWC alone).
3. **Forced 24-tile UBWC GMEM ceiling benchmark on `r27-94`:**
   - Build `hmetal-mesa` and mount via `pa27 overlay`.
   - Force the 80-draw `27`-`fbRead` Control Centre pass into `24`-tile binned UBWC GMEM (`pa27 state set /var/local/hmetal/env:backboardd:HM_GMEM 24,64 --temp` + `HM_GMEM_UBWC=2`, remembering `state` L6's comment-matching quirk in `tools/agent/state.py` and verifying the live `HM_GMEM=24,64` banner in netlog).
   - Capture paired `pa27 framecap` (`--frames 20 --swipe cc --ctr overview`) comparing `24`-tile post-cull binned UBWC GMEM against the `7.2 ms` (`6.84–7.25 ms`, `9.88M` px) sysmem baseline on the exact same 80-draw pass (and total frame time).
4. **Decision gate & verification:**
   - **If 24-tile post-cull UBWC GMEM beats sysmem:** tune `HM_GMEM_UBWC` defaults/heuristics, run UBWC-off `pa27 shot` visual verification across Home/CC, and run a same-boot 5-round `transition-bench.py` A/B.
   - **If it is still slower than sysmem:** revert any production default flip (keeping `HM_GMEM_UBWC=0`), record a definitive negative learning in `docs/learnings/hmetal.md` with the 24-tile post-cull numbers, and close the task.

## Done when

- **verified (host):** `phone/hmetal` host suites pass (`0` failures) with unit tests covering GMEM-path `HM_CULL`/`HM_DEADFILL`/`HM_CLEAR_DCE` and `color1` isolation / 24-tile UBWC GMEM planning.
- **verified (userland):** Paired Control Centre `pa27 framecap` on `r27-94` measures the post-cull 80-draw `27`-`fbRead` pass in `24`-tile binned UBWC GMEM vs the `7.2 ms` sysmem baseline with `0` GPU/SMMU faults; either (a) GMEM wins and is verified via UBWC-off `pa27 shot` + 5-round `transition-bench.py` A/B, or (b) the stop rule triggers and a negative learning is recorded closing out UBWC GMEM on A620.

## Stop and report if

- Even with `HM_CULL`/`HM_DEADFILL`/`HM_CLEAR_DCE` active under GMEM binning and `color1` isolated to keep the 80-draw `27`-`fbRead` pass at `24` tiles, binned UBWC GMEM is still slower than the `7.2 ms` sysmem baseline: record a negative learning in `docs/learnings/hmetal.md` and close the task.

## Result log
- 2026-12-18 12:38 GPU-16/mcp [r27-111 (F2030801)]: Stop rule triggered — definitive A620 UBWC GMEM ceiling measured; paused / ready for owner review. Branch task/GPU-16 @ 50470bb420 (stacked on task/GPU-15 a200f238e6 -> task/GPU-17 669d31d4c6), build builds/hmetal-mesa/task_GPU-16-50470bb420 (461/18/228 a620 host tests, 0 failures); nothing promoted to state/redfin.toml on main, nothing pushed, and GPU-16 overlay dropped cleanly. Code defaults unchanged (HM_GMEM_UBWC=0, HM_GMEM_CULL=0, HM_GMEM_ISOLATE_ML=0 — all opt-in, so default behavior matches GPU-15 a200f238e6). Verified (userland) on r27-111 (F2030801) via 6-arm Control Centre framecap A/B (gpu16-cc-arm{0..5}, 0 GPU/SMMU faults, 0 VSC overruns, 0 crashes): (1) Arm0 sysmem baseline: 80d 27-fbRead 9.88M-px pass = 6.87-7.00 ms (med 6.92 ms, ~6.73 ms unstamped, UCHE:27 619.8k); 81d 4-active 8.56M-px pass = 4.66-4.78 ms (UCHE:27 352.1k); (2) Arm1 legacy UBWC GMEM (24,64 + UBWC=2): 11.59-11.78 ms (+68%, 78t, 21.31M px); (3) Arm2 +HM_GMEM_CULL=1: exact post-cull LRZ=9.88M px, 78t drops to 9.29 ms (-20.1%, still +34% vs sysmem), and single-pass 24t (auto-shrunk via post-cull gmemShare on 8.56M px) = 5.11-5.22 ms (+9.7-12.1% slower than sysmem); (4) Arm3/4/5 +HM_GMEM_ISOLATE_ML=1|2|3 hold opening color0 at 24t: iso2 = 7.49 ms (+8.2% slower), best arm iso3 = 6.62-7.00 ms (med 6.72 ms, UCHE:27 625.4k — dead tie with unstamped sysmem ~6.73 ms, higher DRAM traffic, and 2-6.8x regressions on smaller UBWC passes). Recorded definitive negative learning in docs/learnings/hmetal.md L27; keep HM_GMEM_UBWC=0 by default on A620.
- 2026-12-18 12:41 GPU-16/mcp [r27-111 (F2030801)]: Owner morning test plan correction (GPU-13 -> GPU-17 -> GPU-15 -> GPU-16 stack, phone left clean with 0 overlays mounted): RAM-boot r27-111 (kern.uuid F2030801, task/GPU-13 @ bcbf41f8d0, builds/xnu/task_GPU-13-bcbf41f8d0) and mount builds/hmetal-mesa/task_GPU-16-50470bb420/bench/HakiosMetal.bundle via pa27 overlay. Correction on GPU-13 sysctl: kern.sweet_gpu_preempt defaults to 0 (a6_preempt_mode=0 / sweetgpupreempt boot-arg default 0), NOT 1; try kern.sweet_gpu_preempt=2 (L1+GMEM) with kern.sweet_bg_gpu_pace_ms=66 and 0 as recommended by GPU-13 A/B (check kern.sweet_gpu_preempt_stats and watch Lock/Home/NC/CC + Maps/Safari for any GMEM save/restore visual artifacts). Userland code defaults in task_GPU-16-50470bb420: HM_FBREAD_SINK=1 (GPU-17; opt-in HM_SCALAR_ALU=0), HM_GMEM_FBREAD=1 / HM_GMEM_R16F=1 / HM_VS_SPEC=1 (GPU-15), HM_GMEM_UBWC=0 / HM_GMEM_CULL=0 / HM_GMEM_ISOLATE_ML=0 (GPU-16 opt-in only). [no new learnings: Correction to owner test plan sysctl default only; definitive GPU-16 UBWC GMEM ceiling learning already recorded as hmetal L27]
- 2026-12-18 12:52 GPU-16/mcp [r27-112 (CE1405F2)]: merged: task/GPU-16 (50470bb420) into main; owner tested stack ("ok to merge it seems better"). Opt-in HM_GMEM_CULL=0 and HM_GMEM_ISOLATE_ML=0 (all defaults unchanged; definitive A620 UBWC GMEM ceiling verified (userland) on r27-111, hmetal L27, 461/18/228 a620 host tests, 0 failures). [no new learnings: Definitive GPU-16 UBWC GMEM ceiling learning already recorded (hmetal L27) prior to paused close-out; owner-tested merge only.]
