# GPU-51: Cut Metal CPU/transport/kernel submit overhead and compute serialization (Perf #5, #7-#10, G1.5)

| | |
|---|---|
| State | todo |
| Owner | unassigned |
| Branch | `task/GPU-51` (worktree `~/wt27/GPU-51`) |
| Priority | tier 2 of 4 |
| Value / complexity | 4/5 (eliminates 256 KiB WC slab `memset`, `tb24` EL1 clock traps, per-CB/BO IOKit round-trips, 5x kernel IOSurface lock churn, full-surface flushes, and unconditional compute WFI serialization) / 3/5 |
| Phone use | heavy (1–2 `pa27 cycle` RAM boots for kernel submit/transport ABI changes, `HakiosMetal.bundle` deploy, same-boot A/B `transition-bench.py` / `realuse-bench.py` + Vision/CoreImage/RenderBox microbenchmarks) |
| Owner needed | no |
| Depends on | `GPU-48` (touches `SweetAccelerator.cpp`, `SweetSurfaceCoh.cpp`, `native_adreno_transport.cpp`), `GPU-49` (touches `compute.cpp`, `command.cpp`) |
| Related | `docs/gpu-driver-audit-2026-12.md`, `GPU-48`, `GPU-49`, `GPU-46`, `GPU-32` |
| Learnings | `hmetal`, `perf`, `surface` |
| Visual check | no (enable UBWC-off `pa27 shot --panel` if dirty-range `coh_flush` is implemented) |
| Kernel changes | commits on `task/GPU-51` in `xnu/src` (`iokit/Kernel/arm/SweetAccelerator.cpp`, `SweetGPUABI.h`, `SweetSurfaceCoh.cpp`) plus `phone/hmetal/` |

## Problem

HakiosMetal and the defer thread account for ~28% of `backboardd`'s display-thread CPU time (`16%` HakiosMetal + `12%` waiting on defer, `hmetal` L28), while compute-heavy apps (RenderBox, CoreImage, MPS, Vision) serialize every dispatch. The 2026-12-25 audit (`docs/gpu-driver-audit-2026-12.md`) pinpointed 5 high-leverage CPU, transport, kernel-submit, and compute-serialization bottlenecks:

1. **Recycled 256 KiB command slabs `memset(0)`'d in Write-Combined memory (`Perf #7`):**
   - `phone/hmetal/upstream/include/hakios-metal/command.hpp:1108` declares `takeSlab(..., bool zero = true)`. `CommandBuffer::piece()` (`command.cpp:303`) calls `queue_.takeSlab(kSlabBytes, why)` with default `zero = true`, so `CommandQueue::takeBuffer` (`command.cpp:499, 514`) runs `memset(b->contents(), 0, 262144)` on uncached WC memory on every slab reuse—even when a CB only uses 4–16 KiB.
2. **Remaining `steady_clock::now()` / `mach_continuous_time()` EL1 traps under `tb24=1` (`Perf #8`):**
   - Under `tb24=1`, `steady_clock::now()` and `mach_continuous_time()` trap to EL1 (~361 ns vs ~63 ns fast `mach_absolute_time()` after KRN-14, `perf` L35/L46), yet remain on hot paths:
     - `phone/hmetal/upstream/src/c_api.cpp:23, 133, 259, 283` (`Deferrer::run` 150 us spin loop + `drain()`).
     - `phone/hmetal/upstream/src/gpu.cpp:91, 272, 367` (`cacheGive`, `newBo` called twice per BO).
     - `phone/hmetal/upstream/src/command.cpp:94, 241, 376, 405, 502, 521, 1236` (`poolNowNs()`) and `:1346, 1348, 1352, 1401, 1635, 1637, 1884, 1901` (`transport().nowNs()`).
     - `phone/hmetal/redfin/native_adreno_transport.cpp:410` (`nowNs()` calls `mach_continuous_time()`).
3. **Redundant IOKit/Mach round-trips on BO lifecycle, every CB completion, and `gpuStampsOn()` (`Perf #9`):**
   - `CommandQueue::waiter()` (`command.cpp:1854, 1912`) calls `gpu_.faults()` (`NativeAdrenoMethodGetStatus`) after *every* `gpu_.wait()`, even on `e == 0` (needed today because GPU resets complete fences with `e == 0`).
   - `gpuStampsOn()` (`command.cpp:1317, 1513`) defaults ON, issuing `GetTimestamp` IOKit calibration every 500 ms + allocating a slab piece + 2x `CP_REG_TO_MEM` per CB even when no profiler/consumer reads `gpuTimes()`.
   - `native_adreno_transport.cpp:486-520, 725-730`: BO alloc takes 4 kernel calls (`BoAlloc` + `BoMap` + `BoCpuMap` + `IOConnectMapMemory64`) and free takes 3, serialized under `lock_`; `surface()`/`surfaceUbwc()` (`:594, 615`) linearly scan `bos_`; `Gpu::submit` (`gpu.cpp:456-515`) heap-allocates `std::vector`s per submit.
4. **Kernel submit-path 5x IOSurface lock/lookup churn & full-surface cache flushes (`Perf #10`):**
   - `xnu/src/iokit/Kernel/arm/SweetAccelerator.cpp:1330-1365` iterates the collected surface ID array across 5+ helpers (`gpu_hold(PENDING)`, `coh_before`, `scan_wait`, `xring_wait`, `coh_after`, `gpu_hold(fence)`), repeatedly calling `sweet_surface_copy(ids[i])` + `release()` under the global IOSurface lock.
   - `xnu/src/iokit/Kernel/arm/SweetSurfaceCoh.cpp:41-57` (`coh_flush`) flushes/invalidates the entire surface even when CPU dirtied 1 byte (e.g., glyph/tile uploads).
5. **Compute encoder serialization & per-dispatch CPU churn (`Perf #5` + `G1.5`):**
   - `phone/hmetal/upstream/src/compute.cpp:695` emits `stream.waitForIdle()` after *every* `CP_EXEC_CS` even under `HM_CS_BATCH=1`, and `:818-889` allocates a fresh `kTableBytes` piece, zero-fills 2560 B, heap-allocates vectors, encodes into a temporary `pm4::Stream added`, then re-decodes every packet back into `stream_`.
   - `HMPluginCommandBuffer.m:578-598, 750-776` and `HMPluginEncoders.m:965` lack AGX-style back-to-back compute encoder coalescing (`tryCoalescingPreviousComputeCommandEncoderWithConfig:`).

## Goal

Cut HakiosMetal CPU encoding, transport/IOKit round-trip, kernel submit-path, and compute-serialization overhead measurably across UI transitions and compute workloads (Vision/CoreImage/RenderBox) with zero regressions.

## Steps

1. **WC slab zeroing (`Perf #7`) & `mach_absolute_time()` clocks (`Perf #8`):**
   - Pass `zero = false` at `command.cpp:303` and audit every `piece()` caller so only callers requiring zeroed memory zero their exact sub-allocated range.
   - Switch internal timing/spin/trim clocks in `c_api.cpp`, `gpu.cpp`, `command.cpp`, and `native_adreno_transport.cpp:410` to `mach_absolute_time()` (matching `HMPluginTelemetry.m:314-322` `hm_now()`). Keep kernel `WaitFence` timeout units consistent with `SweetAccelerator`.
2. **IOKit/transport & `gpuStampsOn()` overhead (`Perf #9`):**
   - Extend `WaitFence` response (`SweetGPUABI.h` / `NativeAdrenoABI.h`, versioned/backward-compatible) to return the fault counter inline so `waiter()` (`command.cpp:1912`) skips the per-CB `GetStatus` call while still detecting GPU resets.
   - Gate `gpuStampsOn()` (`command.cpp:1317, 1513`) so timestamps only run when needed (`tuning_`, `HM_PROF`, `HM_UBWC_STANDIN` trial, `HM_FRAMECAP`, or a client reads `gpuTimes()`).
   - Add a combined `BoAllocMap` selector (or fold `BoMap`/`BoCpuMap` into `BoAlloc`), index `bos_` by surface ID in `native_adreno_transport.cpp:594, 615`, and reuse vectors/stack arrays in `Gpu::submit` (`gpu.cpp:456-515`).
3. **Kernel submit single-retain surface array & dirty-range `coh_flush` (`Perf #10`):**
   - Retain `SweetSurface*` pointers once in `v2CollectSurfaces` (`SweetAccelerator.cpp:1330-1365`), pass the pointer array through all submit phases, and release once at the end.
   - Prototype optional dirty page/byte range tracking for `coh_flush()` (`SweetSurfaceCoh.cpp:41-57`), gated by a `kern.sweet_*` sysctl for clean A/B and safety.
4. **Compute encoder coalescing & hazard-driven WFI (`Perf #5` + `G1.5`):**
   - Track open compute encoders in `HakiosMetalCommandBuffer` (`HMPluginCommandBuffer.m:750-776`) to coalesce back-to-back compatible compute encoders.
   - In `compute.cpp:695, 818-889`, track per-buffer/texture read/write hazards across consecutive dispatches (preserving `HM_HEAP_ALIAS` safety, `hmetal` L82) so `waitForIdle()` + cache invalidate is emitted only on true RAW/WAW/WAR hazards; encode directly into `stream_` without the temporary `pm4::Stream` round-trip and reuse descriptor scratch buffers.
5. **Benchmark & verify:**
   - Run host suites (`transport_test`, `e2e`, upstream) and `python3 tools/xnu-diff-audit.py --check`.
   - Build kernel + `HakiosMetal.bundle`, RAM-boot via `pa27 cycle`, and run same-boot interleaved A/B with `transition-bench.py` / `realuse-bench.py`, `tsample` on `backboardd`, and `visiontest` / CoreImage compute microbenchmarks.

## Done when

- **host tests:** Upstream, `transport_test`, and `e2e` host suites pass with 0 failures (including new compute hazard-barrier and transport tests); `python3 tools/xnu-diff-audit.py --check` passes.
- **verified (driver):** `hm3dtest` passes all cases; per-CB `GetStatus` calls drop to 0 on normal completions; `SweetAccelerator` submit path holds each `SweetSurface*` once per submit; `visiontest` results remain bit-identical under hazard-driven compute WFI.
- **verified (userland):** Same-boot A/B shows measurable reduction in `backboardd` HakiosMetal/defer CPU share (`tsample` / `pa27 trace`) and/or `visiontest`/compute wall time, with equal-or-better `transition-bench.py` / `realuse-bench.py` pacing; >=5 min uptime with 0 panics or new CRASHes.

## Stop and report if

- Passing `zero = false` to `takeSlab()` exposes an uninitialized descriptor/constant slot (identify the caller and zero only its slice).
- Hazard-driven compute WFI causes non-bit-identical output on `visiontest` or CoreImage under `HM_HEAP_ALIAS=1` (keep a conservative alias barrier on heap-backed textures/buffers and report).

## Result log

- 2026-12-25 (audit): Created from `docs/gpu-driver-audit-2026-12.md` (Perf #5, #7–#10; Gap `G1.5`; line citations corrected per `#18`).
