# GPU-16: UBWC GMEM ceiling test: GMEM-compatible cull/DCE and memoryless color1 isolation

| | |
|---|---|
| State | todo |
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
