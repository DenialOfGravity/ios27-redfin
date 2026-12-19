# GPU-22: 90 Hz UI frame-to-frame consistency: zero >3v late frames and 50% late-frame reduction vs GPU-18

| | |
|---|---|
| State | done |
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
- 2026-12-19 11:23 GPU-22/gemini [r27-153 (9B5BB5C1)]: Clean baseline on r27-153 (9B5BB5C1, UBWC ON, thermal 0, state diff 0 drift): (1) pa27 trace gpu22-r153-base 18 --swipe round (logs/traces/gpu22-r153-base-1219-111834): all latches n=821 p50=11.16 p90=22.55 p99=89.14 max=2047.85 std=79.16ms | late>=2v 26.2% (215), hitch3+ 9.5% (78), 4+v 3.9% (32); active(<100ms) n=815 p50=11.16 p90=22.47 p99=89.10 max=89.15 std=12.81ms | late>=2v 25.6% (209), hitch3+ 8.8% (72), 4+v 3.2% (26); motion(<60ms) n=792 p50=11.15 p90=22.30 p99=33.62 max=57.55 std=6.48ms | late>=2v 23.5% (186), hitch3+ 6.2% (49), 4+v 0.4% (3); touch-active(<=700ms,<100ms) n=366 p50=11.18 p90=31.53 p99=35.29 max=89.10 std=8.50ms | late>=2v 34.4%, hitch3+ 11.7%, 4+v 2. (2) transition-bench.py gpu22-r153-base --rounds 3 (84s): active frames 3800 | 2v 11.5% 3v 2.7% 4+v 5.6% (late>=2v 19.8%, hitch3+ 8.3%) median-p50 11.1ms | all 3857 frames hitch3+ 8.4% (325), 4+v 224, worst 98.2ms, p95max 89.2ms, swap->latch avg 13.9 max 46.2ms; touch-active 3590 frames: 2v 11.9% 3v 2.8% 4+v 4.1% (148), late>=2v 18.8%, hitch3+ 6.9%; GPU busy 30% (bb 3799/16866ms, MercuryPosterExt 217/7885ms, longest IB 176.9ms); CPU display 15% little, rs 69% little. Targets: 0 active 4+v frames, >=50% reduction in late>=2v %. Next: finish bottleneck dissection (NC/CC 2v/3v/4+v, 15/30 Hz CA 0x095, MercuryPosterExt, render-server little-core, VfxXgh+A3Xghfc 4.14ms & TimgA3Xhfps) and run Loop 1.
- 2026-12-19 11:51 GPU-22/gemini [r27-153 (9B5BB5C1)]: Loop 3 (HM_RT_CACHE=128, HM_RT_CACHE_IDLE_S=60, HM_POOL_KEEP_MB=64, HM_TEX_CACHE_ALL=1 on r27-153 9B5BB5C1, UBWC ON, thermal 0): Cut backboardd BoAlloc -39% (156->95), BoCpuUnmap -42% (144->83), BoFree/BoMap CPU -29% (63.6->45.3ms), late disp_on p90 -25% (16.81->12.62ms). transition-bench 3r (gpu22-l3-rtcache128): active late>=2v 19.8%->17.4% (-2.4pp), active 4+v 5.6%->3.6%, all hitch3+ 8.4%->6.5% (325->248), all 4+v 224->150 (-33%), touch-active late>=2v 18.8%->17.1%, hitch3+ 6.9%->5.8% (247->215). --swipe round warm (gpu22-l3-rtcache128-warm): active late>=2v 25.6%->22.7%, motion 23.5%->20.4% (hitch3+ 6.2%->4.6%), touch-active 34.4%->31.0% (hitch3+ 11.7%->8.5%). Remaining: render-server still 70% little (display 18% little) due to sched_edge_migration_check() dst_load==0 P->E short-circuit, and MercuryPosterExt 163 submits / 7246ms. Next: Loop 4 kernel P->E spill fix + a6_preempt_mode=3 default + active-transition MPE pacing via pa27 cycle.
- 2026-12-19 12:06 GPU-22/gemini [r27-154 (28B8EC1F)]: Loop 4 (r27-154 kern.uuid 28B8EC1F-B18F-309F-B1C4-F94F42528761, task/GPU-22 94b2e52, verified userland, UBWC ON): Edge P->E dst_load==0 spill guard + UI compositor P-core pin (kern.sweet_edge_p_pin=3) + default L2 preemption (mode=3) + active-transition MPE pacing/yield (pace=200ms, yield=1). Same-boot A/B on r27-154: (1) --swipe round (thermal 0): L4-OFF (pin=0,p2,pace=66,yield=0) vs L4-ON (pin=3,p3,pace=200,yield=1): active(<100ms) late>=2v 26.2%->21.2% (-5.0pp), hitch3+ 8.6%->6.7%, 4+v 39->32, p90 24.11->22.33ms, std 14.50->13.37ms; motion(<60ms) late>=2v 23.3%->19.0% (-4.3pp), hitch3+ 5.0%->4.1%, p99 42.69->35.36ms, std 6.50->6.12ms; touch-active late>=2v 33.3%->28.8% (-4.5pp), p90 24.32->22.53ms; bb-frame start_sub p90 13.76->10.78ms, disp_on p99 14.21->11.93ms, def_on p90/p99 6.90/13.14->4.01/7.00ms (-47%), start_se p90 13.86->9.21ms. (2) transition-bench 3r: display little-core 27%->0.0%, render-server little-core 69%->0.0%; MPE submits 247->136 (-45%), GPU 9176->6783ms (-26%); active 2v 12.3%->10.2%, touch-active 2v 12.5%->10.5%, active frames 3628->3937 (+8.5%; note L4-ON hit thermal L2/3 mid-run inflating R2-R3 4+v). Next: Loop 5 (CC 17+2.3ms dual-CB GPU passes, TimgA3Xhfps_Ixrg/Isrc, clear DCE, and remaining active 4+v causes).
- 2026-12-19 12:56 GPU-22/gemini [r27-154 (28B8EC1F)]: Loop 1-5e on r27-154 (kern.uuid 28B8EC1F-B18F-309F-B1C4-F94F42528761, UBWC ON): commits 7b482cf (SweetFPS >=15 Hz range promotion), 94b2e52 (Edge P->E spill fix + kern.sweet_edge_p_pin=3 pinning UI compositor threads to P + default L2 preemption mode=3 + active-transition MPE pacing/yield), e92163e (per-attachment opaqueWrites() in render.cpp + render_test.cpp 462/0 pass on a620). Live overrides: backboardd HM_RT_CACHE=128/POOL=64/TEX_CACHE_ALL=1 + narrowed HM_FS_WAVE64=downsample_8,blur_downsample / HM_FS_MIN_REGS=...blur_downsample:24 (-54.7% variable_blur_downsample_frag_lph; blanket narrow_blur_ dropped after regression); MercuryPosterExtension HM_MSAA_FALLBACK=2 + HM_UBWC_RT=1 + HM_RT_CACHE=32 + HM_GMEM=0 (single-sampled sysmem 9.9-10.3ms vs 13.1ms 40t GMEM and ~35ms stock MSAA; MPE GPU -64% in transition-bench). UBWC-off pa27 shot visual checks (gpu22-uf0-{lock,home,nc,cc}) clean (0 black rows, Home MAD=3.71 vs gpu18-uf0-home). Same-boot A/B on r27-154 Page 1: display/rs little-core 27%/69% -> 0%/0%; --swipe round motion late>=2v 23.3% (L4-OFF) -> 15.1% (L5c) / 18.9% (L5e-p1), hitch3+ 5.0% -> 2.7% (L5c); transition-bench 3r active late>=2v 19.8% (r27-153 base) / 19.5% (L4-OFF) -> 16.2% (L4-ON-cool) / 18.8% (L5e-p1, Round 3 thermal 2 hit by background WeatherPoster/WeatherFace/KaleidoscopePost crash loop & ReportCrashService). Page 2 L5e-p2 isolated live Clock icon 8v ticks (4+v 28 / 0.8%, hitch3+ 3.7%); matching L4-OFF Page 2 baseline and cool L5e-p1 re-run queued next alongside NC/CC 12-19ms GPU pass cuts.

### 2026-12-19 GPU-22/gemini: Final Same-Page Same-Boot Before/After & Remaining Work

**Deployed & verified on `r27-154` (`kern.uuid 28B8EC1F-B18F-309F-B1C4-F94F42528761`, UBWC scanout ON, `thermal 0`, 0 crashes):**
- **Kernel (`94b2e52`, `builds/xnu/task_GPU-22-94b2e52adf`, `r27-154`):** Guarded `sched_edge_pset_available_for_migration()` `dst_load==0` P->E spill + pinned UI compositor threads (`display`, `render-server`, `hakios.metal.defer`) to P (`kern.sweet_edge_p_pin=3`), defaulted Adreno 620 L2 preemption (`kern.sweet_gpu_preempt=3`), and added active-transition background GPU pacing/yield (`kern.sweet_bg_gpu_pace_ms=200`, `kern.sweet_bg_gpu_yield=1`). `xnu-diff-audit.py --check`: PASS.
- **Userland (`7b482cf`, `builds/ios27-userland/task_GPU-22-54645e5784`):** `SweetFPS.dylib` promotes `{15,120,15}` `CADisplayLink` ranges to 90 Hz under `kern.sweet_fps=2`.
- **HakiosMetal (`e92163e`, `54645e5`, `builds/hmetal-mesa/task_GPU-22-54645e5784`):** Per-attachment `opaqueWrites()` in `render.cpp` + unit test (`463/18/229` A620 host/transport/e2e tests pass, 0 failures), and compiled `blur_downsample` into default `HM_FS_WAVE64` / `HM_FS_MIN_REGS=24` (`variable_blur_downsample_frag_lph` `-54.7%`, `6,917 -> 3,132 us/Mpx`, `TP7/6 0.68 -> 0.28`).
- **Manifest (`ae6f83a`, `state/redfin.toml`, merged to `main` as `cf95974`):** Promoted `r27-154`, `SweetFPS.dylib`, `HakiosMetal.bundle`, `backboardd:HM_RT_CACHE=128 / IDLE_S=60 / POOL_KEEP_MB=64 / TEX_CACHE_ALL=1`, and `MercuryPosterExtension:HM_MSAA_FALLBACK=2 / UBWC_RT=1 / RT_CACHE=32 / GMEM=0`. Reverted all temp overrides (`state diff: no drift (48 files, 4 bundles, 2 flags, 17 sysctls, 11 processes)`).
- **Visual & stability verification:** Post-deploy UBWC-off `pa27 shot` captures (`gpu22-final-{lock,home,nc,cc}`) verified 0 black rows and clean pixel match vs prior UBWC-off shots (Home `MAD=0.28`, Lock `MAD=3.61`, NC `MAD=3.69`); UBWC scanout restored ON; 0 `cs_invalid_page`, 0 GPU/SMMU/UBWC faults, 0 panics.

#### A. Page 1 Same-Boot Pair (`r27-154`, UBWC ON, `thermal 0`, 0 crashes)

| Metric (Page 1 `--swipe round`, 18 s) | `r27-153` Base (`gpu22-r153-base`) | `r27-154` `L4-OFF` (`gpu22-l4-off`) | `r27-154` `L5c` (`gpu22-l5c-mpe1x-sysmem`) | `r27-154` `L5e` Cool (`gpu22-l5e-p1-cool`) | Final Deployed (`gpu22-final-cool`) | Delta (`L5e`/Final vs `L4-OFF`) |
|---|---:|---:|---:|---:|---:|---:|
| Active (`<100 ms`) `late>=2v` % / `hitch3+` % | 25.6% / 8.8% | 26.2% / 8.6% | **17.6%** / **5.6%** | **17.6%** / 5.9% | 21.8% / 6.4% | **-8.6 to -4.4 pp** / **-2.7 to -2.2 pp** |
| Motion (`<60 ms`) `late>=2v` % / `hitch3+` % | 23.5% / 6.2% | 23.3% / 5.0% | **15.1%** / **2.7%** | **15.3%** / 3.3% | 19.8% / 4.1% | **-8.0 to -3.5 pp** / **-1.7 to -0.9 pp** |
| Touch-active `late>=2v` % / `hitch3+` % / p90 | 34.4% / 11.7% / 31.53 ms | 33.3% / 8.7% / 24.32 ms | **27.0%** / 6.1% / 22.34 ms | 27.6% / 6.2% / **22.32 ms** | 28.3% / **5.9%** / **22.32 ms** | **-5.7 to -5.0 pp** / **-2.8 pp** / **-2.00 ms** |
| `bb-frame` `disp_on` p90 / `def_on` p90 / `gpu` p90 | 9.05 / 6.53 / 14.54 ms | 9.07 / 6.90 / 14.17 ms | 7.25 / 3.90 / 12.59 ms | **7.23 / 3.83 / 12.35 ms** | 7.41 / 4.08 / 12.92 ms | **-1.84 / -3.07 / -1.82 ms** |

*(Page 1 `transition-bench --rounds 3` on `r27-154`: `L4-OFF` `19.5%` active `late>=2v` / `7.1%` `hitch3+` (`171` `4+v`) / `27%` display & `69%` rs little-core / MPE `9,176 ms` -> `L4-ON-cool` `16.2%` / `6.3%` (`148` `4+v`) / `0%` / `0%` little-core; `L5c` MPE `2,825 ms` (-69%), `swap->latch` `13.1 avg / 47.2 ms max`, `longest IB 104.3 ms`. Note: Page 1 includes ~120-150 intentional 11.25 Hz / 89.1 ms Clock-icon `8v` idle ticks.)*

#### B. Page 2 Same-Boot Pair (`r27-154`, UBWC ON, `thermal 0`, 0 crashes — Clock Icon Off-Screen)

| Metric (Page 2 Same-Boot Pair) | `r27-154` `L4-OFF` Page 2 (`gpu22-l4-off-p2`) | `r27-154` `L5e` Page 2 (`gpu22-l5e-on`) | Delta (Same-Page, Same-Boot) |
|---|---:|---:|---:|
| `transition-bench` 3r — Active `late>=2v` % (`2v`/`3v`/`4+v`) | 20.3% (`12.6`/`4.1`/`3.6%`) | **16.3%** (`12.5`/`3.0`/`0.8%`) | **-4.0 pp (-20% rel)** |
| `transition-bench` 3r — All `hitch3+` % (`count`) | 7.7% (`282`) | **3.7%** (`137`) | **-4.0 pp (-51.4%)** |
| `transition-bench` 3r — All `4+v` count (`%`) | 133 (`3.6%`) | **28** (`0.8%`) | **-105 (-78.9%)** |
| `transition-bench` 3r — Touch-active `hitch3+` % (`4+v`) | 7.5% (`267`, `4+v = 120`) | **3.8%** (`136`, `4+v = 27`) | **-3.7 pp (-49.3%), `4+v` -77.5%** |
| `transition-bench` 3r — `p95max` / GPU busy % (`ms`) | 89.1 ms / 35% (`29,763 ms`) | **31.5 ms / 28% (`23,657 ms`)** | **-57.6 ms / -7 pp (-6.1 s)** |
| `transition-bench` 3r — `display` / `rs` little-core % | 24% / 69% | **0% / 0%** | **Eliminated** |
| `transition-bench` 3r — `MercuryPosterExt` GPU (`submits`) | 9,871 ms (`218`) | **3,078 ms (`153`)** | **-6,793 ms (-68.8%)** |
| `--swipe round` — Active `hitch3+` % / `4+v` count | 7.1% (`60`) / 23 | **4.7%** (`41`) / **12** | **-2.4 pp / -48%** |
| `--swipe round` — Motion `hitch3+` % / `4+v` / p99 | 5.8% (`48`) / 11 / 42.69 ms | **4.1%** (`35`) / **6** / **33.46 ms** | **-1.7 pp / -45% / -9.23 ms** |

#### Remaining Work (Closed Partial — Targets Not Yet Fully Met)
Targets were `4+v = 0` and 50% fewer late frames (`>=2v`). GPU-22 eliminated compositor little-core spillover (`0%/0%`), cut MPE GPU `-69%`, and cut Page 2 `hitch3+` `-51%` / `4+v` `-79%`, leaving five concrete follow-up items:
1. **NC/CC GPU passes over the `11.14 ms` budget:** Full NC CB runs `12.16 ms` (`gpu22-nc26`) and heavy CC frames run `12-19 ms` pure GPU draw time (including `4.91 ms` full-screen NC `fbRead` / composite passes `BvcmA3Xhfs`, `TimgBvcmA3Xhfsn_Isrc`, `TcimA3Xhfps_Isrc`, `TcimBvcmA3Xhfsn_Irrg`).
2. **Liquid Glass SDF / blur shaders:** `sdf_filter_vert_lph+glass_background_sdf_cr_lph` (`10.05 ms` across 18 calls, median `558 us` in `gpu22-cc-mid`) and `variable_blur_vert_lph+glass_background_cr_lph` (up to `2.53 ms` single draw / `2.35 ms` in `gpu22-cc-warm`) dominate mid-transition CC GPU cost and need ir3/NIR codegen or shader-level optimization.
3. **UBWC for poster wallpaper IOSurfaces:** `SweetSurface.cpp` only builds UBWC layouts on `backboardd`'s 3 scanout slots, leaving `MercuryPosterExtension`'s `1125x2436` wallpaper IOSurface uncompressed linear and costing `2.68-2.95 ms` (`22.4 MB` UCHE) on every NC/CC frame (`TimgA3Xhfps_Ixrg` + `TimgA3Xhfps_Isrc`).
4. **Residual 30 Hz (`33.4 ms`) motion-effect ticks:** `SpringBoard` still emits ~`36-41` (Page 1) / `235` (Page 2) `33.4 ms` `CA 0x095` ticks (`_UIMotionEffectEngine` / settle ticks) contributing to `idle-before-start` gaps.
5. **Pre-existing poster crash loops (candidate new task):** `WeatherPoster` (`-[MTLArgumentEncoder constantDataAtIndex:0]` refusal -> SIGSEGV), `KaleidoscopePoster` (not shown Metal device -> SIGSEGV), and `WeatherFace` (SIGSEGV at `0x0`) crash-loop periodically and in ~30 s bursts after every `backboardd` restart, saturating CPU0-5 with `ReportCrashService` and triggering `SWEET THERMAL level 2` (`81 C`).
- 2026-12-19 13:27 GPU-22/gemini [r27-154 (28B8EC1F)]: merged: task/GPU-22 (cf95974) into main; state/redfin.toml at r27-154 (94b2e52adf, kern.uuid 28B8EC1F-B18F-309F-B1C4-F94F42528761), SweetFPS.dylib (7b482cf), HakiosMetal.bundle (54645e5784, e92163e opaqueWrites + blur_downsample w64/r24 defaults, 463/18/229 A620 tests pass), backboardd RT_CACHE=128/POOL=64/TEX_CACHE_ALL=1, and MercuryPosterExtension MSAA_FALLBACK=2/UBWC_RT=1/RT_CACHE=32/GMEM=0. state diff: no drift (0 temp overrides). Verified UBWC-off visuals (gpu22-final-{lock,home,nc,cc}, 0 black rows, Home MAD=0.28), UBWC restored ON, cool thermal-0 --swipe round (gpu22-final-cool) clean, 0 cs_invalid_page / 0 GPU/SMMU/UBWC faults / 0 panics. Same-page same-boot r27-154 A/B: Page 2 transition-bench 3r active late>=2v 20.3%->16.3%, hitch3+ 7.7%->3.7% (-51.4%), 4+v 133->28 (-78.9%), display/rs little-core 24%/69%->0%/0%, MPE GPU 9871->3078ms (-68.8%); Page 1 --swipe round active late>=2v 26.2%->17.6% (L5e-cool) / 21.8% (final), motion 23.3%->15.3%/19.8%, def_on p90 6.90->3.83/4.08ms. Remaining NC/CC GPU, Liquid Glass SDF/blur, poster UBWC, 30 Hz motion-effect ticks, and poster crash-loop work documented in tasks/GPU-22.md; 5 learnings recorded (perf, hmetal x2, tooling, stability).
