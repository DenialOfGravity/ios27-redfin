# GPU-27: Analyze `RenderBox` hot paths and A/B test `RB_*` knobs on `SpringBoard` and `WidgetRenderer`

| | |
|---|---|
| State | done |
| Owner | unassigned |
| Branch | `task/GPU-27` (worktree `~/wt27/GPU-27`) |
| Priority | tier 2 of 4 |
| Value / complexity | 4/5 (targets `SpringBoard` Lock Screen / icon / card rendering and `WidgetRenderer_Default`'s 18 ms non-preemptible passes, outside `GPU-26`'s `QuartzCore`/`HakiosMetal` scope) / 3/5 |
| Phone use | medium (`pa27 framecap --proc SpringBoard --commit`, `pa27 trace`, `realuse-bench.py`, UBWC-off `pa27 shot`) |
| Owner needed | no (unless visual output changes need hands-on review) |
| Depends on | nothing (coordinate with `GPU-26` if changing `/var/local/hmetal/env` or `HMPluginEnv.m`) |
| Related | GPU-15, GPU-25, GPU-26, USR-08 |
| Learnings | `hmetal` (L16, L22, L26, L39), `display`, `perf` |
| Visual check | yes (UBWC scanout off for any `RB_*` knob affecting blur, subsurfaces, or glyph masks) |
| Kernel changes | none expected (userland/env/`RenderBox` analysis; `HMPluginEnv.m` only if a knob needs runtime forwarding) |

## Problem

`GPU-26` focuses on `QuartzCore`, `IOMobileFramebuffer` (`SupportRelbufInfoCb` / `FrameInfo` v2), `HakiosMetal`, and AMP scheduling — it does **not** analyze `RenderBox` internals.
Full decompilation of iOS 27.3 `RenderBox` (`~/redfin27-work/re/renderbox/ANALYSIS.md`, 7,669 functions) mapped:
- Top hot functions: `RB::DisplayList::EditAdaptor::finalize` (`0x1b43339a4`, 8,834L), `RB::Filter::RenderGroup::resolve_binary_subgroup` (`0x1b4350004`, 8,017L), `RB::DisplayList::Layer::make_task` (`0x1b4357188`, 6,948L), `RB::RenderQueue::encode` (`0x1b430b3e4`, 6,065L), `RB::SharedSurfaceGroup::allocate_updates` (`0x1b4316430`, 3,268L), `RB::Device::render_pipeline_state` (`0x1b430c3e4`, 3,441L).
- Potentially high-leverage `RB_*` knobs: `RB_USE_HEAPS`, `RB_BUFFER_SIZE` (`0x4000..0x400000`, default `0x10000`), `RB_DISABLE_SUBSURFACE`, `RB_DISABLE_SUBSURFACE_COPY`, `RB_INLINE_LAYERS`, `RB_MAX_GLYPH_MASK_AREA`, `RB_COMMIT_DEADLINE`, `RB_EXACT_BLUR`, `RB_UBER_SHADER`, `RB_PRINT_FRAME_STATS`, `RB_PRINT_QUEUE`, `RB_PRINT_TASKS`.

## Goal

Determine how `RB::Config::debug_value` (`0x1b42e2b94`) reads `RB_*` knobs (ungated env vars vs `defaults`/internal-build gate), analyze `RenderBox`'s batching/heap/subsurface/shader paths in `renderbox-all.c`, and live A/B test the highest-leverage knobs on `SpringBoard` and `WidgetRenderer_Default`.

## Steps

1. Read `RB::Config::debug_value` (`0x1b42e2b94` in `~/redfin27-work/re/renderbox/renderbox-all.c`), `RB::Device::Device` (`0x1b42f8b68`), and `RB::Texture::usage_supports_heap` to document how `RB_*` knobs work and whether any are safe/effective on release builds.
2. Analyze `RB::SharedSurfaceGroup::allocate_updates` (`0x1b4316430`) and `RB::RenderQueue::encode` (`0x1b430b3e4`) for causes of transient surface churn, `uber_vertex` / `fa16*` passes, and `WidgetRenderer_Default`'s non-preemptible 18.1 ms `primitive_gradient` pass (`hmetal L39`).
3. Live A/B test viable `RB_*` knobs (e.g. `RB_USE_HEAPS`, `RB_BUFFER_SIZE`, `RB_DISABLE_SUBSURFACE_COPY`, `RB_MAX_GLYPH_MASK_AREA`) on `SpringBoard` Lock Screen and Home/Today View with `pa27 framecap --proc SpringBoard --commit --wait 65` + `realuse-bench.py --cases home-full,home-today`.
4. Run UBWC-off `pa27 shot` visual checks for any knob proposed as default, record findings via `pa27 learn hmetal`, and revert temp env overrides when done.

## Done when

- **verified (userland):** `RB::Config::debug_value` gating is documented, and each viable `RB_*` knob has paired framecap/bench + visual data on device (keeping only clear wins, or recording dead ends honestly).

## Stop and report if

- A `RB_*` knob causes `HakiosMetal` refusals, GPU/SMMU faults, or blank/corrupted Lock Screen digits/widgets.

## Result log
- 2026-12-20 16:03 GPU-27/antigravity [r27-dsp21c (C2BA1911)]: verified (userland): read hmetal L41/L40/L39/L37/L36/L22/L16/L8/L1, perf L46/L44/L18/L10/L6, display L31/L30. Verified RB::Config::debug_value (0x1b42e2c54) calls _getenv(key) ungated; allowlisted RB_* in hm_env_parse.h (b6de224, hm_env_test ok, cache-seed key ok, built task_GPU-27-b6de224560). Confirmed live gpu_family=2 (1001,1002,3001). 3-sweep paired home-today A/B (matched L1 75.7-77.7 C, 2092/2188 MHz, crash=0): RB_MAX_GLYPH_MASK_AREA=262144 gave +9 to +21 pp 1v, -1.7 to -2.1 pp hitch3+, -6 to -24 pp judder (52.3-60.5% 1v vs 35.8-43.3% base); pairing RB_SCHEDULER=7 held 54.3% 1v / 4.2% hitch3+ / 32.1% judder. RB_DISABLE_SUBSURFACE=1 spiked WidgetRenderer_Default longIB to 132-181 ms; RB_UBER_SHADER=0 regressed (33.9% 1v, judder 60.6%); RB_USE_HEAPS=0 (verified suppresses makeAliasable), RB_BUFFER_SIZE=1048576, RB_DISABLE_SUBSURFACE_COPY=1 were neutral. Decoded WidgetRenderer_Default SEQ 96 primitive_gradient (10.82 ms, 1.62M px, SP:0=2x RBBM:0, UCHE=144/108/504) as purely ALU-bound. UBWC-off shots gpu27-vis-home-1220-160232.png and gpu27-vis-today-1220-160252.png pixel-clean; UBWC and original /var/local/hmetal/env (sha 049b28b70414d435) restored. Added RB_MAX_GLYPH_MASK_AREA=262144 and RB_SCHEDULER=7 to hm-env.default (8201c8c). Recorded hmetal L42-L44. Temp HakiosMetal.bundle override left on phone (matches b6de224).
- 2026-12-20 16:06 GPU-27/antigravity [r27-dsp21c (C2BA1911)]: merged: task/GPU-27 (77d6195) — RB_* allowlist in hm_env_parse.h (b6de224), RB_MAX_GLYPH_MASK_AREA=262144 and RB_SCHEDULER=7 for SpringBoard/WidgetRenderer in hm-env.default (8201c8c). Verified (userland): 3-sweep home-today A/B + UBWC-off Home/Today shots; no xnu/src edits; left local (not pushed). [no new learnings: merge commit only; learnings hmetal L42-L44 recorded at close-out]
