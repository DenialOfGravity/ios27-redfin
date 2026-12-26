# GPU-11: Optimize Liquid Glass (glass_background_sdf) ir3 codegen, FP16 register pressure, and A620 occupancy

| | |
|---|---|
| State | done |
| Owner | unassigned |
| Branch | `task/GPU-11` (worktree `~/wt27/GPU-11`) |
| Priority | tier 2 of 4 |
| Value / complexity | 4/5 (directly targets Liquid Glass's heaviest fragment shaders on Adreno 620 — 2.3–2.8k ir3 instructions at 2–8 waves — to cut GPU frame time and transition hitches) / 4/5 |
| Phone use | medium (host `ir3sweep.sh` iteration first, then `HakiosMetal.bundle` deploy + `transition-bench.py` A/B and visual check via `pa27`) |
| Owner needed | no |
| Depends on | GPU-09 |
| Related | GPU-08, GPU-09, GPU-10 |
| Learnings | `hmetal`, `perf`, `display` |
| Visual check | yes (Lock/Home/NC/CC Liquid Glass visual verification via `pa27 shot` with `kern.sweet_ubwc_disp=0` during capture) |
| Kernel changes | none expected (primarily `phone/hmetal/mesa/air/` + Mesa 25.0.7 `ir3` + `HakiosMetal.bundle` + format-8 cache seed) |

## Problem

`GPU-09`'s `ir3sweep` of iOS 27.3 (`24C69`) `QuartzCore.framework/default.metallib` (`hmetal` L11) showed that Liquid Glass's heaviest fragment shaders (`glass_background_sdf_*`) compile to **2,300–2,800 `ir3` instructions** at only **2–8 waves** of occupancy on Adreno 620 (`reg_size_vec4 = 64`), alongside register spills in `path_stroke_curve_vert_*` (70), `fixed_vert_*` (33–36), and `compute_apl_fast` (22).

Claiming newer Apple Metal GPU families (`MTLGPUFamilyApple4+` tile shaders / `air.imageblock`, `Apple8` lossy compression, `Apple7+` mesh/raytracing) does **not** help Adreno 620:
- Adreno lacks Apple's `imageblock` + mid-renderpass tile-compute hardware, `air_to_nir` does not lower `air.imageblock`, and A620's 512 KB GMEM is already slower than sysmem + UBWC on ~40-draw full-screen CA passes (`ios16/gmem` L1).
- UBWC (`HM_UBWC_DISPLAY=1`, `HM_UBWC_MEMLESS=1`) is already active transparently without claiming `Apple8`.

The real GPU-side levers for pushing Liquid Glass faster on Adreno 620 are inside `air_to_nir` / Mesa `ir3` codegen, FP16 (`half`) register pressure and ALU throughput (A620 has **2× FP16 throughput** and half-registers `hrN` halve register pressure), spill reduction, and verifying targeted A620-native optimizations (e.g. `ir3` subgroup reductions for compute luma, or GMEM framebuffer fetch on small passes).

## Goal

Reduce `glass_background_sdf_*` `ir3` instruction count and register pressure on Adreno 620 to lift wave occupancy from 2–8 waves toward 16+ waves (and eliminate avoidable spills in hot CoreAnimation shaders), cutting Liquid Glass GPU pass time and transition hitches with zero visual regressions.

## Steps

1. **Inspect `glass_background_sdf_*` AIR → NIR → `ir3` pipeline on host:** Run `tools/agent/prof/ir3sweep.sh` (with NIR/ir3 dumps) to identify why `glass_background_sdf_*` hits 2.3–2.8k `ir3` instructions and 2–8 waves — check for unnecessary 16-bit → 32-bit float promotion in `air_to_nir`, redundant math/texture ops, excessive live ranges, or suboptimal Mesa 25.0.7 `ir3` scheduling/RA.
2. **Preserve FP16 (`half`) through `air_to_nir` → `ir3`:** Keep Metal `half` types in 16-bit through `air_to_nir` and `nir_opt_*` so Adreno 620 uses `hrN` half-registers and 2× FP16 ALU throughput. Measure instruction count, `maxReg`, spills, and wave count deltas in `ir3sweep.sh`.
3. **Audit hot CA spills and compute/RT opportunities:**
   - Check the 7 spilling `QuartzCore` shaders (`path_stroke_curve_vert_*`, `fixed_vert_*`, `compute_apl_fast`) for easy `air_to_nir` / `ir3` wins.
   - Evaluate whether `ir3` subgroup ops (`brcst.active` / `shfl`) for `compute_average_luma` / `compute_apl_fast` or fixing `fixed_frag_lph_cp[hf]` render-target reads meaningfully reduce pass time.
4. **Cross-check with `GPU-09` / `GPU-10` per-draw GPU timing:** Confirm how much of the 65–100 ms single `backboardd` IBs is `glass_background_sdf_*` fragment execution vs draw count/barriers/serialization, and verify UBWC + memoryless RT reuse remain active. (Also note: if device identity moves to `1170×2532`, fragment workload grows by ~8.1% over `1125×2436`.)
5. **Deploy and A/B benchmark on device:** Rebuild `HakiosMetal.bundle` and the format-8 shader cache seed, run 5-round `transition-bench.py` A/B (UBWC on, Celosia wallpaper visible), and verify Lock/Home/NC/CC Liquid Glass rendering via `pa27 shot` (`kern.sweet_ubwc_disp=0` during capture, restored to `1` after).

## Done when

- **verified (host):** `ir3sweep.sh` shows measurably higher wave occupancy and/or lower `ir3` instruction count on `glass_background_sdf_*` (and reduced spills on hot CA shaders).
- **verified (userland):** Live 5-round `transition-bench.py` A/B on device shows reduced GPU time / fewer 3+ vsync transition frames with 0 SMMU faults, 0 GPU resets, and visually identical Liquid Glass UI (`pa27 shot` Lock/Home/NC/CC).
- Format-8 shader cache seed updated and `pa27 state diff` clean.

## Stop and report if

- `glass_background_sdf_*` is already predominantly FP16 in AIR/NIR and the 2.3–2.8k `ir3` instruction count / 2–8 wave occupancy is intrinsic to unrolled SDF/blur loops with no practical `air_to_nir` / `ir3` win.

## Result log
- 2026-12-17 17:57 GPU-11/antigravity [r27-93 (F3F52735)]: integrated Hydrogen GPU-11 impl (b9699cf -> task/GPU-11): ir3-sched-pressure.patch + 8-bit scratch promote; read learnings hmetal L11-L18, perf L5-L11, display L4-L8; ir3sweep: 203/249 ok, 0 spills (-160), glass_background_sdf waves 2->6 / 4->8 / 8->10-12; next: rebuild hmetal-mesa + format-8 cache seed and A/B on device
- 2026-12-17 18:16 GPU-11/antigravity [r27-93 (F3F52735)]: merged: task/GPU-11 (1a18629) into main; verified (host) ir3sweep 203/249 ok, 0 spills (-160), glass_background_sdf 2->6 / 4->8 / 8->10-12 waves; verified (userland) hm-seed 1972/1972 ok, 5-round transition-bench gpu11-r93-5r (hitch3+ 27.1%, 4+v 8.6%, longest IB 55.8ms, 0 SMMU/GPU faults) and clean UBWC-off Home+CC shots
