# GPU-17: Optimize ALU-bound Vfx* CoreAnimation fragment shaders (TimgBvcmA3Xhfs_Ialp and TdkfBvcmA3Xhfs_*)

| | |
|---|---|
| State | todo |
| Owner | unassigned |
| Branch | `task/GPU-17` (worktree `~/wt27/GPU-17`) |
| Priority | tier 2 of 4 |
| Value / complexity | 4/5 (targets the largest remaining ALU-bound fragment shaders in Control Centre's 80-draw pass — 59–72% ALU-bound overall, with `TimgBvcmA3Xhfs_Ialp` at 85% ALU and `TdkfBvcmA3Xhfs_*` vibrancy shaders at 86–176% ALU) / 4/5 |
| Phone use | medium (host `ir3sweep` + `stagedis` iteration first, then `hmesa`/`hmetal-mesa` deploy, `pa27 framecap` A/B, 5-round `transition-bench.py` A/B, and UBWC-off `pa27 shot`) |
| Owner needed | no |
| Depends on | GPU-14, GPU-11, GPU-12 |
| Related | GPU-09, GPU-10, GPU-15 |
| Learnings | `hmetal`, `perf` |
| Visual check | yes (Lock/Home/NC/CC vibrancy & icon compositing visual check via `pa27 shot` with `kern.sweet_ubwc_disp=0` during capture, restored to `1` after) |
| Kernel changes | none expected (`phone/hmetal/mesa/` and/or `phone/hmetal/upstream/src/compiler.cpp` + `HakiosMetal.bundle`) |

## Problem

After `GPU-11` (`ir3-sched-pressure.patch` on `glass_background_sdf`), `GPU-14` (`ir3-ra-compress-retry.patch` on `narrow_blur_15_frag_lph` + `RGBA16Float` UBWC), and `GPU-12` (`Vfx*` `caGeometry()` culling of `VfxXh+A3Xhfs` dead fills), the remaining `~7.2 ms` 80-draw Control Centre pass (`logs/framecap/gpu12-vfx-cc-1217-225759`, `logs/framecap/gpu12-ab-sysmem-1218-000127`) is **59–72% ALU-bound** (`SP:1/SP:0`) on its programmable-blend vibrancy and color-matrix fragment shaders:

- **`VfxU10Xh+TimgBvcmA3Xhfs_Ialp` (`16` draws, `16` `fbRead`):** `~912.5 µs` (`1.52 Mpx`), **`85.3%` ALU** (`UCHE:27=31.9k`).
- **`VfxU10Xh+TdkfBvcmA3Xhfs_*` vibrancy shaders (`6` draws, `6` `fbRead`):** `~807.9 µs` (`0.69 Mpx`), **`86–176%` ALU** — specifically `_Isrc` (`2` draws, `372.7 µs`, `106.0%` ALU), `_Irsd` (`2` draws, `222.4 µs`, `176.0%` ALU), and `_Iscd` (`2` draws, `212.8 µs`, `168.6%` ALU).
- Secondary ALU-heavy peers in the same pass: `VfxU10Xh+TimgBdsoA3Xhfsn_Isrc` (`1` draw, `168.2 µs`, `112.7%` ALU) and `variable_blur_vert_lph+glass_background_cr_lph` (`2` draws, `627.9 µs`, `108.5%` ALU).

**Coverage gap:** No existing task covers these `Vfx*` / `TimgBvcmA3Xhfs_*` / `TdkfBvcmA3Xhfs_*` shaders (`GPU-11` covered `glass_background_sdf`, `GPU-14` covered `narrow_blur_15_frag_lph` and `fa16dhipa4`, and `GPU-15` covers `SpringBoard` Lock Screen RenderBox `fa16dhipa4`/`fa16jbipa4`/`uber_vertex`).

## Goal

Audit the compiled `ir3` ISA for `TimgBvcmA3Xhfs_Ialp`, `TdkfBvcmA3Xhfs_*`, and related ALU-bound `Vfx*` CoreAnimation fragment shaders on Adreno 620, eliminate avoidable `swz`/`cov` churn, broken `(rptN)` packing, and fp16/fp32 precision mismatches (including testing register-slack / RA retry variants inspired by `ir3-ra-compress-retry.patch`), and verify measurable Control Centre GPU savings via `pa27 framecap` and 5-round `transition-bench.py`.

## Steps

1. **Disassemble and profile target `ir3` ISA on host:**
   - Run `stagedis` and `ir3sweep.sh` / `ir3sweep-diff.py` on 24C69 `QuartzCore.framework/default.metallib` (and cached `.stage` manifests from `r27-94`) for `TimgBvcmA3Xhfs_Ialp`, `TdkfBvcmA3Xhfs_Isrc`, `TdkfBvcmA3Xhfs_Irsd`, `TdkfBvcmA3Xhfs_Iscd`, and `TimgBdsoA3Xhfsn_Isrc`.
   - Catalogue instruction count, full/half GPR count, wave occupancy (`16w` vs `12w` vs `8w`), `swz` / `mov` / `cov.f16f32` / `cov.f32f16` churn, broken `(rptN)` vector packing, and redundant matrix/color-conversion math (`air_to_nir` vs `ir3` lowering).
2. **Prototype Mesa `ir3` / `air_to_nir` optimizations:**
   - Test register-slack / RA compression retry variants (extending `phone/hmetal/mesa/ir3-ra-compress-retry.patch` or `ir3_ra` / `ir3_sched` heuristics where tight `16w` pressure causes `swz` storms or breaks `rpt` packing).
   - Investigate `air_to_nir` fp16/fp32 conversion chains (`cov` churn) and color-matrix / `fbRead` half-precision retention.
   - Verify with `ir3sweep-diff.py` across all 203 QuartzCore + 44 RenderBox shaders (zero spills, zero regressions on `glass_background_sdf_*`, `narrow_blur_15_frag_lph`, or `fa16dhipa4`) and full `a620` host test suites (`458/18/226+` tests).
3. **Build, deploy & benchmark on `r27-94`:**
   - Build `hmesa` (if Mesa patched) and `hmetal-mesa`, mount via `pa27 overlay`, and confirm fresh shader compilation or cache-key bump (rebuild format-8 seed if Mesa compiler key changes).
   - Capture paired Control Centre `pa27 framecap` (`--frames 20 --swipe cc --ctr overview` + SP/TP/UCHE counters) comparing `TimgBvcmA3Xhfs_Ialp`, `TdkfBvcmA3Xhfs_*`, and total 80-draw pass GPU µs against `main`.
   - Run same-boot 5-round `transition-bench.py` A/B (UBWC on, 0 stage compiles during measurement) and UBWC-off `pa27 shot` visual checks across Lock/Home/NC/CC (`kern.sweet_ubwc_disp=0` during capture, restored to `1` immediately after).

## Done when

- **verified (host):** `ir3sweep-diff.py` shows measurable ISA/swz/cov/rpt reductions on `TimgBvcmA3Xhfs_Ialp` and/or `TdkfBvcmA3Xhfs_*` with `0` spills and `0` regressions across QuartzCore + RenderBox sweeps, and all `a620` host test suites pass (`0` failed checks).
- **verified (userland):** Paired Control Centre `pa27 framecap` confirms reduced GPU µs on `TimgBvcmA3Xhfs_Ialp` / `TdkfBvcmA3Xhfs_*` and the 80-draw pass, 5-round `transition-bench.py` A/B improves or holds clean with `0` GPU/SMMU faults, and UBWC-off Lock/Home/NC/CC screenshots match cleanly (`0` vibrancy/color artifacts).

## Stop and report if

- `stagedis` / `ir3sweep` shows `TimgBvcmA3Xhfs_Ialp` and `TdkfBvcmA3Xhfs_*` are already near-optimal dense fp16 math with minimal `swz`/`cov` overhead and register-slack / RA-retry variants yield `< 5%` instruction or GPU µs improvement on A620: record the ISA findings in `docs/learnings/hmetal.md` and close the task.

## Result log
