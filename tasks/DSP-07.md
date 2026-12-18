# DSP-07: Investigate intermittent animation/gesture crawls (bb wake->submit 8-11 ms stalls, G-SE GPU queueing, 16-19 ms GPU frames, and untagged worker contention)

| | |
|---|---|
| State | done |
| Owner | unassigned |
| Branch | `task/DSP-07` (worktree `~/wt27/DSP-07`) |
| Priority | tier 2 of 4 |
| Value / complexity | 5/5 (directly targets why the exact same animation/gesture sometimes feels smooth at 90 Hz and sometimes crawls at 30-45 fps after DSP-06) / 4/5 |
| Phone use | heavy (`pa27 trace --pace`, `sweet-cpu.py`, `pa27 perf on` + `HM_PERF` / `hm-passes.py`, `tsample` + `ipsw dyld a2s`, `transition-bench.py` A/B) |
| Owner needed | yes (hands-on confirmation that intermittent crawls and hitches are eliminated) |
| Depends on | DSP-06 |
| Related | GPU-12, GPU-13, GPU-17, FS-03, FS-04 |
| Learnings | `perf`, `display`, `hmetal`, `userland` |
| Visual check | no |
| Kernel changes | possible (`sweet_ui_sched.c`, `sweet_a6xx.c`, `sweet_fb.c`, or `HakiosMetal.bundle` defer/submit path) |

## Problem

After `DSP-06` (`r27-126`, merged into `main`, defaults `kern.sweet_ui_bigcore=767`, `kern.sweet_ui_rebal=7`, `kern.sweet_ui_app_pull_us=2000`), fast Home flicks and transitions improved significantly (`-60%` `SpringBoard` `>11.1 ms` bursts, `-29%` touch-active `4+v` hitches), **but** hands-on testing and trace analysis on `r27-125`/`r27-126` show hitching and missed frames remain high, and the **exact same gesture varies wildly between smooth and crawling** (e.g., 6 swipes in a single 16 s `r27-126` round spanned `37.3 fps` to `60.2 fps`).

Trace evidence from `logs/traces/dsp07-r126-round-1218-175713/` (`16 s` Lock/Wake/Home/Pages/NC/CC, `658` frames, `121` late swipe intervals out of `275`) and `logs/traces/dsp06-r125-bc767-p2000-fast-1218-174358/` (`10 s` fast Home flicks) isolates **four distinct mechanisms**:

1. **`backboardd` `V -> B` (`bb wake -> GPU submit`) `8–11 ms` stalls (`gpu_late`: 41 frames / 16 in swipes; #1 largest gap per frame `151×`):**
   - Example frames in `dsp07-r126-round`:
     - `7631.1 ms` `swap 0x1d7f` (`2v gpu_late`): `V = -9.57 ms`, `B = +1.51 ms` (**`11.08 ms` in `backboardd` before `SwapBegin`!**), `gpu = 7.57 ms`.
     - `9108.9 ms` `swap 0x1dbb` (`2v gpu_late`): `SpringBoard` committed at `-2.25 ms` (took `1.43 ms`), `V = -10.42 ms`, `B = -0.17 ms` (**`10.25 ms` in `backboardd`!**), `gpu = 4.49 ms` -> missed edge by `3.77 ms`.
     - `9141.1 ms` `swap 0x1dbd` (`2v gpu_late`): `V = -9.60 ms`, `B = -1.27 ms` (**`8.33 ms` in `backboardd`!**), `gpu = 4.17 ms`.
   - `backboardd` also has untagged worker threads running `89–97%` on A55 little cores during transitions (`backboardd/9599` `426 ms`, `9498` `335 ms`, `896` `305 ms`).
2. **`G - SE` GPU queueing delay (`+10 ms` above GPU time) + `16–19 ms` GPU-bound frames (`gpu_long`: 109 frames / 73 in swipes — 60% of all swipe hitches!):**
   - Mid-weight frames (`8.16–9.05 ms` GPU) took **`17.4–19.8 ms` wall time** from `SwapEnd` to `GPU done` (`+9–11 ms` hidden queue/defer delay!):
     - `3546.1 ms` `swap 0x1cbf` (`3v`): `SE = -6.65 ms`, `G = +13.10 ms` (`19.75 ms` wall) for `gpu = 9.05 ms`.
     - `3612.3 ms` `swap 0x1cc3` (`3v`): `SE = -6.86 ms`, `G = +12.47 ms` (`19.33 ms` wall) for `gpu = 8.88 ms`.
     - `3677.2 ms` `swap 0x1cc7` (`2v`): `SE = -6.87 ms`, `G = +10.52 ms` (`17.39 ms` wall) for `gpu = 8.16 ms`.
   - Heavy transition frames (`4984–5056 ms`, `0x1cd4`/`0x1cd5`/`0x1cd7`) hit **`16.27–18.56 ms` pure GPU time**, exceeding the `11.14 ms` 90 Hz vsync budget by `1.5×`.
3. **Remaining `SpringBoard` `mixed` CPU bursts & untagged helper threads (`app_rate`: 30 swipe hitches):**
   - On `dsp06-r125-bc767-p2000-fast`, `SpringBoard` `all-big` bursts never exceeded `8.92 ms` (`p99 2.54 ms`), but `162` `mixed` bursts (preempted off CPU7 by `backboardd` `433×/10 s`, then waiting `2 ms` on A55) stretched to `p90 27.18 ms` / `max 99.40 ms` (`A -> C = 14–26 ms` on `0x2fc7`/`0x2fc9`/`0x2fcd`/`0x2fe5`, `0x1da2`/`0x1da3`).
   - On `dsp07-r126-round`, `SpringBoard/3452` burned `1,078 ms` (`96%` A55) and `SpringBoard` main thread was woken `749×` by untagged `SpringBoard` worker threads (`8849` `485×`, `9462` `264×`, `3452` `226×`).
4. **Why it's intermittent (same gesture smooth vs. crawl):**
   - Background CPU/GPU bursts (`MercuryPosterExtension` `1,116 ms`, `WidgetRenderer_Default` `917 ms`, `MTLCompilerService` `600 ms`, `triald` `645 ms`, `cfprefsd` `728 ms`, `kernel_task/252` UFS polling `1,876 ms`) + phase sensitivity around `bb tick ph = 1.55 ms` (a `1–2 ms` jitter flips a frame across the edge into a `2v`/`3v` cascade, or stalls `G - SE` behind a queued IB).

## Goal

Pinpoint and eliminate the primary causes of the intermittent crawls on `r27-126+`:
1. Explain and cut the **`8–11 ms` `backboardd` `V -> B` (`bb wake -> GPU submit`) stalls** (`gpu_late` and #1 largest-gap-per-frame).
2. Explain and cut the **`+9–11 ms` `G - SE` wall-vs-GPU queueing gap** on `8–9 ms` GPU frames (`0x1cbf`/`0x1cc3`/`0x1cc7`), and identify which passes/pipelines drive the `16–19 ms` `gpu_long` transition frames (`0x1cd4`/`0x1cd5`).
3. Determine whether `SpringBoard` untagged helper threads (`3452`, `8849`, `9462`) or `app_pull_us` / `preempt` handoff cause the `22–27 ms` `mixed` `A -> C` bursts, and whether `transition-bench.py` should filter out idle `11.2 Hz` Clock-icon windows (`touch->latch n == 0`) by default so A/B runs aren't noisy.

## Steps

1. Inspect `dsp07-r126-round-1218-175713/perfetto.json` (or write a small Python slice inspector on `trace.swtr`) around:
   - **`V -> B` stalls** (`t = 7615..7635 ms`, `9095..9145 ms`): see what `backboardd[63]/845` (`display`), `1987` (`render-server`), and `825` (`hakios.metal.defer`) are blocked on or waiting for during those `8–11 ms`.
   - **`G - SE` queueing stalls** (`t = 3525..3680 ms`): see what GPU submits (Ring 0 vs Ring 1, `MercuryPosterExtension`, prior `backboardd` IB, or `hakios.metal.defer` submit delay) sit between `SE` and `G`.
2. Record a `pa27 perf on --restart` (`HM_PERF=0xf`) trace of one `round` to get exact per-encoder/per-pass `S0`/`S1` submit-gate timestamps and GPU pass times for the `16–19 ms` `gpu_long` frames (`0x1cd4`/`0x1cd5`).
3. Identify the thread names/roles of `SpringBoard/3452` (`1,078 ms` on A55) and `backboardd/9599`, `9498`, `896` (`tsample` + `ipsw dyld a2s` or `thread_info`), and check if `SpringBoard` main thread is synchronously waiting on them during swipes.
4. Implement the highest-impact fix(es) from Steps 1–3, plus optionally add touch-active window reporting to `tools/agent/transition-bench.py` so idle `11.2 Hz` Clock-icon windows (`touch->latch n == 0`) don't pollute `4+v` counts.
5. Verify with paired `pa27 trace --pace` (Home flicks + `round`) and 3-round `transition-bench.py` A/B, then confirm hands-on with the owner.

## Done when

- **verified (userland):** Root causes of the `8–11 ms` `V -> B` stalls and `+10 ms` `G - SE` queueing delay recorded via `pa27 learn`; `round` trace `gpu_late` and `gpu_long` swipe hitches and `transition-bench.py` touch-active `hitch3+`/`4+v` measurably reduced on `r27-126+` with zero regressions.
- **human-verified:** Owner confirms intermittent gesture/animation crawls are noticeably reduced.

## Stop and report if

- The remaining `gpu_long` (`16–19 ms`) frames are purely Adreno 620 shader/bandwidth limits already at hardware floor (document exact per-pass breakdown from `HM_PERF` and split out shader/GMEM follow-up).

## Result log
- 2026-12-18 18:03 DSP-07/antigravity [r27-126 (CE66694B)]: Read learnings (display L2,L5-L9; perf L1-L26; hmetal L1-L27; userland L4-L15). Analyzed dsp07-r126-round perfetto.json: (1) CA 0x000 (CADisplayTimer) drifts -0.65 ms/s against panel VSYNC (published 11137041 ns vs panel 11142416-11145000 ns), sweeping a full 11.14 ms cycle every ~17s so identical 8.5 ms frames alternate between 90 fps and 45 fps; (2) kern.sweet_gpu_preempt is 0 (ready=1) so MercuryPosterExtension/WidgetRenderer 15-23 ms IBs block backboardd head-of-line for 11-20 ms; (3) backboardd itself has 19-24 ms GPU submits at t=10.5-11s and 14.3-14.9s. Next: inspect SweetFramebuffer vsync phase/publish + GPU-13 caveats + HM_PERF pass profile.
- 2026-12-18 18:19 DSP-07/antigravity [r27-127 (D40DCD55)]: READY FOR OWNER HANDS-ON TEST on r27-127 (05919fd, merge-check ok, panic 0 CRASH 0, 8527 klog lines). Implemented: (1) default kern.sweet_gpu_preempt=2 (keeping sweet_bg_gpu_pace_ms=66 after A/B showed pace=0 regressed hitch3+ 20.7%->24.6%); (2) 16-frame boot INTF1 measure + 7/8 EWMA fFcSmoothNs + 0.025% (2.8 us) republish (published auto-updated 11136750->11143392 ns vs warm panel 11144416 ns); (3) touch-active (touch->latch n>0) summary in transition-bench.py. Verified (userland): 16s round preempt=0->2 active 1v 66.1%->80.0%, hitch3+ 14.6%->5.3%, p90 31.41->22.37 ms; r27-127 3-round default hitch3+ 19.0% (touch-active 18.8%), swap->latch avg 14.0 / max 49.7 ms, 1640 CP_SW switches (517 busy R1->R0, avg 345 us, 0 faults/hangs). HM_PERF confirmed remaining 16-24 ms gpu_long frames are R 1125x2436 sys c3 load/store at A620 LPDDR4X 15.5-21.2 GB/s ceiling (85.9% of backboardd GPU time). Next: owner hands-on check on r27-127, then merge task/DSP-07 to main.
- 2026-12-18 18:44 DSP-07/antigravity [r27-127 (D40DCD55)]: merged: task/DSP-07 (05919fd) into main; human-verified on r27-127 ('it's absolutely much smoother'); 63s Control Center SpringBoard hang diagnosed as userland main-thread block (0 GPU/preempt/kernel faults) and split into USR-08. [no new learnings: All DSP-07 learnings (display L10, perf L27) were already recorded prior to the paused close-out; owner-approved merge only.]
