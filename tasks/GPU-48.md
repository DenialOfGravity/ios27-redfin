# GPU-48: Fix kernel GPU and coherency concurrency/security bugs (B1-B8)

| | |
|---|---|
| State | todo |
| Owner | unassigned |
| Branch | `task/GPU-48` (worktree `~/wt27/GPU-48`) |
| Priority | tier 1 of 4 |
| Value / complexity | 5/5 (closes 2 Critical kernel panic/SError bugs, 3 High coherency/IOVA-security bugs, and 3 Medium permission/coherency/race bugs in `SweetAccelerator`, `sweet_gpu`, `SweetSurfaceCoh`, and `NativeAdrenoTransport`) / 3/5 |
| Phone use | medium (1–2 `pa27 cycle` RAM boots, kernel slumber/wake + concurrent Ring 0/Ring 1 submit stress tests, UBWC-off `pa27 shot`, >=5 min uptime watch) |
| Owner needed | no |
| Depends on | nothing |
| Related | `docs/gpu-driver-audit-2026-12.md`, `GPU-19`, `GPU-45`, `GPU-49`, `GPU-51`, `GPU-54` |
| Learnings | `hmetal`, `surface`, `perf`, `stability` |
| Visual check | yes (UBWC-off `pa27 shot --panel` of Home, Control Center, Maps, and video playback after coherency fixes; restore UBWC afterward) |
| Kernel changes | commits on `task/GPU-48` in `xnu/src` (`iokit/Kernel/arm/SweetAccelerator.cpp`, `SweetSurfaceCoh.cpp`, `bsd/dev/sweet_gpu.c`, `bsd/dev/sweet_a6xx.c`) plus `phone/hmetal/redfin/native_adreno_transport.cpp` |

## Problem

The 2026-12-25 static code and ABI audit (`docs/gpu-driver-audit-2026-12.md`) identified 8 verified concurrency, coherency, and security bugs (`B1`–`B8`) across the kernel GPU driver and `NativeAdrenoTransport`:

1. **`B1` [Critical | UAF / double-free / kernel panic]:** `xnu/src/iokit/Kernel/arm/SweetAccelerator.cpp:512, 983` (cf. `:355, 763-772, 1006`) — `NativeAdrenoMethodBoAlloc` calls `v2PoolAllowed(len)` at `:983` **without `fLock`**. When `fPoolBytes + fReuseBytes + len > cap_mb`, `:512` calls `v2ReuseDrain()` unsynchronized while another thread in the same client (`BoAlloc`/`BoFree` under `fLock`) or another client (`sweet_mtl_reuse_drain_all` at `:355` under `sweet_mtl_reg_lock` + `c->fLock`) concurrently reads/drains `fReuse[i]`, causing double `md->release()`, double `sweet_gpu_pool_free()`, handing out a freed BO/PA, or underflowing `fReuseBytes`.
2. **`B2` [Critical | SError / bus hang / kernel panic]:** `xnu/src/bsd/dev/sweet_gpu.c:1030-1031, 4291` + `SweetAccelerator.cpp:1366` — `sweet_gpu_timestamp()` (`:4291`) checks `!gpu_slumbering` without `sweet_gpu_lock`, and the slumber path (`:1030-1031`) calls `a6_slumber(&gpu)` (collapsing GX/CX GDSCs) **before** setting `gpu_slumbering = true`. A concurrent `NativeAdrenoMethodGetTimestamp` issues uncached MMIO reads (`GREG(0x0980/0x0981)`) against a powered-off GPU.
3. **`B3` [High | coherency race]:** `xnu/src/iokit/Kernel/arm/SweetSurfaceCoh.cpp:68-69, 242-249` — (a) `sweet_surface_coh_before()` flips `s->cohClean` `0 -> 1` *before* running `FlushPoC_DcacheRegion` (~1 ms for 11 MB), so a concurrent submitter sees `cohClean == 1` and submits while CPU lines are still dirty; (b) `sweet_surface_coh_lock()` clears `s->cohWriteFence[r]` to `0` *before* `coh_flush()` finishes, letting a concurrent `IOSurfaceLock` return and read stale CPU cache lines.
4. **`B4` [High | coherency race]:** `phone/hmetal/redfin/native_adreno_transport.cpp:1061, 1088` — `waitFence()` clears `b.writeFence = 0` under `lock_` before unlocking to run `dcacheFlush()`. `flushing_` is only waited in `closeBo()`, not `waitFence()` or `cpuAccess()`, so a concurrent `waitFence()`/`GEM_CPU_PREP` can return `0` while `dc civac` is still in flight.
5. **`B5` [High | ABI / security]:** `SweetAccelerator.cpp:1298-1300` (cf. `:1201`) — `NativeAdrenoMethodSubmit` checks `b->iova < fWinBase || b->iova + b->bytes > fWinBase + fWinSize` without the `b->iova + b->bytes < b->iova` 64-bit wraparound guard present in `BoMap` (`:1201`), allowing arbitrary wrapped IOVAs to reach the CP.
6. **`B6` [Medium | ABI / correctness]:** `SweetAccelerator.cpp:1191-1204`, `xnu/src/bsd/dev/sweet_a6xx.c:1807`, `native_adreno_transport.cpp:562` — `NativeAdrenoMethodBoMap` validates `rq->permissions` (`1` = read-only for `kUserMemoryReadOnly` mmap'd weights) but never passes it to `v2MapPages`/`a6_map_pages_big`, which hardcodes `AP=01` (RW), letting shader writes silently corrupt read-only page-cache pages. Also `BoAlloc` ignores `rq->align_log2` and `GetStatus` leaves `rp->suspends = 0`.
7. **`B7` [Medium | coherency]:** `native_adreno_transport.cpp:646, 676-690, 715, 877` + `SweetSurfaceCoh.cpp:231` — when a `bo.kcoh == true` IOSurface is written by a non-kcoh submit (`>229` imports, `HM_SUBMIT_BOLIST=0`, or `kcohRefused_`), `cpuAccess()`/`:646` and `closeBo()`/`:715` still skip `dcacheFlush()` even though the kernel recorded no `cohWriteFence`; also under `kern.sweet_surf_coh=1`, `sweet_surface_coh_lock` (`:231`) returns `kIOReturnSuccess` without invalidating while a job runs, yet `cpuAccess()` (`:676-690`) clears `invalPending = false`.
8. **`B8` [Medium | cross-ring sync & lock races]:** `SweetSurfaceCoh.cpp:140-154` + `SweetAccelerator.cpp:1134, 1333, 1343, 1371` — `sweet_surface_xring_wait` only checks `cohWriteFence[other]` (missing non-kcoh `gpuWriteFence[other]` and the `gpuWritePending` window before `:1346`) and only counts cross-ring WAR `overwrites` without waiting; in `SweetAccelerator`, `fLastFence`, `fImportBytes`, and `fEpoch`/`fFaults` are accessed without `fLock`.

## Goal

Eliminate all 8 kernel GPU, SMMU permission, and CPU/GPU coherency races (`B1`–`B8`) with clean lock ordering, host transport tests, and zero regressions in UI pacing or media playback.

## Steps

1. **Fix `B1` (`v2ReuseDrain` locking) and `B8` (`SweetAccelerator` client fields):**
   - Protect `v2ReuseDrain()` in `SweetAccelerator.cpp:512, 983` under `fLock` (preserving strict lock hierarchy `sweet_mtl_reg_lock -> fLock` so `sweet_mtl_reuse_drain_all` cannot deadlock).
   - Guard `fLastFence`, `fImportBytes`, and `fEpoch`/`fFaults` (`:1134, 1343, 1371`) with `fLock` or atomics with monotonic max update for `fLastFence`.
2. **Fix `B2` (`sweet_gpu_timestamp` vs `a6_slumber`):**
   - In `sweet_gpu.c:1030-1031`, set `gpu_slumbering = true` (under `sweet_gpu_lock`, with a barrier) **before** calling `a6_slumber(&gpu)`.
   - In `sweet_gpu_timestamp()` (`:4291`), acquire `sweet_gpu_lock` (or trylock/refcount around active GX clock) before checking `!gpu_slumbering` and reading `GREG(0x0980/0x0981)`.
3. **Fix `B5` (Submit IOVA wraparound) and `B6` (RO `BoMap` permissions):**
   - Add `b->iova + b->bytes < b->iova` (and `b->bytes == 0` / alignment checks) in `SweetAccelerator.cpp:1298-1300`.
   - Thread `rq->permissions` through `v2MapPages` -> `a6_map_pages_big` (`sweet_a6xx.c:1807`) so `permissions == 1` maps SMMU stage-1 PTEs read-only (`AP=11` / non-writable) and verify an RO write triggers an SMMU fault rather than corrupting page-cache memory. Honor or explicitly validate `rq->align_log2` in `BoAlloc`.
4. **Fix `B3`, `B4`, `B7`, and `B8` (kernel & transport coherency):**
   - In `SweetSurfaceCoh.cpp:68-69, 242-249`, ensure concurrent callers wait until an in-progress `coh_flush()` finishes before skipping a flush (`cohClean` set after flush, or per-surface flush lock/generation wait; `cohWriteFence[r]` cleared only after invalidation completes).
   - In `SweetSurfaceCoh.cpp:140-154`, cover non-kcoh `gpuWriteFence[other]` and the `gpuWritePending` window in `sweet_surface_xring_wait`, and evaluate/fix cross-ring WAR waits.
   - In `native_adreno_transport.cpp:1061, 1088`, wait for `flushing_` (or flush generation) in `waitFence()` and `cpuAccess()` before returning cleanly.
   - Fix `B7` (`native_adreno_transport.cpp:646, 676-690, 715, 877`): track per-BO whether the last GPU write was actually tracked by kernel coherency (`kcoh`), and fall back to userland `dcacheFlush()` on non-kcoh submits or when `kern.sweet_surf_coh=1` skips invalidation.
5. **Test & verify:**
   - Add unit tests in `phone/hmetal/redfin/tests/` for `B4` concurrent `waitFence()`/`cpuAccess()` flush ordering and `B7` non-kcoh fallback invalidation; run `transport_test`, `e2e`, and upstream host tests.
   - Run `python3 tools/xnu-diff-audit.py --check`, build kernel + `HakiosMetal.bundle`, RAM-boot via `pa27 cycle`, and stress-test slumber/wake + `GetTimestamp`, concurrent BO alloc/free/drain, RO `BoMap`, and Ring 0 + Ring 1 surface coherency.

## Done when

- **host tests:** `transport_test`, `e2e`, and upstream host tests pass (including new tests for `B4`/`B7`); `python3 tools/xnu-diff-audit.py --check` passes.
- **verified (driver):** RAM-booted kernel passes stress loops of `GetTimestamp` across GPU slumber/wake transitions with 0 SErrors/panics (`B2`), concurrent multi-thread BO alloc/free/pool-pressure drain with 0 `fReuseBytes` underflow or panics (`B1`), wrapped IOVA rejection (`B5`), RO `BoMap` PTE verification (`B6`), and clean `kern.sweet_surf_coh_stats` under `sweet_surf_coh=1` and `2` (`B3`/`B7`/`B8`).
- **verified (userland):** Concurrent Ring 0 (`backboardd`) + Ring 1 (`SpringBoard`/Maps/video) rendering has 0 stale-tile or coherency artifacts; UBWC-off `pa27 shot --panel` of Home, Control Center, Maps, and video playback is clean (UBWC restored afterward); >=5 min uptime with 0 panics or new CRASHes.

## Stop and report if

- Holding `sweet_gpu_lock` in `sweet_gpu_timestamp()` causes noticeable submit-path lock contention in `transition-bench.py` (switch to a lightweight lock-free clock-hold/seqlock or coordinate with `GPU-51`'s `gpuStampsOn()` gating).
- Per-surface flush synchronization in `B3` increases `IOSurfaceLock` latency noticeably in `kern.sweet_surf_coh_stats`.

## Result log

- 2026-12-25 (audit): Created from `docs/gpu-driver-audit-2026-12.md` (Bugs `B1`–`B8`).
