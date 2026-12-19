# GPU-22: 90 Hz UI frame-to-frame consistency: zero >3v late frames and 50% late-frame reduction vs GPU-18

| | |
|---|---|
| State | doing |
| Owner | GPU-22/gemini |
| Branch | `task/GPU-22` (worktree `~/wt27/GPU-22`) |
| Priority | tier 1 of 4 |
| Value / complexity | 5/5 (closes the remaining 90 Hz frame-time consistency gaps after GPU-18: heavy Control Center blur/glass frames, MercuryPosterExtension GPU contention, backboardd/render-server little-core placement, and residual 30/15 Hz CA ticks) / 4/5 |
| Phone use | heavy (`pa27 trace --swipe round`, `transition-bench.py` A/B, `pa27 framecap`, `tsample`, kernel & HakiosMetal builds) |
| Owner needed | no (hands-on feel check optional once both targets are met) |
| Depends on | GPU-18 (done) |
| Related | GPU-18, GPU-15, GPU-16, GPU-17, KRN-07, DSP-08, DSP-18, USR-08 |
| Learnings | `hmetal`, `perf`, `display`, `tooling`, `surface` |
| Visual check | yes (screenshots / pixel checks after any rendering-path change; UBWC scanout off while checking, always ON for benchmarks) |
| Kernel changes | allowed on `task/GPU-22` in `xnu/src` (GPU preemption/pacing, SweetCLPC/scheduler, display/scanout) alongside `phone/hmetal` and `phone/fps` as evidence dictates |

## Problem

After GPU-18 (`14dc4a4`, verified on `r27-153` `9B5BB5C1`), Home page swipes run at steady 90 fps (`95.7%` 1v) and `VfxLlnXh` point/line `fbRead` stalls are eliminated (`477 us -> 10.7 us`), cutting `transition-bench` `hitch3+` from `23.0%` to `9.3%` and `--swipe round` on-screen `p90` from `33.38 ms` to `22.51 ms`. However, frame-to-frame consistency across full Lock/Home/NC/CC transitions still misses 90 Hz targets due to four documented areas (plus any new bottlenecks revealed by fresh profiling):

1. **Heavy Control Center frames (`14.3–17.6 ms` GPU, `64` passes/CB):** Main `1125x2436` UBWC sysmem pass (`~6.8 ms` GPU, full-screen `VfxU10Xh+TimgA3Xhfps_{Isrc,Ixrg}` ~1.35 ms each), Liquid Glass `variable_blur_vert_lph+glass_background_cr_lph` / `downsample_blur` passes, and per-frame `Accel BoAlloc`/`BoImport`/`BoFree` CPU spikes.
2. **`MercuryPosterExtension` long GPU jobs and contention:** `216–247` submits / `7.5–8.9 s` GPU (`35–38 ms`/IB, longest IB `115–178 ms`) during Lock/NC/CC transitions despite `kern.sweet_gpu_preempt=2` + `kern.sweet_bg_gpu_pace_ms=66`.
3. **`backboardd` / `render-server` threads landing on little cores:** Under default SweetCLPC (`kern.sweet_ui_bigcore=0`, `kern.sweet_ui_rebal=0`), `render-server` spends `54–69%` and `display` `14–17%` of CPU time on A55 little cores during transitions.
4. **Residual 30 Hz (`33.4 ms`) and 15 Hz (`66.8 ms`) `CA 0x095` ticks and `idle-before-start` gaps:** `gpu18-r153-final` still showed `3v`/`4+v` gaps driven by `idle-before-start` (`24/47` late frames in `bb-frame.py`) and non-90 Hz ticks.

## Goal

Achieve consistent 90 Hz UI frame pacing on live hardware (UBWC scanout ON, `kern.uuid` verified, measured with the same `--swipe round` and `transition-bench.py --rounds 3` harnesses as GPU-18):
- **Zero frames > 3 vsyncs late (`4+v = 0`)** during active UI motion/transitions.
- **50% reduction in all late frames** (every frame missing its 1-vsync budget: `>= 2v` %) vs. the re-measured GPU-18 final baseline on `r27-153`.
- Track after every loop: `late-frame %` (`>=2v`), `hitch3+ %` (`>=3v`), `4+v` count/%, `worst frame`, `p90`/`p99` frame time, and `frame-time stddev`.

## Steps

1. **Clean baseline on current `r27-153` (`9B5BB5C1`, UBWC ON, `thermal 0`):** Re-measure `pa27 trace gpu22-r153-base 18 --swipe round` and `transition-bench.py gpu22-r153-base --rounds 3`, compute full baseline table (`late-frame %`, `hitch3+ %`, `4+v`, `worst`, `p90`/`p99`, `stddev`), and deeply profile every `4+v` and `2v/3v` frame before changing code.
2. **Evidence-driven single-bottleneck loops:** Attack the largest contributors one loop at a time across:
   - `MercuryPosterExtension` contention / preemption / pacing / shader or CB cost
   - `backboardd` / `render-server` little-core placement (SweetCLPC / Edge / UI scheduling)
   - Heavy Control Center blur/glass GPU passes & CPU encode/BO churn
   - Residual 30 Hz / 15 Hz CA ticks and `idle-before-start` gaps
   - Anything else revealed by traces.
   After each loop, run same-boot A/B (`--swipe round` + `transition-bench.py --rounds 3`, UBWC ON, `kern.uuid` verified, visual-check with UBWC off after any rendering change), report full before/after numbers, and checkpoint.
3. **Close-out:** Verify zero regressions (display/touch, Wi-Fi, 0 panics/CRASH/UBWC errors, 0 state drift, no temp overrides, leases released), run `pa27 merge-check GPU-22`, merge locally into `main` (no push), record learnings, update `tasks/GPU-22.md`, `pa27 checkpoint GPU-22 --state done`, `pa27 end GPU-22`, and remove `~/wt27/GPU-22`.

## Done when

- **verified (userland):** On live hardware (UBWC scanout ON, `thermal 0`), both targets are met against the clean `r27-153` baseline:
  - Zero active/transition frames > 3 vsyncs late (`4+v = 0`).
  - >= 50% reduction in all late frames (`>= 2v` %).
  - Zero rendering regressions (UBWC-off screenshots verified), zero GPU/SMMU faults, zero panics/CRASH, and zero state drift.

## Stop and report if

- A change introduces visual artifacts, GPU/SMMU faults, or requires patching Apple binaries.
- All actionable kernel/HakiosMetal/Mesa/userland levers are exhausted without meeting one of the targets (report exact symbolicated/trace breakdown of every remaining late frame).

## Result log
- 2026-12-19 11:16 GPU-22/gemini [r27-153 (9B5BB5C1)]: starting: created tasks/GPU-22.md & ~/wt27/GPU-22 (task/GPU-22). Read perf L30-36, display L1-18, hmetal L1-32. Re-measuring clean baseline on r27-153 (9B5BB5C1, UBWC ON, thermal 0) with --swipe round and transition-bench --rounds 3 before profiling.
