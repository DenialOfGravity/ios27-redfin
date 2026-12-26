# GPU-12: A620 GMEM binning for UBWC targets and high-draw / fbRead passes

| | |
|---|---|
| State | done |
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
- 2026-12-17 23:33 GPU-12/rorya [r27-94 (3B92408D)]: verified (userland): committed iOS 27.3 CA Vfx* caGeometry() fix (05ca04d03e: VfxXh/VfxU10Xh/VfxU10Xhv/VfxU11Xh/VfxLlnXh + *_vert*_lph on buffer(2) mvp_matrix, excluding VfxXgh, plus conservative drawArea fallback for HM_FETCH_ORDER=3), built hmetal-mesa (457/18/225 host tests 0 failures), mounted GPU-12 overlay on r27-94; Control Centre framecap (gpu12-vfx-cc-1217-225759 vs gpu14-cc-f16on2): all VfxXh+A3Xhfs dead fills culled to CP_NOP (14191->247us, -98.3%), main 81-draw pass -26.5% (8989-9808->7085-7158us, -53.6% px 21.31->9.89Mpx), split 7-draw pass -46.5% (5317->2847us), TimgBvcmA3Xhfs_Ialp avg -8.0%; UBWC-off visual checks clean (gpu12-vis-home MAD 0.181/255 99.33%<=2 vs gpu14; gpu12-vis-cc MAD 0.771/255 98.25%<=2, 0 artifacts); same-boot 5-round transition-bench A/B (gpu12-vfx-5r vs gpu12-base-5r, 0 faults/compiles): backboardd -34.8% ms/IB (8.86->5.78 ms/IB TSV; netlog HomePg 9.27->4.38 ms/IB -52.8%, +11.1 pts 1v; NC+CC 8.52->7.37 ms/IB -13.5%), swap->latch avg 18.3->14.9ms (-3.4ms), fence 9.9->7.0ms, steady-state longest IB 34.4-36.1->27.3-28.8ms; next: implement HM_GMEM_UBWC=0|1|2 switch + tests and A/B UBWC GMEM on Control Centre
- 2026-12-18 00:39 GPU-12/rorya [r27-94 (3B92408D)]: merged: task/GPU-12 (e9bd84c9ee) into main (d282181fc8): added iOS 27.3 CA Vfx* caGeometry() parsing + HM_FETCH_ORDER=3 drawArea fallback (05ca04d03e), opt-in HM_GMEM_UBWC=0|1|2 switch default 0 (c472d2980a), and updated state/redfin.toml HakiosMetal.bundle to task_GPU-12-c472d2980a (e9bd84c9ee, sha 920dba9c...); verified (host): 458/18/226 a620 host tests 0 failures, validate-repo.py pass; verified (userland): Control Centre Vfx* dead fills culled -98.3% (14191->247us), main 81-draw pass -26.5% (8989-9808->7085-7158us, -53.6% px), 5-round transition-bench A/B (gpu12-vfx-5r vs gpu12-base-5r) backboardd -34.8% ms/IB (HomePages -52.8%, +11.1 pts 1v, NC+CC -13.5%, swap->latch -3.4ms, 0 faults), UBWC-off Home/CC visuals clean (MAD 0.181/0.771); forced binned UBWC GMEM probe (backboardd:HM_GMEM=24,64 + HM_GMEM_UBWC=2, gpu12-forced-ubwc24-1218-001311, 150 UBWC GMEM passes, 0 faults, clean visuals MAD 0.203/0.763) lost to post-cull sysmem (+60% on 80d pass, 2.5-2.9x on 70-71d pass) due to GMEM disabling HM_CULL/HM_DEADFILL/HM_CLEAR_DCE and memoryless color1 forcing 78-102 tiles, so HM_GMEM_UBWC=0 stays default; learnings recorded (hmetal L23-L24, state L6); overlay dropped and phone verified 0 drift against main; follow-up tasks GPU-16 and GPU-17 queued
