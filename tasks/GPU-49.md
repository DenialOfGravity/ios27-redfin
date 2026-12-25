# GPU-49: Fix HakiosMetal runtime and plugin memory-safety, deadlock, and correctness bugs (B9-B27)

| | |
|---|---|
| State | todo |
| Owner | unassigned |
| Branch | `task/GPU-49` (worktree `~/wt27/GPU-49`) |
| Priority | tier 1 of 4 |
| Value / complexity | 5/5 (closes 6 Critical runtime deadlocks/UAFs/double-close/compute-corruption bugs plus High/Medium plugin & runtime correctness bugs across `HakiosMetal.bundle`) / 4/5 |
| Phone use | medium (host unit tests + `hm3dtest` + `HakiosMetal.bundle` deploy, UI/Maps/Photos/Safari smoke, UBWC-off `pa27 shot`) |
| Owner needed | no |
| Depends on | nothing (`B17` `hm_prewarm_active` header bug is in `GPU-47`; `B25` `framecap.cpp` is in `GPU-50`) |
| Related | `docs/gpu-driver-audit-2026-12.md`, `GPU-47`, `GPU-48`, `GPU-50`, `GPU-51` |
| Learnings | `hmetal`, `surface`, `perf` |
| Visual check | yes (UBWC-off `pa27 shot --panel` of Home, Control Center, Maps, and P010/HDR/YCbCr media playback; restore UBWC afterward) |
| Kernel changes | none |

## Problem

The 2026-12-25 code audit (`docs/gpu-driver-audit-2026-12.md`) verified 6 Critical runtime bugs and a broad set of High/Medium memory-safety, concurrency, and correctness bugs across `phone/hmetal/upstream/src/` and `phone/hmetal/bench/plugin/`:

### Critical runtime bugs (`phone/hmetal/upstream/src/`)
1. **`B19` [Critical | self-deadlock & race]:** `c_api_resources.cpp:299, 304, 332, 347, 373, 378, 406, 421, 445, 454`, `c_api_internal.hpp:244-279`, `c_api.cpp:349-362` — `set_purgeable(kPurgeNonVolatile)` and `liveBuf()`/`liveTex()` hold non-recursive `purge->m` across `newBuffer()`/`Texture::make()`. On GPU pool OOM, `runPoolPurgeHook()` -> `purgeVolatileOnly()` re-locks `p->m` (guaranteed self-deadlock), `volatileBufs`/`volatileTexs` never remove entries on `NonVolatile` and accumulate duplicates unboundedly, and `b->purge`/`b->buffer` mutate concurrently with lock-free reads.
2. **`B20` [Critical | UAF]:** `command.cpp:1948-1968` — `CommandQueue::waiter()` executes `cb->owner_.reset()` at `:1958` on a poisoned (timeout-without-reset) CB *before* `g.lock()` and `inFlight_.pop_front()` (`:1960-1962`); if `cb->owner_` was the last `shared_ptr<CommandQueue>`, `~CommandQueue()` destroys `this` inline before `:1960` (`if (*orphaned) return;` is only at `:1968`).
3. **`B21` [Critical | GEM handle double-close]:** `command.cpp:663-684` — `surfaceBuffer()` deleter handover race between an expiring `Buffer` B1 and a re-imported `Buffer` B2 sharing kernel handle `H` can call `kGemClose(H)` twice, closing an unrelated recycled handle.
4. **`B22` [Critical | GPU corruption / hang under default `HM_CS_BATCH`]:** `compute.cpp:548-552, 608, 620, 860-874, 891` — (a) batched dispatches set `tail=false` (omitting `CACHE_FLUSH_TS`) and `invalidateFirst=false` on dispatch 2+, letting CP read stale DRAM for indirect args/UBOs written via UCHE by dispatch 1; (b) `:862` compares `sharedBytes` *before* `o.packed` scaling (`:259`), so consecutive packed dispatches with the same program and larger pack factor skip re-emitting `SP_CS_CTRL_REG1.SHARED_SIZE` -> OOB local-memory corruption / GPU hang.
5. **`B23` [Critical | stale swizzle & data race]:** `texture.cpp:1166, 1222-1225`, `texture_codecs.cpp:304, 398, 838, 864` — `takeYcCopyFromPool()` returns a `Texture` with `sampledDescReady_ == true`; `xrCopyFor`, `xrDecodeReuse`, and `ycbcrCopyFor` overwrite `swizzle_[0..3]` without invalidating `sampledDescReady_`, and concurrent `sampledDescriptor()` calls race without synchronization.
6. **`B24` [Critical | P010 RGB corruption]:** `texture_codecs.cpp:818, 846, 1026-1044` vs `texture.cpp:1645` — `ycbcrCopyFor` and `ycbcrDecodeInto` check only `yc_.planes == 2`, misallocating 3-plane P010 RGB (format 505) as 8-bit NV12 `RGBA8Unorm`.

### High & Medium plugin / runtime bugs (`B9`–`B18`, `B26`–`B27`)
7. **`B9` & `B10` [High, fallback-only — downgraded from Critical]:** `HMPluginEncoders.m:2017-2145, 830`, `HMPluginResources.m:898-918, 967-972` — render encoder & indirect compute dispatch never call `hakiosBeginUseOn:` on fallback `_callerBytes` no-copy buffers; `_gpuInflight` only syncs on `0 -> 1`, runs `memcpy` lock-free across overlapping CBs, wedges permanently on uncommitted CBs, and `newTextureWithDescriptor:offset:bytesPerRow:` reads `_buffer` instead of `_callerBytes`. (Page-aligned zero-copy userptr is unaffected.)
8. **`B11` [High, startup-only race — downgraded from Critical]:** `HMPluginCommandBuffer.m:14-17, 33-36, 571-574` — `looked = YES` written before `ivar = hm_ivar(...)` without `dispatch_once`/atomics can skip `dispatch_semaphore_signal`, leaking queue slots to deadlock.
9. **`B13`–`B16` [High]:** `HakiosMetalHeap` `_used` never decrements on dealloc (`HMPluginResources.m:608-622, 730-738`); MRC `MTLLibrary` leak in `newLibraryWithSource:options:completionHandler:` (`HMPluginDevice.m:2151-2160`); unsynchronized `_shadowBase` UAF/double-free (`HMPluginResources.m:1340-1384, 1663-1735, 2091-2150`); CB handler ordering races, NULL `_cb` leak, and uncommitted CB retained-resource leaks (`HMPluginCommandBuffer.m:527, 645, 1302-1307, 2403-2469, 2612-2697, 2719-2727`, `HMPluginResources.m:1402-1413`).
10. **`B17` [High in `bench/plugin/`]:** `hm_refl_texture()` strips `"metal::"` after computing `head` (`HMPluginReflection.m:354-365`); `hm_script_constants` `HM_FITS` wraparound & unchecked `b[ft]` (`HMPluginDevice.m:1258-1315`); `newTextureViewWithPixelFormat:` truncates slices to `NSMakeRange(0, 1)` & omits `hm_surf_live` increment (`HMPluginResources.m:1071, 1214, 1787-1844, 2077`); parallel encoder NULL `sub`, no-op `setStencilStoreAction:`, and resolve targets missing shadow/writeback tracking (`HMPluginEncoders.m:2462-2548`, `HMPluginCommandBuffer.m:1275-1308`); `setScissorRects:count:` dropped when `_viewportCount <= 1` (`HMPluginEncoders.m:2126-2129`); dangling `UTF8String` & unpruned pointer-keyed program caches (`HMPluginSpec.m:338-365, 757-790`, `HMPluginEncoders.m:1770-1785`); diagnostic sampler `dladdr`/`pthread_from_mach_thread_np` under `thread_suspend` and unbounded `fp` walk (`HMPluginDevice.m:212-235`, `HMPluginTelemetry.m:1875-1910`, `HMPluginCommandBuffer.m:1922-1960`, `HMPluginEncoders.m:2000-2013`). *(Note: `B17` `hm_prewarm_active` is in `GPU-47`; `B17` upstream `phone/hmetal/upstream/plugin/HakiosMetal.m` is downgraded to Low as not deployed on iOS 27.3.)*
11. **`B26` [High runtime]:** `cb_dispatch_indirect`/`cb_set_indirect` bypassing `liveBuf()` & unchecked `liveBuf()`/`liveTex()` NULL derefs (`c_api.cpp:702, 725, 751, 794, 999, 1259, 1282`, `c_api_resources.cpp:738, 748, 1156, 1170, 1188`); missing `markPosted(cb)`, undrained `cb_append(cb, other)`, and non-atomic `st.quit` (`c_api.cpp:263, 693-795, 804-903, 989-996, 1271-1277, 2064, 2170, 2201, 2236, 2274, 2280`); unlocked `xrCopy_[slot]` vs `dropIdleDecodedCopies()` (`texture_codecs.cpp:284-312, 899-907`) and `xrRenderView`/`xrSampleView` UAF/ABA (`:171-197`); `HM_REUSE` dropping non-idempotent `fbRead` passes & >16-target passes (`reuse.cpp:190, 223, 344, 542-565, 596`); `keepPassAlive` omitting `pass->stencil` (`c_api.cpp:1848-1869`); `decodePvrtc()` non-PoT over-read (`texture.cpp:874-886, 924`) & compute framecap immediates over-read (`compute.cpp:981-989`); `Texture::view()` dropping `swizzle_`/`surfaceW_`/`surfaceH_` (`texture.cpp:1766-1870`); `packedKernel()` missing `!doubleThreadsize && !hasBarrier` check (`c_api.cpp:1175-1198, 1231`); `recoverAfterReset` double-execution risk when `HM_FAULTS_AT_COMMIT=0` (`command.cpp:1630, 1673-1715`).
12. **`B18` & `B27` [Medium] + `B12` [Low legacy]:** Plugin blit `bytesPerRow==0`/compressed `copyFromTexture:toBuffer:`/shift UB (`HMPluginEncoders.m:165, 201-310, 354-375, 420-455`), `HakiosMetalArgumentEncoder` bounds & `Half*x*` (`HMPluginResources.m:286-360, 456-475`), arena wrap/dealloc wait & MSAA stencil resolve slice (`HMPluginCommandBuffer.m:479-495, 587-595, 943-956`), `hakiosTransposedTexture` atomics (`HMPluginResources.m:1299-1326`), telemetry races & swapped `PassKind` labels (`HMPluginTelemetry.m:135-160, 1135-1155, 1391`), reflection/spec bounds (`HMPluginReflection.m:466`, `HMPluginSpec.m:56-160`); runtime resource-ID/address registry, `TILE6_3` linear access & `slicesFit` wrap, failed OOM purge state, YCbCr inline sampler pointers, `gXrLock` lock scope (`c_api_resources.cpp`, `texture.cpp`, `c_api.cpp`, `texture_codecs.cpp`); remove/gate legacy `HM_LUMA_KNOB` raw pointer deref (`B12`, Low — `HMPluginEnv.m:195-200`, `HMPluginEncoders.m:1938-1945`).

## Goal

Fix every Critical and High memory-safety, deadlock, handle-lifetime, and correctness bug in the HakiosMetal runtime and iOS 27.3 plugin (`B9`–`B24`, `B26`–`B27`), backed by host unit tests and device verification.

## Steps

1. **Fix Critical runtime bugs (`B19`–`B24`):**
   - `B19`: Release `purge->m` before invoking `newBuffer()`/`Texture::make()`, remove entries from `volatileBufs`/`volatileTexs` on `NonVolatile` (deduplicating on `Volatile`), and make `b->purge`/`b->buffer` access race-free.
   - `B20`: Move `cb->owner_.reset()` *after* `inFlight_.pop_front()` and the `*orphaned` check (keep a local `shared_ptr<CommandQueue>` alive across the loop iteration).
   - `B21`: Hold/compare the owning `Buffer` identity under `gSurfaceLock` (or atomic refcount handover) so only the active owner calls `kGemClose(H)`.
   - `B22`: Emit `CACHE_FLUSH_TS` / invalidate when a batched dispatch writes indirect/UBO buffers read by a subsequent dispatch, and compare post-pack `sharedBytes` before setting `skipProgram = true`.
   - `B23` & `B24`: Clear `sampledDescReady_` whenever `swizzle_` changes and guard `sampledDescriptor()` with a mutex/atomic; handle `yc_.planes == 3` in `ycbcrCopyFor`/`ycbcrDecodeInto` as P010.
2. **Fix High runtime bugs (`B26`) and Medium runtime bugs (`B27`):**
   - Route `cb_dispatch_indirect`/`cb_set_indirect` through `liveBuf()`, add NULL checks on `liveBuf()`/`liveTex()`, add missing `markPosted(cb)` & `cb_append` drain & atomic `st.quit`.
   - Synchronize `xrCopy_` and fix `xrRenderView`/`xrSampleView` lifetime/ABA, fix `HM_REUSE` `fbRead` and >16-target checks, retain `pass->stencil` in `keepPassAlive`, fix `decodePvrtc()` and framecap immediates bounds, preserve `swizzle_`/`surfaceW_`/`surfaceH_` in `Texture::view()`, add `!doubleThreadsize && !hasBarrier` to `packedKernel()`, and harden `recoverAfterReset`.
   - Address `B27` registry/wrap/`TILE6_3`/lock-scope issues.
3. **Fix High plugin bugs (`B9`–`B11`, `B13`–`B17`) and Medium/Low plugin cleanup (`B18`, `B12`):**
   - `B9`–`B10`: Call `hakiosBeginUseOn:` in render & indirect-compute encoders; serialize fallback `_callerBytes` sync properly with per-CB completion tracking and uncommitted-CB cleanup; fix `newTextureWithDescriptor:offset:bytesPerRow:`.
   - `B11`: Replace `looked = YES` races with `dispatch_once`.
   - `B13`–`B16`: Decrement `HakiosMetalHeap._used` on dealloc, release `MTLLibrary` in `newLibraryWithSource:options:completionHandler:`, synchronize `_shadowBase`, and fix CB handler ordering / NULL `_cb` / uncommitted-CB retention leaks.
   - `B17` & `B18` & `B12`: Fix reflection `"metal::"` prefix, `HM_FITS` bounds, texture-view slices & `hm_surf_live`, parallel encoder & resolve tracking, `setScissorRects:count:`, `hm_ca_info_of` lifetime & program-cache pruning, diagnostic sampler safety, `B18` edge cases, and remove/guard legacy `HM_LUMA_KNOB` (`B12`). (Optionally fix Low unbuilt `upstream/plugin/HakiosMetal.m` items in a separate commit.)
4. **Tests & device verification:**
   - Add host unit tests in `phone/hmetal/upstream/tests/` and `phone/hmetal/redfin/tests/` covering `B19` (OOM re-materialization), `B20` (poisoned CB queue teardown), `B21` (surface handover), `B22` (packed `SHARED_SIZE` & batched indirect dispatch), `B23` (pooled swizzle invalidation), `B24` (3-plane P010), and `B26` (`HM_REUSE` `fbRead` / `Texture::view` swizzle).
   - Build and deploy `HakiosMetal.bundle`, run `hm3dtest` and UI/Maps/Photos/Safari/P010 media smoke tests, and run UBWC-off `pa27 shot --panel`.

## Done when

- **host tests:** Upstream, `transport_test`, and `e2e` host suites pass with 0 failures, including new regression tests for `B19`–`B24` and `B26`.
- **verified (driver):** `hm3dtest` passes all cases on the device; `HM_CS_BATCH=1` packed-dispatch and indirect-dispatch cases pass with 0 hangs/faults.
- **verified (userland):** Home, Control Center, Maps, Photos/Vision, Safari, and YCbCr/P010 playback render cleanly; UBWC-off `pa27 shot --panel` shows 0 visual regressions (UBWC restored afterward); >=5 min uptime with 0 panics or new CRASHes.

## Stop and report if

- Fixing `B22` (`HM_CS_BATCH` flush/invalidate) regresses `visiontest` `ClassifyImage` or `GenerateForegroundInstanceMask` runtime noticeably (report the delta and coordinate hazard scoping with `GPU-51`).
- Any `B16`/`B17` plugin change alters `backboardd` or `SpringBoard` CB completion timing in `transition-bench.py`.

## Result log

- 2026-12-25 (audit): Created from `docs/gpu-driver-audit-2026-12.md` (Bugs `B9`–`B24`, `B26`–`B27`; `B9`–`B11` downgraded to High and `B12`/`B17-upstream` to Low per `#25`).
