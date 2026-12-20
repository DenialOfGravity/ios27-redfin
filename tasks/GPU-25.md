# GPU-25: Analyze slow-motion stutter video and fix remaining UI frame drops

| | |
|---|---|
| State | done |
| Owner | GPU-25/antigravity |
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
- 2026-12-20 01:13 GPU-25/antigravity [r27-161 (ADCE4FE3)]: starting: created task/GPU-25 worktree, located 240fps 8x slow-motion clip PXL_20261219_235407550.mp4 (11598 frames = 48.3s real-time, recorded 2026-12-20 00:54-00:55 CET on r27-161); read learnings display (L1-L19), perf (L1-L9, L36-L42), hmetal (L36-L38), tooling (L23-L34). Next: extract 12+ spread-out overview frames and run PWM-immune programmatic frame-pacing cadence analysis across 12 sampled windows.
- 2026-12-20 01:19 GPU-25/antigravity [r27-161 (ADCE4FE3)]: video analysis done (12 spread-out 14s samples = 309 clean steady-motion OLED intervals via PWM-immune U+L subpixel 2D NCC staircase tracker): panel refreshes cleanly at 90Hz (no hardware/DSI/TE slip; S05 Home hits 96.1% 1v, S03 Settings 95.3% 1v), overall 1v=71.5% 2v=13.9% 3v=6.8% 4+v=7.8% (closely matching owner-home-1 kdebug 73.1% 1v). Three consistent stutter types found on OLED glass: (A) Home Page 1->2 deceleration dropping to 22-30Hz (3v/4v runs in S04), (B) sustained 1v<->2v (45-60Hz) and 2v/3v runs on Home Page 2->App Library (S06: 31.4% 1v) and App Switcher (S10/S11: 50.0% 1v), (C) mid-swipe 100-180ms freezes (S01/S06/S07/S11). Next: live kdebug+CPU+GPU traces on r27-161 targeting Home Page 1->2->App Library and App Switcher.
- 2026-12-20 01:38 GPU-25/antigravity [r27-161 (ADCE4FE3)]: root-cause correlation done on r27-161: (1) App Library framecap = 13.26 ms GPU (> 11.13 ms vsync), with 4.15 ms (31%) in 576x1280 backdrop downsample + 2x narrow_blur_15 at CA_BACKDROP_SCALE=2, directly explaining S06_Home_3's 31.4% 1v; (2) App Switcher trace has 74/83 (89%) 2v drops from gpu_late because free-running CADisplayTimer wakes 4.29 ms (p90 6.93 ms) after VSYNC and sweeps across INTF_FRAME_COUNT (RD_PTR_IRQ - 1.52 ms = +9.61 ms); live test of kern.sweet_frame_info=3 shift_us=3000 locked Flip phase dead-center at 4.28..7.86 ms, cutting Switcher hitch3+ 14.0->7.5% (-46%), stalls>=100ms 13->5 (-62%), touch->latch p95 62.8->43.8 ms (-30%), and raising swipe FPS 40.4->50.9 (+26%); (3) during Home/Switcher swipes, WidgetRenderer_Default (886 ms) and MTLCompilerService (295 ms) steal P-cores c6/c7, spilling SpringBoard/14108 onto A55 little cores (451-460 ms). Next: A/B test CA_BACKDROP_SCALE=3..4 on App Library/CC, full realuse-bench A/B of kern.sweet_frame_info=3, and inspect P-core eviction of SpringBoard.
- 2026-12-20 03:03 GPU-25/antigravity [r27-164 (0A8E6889)]: OWNER ACTION: hands-on smoothness check on r27-164 (task/GPU-25 56c563e, kernel 8e95ff9, UUID 0A8E6889). Verified (userland): 240 fps slow-mo 12-sample cadence (71.5% 1v) matches kdebug (0 OLED/DSI/TE slip); r27-164 fixes SpringBoard A55 spill (0% little / 100% P-core), defers Widget/Poster Ring-1 GPU on touch/anim (bg_yield=3), raises active framehold=95%, and phases sweet_scan_thread latch sleep to RD_PTR_IRQ+750us + flipVirqN [T_fc,TE] 9 ms fix (586/589 latches at +0.81 ms, wakeups -60%). Same-boot ABBA realuse-bench: switcher hitch3+ 6.1->1.9% (-69%) / tot p95 56.7->31.9 ms (-44%), home-full 1v 82.6->88.1% / hitch3+ 8.5->4.8%, home-today stalls100 12.5->5.0 / Widget GPU -79%, home-flicks tot p95 79.8->62.2 ms, cc hitch3+ 1.2->0.15%. >15 min uptime, panic 0, CRASH 0, idle 47.8C/0.9%/652&806MHz, merge-check ok. Next: merge task/GPU-25 into main once owner confirms hands-on.
- **2026-12-20 — Owner hands-on confirmation (`human-verified`):** Owner confirmed on `r27-164`: *"it's noticeably better, but still with some stutter that is intended to be addressed further in gpu-26"*, and approved merge to `main` and push to `origin`.
- **Summary of landed fixes (`r27-164`, kernel `8e95ff9`, UUID `0A8E6889-C12F-3EE7-8A07-6733D4FC8DF5`):**
  - `sched_clutch.c` + `sweet_ui_sched.c` + `sweet_cpufreq.c`: `kern.sweet_edge_p_pin=7` (bit 4 pins `SpringBoard` + true foreground user `.app` main threads to P-cores while keeping `backboardd` FIXPRI strictly prioritized and excluding `AccessibilityUI`/`systemstatusd`/`kbd`/`InputUI`/`backboardd`/`*Poster*`/`*Widget*`/`*Extension*`/`*Service*`/`*UIServ*`); `kern.sweet_gov_framehold=95` (active `<50 ms` animations only; idle settles to `652/806 MHz`, `47.8 °C`, `0.9%` CPU).
  - `sweet_gpu.c`: `kern.sweet_bg_gpu_yield=3` (bit 2 defers `Poster`/`WidgetRenderer` Ring-1 submits in `40 ms` steps up to `500 ms` during touch/active animation).
  - `SweetFramebuffer.cpp` + `sweet_fb_sysctl.c`: `kern.sweet_scan_latch_irq=1` (phases `sweet_scan_thread` sleep to `sweet_virq_last + 750 µs` / next period `+ 750 µs` + `flipVirqN` `[T_fc, RD_PTR_IRQ]` `9 ms` false latch delay fix -> `586/589` latches at `+0.81 ms`, wakeups `-60%`); opt-in `kern.sweet_frame_info` bit `8` (`1/16` throttle, default `1` unchanged).
- 2026-12-20 03:12 GPU-25/antigravity [r27-164 (0A8E6889)]: merged: task/GPU-25 (56c563e) into main (59ee6ad); human-verified by owner on r27-164 (0A8E6889: 'noticeably better, residual stutter tracked for GPU-26') [no new learnings: display/hmetal/perf learnings already recorded at 03:03 before owner hands-on confirmation]
