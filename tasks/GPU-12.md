# GPU-12: A620 GMEM binning for UBWC targets and high-draw / fbRead passes

| | |
|---|---|
| State | doing |
| Owner | GPU-12/rorya |
| Branch | `task/GPU-12` (worktree `~/wt27/GPU-12`) |
| Priority | tier 2 of 4 |
| Value / complexity | 5/5 (eliminates 119/119 sysmem fallbacks in Control Centre / CoreAnimation Liquid Glass frames, including 80-draw `fbRead` / icon compositing passes currently doing DDR read-modify-writes per draw) / 4/5 |
| Phone use | medium (`pa27 framecap`, `transition-bench.py` A/B, and UBWC-off `pa27 shot` visual check) |
| Owner needed | no |
| Depends on | GPU-10, GPU-11 |
| Related | GPU-04, GPU-09, GPU-14 |
| Learnings | `hmetal`, `perf`, `display` |
| Visual check | yes (Lock/Home/NC/CC visual check via `pa27 shot` with `kern.sweet_ubwc_disp=0` during capture, restored to `1` after) |
| Kernel changes | none expected (primarily `phone/hmetal/upstream/src/render.cpp` + `HakiosMetal.bundle`) |

## Problem

`GPU-10`'s live `pa27 framecap` of a 24C69 `backboardd` Control Centre Liquid Glass frame (`logs/framecap/bb-cc-1217-180351/report.txt`, 17.93 ms across 12 passes / 118 draws) showed that **every single pass (119/119 draws)** ran in `sysmem` (`HAZARD:SYSMEM`) because HakiosMetal forces *"colour attachment 0 (BGRA8Unorm 1125x2436): compressed (UBWC targets stay in sysmem)"*.

Notable casualties in that frame:
- **Pass 7 (`80` draws, `4.56 ms`):** 18× `VfxU10Xh+TimgBvcmA3Xhfs_Ialp` (`fbRead` programmable-blend vibrancy), 19× `TimgA3Xhfsn_Isrc`, 18× `TimgA3Xhfs_Ialp`, and other glyph/control draws — all reading and writing DDR sysmem per draw on a single `1125x2436` UBWC target.
- **Pass 3 (`7` draws, `5.27 ms`):** full-screen UBWC compositing + Liquid Glass SDF draws in sysmem.
- **Pass 10 (`2` draws, `3.73 ms`):** `narrow_blur_15_frag_lph` in sysmem.

Note `ios16/gmem` L1 found that GMEM was slower than sysmem+UBWC on ~40-draw full-screen CA passes when UBWC wasn't supported in GMEM resolve/load; on Adreno 620, A6xx RB supports UBWC load/resolve directly into/from 512 KB GMEM bins, and 80-draw / `fbRead` passes are strong candidates where on-chip GMEM bandwidth beats DDR RMW.

## Goal

Support GMEM binning (including UBWC load/resolve and `fbRead` / programmable-blend passes) in HakiosMetal and tune the auto GMEM-vs-sysmem heuristic so high-draw and `fbRead` CoreAnimation passes run in GMEM whenever it measurably beats sysmem on Adreno 620.

## Steps

1. Inspect HakiosMetal's pass-mode selector and UBWC GMEM load/resolve paths (`phone/hmetal/upstream/src/render.cpp`, `HM_GMEM` auto logic) and verify why UBWC render targets are currently unconditionally forced to `sysmem`.
2. Implement/verify A620 UBWC GMEM load + resolve (and bin sizing for `1125x2436` BGRA8Unorm + optional depth/stencil) with host unit tests + `mosaic.sh` pixel-exact checksums.
3. Capture `pa27 framecap` A/B (with `RBBM`, `SP`, `TP`, `UCHE` counters) on `backboardd` Control Centre / Home / Lock→Home frames comparing `sysmem` vs UBWC GMEM across pass draw counts and `fbRead` passes; keep `sysmem` where it is still faster (e.g. ≤5 draws).
4. Run 5-round `transition-bench.py` A/B (UBWC on, Celosia wallpaper visible) and UBWC-off `pa27 shot` visual verification across Lock/Home/NC/CC.

## Done when

- **verified (host):** `phone/hmetal` host tests + `mosaic.sh` pass with UBWC GMEM enabled.
- **verified (userland):** `pa27 framecap` and 5-round `transition-bench.py` A/B show reduced `backboardd` GPU pass time / fewer 3+v frames with 0 SMMU faults, 0 GPU resets, and visually identical Lock/Home/NC/CC screenshots.

## Stop and report if

- A620 UBWC GMEM load/resolve overhead + binning cost still loses to sysmem+UBWC even on the 80-draw / `fbRead` Pass 7 (`ios16/gmem` L1 confirmed on iOS 27.3 for UBWC targets too).

## Result log
- 2026-12-17 22:36 GPU-12/rorya [r27-94 (3B92408D)]: starting: created ~/wt27/GPU-12 (task/GPU-12) from main (04dfaad) and inspecting UBWC GMEM binning paths in render_encode.cpp, render.cpp, fake_gpu.cpp, and HMPluginTelemetry.m; read learnings hmetal L20-L22, perf L11-L13, display L6-L8, ios16/gmem L1-L5, ios16/gpu L15/L19/L31
