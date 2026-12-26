# GPU-47: Reconcile /var/local/hmetal/env drift (CA_DISABLE_THROTTLE=1, RB_*), enable HM_SCALAR_ALU=1, fix hm_prewarm_active header bug, and clean stale GPU learnings

| | |
|---|---|
| State | todo |
| Owner | unassigned |
| Branch | `task/GPU-47` (worktree `~/wt27/GPU-47`) |
| Priority | tier 1 of 4 |
| Value / complexity | 5/5 (restores missing `CA_DISABLE_THROTTLE=1` required by default `sweet_frame_info=51`, restores `RB_*` glyph/scheduler wins, enables silicon-verified `HM_SCALAR_ALU` -9.8% vibrant CC cost, fixes broken `hm_prewarm_active` linkage, and cleans 4 contradicted + ~40 stale GPU learnings) / 1/5 |
| Phone use | light (deploy reconciled `/var/local/hmetal/env` and `HakiosMetal.bundle` + cache-seed rebuild for `HM_SCALAR_ALU`, short `transition-bench.py` / `realuse-bench.py` A/B, UBWC-off `pa27 shot`) |
| Owner needed | no |
| Depends on | nothing |
| Related | `docs/gpu-driver-audit-2026-12.md`, `GPU-17`, `GPU-26`, `GPU-27`, `DSP-18` |
| Learnings | `hmetal`, `display`, `perf`, `power`, `surface` |
| Visual check | yes (UBWC-off `pa27 shot` of Control Center, Home, and Lock Screen after enabling `HM_SCALAR_ALU=1`; restore UBWC afterward) |
| Kernel changes | comment-only cleanup in `xnu/src/iokit/Kernel/arm/SweetFramebuffer.cpp:2179` (no functional kernel change) |

## Problem

The 2026-12-25 Metal GPU driver audit (`docs/gpu-driver-audit-2026-12.md`) found high-impact configuration drift, an already-verified shader optimization left off, a broken header variable, a stale kernel comment, and ~44 unmarked contradicted/stale learnings:

1. **`state/redfin.toml` vs `phone/hmetal/bench/hm-env.default` drift (Perf #1 — P0):**
   - `xnu/src/iokit/Kernel/arm/SweetFramebuffer.cpp:3934-3936` defaults `kern.sweet_frame_info = 51` and `kern.sweet_frame_info_shift_us = 2500` ("paired with `CA_DISABLE_THROTTLE=1`"), and `state/redfin.toml` does not override `kern.sweet_frame_info`.
   - Yet `state/redfin.toml:644-712` **omits `backboardd:CA_DISABLE_THROTTLE=1`** as well as `GPU-27`'s `SpringBoard,WidgetRenderer_Default:RB_MAX_GLYPH_MASK_AREA=262144` and `RB_SCHEDULER=7` (all three are present in `phone/hmetal/bench/hm-env.default:37, 60-61`). Per `docs/learnings/display.md` L28, running `sweet_frame_info=51, shift_us=2500` without `OPT[216]` (`CA_DISABLE_THROTTLE=1`) regressed `transition-bench` (`hitch3+ 2.9% -> 4.7%`, `4+v 1.8% -> 3.3%`, `p95max 55.6 -> 66.8 ms`), whereas with `OPT[216]=1` it beat `fi=49` off (`switcher` 1v `68.5%` vs `62.8/65.2%`, `cc` s2l p50 `15.8` vs `18.6/18.8 ms`). Per `hmetal` L43, `RB_*` added `+9–21 pp` 1v on `home-today`.
   - Conversely, `phone/hmetal/bench/hm-env.default:26-29` (installed into fresh images by `tools/mkios27root-wsl.sh:521`) is stale vs `state/redfin.toml:670-674, 698, 704-708`: it still carries `HM_RT_CACHE=32` / `HM_RT_CACHE_IDLE_S=10` / `HM_POOL_KEEP_MB=16` instead of `128 / 60 / 64`, and omits `HM_TEX_CACHE_ALL=1`, `Maps:HM_MSAA_FALLBACK=2`, and `MercuryPosterExtension:*`.
2. **`HM_SCALAR_ALU` left default OFF despite silicon verification (Perf #2 — P0):**
   - `phone/hmetal/upstream/src/compiler.cpp:124` defaults `HM_SCALAR_ALU` to `false` and `state/redfin.toml` does not set it. `GPU-17` (`hmetal` L25) verified `has_scalar_alu=true` clean on Adreno 620 silicon (`0.04/255` diff), shrinking `TdkfBvcm*` from 6r/10w to 4r/16w, saving 20–84 preamble instructions, and cutting vibrant Control Center draw GPU time by **9.8%**.
3. **Per-TU `static volatile int hm_prewarm_active` in header (Bug B17):**
   - `phone/hmetal/bench/plugin/HMPluginInternal.h:267` declares `static volatile int hm_prewarm_active`, giving `HMPluginSpec.m:417, 419` and `HMPluginCommandBuffer.m:2346` independent copies so `HMPluginCommandBuffer.m:2346` always reads `0`.
4. **Stale misleading comments:**
   - `xnu/src/iokit/Kernel/arm/SweetFramebuffer.cpp:2179` says `(type 9)` for `SWEET_FB_NOTIFY_RELBUF` (actual type is `7` at `:392`; type 9 is `ReqDCPReset`).
   - `phone/hmetal/upstream/src/c_api_resources.cpp:1029` still claims the core has no multisample `Depth32Float_Stencil8` layout (added in `GPU-44` `ec86c85`).
5. **Unmarked contradicted and stale GPU learnings:**
   - 4 factual contradictions (`hmetal L10`, `display L10`, `display L23`, `power L1`) and ~20 high-impact superseded defaults/limits across `hmetal`, `display`, `power`, `perf`, plus confirmations for `hmetal L82` and `surface L4`.

## Goal

Reconcile `/var/local/hmetal/env` between `state/redfin.toml` and `phone/hmetal/bench/hm-env.default`, enable `HM_SCALAR_ALU=1` by default with an updated cache seed, fix `hm_prewarm_active` linkage and stale comments, and apply the validated `pa27 learn` cleanup batch so every later GPU task starts from accurate defaults and learnings.

## Steps

1. **Reconcile `/var/local/hmetal/env` (`state/redfin.toml` and `phone/hmetal/bench/hm-env.default`):**
   - Add `backboardd:CA_DISABLE_THROTTLE=1`, `SpringBoard,WidgetRenderer_Default:RB_MAX_GLYPH_MASK_AREA=262144`, and `SpringBoard,WidgetRenderer_Default:RB_SCHEDULER=7` to `state/redfin.toml` (matching `hm-env.default:37, 60-61`).
   - Sync `phone/hmetal/bench/hm-env.default` with `state/redfin.toml:670-674, 698, 704-708` (`HM_RT_CACHE=128`, `HM_RT_CACHE_IDLE_S=60`, `HM_POOL_KEEP_MB=64`, `HM_TEX_CACHE_ALL=1`, `Maps:HM_MSAA_FALLBACK=2`, `MercuryPosterExtension:*`).
   - Deploy via `pa27` and run a short same-boot `transition-bench.py` / `realuse-bench.py` A/B confirming `CA_DISABLE_THROTTLE=1` + `RB_*` recover transition pacing without regressions.
2. **Enable `HM_SCALAR_ALU` by default (`phone/hmetal/upstream/src/compiler.cpp:124`):**
   - Flip the default in `compiler.cpp:124` to `true` (keep env override `HM_SCALAR_ALU=0` working).
   - Verify `stageCodegenFlags()` / cache-seed key distinguishes scalar-ALU codegen cleanly; run host tests (`transport_test`, `e2e`, upstream suite) and `ir3sweep` to confirm 0 new refusals/spills.
   - Rebuild `HakiosMetal.bundle` and the host cache seed (`HM_SCRATCH_FOLD=1 HM_SCRATCH_PROMOTE=1 phone/hmetal/bench/mkseed.sh compile`).
3. **Fix `hm_prewarm_active` linkage (`B17`) and stale comments:**
   - Replace `static volatile int hm_prewarm_active` in `phone/hmetal/bench/plugin/HMPluginInternal.h:267` with `extern _Atomic int hm_prewarm_active;` (or `extern volatile int`) defined once in `HMPluginSpec.m`, and verify `HMPluginCommandBuffer.m:2346` observes prewarm state.
   - Update the stale `(type 9)` comment at `xnu/src/iokit/Kernel/arm/SweetFramebuffer.cpp:2179` to `(type 7)` and update `phone/hmetal/upstream/src/c_api_resources.cpp:1029`.
4. **Apply the validated `pa27 learn` cleanup batch:**
   - Run the validated `pa27 learn --contradict` and `--confirm` commands listed in `docs/gpu-driver-audit-2026-12.md` across `hmetal` (`L3, L10, L14, L15, L16, L48, L49, L77, L81` [using the tightened wording noting 4x MSAA `fbRead` at `render_encode.cpp:3691-3693` still drops Maps to sysmem so `Maps:HM_MSAA_FALLBACK=2` remains required], `L87`; `--confirm 82`), `display` (`L10, L15, L21, L23`), `power` (`L1, L5`), `perf` (`L4, L27, L50, L55, L56`), and `surface` (`--confirm 4`).
5. **Cross-check `tasks/DSP-18.md`:**
   - Once `CA_DISABLE_THROTTLE=1` is deployed and verified with default `sweet_frame_info=51`, check whether `DSP-18` can be closed as superseded by `GPU-26` + `GPU-47` or kept only for further FrameInfo tuning.
6. **Verify on device:**
   - Deploy the updated `/var/local/hmetal/env`, `HakiosMetal.bundle`, and cache seed via `pa27`.
   - Turn UBWC scanout off (`kern.sweet_ubwc_disp 0` + `sweetctl kill backboardd`), take `pa27 shot --panel` visual checks of Control Center, Home, and Lock Screen, then turn UBWC back on.

## Done when

- **host tests:** Upstream, `transport_test`, and `e2e` host suites pass with 0 failures; `ir3sweep` shows 0 new refusals/spills with `HM_SCALAR_ALU=1`; `$PF27/hmetal-cache-seed.key` matches the new build.
- **verified (driver):** `state/redfin.toml` and `phone/hmetal/bench/hm-env.default` match with zero drift; `pa27 state diff` is clean after deploy; `HMPluginCommandBuffer.m:2346` links to the single `hm_prewarm_active` symbol (`llvm-nm`).
- **verified (userland):** Same-boot `transition-bench.py` / `realuse-bench.py` shows improved or equal 1v/hitch3+ pacing with `CA_DISABLE_THROTTLE=1` + `RB_*` + `HM_SCALAR_ALU=1`; UBWC-off `pa27 shot --panel` of Control Center, Home, and Lock Screen is artifact-free (UBWC restored afterward); >=5 min uptime with 0 panics or new CRASHes.
- **learnings:** Validated `pa27 learn --contradict/--confirm` batch applied cleanly to `docs/learnings/`.

## Stop and report if

- `HM_SCALAR_ALU=1` introduces visual artifacts on any Liquid Glass / Maps / 3D shader or increases register spills in `ir3sweep` (fall back to `HM_SCALAR_ALU=0` and report the offending shader).
- Restoring `CA_DISABLE_THROTTLE=1` or `RB_*` regresses current `realuse-bench.py` / `transition-bench.py` metrics on the latest kernel.

## Result log

- 2026-12-25 (audit): Created from `docs/gpu-driver-audit-2026-12.md` (Perf #1–#2, Bug B17 header linkage, learnings audit).
- 2026-12-25 11:18 GPU-47/antigravity [rtr-0003 (4C7FCC71)]: Read: hmetal L3/L10/L14-16/L48-49/L77/L81-82/L87, display L10/L15/L21/L23/L28, power L1/L5, perf L4/L27/L50/L55-56, surface L4; commit 1a1b920 on task/GPU-47: reconciled state/redfin.toml <-> hm-env.default (exact match), enabled HM_SCALAR_ALU=1 default + compiler_test coverage, fixed B17 hm_prewarm_active extern linkage (verified single symbol via llvm-nm), fixed stale comments (SweetFramebuffer.cpp:2179 type 7, c_api_resources.cpp:1029), applied all 23 validated pa27 learn --contradict/--confirm updates on main; host tests pass (a620 497/497, transport 18/18, e2e 249/249, hm_env_test 0 fails, m2shim_test 0 fails), MESA=1 HakiosMetal.bundle built cleanly, xnu-diff-audit & secret-scan clean; pending phone verification
