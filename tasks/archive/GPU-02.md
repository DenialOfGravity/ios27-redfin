# GPU-02: Fix iOS 27 RenderBox SMMU faults and backboardd Liquid Glass glass_background_sdf resets

| | |
|---|---|
| State | done |
| Owner | unassigned |
| Branch | `task/GPU-02` (worktree `~/wt27/GPU-02`) |
| Priority | tier 2 of 4 |
| Value / complexity | 4/5 (unlocks full Adreno 620 GPU acceleration for SpringBoard, iconservicesagent, WidgetRenderer_Default, and SwiftUI/UIKit apps + eliminates heavy Liquid Glass transition resets) / 4/5 |
| Phone use | heavy (live `pa27` Metal/SMMU fault debugging, `HM_HANG_DUMP` traces, `metal_procs=` opt-in tests, and OLED screenshot verification) |
| Owner needed | no (RAM-only boot + `HakiosMetal.bundle` updates via `pa27`) |
| Depends on | GPU-01, USR-04 |
| Related | USR-04, SYS-01 |
| Learnings | `hmetal`, `springboard`, `display` |
| Visual check | yes (verify icons, Settings row icons, Weather/Calendar widgets, Lock/Home/CC/NC Liquid Glass via screenshots; restore `kern.sweet_ubwc_disp=1` after) |
| Kernel changes | minimal (only if SMMU mapping / `SweetAdreno` fault handling requires fixes; most work is in `phone/hmetal/`) |

## Problem

During `USR-04` (`r27-55`), two iOS 27.3 (`24C69`) GPU issues were isolated and worked around so `backboardd` + `MercuryPosterExtension` (3D Celosia wallpaper) stay stable:

1. **iOS 27 RenderBox SMMU `cb1` translation faults (`fsr 2`):**
   - Lowering `HM_DENY_WORDS` default from `24576` to `12288` (`c1bc163`) fixed RenderBox's `15424`-word uber shader (`uber_vertex+fa16dhipa4` / `fa17fipa4`) specialising down to 64–448 words in 1–4 ms from cache.
   - However, when `SpringBoard`, `iconservicesagent`, or `WidgetRenderer_Default` are shown the Metal device (via `HM_SHOWN` or `metal_procs=`), they still trigger SMMU `cb1` translation faults:
     - `SpringBoard`: `smmu fsr 2 far 0 fsynr0 10002` and `far 1100bb8240 fsynr0 10013` (blocking Lock Screen clock/text draw and aborting concurrent `MercuryPosterExtension` blits).
     - `iconservicesagent`: `smmu fsr 2 far 0 fsynr0 10002` and `far 1263522fc0 fsynr0 10001` (caching blank/placeholder icons into `/var/containers/Shared/SystemGroup/*/Library/Caches/com.apple.IconsCache/*`).
     - `WidgetRenderer_Default`: `smmu fsr 2 far 1200778400 fsynr0 10013` after specialising configuration `#16` of `uber_vertex+fa17fipa4` (turning Weather black / Calendar blank).
   - Because of this, `HM_SHOWN` in `phone/hmetal/bench/plugin/HMPluginDevice.m` currently excludes RenderBox clients (keeping them on CPU fallback, which also leaves Settings row icons as grey placeholders until `iconservicesagent` runs on Metal).
2. **`backboardd` heavy Liquid Glass transition resets (`glass_background_sdf_cr_lph`):**
   - During heavy multi-layer NC/app-launch transitions (`46 passes, 172 draws`), `backboardd[63]` hit 2 recoverable GPU resets (`fence 411`/`416`, `smmu fsr 2 far 1009147800 fsynr0 10003`), blamed on `sdf_filter_vert_lph+glass_background_sdf_cr_lph` (`fsw 3968`).

## Goal

Root-cause and fix both the RenderBox SMMU `fsr 2` translation faults and `backboardd`'s `sdf_filter_vert_lph+glass_background_sdf_cr_lph` fault/hang, then expand `HM_SHOWN` to cover `iconservicesagent`, `WidgetRenderer_Default`, `SpringBoard`, and core first-party apps with zero GPU faults/resets.

## Steps

1. Reproduce `WidgetRenderer_Default` (`metal_procs=WidgetRenderer_Default`) and `iconservicesagent` (`metal_procs=iconservicesagent`) faults with `HM_HANG_DUMP` / buffer-binding logging to see whether `far 0` / `far 0x1200xxxxxx` comes from an unbound vertex/fragment buffer slot, a `MTLHeap`/aliased texture lifetime unmap, or an `air_to_nir.c` pointer-lowering bug in `uber_vertex` / compute shaders (`F9V`, `U16P3F3H`).
2. Inspect `backboardd`'s `sdf_filter_vert_lph+glass_background_sdf_cr_lph` (`fsw 3968`, `far 1009147800 fsynr0 10003`) pass during NC/Settings transitions; verify whether an intermediate render target or no-copy buffer is unmapped before GPU completion or whether the shader reads out-of-bounds.
3. Add unit/e2e regression tests in `phone/hmetal/upstream/tests/` (`a620`, `MESA=1`) for any compiler/runtime/buffer-lifetime bug found.
4. Re-enable `iconservicesagent`, `WidgetRenderer_Default`, `SpringBoard`, and core apps in `HM_SHOWN` (`HMPluginDevice.m`) and verify cold boot + full gesture walkthrough (Lock, Unlock, Home widgets + all icons, Settings row icons, NC, CC, apps) with zero SMMU faults and zero GPU resets.
5. Run `HakiosMetal` `a620` host tests (`MESA=1`), `xnu-diff-audit.py --check`, `validate-repo.py`, `secret-scan.py --staged`, and `pa27 merge-check GPU-02`.

## Done when

- `WidgetRenderer_Default`, `iconservicesagent`, `SpringBoard`, and core first-party apps run on Adreno 620 (`HM_SHOWN`) with 0 SMMU `cb1` faults and 0 GPU resets.
- `backboardd` runs NC/CC/app-launch Liquid Glass transitions (`glass_background_sdf_cr_lph`) with 0 GPU resets.
- All Home Screen icons, Settings row icons, Weather/Calendar widgets, and 3D Celosia wallpaper render crisply (visually verified via screenshots with `kern.sweet_ubwc_disp=1` restored after).
- `HakiosMetal` `a620` host tests (`MESA=1`) and all repo audits pass.

## Stop and report if

- A fault traces to an iOS 27 `MTLHeap` / sparse texture / raytracing feature that requires a larger `HakiosMetal` architectural redesign rather than a targeted fix.

## Result log
- 2026-12-15 19:39 GPU-02/gemini [r27-55 (B371D859)]: started; read learnings hmetal L1-L3, springboard L1, display L1-L2; created wt27/GPU-02; next: inspect hmetal/SMMU code & reproduce RenderBox + backboardd faults
- 2026-12-15 20:59 GPU-02/gemini [r27-55 (B371D859)]: merged: task/GPU-02 (66e5da4 -> merge d6b6364); A620 fibersPerSp=4096 + regSizeVec4=64 + compute::maxLocalThreads + gfxIbos holeMask + expanded HM_SHOWN; 0 SMMU faults / 0 GPU resets across Lock/Home/Today/CC/NC/Settings; a635+a620 MESA=1 host tests 100% pass
