# GPU-25: Analyze slow-motion stutter video and fix remaining UI frame drops

| | |
|---|---|
| State | blocked (owner hands-on check) |
| Owner | antigravity |
| Branch | `task/GPU-25` (worktree `~/wt27/GPU-25`) |
| Priority | tier 1 of 4 |
| Value / complexity | 5/5 (grounds remaining perceived UI stutter directly in high-speed slow-motion video frame cadence and correlates visible hitches with kdebug/GPU/display telemetry) / 3/5 |
| Phone use | medium (trace capture, optional replay of `owner-home-1` slices, A/B verification) |
| Owner needed | yes (provide the slow-motion video clip and confirm hands-on smoothness after fixes) |
| Depends on | GPU-24 |
| Related | GPU-24, DSP-08, DSP-18, GPU-22, GPU-23 |
| Learnings | `perf`, `display`, `hmetal`, `tooling` |
| Visual check | no (turn UBWC scanout off only if any HakiosMetal rendering changes are made) |
| Kernel changes | commits on `task/GPU-25` in `xnu/src` (if display/pacing/scheduler changes are needed) |

## Problem

After `GPU-24` (`r27-161` + `HakiosMetal 53399f54fa`, merged at `203d8c9`), the owner confirmed hands-on that UI smoothness is better than before, but residual stutter is still visible and the owner recorded a slow-motion video of it.

Known remaining stutter candidates carried forward from `GPU-24`'s `owner-home-1` analysis (`~/ios27-redfin-data/logs/traces/owner-home-1-1219-234903/`):
- **2v (`45 Hz`) `flip` / `gpu_late` cadence misses (~35% of late frames across Home, Settings, Switcher, CC):** `MDP_CTL_FLUSH` latches at `INTF_FRAME_COUNT` (~1.55 ms before `RD_PTR_IRQ`), while CoreAnimation's free-running `CADisplayTimer` drifts across that cutoff (`display L13`, `display L15`), causing even light 3.3 ms Home frames and 8–10 ms CC frames to alternate `1v ↔ 2v`.
- **Control Center CPU + GPU ceiling:** `backboardd` `start->submit p50=9.42 ms` (`disp_on 7.58 ms`, `def_on 4.79 ms`) and `GPU p50=10.85 ms` (`p90=16.46 ms`, 59 passes) sit right on the 11.14 ms 90 Hz budget.
- **Home / Today View / App Switcher residual hitches:** `SpringBoard` `app_rate` / stale drag latches (including `libate.dylib` ASTC compression on `SpringBoard` workers), `backboardd` worker threads on A55s, and heavy multi-pass Switcher frames.
- Replayable 180 Hz touch slices from `owner-home-1` are already extracted at `~/ios27-redfin-data/scratch/GPU-24/replays/owner-{home,settings,switcher,cc,full}.tsv`.

## Goal

1. Inspect the owner's slow-motion video frame-by-frame (measure exact display refresh cadence, duplicated/held frames, tearing, touch-to-motion lag, and which gestures/transitions exhibit visible stutter).
2. Correlate the exact visible stutter patterns in the video against live `pa27 handtrace` / `sweet-trace.py --pace --chain` / `framecap` data on `r27-161+` (to rule out any remaining blind spot between what the panel displays and what our metrics report).
3. Design, implement, and A/B-verify targeted fix(es) for the dominant visible stutter root cause(s).

## Steps

1. Receive the slow-motion video file from the owner (keep outside git in `~/ios27-redfin-data/scratch/GPU-25/`).
2. Analyze the video frame-by-frame (e.g., `ffprobe` / `ffmpeg` / `read_file` video frames + frame-diff cadence script) to classify every visible hitch: single dropped frame (`2v` judder), multi-frame freeze (`3+v` / `>=100 ms`), touch-start lag, spring-deceleration hitch, or partial update/tear.
3. Capture a matching live `pa27 handtrace` (or replay the matching `owner-*.tsv` gesture) to tie the observed visual stutter to exact kernel/display/GPU/userland events.
4. Implement and same-boot A/B verify the fix(es), then get owner hands-on confirmation (and follow-up slow-mo check if helpful).

## Done when

- Slow-motion video frame cadence report is completed and matched to live telemetry (`verified (userland)`).
- Top root cause(s) identified in the video are fixed and verified via same-boot A/B (`verified (userland)`).
- Owner confirms hands-on improvement (`human-verified`).

## Stop and report if

- The video shows a display/panel-level artifact (e.g. panel self-refresh, DSI/TE slip, or scanout glitch) that disagrees with kernel `INTF_FRAME_COUNT` / `SCAN_LATCH` timestamps — report immediately before tuning userland/GPU.

## Result log

- **2026-12-20 — Slow-motion video cadence report (`verified (userland)`):**
  - Analyzed owner's 8× slow-motion recording (`240 fps` capture, `30 fps` playback, `48.3 s` real-time on `r27-161`, stored outside git at `~/ios27-redfin-data/scratch/GPU-25/slowmo.mp4`) using a PWM-immune horizontal-box-normalized log-luminance 2D NCC staircase tracker (`analyze_staircase.c`) across 12 spread-out 14 s samples (`S01..S12`, 309 active OLED intervals).
  - **No panel/DSI/TE/hardware slip:** OLED refreshes cleanly at `89.8 Hz` (`2,3,3` camera frames). Combined video cadence (`1v 71.5%`, `2v 13.9%`, `3v 6.8%`, `4+v 7.8%`) matches `owner-home-1` kdebug (`73.1% 1v`).
  - Scene breakdown: Settings (`S01–S03`) `85.2% 1v` (up to `95.3%`), Home (`S04–S08`) `65.8% 1v` (`S05` `96.1%`, `S06` Page 2→App Library `31.4% 1v`, `S07` `125 ms` freeze), Spotlight (`S09`) `81.8% 1v`, App Switcher (`S10–S11`) `50.0% 1v` / `35.0% 2v` + `100–221 ms` freeze, Lock/NC (`S12`) `57.9% 1v` / `31.6% 3v`.
- **2026-12-20 — Root causes matched in live `r27-161` traces & GPU framecaps (`verified (userland)`):**
  1. `SpringBoard` main thread spilled `451–460 ms` onto A55 E-cores per 12 s trace because `SweetCLPC` sets `kern.sweet_ui_bigcore=0`, disabling `TH_SFLAG_SWEET_UI_APPMAIN` tagging (`perf L43`).
  2. `WidgetRenderer_Default` submitted `18.1 ms` sysmem passes (`2× 5.41 ms` non-preemptible `primitive_gradient` draws on `1024×1632` UBWC, `89.9 ms` `longIB`, `38.3 ms` `r1→r0` preemption stall) and burned `886 ms` P-core CPU mid-gesture.
  3. Exact SM7250 command-mode latch timing decoded from traces: `INTF_FRAME_COUNT` and `PP0_DONE` fire at `RD_PTR_IRQ - 1.43 ms` (prior DSI transfer end), while `MDP_CTL_FLUSH` clears `2.13 ms` later at `RD_PTR_IRQ + 0.70 ms` (`TE + 0.20 ms`). Requiring `frames >= 1 && bits` held ~15% of flips (`115/780`) landing in `[T_fc, RD_PTR_IRQ]` for an extra `9.0 ms`, and active `250 µs` polling in `sweet_scan_thread` caused `6,600–7,575` wakeups / `206–254 ms` E-core CPU per 12 s trace (`display L21`).
  4. Heavy blur ceilings (`App Library` `13.26 ms` GPU, `Control Center` `12.35 ms` GPU; `CA_BACKDROP_SCALE=3|4` tested and confirmed ineffective at shrinking the `576×1280` backdrop) and free-running `CADisplayTimer` phase drift (`display L20`; `1/16` `frameInfo` bit 8 tested: boosted Switcher to `77.4% 1v / 1.1% hitch3+ / max 44.7 ms` but dropped `home-today` to `42.1% 1v`, confirming `kern.sweet_frame_info=1` stays default pending `DSP-18`).
- **2026-12-20 — Kernel fixes on `task/GPU-25` (`8e95ff9`, `r27-164`, UUID `0A8E6889-C12F-3EE7-8A07-6733D4FC8DF5`, `verified (userland)`):**
  - `sched_clutch.c` + `sweet_ui_sched.c` + `sweet_cpufreq.c`: `kern.sweet_edge_p_pin=7` (bit 4 pins `SpringBoard` + true foreground user `.app` main threads to P-cores while keeping `backboardd` FIXPRI strictly prioritized and excluding `Poster`/`Widget`/`Extension`/`Service`/`UIServ`/`AccessibilityUI`/`systemstatusd`/`kbd`/`InputUI`); `kern.sweet_gov_framehold=95` (active `<50 ms` animations only; idle settles to `652/806 MHz`, `47.8 °C`, `0.9%` CPU).
  - `sweet_gpu.c`: `kern.sweet_bg_gpu_yield=3` (bit 2 defers `Poster`/`WidgetRenderer` Ring-1 submits in `40 ms` steps up to `500 ms` while touch is down or `backboardd` is actively animating).
  - `SweetFramebuffer.cpp` + `sweet_fb_sysctl.c`: `kern.sweet_scan_latch_irq=1` (phases `sweet_scan_thread` sleep to `sweet_virq_last + 750 µs` / next period + `750 µs` and adds `flipVirqN` check so `[T_fc, RD_PTR_IRQ]` flips latch at `TE + 0.20 ms` instead of waiting `+9.0 ms`); opt-in `kern.sweet_frame_info` bit 8 (`1/16` throttle, default `1` unchanged).
  - **Trace check (`gpu25-r164-home-1220-024730`):** `SpringBoard` and all 3 `backboardd` threads 100% P-core / 0% E-core (`0` `SpringBoard` preemptions of `backboardd`); `SCAN_LATCH` in `[0.0, 1.5) ms` after `VSYNC` on `586/589` (`99.5%`, median `0.81 ms`; `9 ms` late `[T_fc, TE]` latches dropped `115/780 → 2/589`); `sweet_scan_thread` wakeups `7,575 → 3,023` (`-60%`), CPU `206–248 → 150 ms` (`-35%`).
  - **Interleaved ABBA `realuse-bench.py` (`--dur 12`, same boot on `r27-164`, `NEW 7/3/95/1` vs `OLD 3/1/65/0`):**
    - `switcher`: `hitch3+ 6.1% → 1.9%` (`-69%`), `stalls100 16.5 → 4.5` (`-73%`), `s2l 14.7 → 10.2 ms` (`-31%`), `tot p95 56.7 → 31.9 ms` (`-44%`), `max 98.7 → 61.2 ms`.
    - `home-full`: `1v 82.6% → 88.1%` (`+5.5 pp`), `hitch3+ 8.5% → 4.8%` (`-44%`), `s2l 12.2 → 9.3 ms` (`-24%`), `tot p95 103.7 → 79.3 ms` (`-24%`), `WidgetRenderer 158 → 102 ms`.
    - `home-today`: `1v 67.3% → 90.0%` (`83.3%` on heavy `4.6 s` GPU arm), `hitch3+ 5.7% → 3.8%`, `stalls100 12.5 → 5.0` (`-60%`), `s2l p95 24.5 → 14.0 ms` (`-43%`), `WidgetRenderer 548 → 115 ms` (`-79%`).
    - `home-flicks`: `s2l p95 18.9 → 15.0 ms` (`-21%`), `tot p95 79.8 → 62.2 ms` (`-22%`), `WidgetRenderer 76 → 44 ms` (`-42%`).
    - `cc`: `1v 51.7% → 52.8%`, `hitch3+ 1.2% → 0.15%`, `stalls100 1.5 → 0.5`, `max 23.0 ms` (clean arm).
  - **Stability (`r27-164`):** `> 15 min` uptime, `panic 0, CRASH 0`, idle `47.8 °C / 0.9% CPU / 652 & 806 MHz`, display/touch/Wi-Fi working.
  - **Next:** Waiting on `OWNER ACTION` hands-on smoothness confirmation before merging `task/GPU-25` into `main`.

