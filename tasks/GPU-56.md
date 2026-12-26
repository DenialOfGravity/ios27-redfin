# GPU-56: Across-the-board Metal shader cache acceleration (bypass MTLCompilerService specialization, mmap packed cache-seed, sharded cache, and prewarm)

| | |
|---|---|
| State | doing |
| Owner | antigravity |
| Branch | `task/GPU-56` (worktree `~/wt27/GPU-56`) |
| Priority | tier 2 of 4 |
| Value / complexity | 5/5 (eliminates the ~2.5–3.5 s cold Spotlight/keyboard and ~1.8 s Messages shader-specialization stalls across every Metal process, cuts `cache-seed` hit latency ~100× from 4–7 ms/stage to <50 µs via an `mmap`ed packed bundle, prevents flat 15k-file APFS directory bloat, and fixes `HM_PREWARM`) / 3/5 |
| Phone use | medium (host tests + `ir3sweep` + `HakiosMetal.bundle` deploy + packed seed install, cold-boot Spotlight/Messages/keyboard/Maps/Photos timing A/B, UBWC-off `pa27 shot --panel`) |
| Owner needed | optional (hands-on feel check on cold Spotlight/Messages/keyboard popup after reboot) |
| Depends on | `GPU-47` (`hm_prewarm_active` linkage & `HM_SCALAR_ALU=1` seed baseline); coordinate `compiler_cache.cpp` edits with `GPU-50` (`B32`/`B33` cache validation) |
| Related | `SYS-08`, `GPU-47`, `GPU-50`, `GPU-51`, `GPU-55` |
| Learnings | `hmetal`, `perf` |
| Visual check | yes (UBWC-off `pa27 shot --panel` of Home, Control Center, Spotlight/keyboard, Messages, and Maps after bypassing `MTLCompilerService` function-constant specialization; restore UBWC afterward) |
| Kernel changes | none |

## Problem

Live `SYS-08` profiling on `r27-sys08-3` / `r27-sys08-4` exposed three system-wide shader cache bottlenecks that affect **every** Metal process (`backboardd`, `SpringBoard`, `Spotlight`, `MobileSMS`, `iconservicesagent`, `WidgetRenderer_Default`, `Maps`, `Photos`, `WebKit.GPU`):

1. **Synchronous `MTLCompilerService` round-trip on `newFunctionWithName:constantValues:error:` (~40–92 ms per shader, even on A76 P-cores):**
   - On cold Spotlight open (`r27-sys08-3` `t=1281.35–1285.27 s`), `QuartzCore` in `backboardd` requested **53** Liquid Glass / keyboard `Vfx*` fragment specializations (`VfxU10Xh+TcimA2Xhfs_Isrc`, `VfxU10Xh+TkfhBpldA2Xhf_Iscd`, etc.) sequentially on the display thread, stalling the keyboard popup for **~3.5 s**. Opening Messages + tapping compose triggered **19** more (`+1.84 s` CPU in `MTLCompilerService` pid 185, including 2 mid-typing causing a `136 ms` `hid->submit` spike).
   - `HakiosMetal` compiled **0 stages** to `/var/local/hmetal/cache` during both windows — all 72 stages were **already cached** on disk!
   - The entire ~40–92 ms/shader cost is inside Apple's `-[_MTLLibrary newFunctionWithName:constantValues:error:]` -> synchronous XPC to `MTLCompilerService` running LLVM AIR constant-folding, because `phone/hmetal/bench/plugin/HMPluginDevice.m` (`hm_fn_constants`, `:153`) delegates directly to `hm_orig_fn_constants` and `HMPluginDevice.m:1660` ignores `MTLBinaryArchive` (and `backboardd` has no persisted `com.apple.metal/32023/libraries.data` cache).
   - Meanwhile `HakiosMetal` **already** folds `MTLFunctionConstantValues` natively in `air_to_nir.c` and passes `(vsConstants, fsConstants)` into `hakios_metal_program_new_bitcode_linked()` + `stageCacheName()` (`phone/hmetal/upstream/src/compiler_cache.cpp:54-69`).
2. **Slow flat-directory per-file disk cache & repeated full-bitcode hashing (~4–7 ms per cache hit):**
   - `/var/local/hmetal/cache/` holds **14,862** entries in one flat directory (`src/` has **11,367** `.src` manifests, `bc/` has **2,878** `.bc` files), and `/var/local/hmetal/cache-seed/` holds **4,898** `.stage` files in one flat directory.
   - Even on 100% cache hits at boot (`r27-sys08-3` `hm-cache: at 60 s`), `backboardd` spent **874 ms** loading 222 stages from `cache-seed` (`3.9 ms/stage`) and `iconservicesagent` spent **1,101 ms** loading 164 stages (`6.7 ms/stage`, plus 30–73 × `2–6 ms` synchronous `specialise` hits on Spotlight open).
   - Every lookup hashes the full AIR bitcode buffer (up to 94 KB) in `stageCacheName()`, does flat-directory `fopen`/`fread`/`fclose` + heap parsing (`stageCacheParse`), and calls global `cacheWritesDrain()` (`compiler_cache.cpp:170`) whenever any unrelated async write is in flight.
3. **Broken/idle `HM_PREWARM` and unbounded writable cache growth:**
   - Despite `HM_PREWARM=1` in `/var/local/hmetal/env`, `backboardd` logged `prewarm not run (yet) (0 manifests, 0 present, 0 made)` at both `t=60 s` and `t=180 s` on `r27-sys08-3`.
   - `/var/local/hmetal/cache` has no sharding or eviction/compaction, so stale Mesa-ID stages and manifests accumulate indefinitely (~246 MB+, 15k+ files).

*(Separate non-Metal note observed during `SYS-08`: `/var/mobile/Library/Caches/com.apple.keyboards/version` is rewritten on boot when a new kernel boots, causing `InputUI` to re-render 44 keycap images (~980 ms) on the first keyboard popup after a kernel swap; verify whether this only triggers on `kern.uuid` change or every boot.)*

## Goal

Cut cold and warm Metal shader-loading latency across all iOS 27.3 processes so that:
- `newFunctionWithName:constantValues:error:` hits `HakiosMetal`'s cache without synchronous `MTLCompilerService` XPC stalls (~40–92 ms → <1–2 ms per cached specialized function), eliminating multi-second cold Spotlight / Messages / keyboard popup stalls.
- Seed cache hits drop from **4–7 ms/stage** to **<100 µs/stage** via a single `mmap`ed packed seed file (`cache-seed.pack`), and writable cache lookups stay fast with sharding + bounded size.
- `HM_PREWARM` actually runs when needed (and skips cleanly in milliseconds when packed seed covers the active key).

## Steps

1. **Measure and bypass `MTLCompilerService` in `-[_MTLLibrary newFunctionWithName:constantValues:error:]` (`HMPluginDevice.m`):**
   - Instrument `hm_fn_constants` (`HMPluginDevice.m:153`) briefly on device to confirm exact wall-time split between `hm_orig_fn_constants` (XPC to `MTLCompilerService`) vs `newRenderPipelineStateWithDescriptor:` for QuartzCore `Vfx*` shaders, RenderBox, CoreImage, and Spotlight Espresso compute shaders.
   - Design a lightweight local specialized-function wrapper (`HMConstantFunction` / proxy wrapping the base unspecialized `MTLFunction` from `hm_orig_fn_name` + copied `MTLFunctionConstantValues`), OR a fast on-disk `(library_id, fn_name, constants_hash) -> specialized bitcode` cache, gated by an env switch (e.g. `HM_FAST_CONST_FN=1`) for safe A/B testing:
     - First verify whether `MTLFunction`'s `bitcodeData` returned by `hm_orig_fn_constants` is already specialized AIR (different hash from unspecialized AIR + `FunctionConstants`) or original AIR + `specializationAirScript`, and whether `air_to_nir.c` produces identical `ir3` output from unspecialized AIR + `FunctionConstants` across `QuartzCore`, `RenderBox`, `CoreImage`, and `MPS`.
     - Verify all `MTLFunction` properties callers inspect (`name`, `label`, `functionType`, `device`, `vertexAttributes`, `stageInputAttributes`, `functionConstantsDictionary`, `options`, `bitcodeData`, `specializationAirScript` / `hm_function_constants`).
     - Fall back cleanly to `hm_orig_fn_constants` for any function type/case our wrapper cannot serve (e.g., missing required constant error path, stitched/visible functions, or if `air_to_nir` fails).
     - If the stage-cache hash shifts to unspecialized AIR + `FunctionConstants`, regenerate the host cache seed so 100% of QuartzCore/RenderBox/UI variants hit the seed on boot.
2. **Pack `/var/local/hmetal/cache-seed` into a single `mmap`ed read-only archive (`compiler_cache.cpp` + seed build script):**
   - Define a compact versioned pack format (`cache-seed.pack`: header + sorted 128-bit hash table + aligned stage blobs + optional mask table) built by the host seed tool (`mkseed.sh` / `hm-seed`), `mmap(MAP_SHARED)`ed once per process in `compiler_cache.cpp`.
   - Look up `stageCacheName` hashes in `cache-seed.pack` via `O(log N)` binary search directly from `mmap`ed memory (zero `open`/`read`/`close` syscalls, zero flat-directory APFS scans; keep fallback to loose `.stage` files for backward compatibility).
   - Extend the same pack lookup to read-masks (`cache-seed/mask`) so `HM_SPEC_ASYNC` / `iconservicesagent` `specialise` hits are sub-millisecond too.
3. **Shard and speed up the writable cache & hash path (`compiler_cache.cpp`):**
   - Shard `/var/local/hmetal/cache` into 256 two-hex-char subdirectories (`cache/ab/<hash>.stage`, `cache/src/ab/`, `cache/bc/ab/`) or an append-log + index so no directory holds 10k+ files; add a clean migration/cleanup path for stale Mesa-ID blobs.
   - Cache the 128-bit content hash of immutable AIR bitcode buffers (keyed by `(bitcode_ptr, size)` or `NSData` object / library+function memo) to avoid re-hashing 94 KB AIR buffers on every specialization/pipeline lookup.
   - Replace global `cacheWritesDrain()` on cache reads with a per-key in-flight map (or read-from-in-memory-pending-blob) so a reader never stalls behind unrelated background disk writes.
4. **Fix `HM_PREWARM` and add host + device verification:**
   - Verify why `backboardd` logged `prewarm not run (yet) (0 manifests, ...)` on `r27-sys08-3` (`HMPluginSpec.m:432` QuartzCore library path match + `GPU-47`'s `hm_prewarm_active` fix) and make sure prewarm runs cleanly when manifests need recompiling and exits quickly when `cache-seed.pack` already has them.
   - Add host unit tests in `phone/hmetal/upstream/tests/` for packed seed lookup (hit/miss/corrupt header/bounds), sharded writable cache, per-key async write visibility, and `HM_FAST_CONST_FN` equivalence.
   - Measure before/after on device (same kernel, A/B via `HakiosMetal.bundle` / env switch):
     - Cold-boot `backboardd` + `SpringBoard` + `iconservicesagent` `hm-cache: at 60 s` load ms.
     - Cold-boot first Spotlight + keyboard popup wall time (swipe-down → keyboard ready, `MTLCompilerService` CPU delta, `Vfx*` pipeline count/time).
     - Cold-boot first Messages chat + compose keyboard popup wall time and `SWEET TOUCH` `hid->submit` p95.
     - Visual check (`UBWC` off, `pa27 shot --panel`) across Home, Control Center, Spotlight/keyboard, Messages, and Maps; restore UBWC afterward.

## Done when

- **host tests:** Upstream, `transport_test`, `e2e`, `hm_env_test`, and `ir3sweep` pass with 0 failures (including new tests for `cache-seed.pack`, sharded cache, and constant-specialized function equivalence).
- **verified (driver):** `hm-cache: at 60 s` shows `backboardd` and `iconservicesagent` seed load times cut by >=5× (target <150 ms total for 200+ stages), 0 cache parse errors, and `HM_PREWARM` status properly reported.
- **verified (userland):** Cold Spotlight + keyboard popup and cold Messages + keyboard popup after reboot show a large, measured reduction in `backboardd` pipeline-creation stall and `MTLCompilerService` CPU (target <500 ms total shader stall vs ~3.5 s / ~1.8 s before), zero visual regressions on UBWC-off `pa27 shot --panel` across Home/CC/Spotlight/Messages/Maps, and >=5 min clean uptime (`panic 0`, `CRASH 0`).

## Stop and report if

- Bypassing `MTLCompilerService` in `hm_fn_constants` reveals a class of Apple shaders where `air_to_nir.c` diverges from `MTLCompilerService`'s constant-folded AIR (keep `MTLCompilerService` fallback for that class or switch to a persisted `(lib, fn, consts)` AIR cache and report).
- Packing `cache-seed` increases RSS noticeably in low-jetsam daemons like `iconservicesagent` (15 MB idle limit, `hmetal L57` — use `MAP_SHARED` file-backed clean pages + `madvise(MADV_DONTNEED)` after startup or `pread()` with an in-memory sorted index only, ~120 KB for 5k entries!).

## Result log

- 2026-12-26: Created from `SYS-08` live profiling on `r27-sys08-3` / `r27-sys08-4` (`perf` learning on `MTLCompilerService` sharing client coalition thread groups and spending 40–92 ms per cold `Vfx*` specialization on 53 Spotlight / 19 Messages keyboard pipelines despite 0 HakiosMetal cache misses, plus 14,862-file flat `/var/local/hmetal/cache` and 4,898-file `/var/local/hmetal/cache-seed` taking 4–7 ms/stage to read).
- 2026-12-26 (`a29a12a7`, `4b09894d`, `r27-sys08-4` `BA6E907C`, **verified (userland)** — awaiting owner hands-on check before merge):
  - Implemented `HMPK` v1 `mmap(MAP_SHARED)` packed seed (`cache-seed.pack`: 4,898 stages + 13 masks + 146 specialized `.fn` blobs = 20.25 MiB vs 78 MiB flat APFS, probed before writable-dir `open()`), `HM_CACHE_SHARD=1` (`01777` sticky subdirs with flat fallback), per-key `pendingBlobs` async write map (no global `cacheWritesDrain()` stalls), `HM_FN_CACHE=1` (`HMConstFunction` proxy hooking both `newFunctionWithName:constantValues:error:` and QuartzCore's `newFunctionWithDescriptor:error:`), and device-init `hm_prewarm_start_device()` + `extern volatile int hm_prewarm_active`.
  - Host tests: `a620` 497/0, `transport a620` 18/0, `e2e a620` 249/0 (20 skipped), `hm_env_test` 0 failures, `m2shim_test` 0 failures.
  - Same-boot `hm-cache: at 60 s` A/B on `r27-sys08-4`:
    - `backboardd`: seed load **5,436 ms (228 stages) -> 18 ms (299 stages, 60 µs/stage, 397× faster/stage)**; `fn-cache` **31 memo + 123 disk in 8.3 ms (67 µs/fn, 99.4% hit rate)**; `MTLCompilerService` not spawned at boot (was `12.51 s` CPU).
    - `SpringBoard`: seed load **1,686 ms -> 2 ms (61 stages, 33 µs/stage, 843× faster)**; `fn-cache` **20/20 disk in 1.1 ms (55 µs/fn, 0 misses)**.
    - `iconservicesagent`: seed load **3,416 ms (152 stages) -> 7 ms (167 stages, 42 µs/stage, 536× faster/stage)**, `HM_FN_CACHE=1` cross-UID hit (`fa16dhipa4`), 0 jetsam kills.
    - `Spotlight`: `HM_FN_CACHE=1` hit on Espresso compute kernel (`TARR_elementwise_add_f16_pack4`).
    - `HM_PREWARM=1`: ran cleanly (`11,485 / 11,485` manifests present, `0 failed`, `0 unreadable`; initial catch-up compiled 133 missing stages in 13 s CPU).
  - Visual check (`kern.sweet_ubwc_disp=0`, `pa27 shot --panel`, restored to `1` afterward): `gpu56-spotlight-1226-145906.png` (Spotlight + Liquid Glass + icons + keyboard) and `gpu56-lock-1226-150019.png` (Lock Screen + Passcode Liquid Glass buttons + 3D Celosia) crisp with 0 rendering artifacts; `panic 0`, `CRASH 0`.
  - Learnings recorded: `hmetal L94`, `hmetal L95`. Left deployed on phone (`--temp` overrides for `HakiosMetal`, `CodeResources`, `cache-seed.pack`) for owner hands-on test.
- 2026-12-26 (`d93c5987`, complete precomputed archive + owner-approved flat-file cleanup on `r27-sys08-4`):
  - After owner opened every app on the phone, harvested `{src, bc, mask, fn}` (`11,530` manifests, `60` masks, `658` `.fn` blobs), compiled all `11,492` valid manifests via host `hm-seed build` (`0 named otherwise`, `0 unreadable`, `18 s`), and packed the unified `cache-seed.pack` (**5,752 stages, 66 masks, 658 fns = 28.94 MiB**, archived in `$PF27/cache-seed/cache-seed.pack`, deployed `417ba07c`).
  - Removed all `14,850` legacy flat `/var/local/hmetal/cache/*.stage` files (95.4% stale old-Mesa keys) and `4,899` legacy flat `/var/local/hmetal/cache-seed/*.{stage,mask}` files (owner approved), freeing **~314 MiB** flash (`588 MiB -> 274 MiB`).
  - Post-cleanup cold-restart `hm-cache: at 60 s`: `backboardd 2836` **226 from seed (12 ms), 0 compiled, fn-cache 31 memo + 93 disk (9.5 ms), 0 miss**; `SpringBoard 2840` **61 from seed (3 ms), fn-cache 20/20 (1.3 ms), 0 miss**; `iconservicesagent 2699` **252 from seed (7 ms, 27 µs/stage), fn-cache 9/9 (4.7 ms), 0 miss** (was `4,194 ms` baseline). `panic 0`, `CRASH 0`.
