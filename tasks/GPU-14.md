# GPU-14: Optimize Liquid Glass separable blur (narrow_blur_15_frag_lph) and texture-bound RenderBox fa16dhipa4

| | |
|---|---|
| State | done |
| Owner | GPU-14/gemini |
| Branch | `task/GPU-14` (worktree `~/wt27/GPU-14`) |
| Priority | tier 2 of 4 |
| Value / complexity | 4/5 (targets the #1 single GPU pipeline in Control Centre — `narrow_blur_15_frag_lph` at 3.74 ms / 21% of frame — and the 25–45 ms texture-bound Lock Screen clock pass `fa16dhipa4`) / 4/5 |
| Phone use | medium (`pa27 framecap` with TP/UCHE/SP counters, `transition-bench.py` A/B, UBWC-off `pa27 shot`) |
| Owner needed | no |
| Depends on | GPU-10, GPU-11 |
| Related | GPU-09, GPU-12 |
| Learnings | `hmetal`, `perf` |
| Visual check | yes (Lock/Home/NC/CC blur & Lock Screen clock visual verification via `pa27 shot` with `kern.sweet_ubwc_disp=0` during capture, restored to `1` after) |
| Kernel changes | none expected (`phone/hmetal/` + Mesa `ir3` / texture layout) |

## Problem

Two specific shader/texture bottlenecks remain the largest individual GPU consumers after `GPU-11`:
1. **`narrow_blur_15_frag_lph` (`backboardd`, Control Centre / Liquid Glass):** `GPU-10`'s `bb-cc` capture (`logs/framecap/bb-cc-1217-180351/report.txt`) showed `downsample_blur_vert_lph + narrow_blur_15_frag_lph` (`255i 4r 16w sp=0`) is the **#1 GPU pipeline** in Control Centre at **`3.74 ms` for 2 draws** (`1.87 ms/draw`, 21% of the entire 17.93 ms frame — 4.5× more expensive than `glass_background_sdf_cr_lph` at `0.83 ms`).
2. **`uber_vertex + fa16dhipa4` (`SpringBoard`, Lock Screen clock):** `perf` L10 identified a 25–45 ms `fa16dhipa4` pass whose 64-word draw is severely texture-bound (**TP L1 miss 94%, 177 MB read for 200k pixels**).

## Goal

Use `pa27 framecap` with targeted a6xx TP/UCHE/SP counters to diagnose why `narrow_blur_15_frag_lph` and `SpringBoard` `fa16dhipa4` are slow on Adreno 620 (linear vs tiled/UBWC texture layout, sampler addressing/filtering, `ir3` texture-fetch scheduling / `sy` batching, or mip/format mismatches) and cut their GPU execution time without visual regression.

## Steps

1. Capture `pa27 framecap` on both `backboardd` (Control Centre, `narrow_blur_15_frag_lph`) and `SpringBoard` (Lock Screen, `fa16dhipa4`) with `TP:6/7` (L1 req/miss), `UCHE:27/28/39`, and `SP:0/1/2` counters plus `--consts` / texture binding metadata (format, size, linear vs UBWC/tiled).
2. Inspect `narrow_blur_15_frag_lph` and `fa16dhipa4` `ir3` disassembly (`stagedis` / `ir3sweep.sh`) and texture layouts: check whether intermediate blur targets or RenderBox atlases are linear instead of UBWC/macrotiled, whether `ir3-sched-pressure.patch`'s `sy` cap affected texture-bound 16-wave shaders (`narrow_blur_15_frag_lph` only uses 4 regs!), or whether sampler/UBO layout triggers TP thrashing.
3. Implement targeted texture-layout / `ir3` scheduling / HakiosMetal fixes and verify on host (`ir3sweep-diff.py`, unit tests).
4. Deploy `HakiosMetal.bundle`, run `pa27 framecap` A/B + 5-round `transition-bench.py` A/B + UBWC-off `pa27 shot` visual check.

## Done when

- **verified (userland):** `pa27 framecap` shows measurable GPU µs reduction on `narrow_blur_15_frag_lph` and/or `fa16dhipa4` with improved TP L1 hit rate / UCHE bandwidth, 5-round `transition-bench.py` improves or holds clean with 0 faults/resets, and Lock/Home/NC/CC screenshots are visually clean.

## Result log
- 2026-12-17 19:12 GPU-14/gemini [r27-94 (3B92408D)]: starting: inspecting cached narrow_blur_15_frag_lph and fa16dhipa4 stage disassemblies and texture layouts; read learnings hmetal L1/L13/L14/L17/L19/L20, perf L10, ios16/gpu L28/L36, ios16/hmetal L2
- 2026-12-17 19:29 GPU-14/gemini [r27-94 (3B92408D)]: committed 55dc11d on task/GPU-14: added phone/hmetal/mesa/ir3-ra-compress-retry.patch (auto-picked up by build-mesa.sh ir3-*.patch / *.patch globs); verified (host): clean patch apply on src-host/src-ios, debug+NDEBUG compile clean, 0/195 ISA diffs under dry-run no-bump, QuartzCore 203-shader + RenderBox 44-shader sweeps change only narrow_blur_15_frag_lph (255->163 instrs, 384->224 words, 42->0 swz, 7->4 (sy), 16w->12w, 0 spills, 0 glass_background_* regressions); next: prototype RGBA16Float UBWC in texture.cpp/HMPluginTelemetry.m and capture live SpringBoard Lock Screen fa16dhipa4 framecap
- 2026-12-17 19:42 GPU-14/gemini [r27-94 (3B92408D)]: committed RGBA16Float UBWC support (texture.cpp PIPE_FORMAT_R16G16B16A16_FLOAT, c_api_resources.cpp lazy memoryless, fake_gpu.cpp validation, HMPluginTelemetry.m HM_UBWC_F16=1 default) + 3 unit tests on task/GPU-14; verified (host): make test MESA=1 passed 455/455 tests (0 failed checks) on a620 including 576x1280 RGBA16Float 8x4 UBWC block layout, clear/draw/sample/fbRead/UBWC-copy/resolve, and lazy memoryless compressed RGBA16Float; next: capture live SpringBoard Lock Screen fa16dhipa4 framecap and build/test hmesa + hmetal-mesa on device
- 2026-12-17 20:27 GPU-14/gemini [r27-94 (3B92408D)]: verified (userland): built hmesa + hmetal-mesa (task/GPU-14 @ 7ad1c44295), mounted HakiosMetal.bundle via GPU-14 overlay, ran paired 10-frame Control Centre pa27 framecap A/B (HM_UBWC_F16=1 gpu14-cc-f16on2-1217-195820 vs HM_UBWC_F16=0 gpu14-cc-f16off2-1217-201547 vs main bb-cc-1217-180351) and UBWC-off visual check (gpu14-vis-home-1217-202219, gpu14-vis-cc-1217-202418); results: ir3-ra-compress-retry cuts narrow_blur_15 H pass -9.4% (1757->1592us), HM_UBWC_F16=1 cuts matched CB5 576x1280 RGBA16Float chain -28.8% (5072->3610us; TimgA2Xhfue_Isrc -19.3%, narrow_blur_11 H+V -22.9%, Tc3sA2Xhfu_Idst -44.5%, downsample_4 +6.1% / +47us), visual diff vs gpu11 golden shots 99.63% Home / 99.16% CC within <=2/255 with 0 artifacts/0 GPU or SMMU faults; restored kern.sweet_ubwc_disp=1; next: capture SpringBoard Lock Screen fa16dhipa4 framecap or run 5-round transition-bench.py A/B
- 2026-12-17 20:49 GPU-14/gemini [r27-94 (3B92408D)]: verified (userland): ran same-boot r27-94 5-round transition-bench.py A/B: GPU-14 active (gpu14-on-5r, HM_UBWC_F16=1) vs main baseline (main-base-5r, overlay suspended); full 5r: backboardd GPU 32172->25887ms (-19.5% TSV; full-span netlog 7.50->6.61 ms/IB, -11.9%), swap->latch avg 17.3->16.0ms (-1.3ms), max 80.6->63.5ms (-17.1ms), heavy-anim (>=100 latches) hitch3+ 28.3%->26.4% (-1.9 pts, med-p50 13.1->11.3ms), warmup hitch3+ 19.4%->15.2%, 0 GPU/SMMU faults; GPU-14 overlay resumed and verified active
- 2026-12-17 21:17 GPU-14/gemini [r27-94 (3B92408D)]: verified (userland): committed framecap env-refresh + :commit trigger token (30d3eda389), rebuilt hmetal-mesa (456/18/224 host tests 0 failures), captured live SpringBoard Lock Screen framecap (gpu14-sb-lock-1217-211108: 4 CBs 16.02ms total; GMEM(3t)+bin on CB4 P0 cuts pixel-matched fa16dhipa4 fbRead -30.6% 1392->967us and UCHE:27 -98.3%, while R16Float fa16jbipa4 P1+P2 is 4.81ms sysmem), and completed UBWC-off Lock Screen visual check (gpu14-vis-lock-1217-211638 vs gpu09-lockscreen: 100.00% MAD 0.000/255 on Celosia wallpaper, clean glass clock/buttons, 0 artifacts); restored kern.sweet_ubwc_disp=1 and verified live UBWC scanout
- 2026-12-17 22:07 GPU-14/gemini [r27-94 (3B92408D)]: verified (userland): rebuilt format-8 stage cache seed for 30d3eda389 (hm-seed 1972/1972 ok, key 25.0.7+f21377f2d9c5, 1665 stages + 6 masks, 1.3M tgz in PF/hmetal-cache-seed[-gpu14].tgz), deployed to /var/local/hmetal/cache-seed on r27-94, and verified live empty-cache seed hits (job-20261217-220304-a23751, 0 faults): backboardd 71 from a seed (74ms) / 0 disk / 3 compiled + 34 read-masks, SpringBoard 37 from a seed (16ms) / 0 disk / 2 compiled (all fa16dhipa4+fa16jbipa4 specs), WidgetRenderer_Default 11 fa17fipa4 specs from seed; restored /var/local/hmetal/cache (5402 stages), pa27 state diff zero drift, recorded hmetal L21-L22 and tasks/GPU-15.md; task/GPU-14 (22a8e5c) passes merge-check and is ready to merge into main
- 2026-12-17 22:34 GPU-14/gemini [r27-94 (3B92408D)]: merged: task/GPU-14 (22a8e5c) into main (4e92f0c): added ir3-ra-compress-retry.patch (55dc11d), A620 8x4 RGBA16Float UBWC with HM_UBWC_F16=1 default (7ad1c44), framecap late-env refresh + :commit trigger token + pa27 framecap --commit/--wait (30d3eda), and updated state/redfin.toml HakiosMetal.bundle to task_GPU-14-30d3eda389 (22a8e5c, sha 1ce02f10...); verified (host): ir3sweep 203 QC + 44 RB shaders (narrow_blur_15 255->163 instrs, 42->0 swz, 7->4 sy, 0 regressions), 456/18/224 host tests 0 failures, validate-repo.py pass; verified (userland): Control Centre framecap A/B (-9.4% narrow_blur_15 H pass, -28.8% matched 576x1280 RGBA16Float chain 5072->3610us), same-boot r27-94 5-round transition-bench A/B (backboardd -11.9% ms/IB, swap->latch avg 17.3->16.0ms / max 80.6->63.5ms, heavy-anim hitch3+ 28.3%->26.4%, med-p50 13.1->11.3ms, 0 GPU/SMMU faults), UBWC-off Lock/Home/CC shots clean, and format-8 cache-seed (25.0.7+f21377f2d9c5, 1665 stages + 6 masks) deployed with live empty-cache seed hits (bb 71, SB 37, WidgetRenderer 11); left on phone: none (overlay dropped, kern.sweet_ubwc_disp=1, pa27 state diff zero drift on main); open follow-up: GPU-15 (SpringBoard Lock Screen RenderBox GMEM/R16Float/uber_vertex)
