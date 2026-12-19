# GPU-18: UI smoothness at steady 90 fps (median 11.1 ms, p90 <= 1 vsync, hitch3+ < 5%)

| | |
|---|---|
| State | in_progress |
| Owner | unassigned |
| Branch | `task/GPU-18` (worktree `~/wt27/GPU-18`) |
| Priority | tier 1 of 4 |
| Value / complexity | 5/5 (end-to-end 90 fps UI smoothness across GPU time, CA tick timing/pacing, HakiosMetal encode/submit, and kernel GPU/display paths) / 4/5 |
| Phone use | heavy (`pa27 trace --swipe round`, `transition-bench.py` A/B, `HM_TRACE` / `HM_PERF` / `pa27 framecap`, kernel & HakiosMetal builds) |
| Owner needed | no (hands-on feel check before closing once numbers hit target) |
| Depends on | nothing |
| Related | KRN-07, DSP-07, DSP-08, DSP-18, GPU-09, USR-08 |
| Learnings | `hmetal`, `perf`, `display`, `tooling`, `surface` |
| Visual check | yes (screenshots / pixel checks after any rendering-path change; UBWC scanout off while checking, always ON for benchmarks) |
| Kernel changes | allowed on `task/GPU-18` (`xnu/src` GPU/display/scheduling/timebase paths) alongside `phone/hmetal` (HakiosMetal / Mesa) as evidence dictates |

## Problem (Re-scoped 2026-12-19)

Step 1 (2026-12-18, `r27-136`) established that backboardd CPU alone is **not** the primary hitch lever:
- Once `sweet-trace.py`'s `bb wake` pairing artefact was fixed (`b3c54fa`), backboardd CPU (`render_for_time` -> submit) measured 5.5 ms median / 12.3 ms p90, accounting for only 3.7% of touch-active frames over 11.1 ms on its own.
- Instead, the dominant costs in touch-active / transition frames are **GPU time per frame** (17% GPU-only over 11.1 ms, 22% both CPU+GPU), **CA tick timing / pacing** (`app->bb msg -> bb wake`, largest gap 341x, plus light content ticking at 30 Hz / 33.4 ms), and secondary overheads across HakiosMetal encode/submit, kernel GPU/display scheduling, and `tb24=1` timebase traps (`perf L35`).

Owner re-scope (2026-12-19): follow the evidence wherever it leads across **GPU time per frame**, **CA tick timing and pacing**, **HakiosMetal encode and submit**, and **kernel GPU and display paths** until UI transitions and swipes hit steady 90 fps without major hitches or frame-time inconsistency.

## Goal

Steady **90 fps** UI smoothness during swipes and transitions on live hardware (UBWC scanout ON):
- **Median frame time:** `~11.1 ms` (steady 90 fps) during swipes and transitions
- **p90 frame time:** within one vsync (`<= ~11.1-12.5 ms`)
- **hitch3+ %:** `< 5%`
- **Track every round:** frame-time median, p90, p99, `hitch3+ %`, `touch-active 4+v %`, and swipe/transition fps against baseline (always verifying `kern.uuid`, holding a `perf` lease for temp overrides, reverting when done, and never benchmarking with UBWC scanout off).

## Steps

1. **Baseline on current image (`r27-153`+):** Run `pa27 trace --swipe round`, `transition-bench.py`, and `bb-frame.py` / `HM_PERF` / `HM_TRACE` / `pa27 framecap` as needed. Record frame-time median, p90, p99, `hitch3+ %`, `touch-active 4+v %`, fps, and stage breakdown.
2. **Short evidence-driven loops:** For each iteration:
   - Identify the single largest remaining contributor to frame time >11.1 ms or 3+v hitches from trace/profile data.
   - Implement a targeted fix (behind a toggle/knob where practical for clean same-boot A/B).
   - Run same-boot A/B (`transition-bench.py` + `pa27 trace --swipe round`), checking `kern.uuid` and UBWC scanout ON.
   - Visual-check (UBWC off) after any rendering-path change, then restore UBWC ON before benchmarking.
   - Checkpoint progress (and merge verified improvements to bank them) and continue until targets are met.

## Done when

- **verified (userland):** on live hardware (UBWC scanout ON), swipes and transitions achieve **median ~11.1 ms (steady 90 fps)**, **p90 within one vsync**, and **hitch3+ < 5%**, with zero rendering regressions and zero new `CRASH`es/panics.
- **human-verified:** owner confirms transitions and swipes feel steady at 90 fps before closing.

## Stop and report if

- A change introduces visual artifacts, GPU/SMMU faults, or requires patching Apple binaries.
- Every actionable kernel/HakiosMetal/Mesa lever is exhausted and remaining hitches are purely inside Apple QuartzCore/SpringBoard code (report exact symbolicated evidence before closing).

## Result log
- 2026-12-18 22:15 GPU-18/claude [r27-136 (DE49B736)]: step 1 measured on r27-136 (verified userland, trace + tsample): bb CPU start->submit 5.5/12.3 ms (the 8.5 ms stage was a sweet-trace pairing artefact, fixed + merged main b3c54fa); touch frames: GPU-only over 17%, both 22%, CPU-only 3.7% -> backboardd CPU is not the hitch lever; GPU time and CA tick (DSP-08) are. Read: hmetal L1-27, perf L30-33, display L10-11, tooling L24-25, surface L1-2, ios16/gpu L27/29/33. Next: owner decides re-scope (GPU per-frame time or DSP-08 first)


### 2026-12-18 GPU-18/claude: step 1 (measure) done: the brief's premise does not hold

Learnings read: hmetal L1-L27, perf L30-L33, display L10-L11, tooling L24-L25, surface L1-L2, ios16/gpu L27/L29/L33,
ios16/hmetal L3/L6/L7.

- **The 8.5 ms "bb wake -> GPU submit" was a measurement artefact** of `sweet-trace.py`'s stage table: it took the display
  thread's first wake after the previous SwapEnd (it wakes ~4x per frame), not the frame's start. Measured from CA's own
  `render_for_time` (kdebug CA 0x003) on r27-136 (`pa27 trace gpu18-r136-base`, verified (userland) trace data):
  start -> submit **median 5.5 ms, p90 12.3**; display thread on CPU 4.2 / 8.9; hakios.metal.defer thread 2.4 / 6.4;
  GPU (submit -> fence) 6.9 / 15.0. Fixed in `sweet-trace.py` (46b9bdf, merged into main b3c54fa): with the fix
  "bb wake -> GPU submit" is the largest gap in 58 of 1202 frames (was 329); "app->bb msg -> bb wake" (CA's
  free-running tick, DSP-08) is now the largest, 341x.
- **Touch-active frames (456):** 58% fit one vsync on both CPU and GPU; 17% only the GPU is over 11.1 ms; 22% both;
  **3.7% only the CPU**. Cutting backboardd CPU alone moves at most ~4% of frames; the GPU side moves 17% on its own.
  Late (>=3 vsync) frames are mostly frames not started in the gap: light content ticking at a steady 33.4 ms
  (CA running at 30 Hz) and GPU-heavy frames (GPU 11-25 ms). CPU and GPU are pipelined (204 of 242 heavy frames start
  before the previous frame's GPU is done), so it is not a serialization problem.
- **Where the CPU goes** (tsample, symbolicated: `tools/agent/prof/tsample-sym.py`; hmetal L28): display thread CA
  54% (Apple), HakiosMetal 16%, waiting for the defer thread in `commitAndWaitUntilSubmitted` 12%, malloc xzone
  `madvise` 8%, CA swap wait 6%. Defer thread busy time ~70% PM4 draw recording, ~9% `madvise`. HakiosMetal-side
  cuts exist (draw recording, per-frame BO map/unmap churn, madvise-heavy vector frees) but each is a fraction of a
  ~5 ms frame.
- Side finding (perf L35; frame split: perf L34): under `tb24=1` every userspace `mach_absolute_time` / `clock_gettime` is a kernel trap
  (USER_TIMEBASE_NONE), system-wide.

Stopped at the brief's "stop and report": the lever for hitches is GPU time per frame and CA's tick timing (DSP-08),
not backboardd CPU. Waiting on the owner's call on re-scoping. No phone state changed (lease released, state diff
clean, no temp overrides).
- 2026-12-19 05:08 GPU-18/gemini [r27-153 (9B5BB5C1)]: Re-scoped to steady 90 fps (median 11.1 ms, p90 <= 1v, hitch3+ < 5%). Read display L1-17, perf L1-36, hmetal L1-31, surface L1-2, tooling L29-31. Baseline on r27-153 (9B5BB5C1, UBWC ON): (1) pa27 trace gpu18-r153-base 18s --swipe round (n=821 on-screen / 781 motion): on-screen iv median 11.17 ms, p90 33.38 ms, mean 21.91 ms (1v 72.0%, 2v 16.0%, 3v 5.5%, 4+v 6.6%); bb-frame motion iv median 11.27 ms, p90 25.83 ms, p99 41.91 ms, >=3v 7.9%, touch-active >=3v 10.5%; GPU median 7.24 ms / p90 17.72 ms; CPU start->sub median 5.75 ms / p90 19.15 ms (disp_on 4.45/9.77, def_on 2.27/7.35). (2) transition-bench.py gpu18-r153-base --rounds 3 (84s, 2833 frames): median-p50 11.2 ms, 2v 18.0%, 3v 16.7%, 4+v 6.6%, hitch3+ 23.0% (651), touch-active 4+v 5.7% (158) / hitch3+ 22.7%, swap->latch avg 15.7 max 46.8 ms, GPU busy 32% (bb 2882/17798ms = 6.2ms/IB, MercuryPosterExt 226/8538ms = 37.8ms/IB, longest IB 115.0ms), display 17% little / rs 54% little. Next: dissect 3v (16.7%) & 4+v (6.6%) root causes (30 Hz ticks vs GPU time vs BoImport/BoAlloc vs MercuryPosterExt/preempt).
- 2026-12-19 05:26 GPU-18/gemini [r27-153 (9B5BB5C1)]: Loop 1 (SweetFPS.dylib adaptive range promotion, r27-153 9B5BB5C1, UBWC ON, thermal 0): Root-caused SpringBoard 30 Hz (3v) ticks via SweetFPS logging + ipsw a2s: UIKit.inProcessAnimationManager requests CADisplayLink setPreferredFrameRateRange:{20,120,30}, which bypassed SweetFPS's top=max check and locked frameInterval=3 (33.42 ms) during scroll deceleration/settle. Patched phone/fps/SweetFPS.m to promote setPreferredFrameRateRange when max>=60 && preferred in [20, target) while leaving _UIMotionEffectEngine (32 fps) and SBHClockApplicationIconImageView ({10,120,10}) untouched. Same-boot A/B vs baseline (gpu18-r153-base -> gpu18-r153-fps18-clean): transition-bench 3r active frames 2801->3583 (+27.9%), median-p50 11.2->11.1 ms, 2v 18.0%->12.9%, 3v 16.7%->3.3%, 4+v 6.6%->5.7%, hitch3+ 23.0%->9.3% (-13.7 pp), touch-active hitch3+ 22.7%->6.5% & 4+v 5.7%->3.1%, page-swipe windows now 95.7% 1v (p50 11.1 / p95 11.4 ms); pa27 trace --swipe round on-screen median 11.17->11.16 ms, p90 33.38->24.26 ms (-9.1 ms), hitch3+ 12.1%->9.2% (bb-frame motion p90 25.83->24.05, p99 41.91->39.22, >=3v 7.9%->5.9%). Next (Loop 2): diagnose & cut CC/NC GPU bottleneck (VfxLlnXh+TcmaBvcmA3LlnXhfs 24.5 ms / ~900 cyc/pt under FLUSH_PER_OVERLAP_AND_OVERWRITE, 18.5-19.0 ms CC frames, and backboardd display/rs little-core scheduling).
