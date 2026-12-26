# GPU-29: HakiosMetal scratch-clear/fetch audit, arcturus draw-state grouping, and spare GPU buffers

| | |
|---|---|
| State | done |
| Owner | unassigned |
| Branch | `task/GPU-29` (worktree `~/wt27/GPU-29`) |
| Priority | tier 2 of 4 |
| Value / complexity | 3/5 (optional follow-ups spun off from `GPU-26` after Stages 0–3, `HakiosMetal`, Clock 1 Hz, `RelbufInfo` type 7, and `CA_DISABLE_THROTTLE=1` + `FrameInfo` v2 landed on `r27-170`) / 3/5 |
| Phone use | medium (`pa27 framecap`, `realuse-bench.py`, `sweet-trace.py --pace`, UBWC-off `pa27 shot`) |
| Owner needed | no (unless visual/feel confirmation is requested after a pixel change) |
| Depends on | GPU-26 (merged at `779ebd3`) |
| Related | GPU-26, GPU-24, GPU-25 |
| Learnings | `hmetal`, `display`, `perf` |
| Visual check | yes (UBWC scanout OFF `pa27 shot` required for scissored scratch-clear clipping, `HM_FETCH_ORDER=3` fixes, `CA_VIBRANT_CLAMP_LIMIT`, and `arcturus` draw-state grouping; always toggle `HM_UBWC_DISPLAY` and `kern.sweet_ubwc_disp` together around `sweetctl render`, and restore ON before benchmarking) |
| Kernel changes | optional (`SweetAccelerator` / GPU BO pool only if Step 3 is triggered) |

## Problem

Three optional, evidence-gated items were spun off when closing `GPU-26` (`779ebd3`, verified on `r27-170`):

1. **Scissored Liquid Glass scratch-clear & multi-attachment fetch audit (`iDroid` `#2496` Part 2, `#3375`):**
   - `phone/hmetal/upstream/src/{render.cpp,render_encode.cpp}` (`HM_CLEAR_DCE=2` at lines 2081, 2389, 4127; render area at line 1271) may leave full-target clears on sysmem passes where a discarded scratch color attachment is drawn only under a tight scissor union.
   - `HM_FETCH_ORDER=3` (`render.cpp:2222`) has not been audited against `#3375`'s stale color-1 hazard (fetch reading color 0 while writing color 1, then fetching both without a barrier).
   - Light-mode Settings Back-button press highlight may benefit from `CA_VIBRANT_CLAMP_LIMIT=1` (via `HMPluginEnv.m`).
2. **`arcturus` draw-state grouping (`~/ref/hakios-xnu-kernel/graphics/arcturus/src/render.cpp:3297-3455`):**
   - `phone/hmetal/upstream/src/render.cpp` lacks `arcturus`'s compact 8-byte `Mirror` (`{value, gen}`), raw-slab `groupWords()` (eliminating `shared_ptr` refcount atomics after WC writes), and per-pass `StaticGroup` caching. Only worth porting if `backboardd` `def_on` still limits `cc` or `switcher` after `GPU-26`.
3. **Bounded spare large GPU buffers (`~/ref/hakios-xnu-kernel/drivers/iokit/BoardGPU.cpp:656-720`, commit `e0a081a`):**
   - Only implement (tightly capped at 32–48 MiB with immediate jetsam/pressure drain, given Pixel 5's `mem_free_mb` headroom) if `gem-new` allocation stalls still appear in traces.

Note: `state/redfin.toml` has pre-existing duplicate keys at lines 130/133 (`kern.sweet_edge_p_pin`, `kern.sweet_bg_gpu_yield`) that were left untouched during `GPU-26`; clean up separately when convenient.

## Goal

Audit the remaining `HakiosMetal` clear/fetch/draw-state paths and only land changes backed by `pa27 framecap` / `sweet-trace.py` / `realuse-bench.py` evidence with zero visual regressions.

## Steps

1. Start with `pa27 start GPU-29 --agent <you>` from `~/wt27/GPU-29` and read `pa27 learnings --task GPU-29`.
2. **Scissored scratch-clear & `#3375` fetch audit:**
   - Capture `pa27 framecap` on `cc` and `home-applib` to check whether sysmem passes with a discarded scratch color attachment + tight scissor union still emit full-frame clears; if so, clip scratch clears to tile-aligned scissor union under `#2496`'s safety guards (`samples == 1`, no depth/stencil/resolves, retained colors load, scratch discarded).
   - Audit `HM_FETCH_ORDER=3` (`render.cpp:2222`) for `#3375`'s stale color-1 hazard; inspect light-mode Settings Back-button press highlight and test `CA_VIBRANT_CLAMP_LIMIT=1` in `HMPluginEnv.m` if washed out.
   - Mandatory UBWC-off `pa27 shot` visual check on Today View, App Library corners, CC, popovers, and Settings Back press (light + dark), then restore UBWC ON and run paired `pa27 framecap` + `realuse-bench.py`.
3. **`arcturus` draw-state grouping (conditional on `def_on`):**
   - Measure `def_on` p50/p90 and `start->submit` on `cc` and `switcher` via `sweet-trace.py --pace`; if still limiting, port `Mirror`, raw-slab `groupWords()`, and `StaticGroup` from `~/ref/hakios-xnu-kernel/graphics/arcturus/src/render.cpp:3297-3455` into `phone/hmetal/upstream/src/render.cpp`, pass full host `fake_gpu` tests, UBWC-off `pa27 shot`, and paired `realuse-bench.py`.
4. **Bounded spare large GPU buffers (conditional on `gem-new` stalls):**
   - Only if `gem-new` allocation stalls appear in traces, prototype a 32–48 MiB bounded spare pool with pressure drain.

## Done when

- **verified (userland):** Each kept `HakiosMetal` change passes host `fake_gpu` tests, UBWC-off `pa27 shot` checks with zero artifacts across Home/Today/App Library/Switcher/CC/Settings (light + dark), and paired UBWC-ON `realuse-bench.py` / `pa27 framecap` checks.
- **verified (driver):** Any conditional Step 3/4 decision is backed by a `sweet-trace.py` measurement (or explicitly skipped with the measurement recorded).

## Stop and report if

- Any scissored clear or `HM_FETCH_ORDER=3` edit produces pixel glitches, black regions, or SMMU faults: revert immediately and report with screenshots.
- `mem_free_mb` drops under sustained use if testing Step 4 spare GPU buffers.

## Result log

- 2026-12-20 13:59 GPU-26/antigravity: Spun off from `GPU-26` (items 10, 11, 13) when merging and closing `GPU-26` at `779ebd3` (`r27-170`).
- 2026-12-20 18:02 GPU-29/antigravity [r27-tel05 (1AE9F287)]: merged: task/GPU-29 (461497f -> 1ad1c7f): read hmetal L23/L24/L27/L39; verified (driver) HM_FETCH_ORDER=3 safe against iDroid #3375 + added regression test (463 tests, 0 failed checks); verified CA_VIBRANT_CLAMP_LIMIT is QuartzCore float_values[76]; skipped arcturus draw-state grouping (cc GPU-bound at 10.36 ms/IB, max 12.46 ms, 0% little-core) and spare GPU buffer pool (no gem-new stalls, ~110 MB mem_free_mb headroom). Recorded hmetal learning.
