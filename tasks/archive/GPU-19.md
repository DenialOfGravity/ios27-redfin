# GPU-19: Fix dual-ring GPU/surface coherency, preemption races, and HakiosMetal compiler/GMEM/transport bugs

| | |
|---|---|
| State | done |
| Owner | unassigned |
| Branch | `task/GPU-19` (worktree `~/wt27/GPU-19`) |
| Priority | tier 2 of 4 |
| Value / complexity | 5/5 (fixes live dual-ring `cohWriteFence` corruption under default `a6_preempt_mode=2`, an unclocked GPU MMIO panic race in `sweet_gpu_preempt_stats`, and HakiosMetal compiler/transport/UBWC-GMEM bugs) / 3/5 |
| Phone use | medium (1 `pa27 cycle` RAM boot for kernel GPU/surface fixes, `HakiosMetal.bundle` deploy, `IOSurfaceLock` + M2Scaler video playback check, UBWC-off `pa27 shot` visual check) |
| Owner needed | no |
| Depends on | nothing |
| Related | GPU-13, GPU-16, GPU-17, DSP-07 |
| Learnings | `hmetal`, `surface`, `display`, `perf` |
| Visual check | yes (UBWC scanout off during screenshot/pixel checks of Home, Control Center, Lock Screen, and video playback; back on when done) |
| Kernel changes | commits on `task/GPU-19` in `xnu/src` (`iokit/Kernel/arm/SweetSurface.h`, `SweetSurface.cpp`, `SweetSurfaceCoh.cpp`, `SweetM2Scaler.cpp`, `bsd/dev/sweet_gpu.c`) plus userland `phone/hmetal/` |

## Problem

A static codebase audit (`~/redfin27-scratch/gpu-audit-report.md`, validated against `main` `2b92983`) confirmed live correctness and race bugs across the dual-ring GPU kernel stack and HakiosMetal:

1. **Single scalar `cohWriteFence` breaks under dual-ring `A6_FENCE_RING1` (Audit H1 — High, live under default `a6_preempt_mode=2`):**
   - `xnu/src/iokit/Kernel/arm/SweetSurfaceCoh.cpp:89-93, 129-154`, `SweetSurface.h:69`, `SweetSurface.cpp:1804, 1840`, `SweetM2Scaler.cpp:368, 1268`: Since `DSP-07`, Ring 0 (`backboardd`) returns `seq` (`1..0x7fffffff`) while Ring 1 (apps) returns `0x80000000 | seq`. `sweet_surface_coh_after()` compares `(int32_t)(fence - old) > 0` on one `uint32_t cohWriteFence`, so Ring 1 overwrites/drops an active Ring 0 fence and Ring 0's newer write fence is ignored after a Ring 1 fence. `IOSurfaceLock` and `m2_wait_gpu_fence()` can invalidate/return while the GPU is still writing.
2. **Unlocked `sysctl_sweet_gpu_preempt_stats` and unclocked MMIO race (Audit M3 — Medium, SError/panic risk):**
   - `xnu/src/bsd/dev/sweet_gpu.c:1294-1312`: Reads `gpu.*` counters and calls `a6_ring_rptr(&gpu, 0/1)` without `sweet_gpu_lock` / `a6_preempt_lock`. Concurrent entry to `gpu_slumbering` can cause an unclocked `CP_RB_RPTR` MMIO read.
3. **GPU ring selection outside `sweet_gpu_lock` & recovery ordering (Audit M4, M5 — Medium):**
   - `xnu/src/bsd/dev/sweet_gpu.c:3996-4021`: `ring` is chosen before taking `sweet_gpu_lock`; if `gpu.preempt_ready` flips `false` across a recovery, `a6_submit_ibs_ring()` silently clamps to Ring 0 after `a6_rb_has_room_ring()` waited on Ring 1.
   - `xnu/src/bsd/dev/sweet_gpu.c:1555, 4072, 4087`: `gpu_recover_locked()` calls `sweet_surface_gpu_kick()` before `a6_recover()` / `a6_fence_force(&gpu)`, and `sweet_gpu_wait_fence_ns()` traces Ring 0 only (`a6_fence_read(&gpu)`).
4. **`isPureNonDerivAlu()` does not exclude derivative ALU ops (Audit H2 — High defensive):**
   - `phone/hmetal/upstream/src/compiler.cpp:1257-1259`: `sinkFbReadPastDiscard()` only checks `ins->type == nir_instr_type_alu` without excluding `nir_op_fddx`, `nir_op_fddy`, `_fine`, `_coarse` (29/29 eligible iOS 27.3 `.bc` shaders contain `fwidth`; not triggered in the 3 NIR-dumped shaders, but a latent corruption risk for other shaders).
5. **`NativeAdrenoTransport` pre-flush state clearing, single-ring fence math, and deadline overflow (Audit M6 — Medium):**
   - `phone/hmetal/redfin/native_adreno_transport.cpp:650-651, 844-863, 942-951`: Clears `b->invalPending` and updates `b->cleanSeed` *before* dropping `lock_` to run `dcacheFlush()`, assumes single-ring `int32_t(a - b)` in `fenceAfter()`/`fencePassed()`, can overflow `int64_t` in `deadline.seconds * 1000000000`, and ignores `IOSurfaceLock` return values.
6. **UBWC 16-row alignment mismatch in GMEM load/clear skip & `HM_GMEM_ISOLATE_ML=2` store bug (Audit M1 + `render.cpp:4243`, M2 — Medium):**
   - `phone/hmetal/upstream/src/render.cpp:3957, 4243`: Both `c0GmemClear` and `inside` check `a6xx::chip().gmemAlignH` (4) instead of UBWC's 16-row alignment (`render_encode.cpp:3233`), misclassifying heights like `1125x2436` (`2436 % 16 == 4`) on UBWC targets.
   - `phone/hmetal/upstream/src/render.cpp:1706-1709, 4249-4268`: `HM_GMEM_ISOLATE_ML=2` sets `open_->goesOn = true`, forcing `store` on memoryless attachments when `HM_MEMLESS=0`.

*(Out of scope for `GPU-19`: Audit M23 `turnip-darwin.patch` `timeline_cond` is unbuilt under `-Dvulkan-drivers=`; Audit M7 per-submit cluster restore / double WFI is a separate silicon perf optimization experiment.)*

## Goal

Make dual-ring GPU/surface coherency, preemption stats/submit/recovery, and HakiosMetal's compiler, transport, and UBWC GMEM paths race-free and alignment-safe with zero visual regressions.

## Steps

1. **Commit 1 — Dual-ring `cohWriteFence[2]` (H1):**
   - Replace `cohWriteFence` with `cohWriteFence[2]` in `SweetSurface.h:69`, clear both slots in `SweetSurface.cpp:1804, 1840`.
   - In `SweetSurfaceCoh.cpp`, index by `(fence >> 31) & 1u` with 31-bit wrap compare `(int32_t)((fence - old) << 1) > 0`, and use a two-pass check-before-clear in `sweet_surface_coh_lock()` so an early return on a busy Ring 1 fence never drops a pending Ring 0 invalidate.
   - In `SweetM2Scaler.cpp:366-376, 1268`, check and wait both `cohWriteFence[0]` and `cohWriteFence[1]` (plus distinct `gpuWriteFence`).
2. **Commit 2 — `sweet_gpu.c` preemption & recovery races (M3, M4, M5):**
   - Snapshot `sysctl_sweet_gpu_preempt_stats` fields and guard `a6_ring_rptr()` with `!gpu_slumbering` under `sweet_gpu_lock` / `a6_preempt_lock`.
   - Compute/validate `ring` under `sweet_gpu_lock` before `a6_rb_has_room_ring()`.
   - Move `sweet_surface_gpu_kick()` after `a6_recover()` / `a6_fence_force(&gpu)`, and trace the fence's own ring in `sweet_gpu_wait_fence_ns()`.
3. **Commit 3 — HakiosMetal compiler, transport, and UBWC GMEM fixes (H2, M6, M1+`render.cpp:4243`, M2):**
   - Reject `nir_op_fddx`/`nir_op_fddy`/`_fine`/`_coarse` in `isPureNonDerivAlu()` (`compiler.cpp:1257-1259`).
   - Fix `NativeAdrenoTransport` (`native_adreno_transport.cpp`): track per-ring `passedFence_[2]`/`highestFence_[2]`, update `cleanSeed`/`invalPending` safely around unlocked `dcacheFlush()`, clamp deadline `int64_t` math, and check `IOSurfaceLock` return value.
   - Use `compressed() ? 16u : a6xx::chip().gmemAlignH` in `render.cpp:3957` and `render.cpp:4243`; gate `HM_GMEM_ISOLATE_ML` on `render::memlessMode() != 0` (or avoid forcing `store` on `mlMask`).
   - Add unit tests in `phone/hmetal/upstream/tests/` for derivative exclusion, non-16-aligned UBWC `c0GmemClear`/`inside`, and `HM_GMEM_ISOLATE_ML=2` + `HM_MEMLESS=0`.
4. Build kernel (`tools/xnu-diff-audit.py --check`) and `HakiosMetal.bundle`, RAM-boot via `pa27 cycle`, and run verification + visual check.

## Done when

- **verified (driver):** `tools/xnu-diff-audit.py --check` passes; host HakiosMetal unit tests pass; `kern.sweet_gpu_preempt_stats` read in a loop across GPU slumber/wake transitions with zero faults; `kern.sweet_surf_coh_stats` shows clean dual-ring counts under both `kern.sweet_surf_coh=1` and `2`.
- **verified (userland):** Concurrent Ring 0 (`backboardd`) + Ring 1 (SpringBoard/app) rendering and M2Scaler video playback show zero stale-tile artifacts, hangs, or timeouts; UBWC-off `pa27 shot` visual check of Home, Lock Screen, and Control Center is clean (with UBWC restored afterward); >=5 min uptime with 0 panics/CRASHes.

## Stop and report if

- `cohWriteFence[2]` changes `IOSurfaceLock` wait latency noticeably in `kern.sweet_surf_coh_stats` or `transition-bench.py`.
- `isPureNonDerivAlu()` or `render.cpp:4243` UBWC alignment causes unexpected stage-cache invalidation requiring a host seed rebuild.

## Result log
- 2026-12-18 23:14 GPU-19/antigravity [r27-141 (4F444580)]: Read learnings: hmetal L24-L28, surface L1-L2, display L1/L3/L9-L11, perf L18-L27. Committed 3 commits on task/GPU-19 (4ab5bd0 cohWriteFence[2], c83ee71 sweet_gpu.c preempt/recovery races, 64bfe77 NativeAdrenoTransport + UBWC GMEM alignment + HM_GMEM_ISOLATE_ML gating + unit tests). Found Mesa 25.0.7 represents all 6 derivative ops as nir_intrinsic_ddx*/ddy* (not ALU), so isPureNonDerivAlu already excludes them. xnu-diff-audit --check PASS; host tests PASS (a620 463/0, transport 18/0, e2e 229/0/20skip). Next: build xnu + HakiosMetal.bundle and verify on phone.
- 2026-12-18 23:16 GPU-19/antigravity [r27-141 (4F444580)]: All code, tests, and builds complete on task/GPU-19 (HEAD 64bfe77): commits 4ab5bd0 (cohWriteFence[2]), c83ee71 (sweet_gpu.c preempt_stats lock + submit ring lock/recheck + kick order + wait_fence trace ring), 64bfe77 (NativeAdrenoTransport per-ring fences + invalGen unlocked-flush guard + deadline clamp + IOSurfaceLock check; render.cpp 16-row UBWC c0GmemClear/inside + HM_GMEM_ISOLATE_ML gated on HM_MEMLESS; Mesa 25.0.7 deriv intrinsic note; unit tests). Verified: xnu-diff-audit --check PASS; host tests PASS (a620 463/0, transport 18/0, e2e 229/0/20skip); kernel built (builds/xnu/task_GPU-19-64bfe774e7/kernel.development.sweet.gz, SHA256 05c40d65c6291980...); hmetal-mesa built (builds/hmetal-mesa/task_GPU-19-64bfe774e7/bench/HakiosMetal.bundle). Next: wait for DSP-08/claude perf lease to clear (~8 min remaining, running pa trace dsp08-r141-irq1), then deploy HakiosMetal.bundle, pa27 cycle kernel, verify preempt_stats/surf_coh_stats/video/UBWC-off shots, >=5 min clean uptime, and merge.
- 2026-12-19 01:18 GPU-19/antigravity [rtr-0008 (1979D8DD)]: merged: task/GPU-19 (9295f03) verified (driver+userland+visual) on rtr-0008 (10m+ uptime, 0 panics, 0 CRASH): HakiosMetal.bundle 7e5744e21113 deployed, UBWC-off Lock/Home/CC shots artifact-free (UBWC restored), 150x preempt_stats during live slumber (cx=0 gx=0) + 300x across wake with 0 MMIO faults, surf_coh=1/2 OK, avplay M2Scaler 148 frames/3.0s smmu_flt=0
