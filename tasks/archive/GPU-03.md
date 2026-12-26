# GPU-03: Patch Mesa A620 device limits, harden compute barrier & IBO validation, audit icon/app Metal rendering, and zero state drift

| | |
|---|---|
| State | done |
| Owner | GPU-03/mcp |
| Branch | `task/GPU-03` (worktree `~/wt27/GPU-03`) |
| Priority | tier 2 of 4 |
| Value / complexity | 4/5 (aligns Mesa 25.0.7 ir3 codegen with A620 64-vec4/4096-fiber silicon, prevents illegal THREAD128 & barrier deadlocks, verifies uncached icon & first-party app Metal rendering, and restores zero state drift) / 3/5 |
| Phone use | heavy (cold RAM-boot with cleared `IconsCache` & stage cache, first-party app Metal launch + OLED screenshot verification, and `pa27 state diff` cleanup) |
| Owner needed | no (RAM-only boot + `HakiosMetal.bundle` updates via `pa27`) |
| Depends on | GPU-02 |
| Related | GPU-01, GPU-02, USR-04 |
| Learnings | `hmetal`, `springboard`, `display` |
| Visual check | yes (verify uncached Home/Settings icons and first-party apps on Metal via screenshots; keep `kern.sweet_ubwc_disp=1` restored) |
| Kernel changes | none (all edits in `phone/hmetal/`, `tools/`, and `state/redfin.toml`) |

## Problem

Post-merge audit of `GPU-02` (`66e5da4` / `ec98d89`) identified five gaps:

1. **Unpatched Mesa 25.0.7 (`freedreno_devices.py`):** `GPU-02` updated `kChipA620` in `a6xx_compute.hpp` (`fibersPerSp = 4096`, `regSizeVec4 = 64`), but Mesa 25.0.7's `GPUId(620)` row still uses `a6xx_gen1` (`reg_size_vec4 = 96`, `fibers_per_sp = 2048`). Consequently, `ir3` still compiles 33-48 `vec4` fragment/compute shaders as `THREAD128` (`66-96 vec4` per wave-pair, exceeding A620's 64-`vec4` SP register file), under-spills fixed-workgroup barrier compute kernels by 1.5x in `calc_limit_pressure_for_cs_with_barrier()`, and leaves stale `reg_size_vec4 = 96` `.stage` entries in `/var/tmp/hakios-metal-cache`.
2. **Incomplete `compute::maxLocalThreads()`, `encodeAny()`, and `gfxIbos()`:**
   - `compute::maxLocalThreads()` (`compute.cpp:91-109`) clamps `wavePairs == 0` up to 1 wave, ignores `branchstack` and `sharedSize` concurrent wave limits (`ir3_get_reg_independent_max_waves`), and rounds down to `pow2` without checking whether `QuartzCore` requires power-of-two caps.
   - `compute::encodeAny()` does not reject workgroup-barrier (`has_barrier`) dispatches whose wave count exceeds concurrent SP capacity.
   - `gfxIbos()` (`render_encode.cpp:994-1061`) leaves structural VS-to-`fsIboBase` padding slots at address `0` when `HM_ZERO_UNBOUND=0` instead of unconditionally pointing structural padding at `table + kTableHoleAt`.
3. **Unverified `glass_background_sdf_cr_lph` / `glass_background_cr_lph` specialization & codegen:** `GPU-02` never swept `QuartzCore`/`RenderBox` metallibs under `reg_size_vec4 = 64` or evaluated `HMPluginResources.m`'s `4096`-word `hakiosKeepFragment:` threshold vs `ArcturusEngineCA.m`'s `1200`-word threshold (`glass_background_cr_lph` is `1600` words, `glass_background_sdf_cr_lph` is `3968` words) and `iconservicesagent` RenderBox buffer-6 specialization exclusion.
4. **Missing cold-boot, cleared `IconsCache`, and first-party app Metal verification:** `GPU-02` did not reboot with cleared `/var/containers/Shared/SystemGroup/*/Library/Caches/com.apple.IconsCache/*`, and zero first-party apps opened `HakiosMetal` during `GPU-02`'s walkthrough (`MobileCal` tap missed; `MobileTimer` ran on CPU; `Preferences` was not restarted after `HM_SHOWN` expanded).
5. **Phone state drift & unfinished A635 cleanup:** `pf:state/temp-overrides.json` points to deleted `~/wt27/GPU-02`, `state/redfin.toml` does not track `HakiosMetal.bundle`, stale `hmetal` `L1` was not contradicted, and `ec98d89` left 45 dead A635 `tests/fixtures/*_air.hpp` headers, A635 compilation in `gen-fixtures.sh`, and `&kChipA635` defaults in `gpu.cpp` / `fake_gpu.cpp`.

## Goal

Align Mesa 25.0.7 and `HakiosMetal` on Adreno 620's real silicon limits (`fibers_per_sp = 4096`, `reg_size_vec4 = 64`), harden compute barrier & 3D IBO hole handling with host regression tests, verify `QuartzCore`/`RenderBox` metallibs + cold-boot uncached icons + first-party apps on Metal with zero SMMU faults/resets, finish A635 host-fixture cleanup, and restore zero `pa27 state diff` drift.

## Steps

1. Patch Mesa 25.0.7 `freedreno_devices.py` (`GPUId(620)`: `fibers_per_sp = 128 * 2 * 16`, `reg_size_vec4 = 64`) via `phone/hmetal/mesa/ir3-a620-devinfo.patch`, assert `dev_info` parity in `compiler.cpp:makeCompiler()`, drop A635 from `gen-fixtures.sh` & dead `tests/fixtures/*_air.hpp`, switch `gChip`/`FakeGpu::defaultChip()` defaults to `kChipA620`, and rebuild `hmesa` + A620 fixtures.
2. Inspect `QuartzCore` (`compute_average_luma`, `glass_background_*`) and `RenderBox` metallibs via `sweep`, refine `compute::maxLocalThreads()` + `compute::encodeAny()` barrier wave validation (exporting `Kernel::hasBarrier`) + `gfxIbos()` structural gap holes, evaluate `HMPluginResources.m` specialization thresholds / `iconservicesagent` behavior, and add host unit/e2e regression tests.
3. Build `hmetal-mesa` via `pa27 build hmetal-mesa` (so `PF/builds/` owns the artifact and `HAKIOS_METAL_MESA_ID` invalidates stale `.stage` caches), clear `IconsCache` and `/var/tmp/hakios-metal-cache/*`, deploy, and perform a cold RAM-boot (`r27-55`).
4. Visually verify Lock Screen, Home Screen icons, Today widgets, CC/NC Liquid Glass transitions, scrolled Settings row icons, and core first-party apps (`Preferences`, `MobileCal`, `MobileTimer`, `Calculator`, `MobileNotes`, `Photos`, `Weather`, `Maps`, `MobileSafari`) opening `HakiosMetal` in `netlog` with 0 SMMU faults and 0 GPU resets.
5. Record managed phone state in `state/redfin.toml`, clean temporary overrides/backups so `pa27 state diff` reports zero drift, run `validate-repo.py`, `secret-scan.py --staged`, `xnu-diff-audit.py --check`, and `pa27 merge-check GPU-03`.

## Done when

- Mesa 25.0.7 `fd_dev_info` and `HakiosMetal` `kChipA620` match (`fibers_per_sp = 4096`, `reg_size_vec4 = 64`), enforced at compiler init, and `QuartzCore`/`RenderBox` metallibs sweep cleanly on A620.
- `compute::maxLocalThreads()`, `compute::encodeAny()`, and `gfxIbos()` handle register/branchstack/shared-memory wave limits, barrier validation, and structural IBO gaps with 100% passing A620 `MESA=1` host tests (`upstream`, `transport`, `e2e`, `m2shim_test`).
- Cold boot with cleared `IconsCache` + stage cache renders crisp Home & Settings icons, widgets, Liquid Glass transitions, and first-party apps on Adreno 620 with 0 SMMU faults and 0 GPU resets.
- `pa27 state diff` reports no drift and all repo validation checks pass.

## Stop and report if

- A first-party app crash or visual regression traces to a non-GPU subsystem (e.g., missing iOS 27 daemon/entitlement/network/location service) unrelated to `HakiosMetal`.

## Result log
- 2026-12-15 21:54 GPU-03/mcp [r27-55 (B371D859)]: starting: read learnings hmetal L1-L5, springboard L1, display L1-L2; contradicted stale hmetal L1; created wt27/GPU-03; next: inspect QuartzCore/RenderBox metallibs, patch Mesa A620 freedreno_devices.py, and harden compute/gfxIbos
- 2026-12-15 22:20 GPU-03/mcp [r27-55 (B371D859)]: hmesa rebuilt with ir3-a620-devinfo.patch (reg_size_vec4=64, fibers_per_sp=4096); 4 A620 fixtures updated (maxReg 11->7); A620 MESA=1 host tests 446/446 + 18/18 + 223/223 + m2shim_test pass; RenderBox (24/24 VS, 20/58 FS) & QuartzCore (39/39 VS, 154/156 FS, 8/54 CS) sweeps clean; next: build hmetal-mesa & cold-boot verification
- 2026-12-15 23:07 GPU-03/mcp [r27-55 (B371D859)]: merged: task/GPU-03 (9356e4d): patched Mesa 25.0.7 A620 limits (reg_size_vec4=64, fibers_per_sp=4096) + makeCompiler() parity check + cache format 8 (compute_average_luma back to 1024 threads); hardened compute barrier & gfxIbos hole checks (446+18+223+m2shim A620 MESA=1 tests, RenderBox/QuartzCore sweeps); verified cold-boot r27-55 with cleared IconsCache + first-party apps on Metal (0 SMMU faults/resets, kern.sweet_ubwc_disp=1); state diff: no drift (18 files, 1 bundles, 1 flags, 0 sysctls, 7 processes)
