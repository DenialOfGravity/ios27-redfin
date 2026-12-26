# GPU-21: HakiosMetal/Mesa ABI hygiene, Turnip clock fix (M23), patch cleanup, and host test gaps

| | |
|---|---|
| State | done |
| Owner | unassigned |
| Branch | `task/GPU-21` (worktree `~/wt27/GPU-21`) |
| Priority | tier 3 of 4 |
| Value / complexity | 3/5 (closes the confirmed Mesa 25.0.7 Turnip `timeline_cond` clock bug before Vulkan is ever enabled, addresses `NativeAdrenoABI.h` drift and `ir3-ra-compress-retry.patch` type assumptions, cleans stale Darwin patch/comment debt, and closes host test gaps with no phone contention) / 2/5 |
| Phone use | none (host-only builds and unit tests; no kernel boot or deploy required) |
| Owner needed | no |
| Depends on | nothing (`GPU-19` touches `native_adreno_transport.cpp` and `render_test.cpp`; coordinate or rebase after `GPU-19` merges) |
| Related | GPU-14, GPU-15, GPU-16, GPU-17, GPU-19 |
| Learnings | `hmetal`, `surface`, `tooling` |
| Visual check | no |
| Kernel changes | none (userland/host only: `phone/hmetal/redfin/`, `phone/hmetal/mesa/`, `phone/hmetal/upstream/src/framecap.cpp`, `phone/hmetal/upstream/tests/`) |

## Problem

Follow-up hygiene, latent bug, and test-coverage items from `~/redfin27-scratch/gpu-audit-report.md` (re-verified against `main` `fd70420`) that were left out of `GPU-19`:

1. **`turnip-darwin.patch` `timeline_cond` clock mismatch (Audit M23 — Medium, inactive in `build-mesa.sh`):**
   - `phone/hmetal/mesa/turnip-darwin.patch` omits `pthread_condattr_setclock(&condattr, CLOCK_MONOTONIC)` on `__APPLE__` in Mesa 25.0.7's `tu_device.cc:2728-2737`, leaving `device->timeline_cond` on Darwin's `CLOCK_REALTIME`.
   - `tu_knl_drm.cc:278, 349-362` (`tu_timeline_sync_wait()`, wired via `tu_knl_drm_msm.cc:1108`) passes monotonic `abs_timeout_ns` (from `os_time_get_nano()` via `timespec_get(&ts, TIME_MONOTONIC)`) directly into `abstime.tv_sec`, causing immediate `ETIMEDOUT` spin if Turnip is built on Darwin and hits a wait-before-submit timeline semaphore. (Currently unbuilt because `phone/hmetal/mesa/build-mesa.sh:58` passes `-Dvulkan-drivers=`.)
   - The patch also passes `-Wl,-undefined,dynamic_lookup` (`turnip-darwin.patch:37`), allowing silent `NULL` weak symbols (document or verify why each symbol is intentionally weak).
2. **`NativeAdrenoABI.h` drift and stale `native_adreno_transport.hpp` comments:**
   - `phone/hmetal/redfin/native_adreno_transport.cpp:195-201` defines `kSubmitKernelCoherent` (`4u`), `kMapKernelCoherent` (`1u`), and `struct BoMapReply2` privately without exporting them or adding `static_assert` layout checks in `phone/hmetal/redfin/NativeAdrenoABI.h`.
   - `phone/hmetal/redfin/native_adreno_transport.hpp:2, 12-18, 45-47` still references `phone/turnip/NativeAdrenoABI.h`, claims "does every one every time" (contradicting seed-skip, `HM_FLUSH_AFTER=lazy`, and `kcoh`), and hardcodes `kMaxFrequencyHz = 625000000` (check whether ABI v1 or comments should clarify the fixed cap).
3. **`ir3-ra-compress-retry.patch` type/lifetime hygiene and scratch drift:**
   - `phone/hmetal/mesa/ir3-ra-compress-retry.patch:222-227, 240-244` saves `def->merge_set->preferred_reg` into `uint16_t *saved_pref` assuming `physreg_t` is `uint16_t`.
   - `ctx->dry_def_physreg` (`L230-231`) and `saved_pref` stay allocated on `ctx` until `ralloc_free(ctx)` (and the committed patch omits `GPU14_DRY_NO_BUMP` present in `~/redfin27-scratch/GPU-14/ra_retry/ir3_ra.c:2777`).
4. **`freedreno-darwin.patch` hygiene:**
   - `phone/hmetal/mesa/freedreno-darwin.patch:252` contains a stray localized diff line (`Только в b2/src/gallium/frontends/osmesa: osmesa.c.orig`).
   - `osmesa_st_validate_egl_image()` (`L234-237`) unconditionally returns `true`.
   - `osmesa_surface_resource()` (`L335`) checks `s.planes != 0` via `hakios_drm_surface()` (distinct from `native_adreno_transport.cpp:565` mapping `0 -> 1`; confirm `hakios_drm_surface()`'s contract before changing).
5. **`framecap.cpp` silent `strtol()` fallback:**
   - `phone/hmetal/upstream/src/framecap.cpp:419` parses multi-part trigger frame counts (`proc:frames:...`) with `strtol(framesStr.c_str(), nullptr, 10)` instead of checking `endptr` like `L405`.
6. **Host test gaps (`c_api_test.cpp`, `render_test.cpp`):**
   - `phone/hmetal/upstream/tests/c_api_test.cpp:1311` (`c_api_gpu15_specialize_vs_toggle`) only tests a small VS (<1,024 words), not an actual specialized VS path.
   - `phone/hmetal/upstream/tests/render_test.cpp:10586` (`gpu15_cold_rgba16f_fbread_and_r16float_gmem_toggles`) does not assert pixel readback. (Also confirm after `GPU-19` merges whether `gpu16_gmem_cull_deadfill_cleardce_and_ml_isolation` at `L10690` gained `HM_GMEM_ISOLATE_ML=2` + `HM_MEMLESS=0` and non-16-aligned UBWC coverage; add any missing case.)

*(Note: Audit minor `render_encode.cpp` `gmemClearWords()` for `FMT6_16_FLOAT` is already clean at `L3373-3374` — `out[0..3]` are zeroed at entry. `H2` `isPureNonDerivAlu()` was already resolved as not-a-bug in `GPU-19` (`64bfe77`/`bc4b445`).)*

## Goal

Close M23, clean up ABI/patch/comment drift, tighten `framecap.cpp` trigger parsing, and fill the remaining HakiosMetal host test gaps — all cleanly on the host without touching the phone or altering runtime shader cache keys.

## Steps

1. **Commit 1 — `NativeAdrenoABI.h` & `framecap.cpp` (`phone/hmetal/redfin/`, `phone/hmetal/upstream/src/framecap.cpp`):**
   - Move `NativeAdrenoAbiSubmitKernelCoherent` (`4u`), `NativeAdrenoAbiMapKernelCoherent` (`1u`), and `struct NativeAdrenoAbiBoMapReply2` into `NativeAdrenoABI.h` with `static_assert(sizeof(...) == 16, ...)`, and reference them from `native_adreno_transport.cpp:195-201, 502-513, 880, 895`.
   - Refresh stale comments in `native_adreno_transport.hpp:2, 12-18, 45-47` to match current `NativeAdrenoABI.h` location, `kcoh`/`HM_FLUSH_AFTER=lazy` behavior, and the `kMaxFrequencyHz` assumption.
   - In `framecap.cpp:419`, pass `&stop` to `strtol()` and reject/warn on non-numeric or out-of-range tokens, matching `L405`.
   - Check `fbReadSinkEligible()` (`compiler.cpp:668`) only to confirm whether a comment noting the raw-bitcode scan limitation is sufficient (do **not** change cache-key logic here).
2. **Commit 2 — Mesa Darwin patches (`phone/hmetal/mesa/`):**
   - In `turnip-darwin.patch`, add the `#ifdef __APPLE__` relative `CLOCK_MONOTONIC` → `CLOCK_REALTIME` deadline conversion in `tu_knl_drm.cc:349-356` (matching `tu_knl_darwin.cc:719-733` in the newer `redfin-build` Mesa tree: `relative = abs_timeout_ns - os_time_get_nano()`, added to `clock_gettime(CLOCK_REALTIME, &abstime)`). Leave `-Dvulkan-drivers=` unchanged in `build-mesa.sh`. Add a brief note explaining `-Wl,-undefined,dynamic_lookup` or check whether it can be narrowed.
   - In `ir3-ra-compress-retry.patch`, replace `uint16_t` in `saved_pref` with `physreg_t` (or add `_Static_assert(sizeof(physreg_t) == sizeof(uint16_t))`), free temporary `saved_pref` / `dry_def_physreg` arrays after the dry run with `ralloc_free()`, and decide whether to drop or keep the note on scratch-only `GPU14_DRY_NO_BUMP`.
   - In `freedreno-darwin.patch`, remove the stray `osmesa.c.orig` line (`L252`), verify `hakios_drm_surface()`'s `s.planes` contract before touching `L335`, and document (or validate) `osmesa_st_validate_egl_image()` (`L234-237`).
   - Re-verify patch application cleanly via `phone/hmetal/mesa/build-mesa.sh` (`git apply --check` / Mesa 25.0.7 build).
3. **Commit 3 — Host unit test gaps (`phone/hmetal/upstream/tests/`):**
   - Add a `>= 1,024`-word VS test (or synthetic/existing larger VS fixture) in `c_api_test.cpp` verifying actual `HM_VS_SPEC=0/1` specialization behavior and cache-key preservation.
   - Add pixel readback assertions to `gpu15_cold_rgba16f_fbread_and_r16float_gmem_toggles` (`render_test.cpp:10586`).
   - Rebase onto post-`GPU-19` `main` and verify whether `HM_GMEM_ISOLATE_ML=2` + `HM_MEMLESS=0` and non-16-aligned UBWC `c0GmemClear`/`inside` cases are already covered; add only what is still missing.
   - Run host test suite restricted to A620 (`HMETAL_TEST_CHIPS=a620`) plus `framecap` trigger parsing unit tests if present.

## Done when

- **verified (driver):**
  - `phone/hmetal/mesa/build-mesa.sh` applies all patches cleanly and builds Mesa 25.0.7 with no new warnings (confirming `MANIFEST.txt` / patch list matches).
  - Host `hakios-metal` unit tests pass with `HMETAL_TEST_CHIPS=a620` (0 failures), including the new >1,024-word VS specialization check and `GPU-15` pixel readback assertions.
  - No `HakiosMetal.bundle` runtime behavior or persistent stage-cache key changes (unless an explicit bug is uncovered during patch verification).

## Stop and report if

- Modifying `ir3-ra-compress-retry.patch` changes generated A620 shader words or invalidates the format-8 stage cache seed (`hmetal-cache-seed.tgz`).
- `turnip-darwin.patch` fails to apply cleanly against Mesa 25.0.7 or requires pulling in unrelated Vulkan build changes.
- Rebase onto `task/GPU-19` shows conflicting changes in `native_adreno_transport.cpp` or `render_test.cpp` (wait for `GPU-19` merge first).

## Result log
- 2026-12-19 04:51 GPU-21/gemini [r27-152 (3DAA9E6E)]: Read hmetal L11/L19/L21-L30, surface L1-L2, tooling L30-L31. merged: task/GPU-21 (5fb5912) into main. Exported NativeAdrenoAbiMapKernelCoherent/SubmitKernelCoherent/BoMapReply2 with static_asserts in NativeAdrenoABI.h, updated native_adreno_transport.{hpp,cpp} & fake_native_adreno.cpp, tightened framecap.cpp trigger parsing, documented compiler.cpp fbReadSinkEligible(), fixed Turnip timeline_cond CLOCK_MONOTONIC->CLOCK_REALTIME (M23) in turnip-darwin.patch, switched ir3-ra-compress-retry.patch saved_pref to physreg_t + ralloc_free(), cleaned freedreno-darwin.patch, and added >=1024-word VS specialization, GPU-15 RGBA16Float/R16Float pixel readback, and framecap invalid-trigger host tests. Verified (driver): build-mesa.sh host+ios clean (0 warnings in ir3_ra.c), gen-fixtures.sh 59/59 A620 fixtures bit-identical (0 B diff), MESA=1 CHIP=a620 host tests 463/463 pass + redfin transport 18/18 + e2e 229/229 pass (0 failures); host-only task (no phone deploy, live HakiosMetal.bundle and format-8 seed untouched; next hmetal-mesa bundle deploy will need mkseed.sh compile due to MESA_ID hashing *.patch). Not pushed.
