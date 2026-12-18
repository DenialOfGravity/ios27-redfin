# DSP-06: Reduce SpringBoard fast-flick app_rate hitches, 30 Hz idle Home ticks, and A55 CPU bursts

| | |
|---|---|
| State | done |
| Owner | unassigned |
| Branch | `task/DSP-06` (worktree `~/wt27/DSP-06`) |
| Priority | tier 2 of 4 |
| Value / complexity | 4/5 (targets the remaining fast-flick Home `app_rate` hitches where `SpringBoard` runs 97–99% on A55s with 27–36 ms p99 bursts and fires continuous 30 Hz idle ticks) / 3/5 |
| Phone use | heavy (`pa27 trace`, `sweet-cpu.py`, `tsample`/`sweet-prof.py`, DSC symbolication, `transition-bench.py` A/B) |
| Owner needed | yes (hands-on confirmation of smoother fast Home flicks if scheduler/userland changes land) |
| Depends on | DSP-04 |
| Related | GPU-09, GPU-13, USR-07 |
| Learnings | `perf`, `display`, `userland` |
| Visual check | no |
| Kernel changes | possible (`xnu/src/osfmk/kern/sweet_ui_sched.c` or AMP/Edge scheduler topology, or userland/shim fix) |

## Problem

After `DSP-04` (`r27-116`, merged at `df7a5382aa`) fixed the 60→90 Hz boot settle race (`0` lost ticks, `89.8 Hz` locked) and defaulted `kern.sweet_ui_rebal=7` (`backboardd` `display` `1–2%` little, `render-server` `14–15%` little, slow Home swipes `89.9%` 1v), fast `140 ms` Home flicks remain bottlenecked on `SpringBoard`:

1. **`SpringBoard` main thread runs 97–99% on little A55 cores (`CPU0–5`)** under default `kern.sweet_ui_bigcore=63`:
   - `r27-116 bc63-r7-slow` (`logs/traces/dsp04-r116-bc63-r7-slow-1218-141649`): `SpringBoard[29]/304` burned `6,653 ms` in 10 s (`97%` A55 / `3%` big), `149` bursts >`11.1 ms` (all-silver `p90 22.1 ms`, `p99 36.4 ms`, `max 50.0 ms`); woke onto A55 `735×` with a big core idle `87%` of the time.
   - `r27-116 bc63-r7-fast` (`logs/traces/dsp04-r116-bc63-r7-fast-1218-141727`): `2,874 ms` (`99%` A55 / `1%` big), `71` bursts >`11.1 ms` (all-silver `p99 27.1 ms`, `max 50.5 ms`), waking onto A55 `1,211×` with a big core idle `98%` of the time. `app_rate` accounts for `62` of `71` late swipe intervals (`76.0%` 1v / `13.8%` 3+v on active `GPU >= 0.5 ms` frames).
2. **Continuous `30 Hz` idle Home screen ticks:** Even between swipes, the Home screen emits `~114–115` frames per 10 s at `33.4 ms` intervals with `0.03–0.08 ms` GPU and `0.7–1.0 ms` `app->msg` gaps. These wake `SpringBoard` and `backboardd` continuously and pollute fast-flick swipe metrics (`sweet-trace.py` 700 ms post-lift window absorbs ~10 idle `3v` frames per flick into `app_rate`).
3. **Home swipe `SpringBoard` CPU hot stacks (`pf:scratch/DSP-04/sb-fast-tsample.txt`, `sb-fast-a2s.txt`):**
   - `450` samples (`5 ms` interval) across 6 fast Home flicks: `206` active on-CPU samples (`45.8%`).
   - Top inclusive images: `UIKitCore` `100.0%` (`14` leaf), `UpdateCycle` `58.7%`, `QuartzCore` `57.3%` (`24` leaf), `SpringBoardHome` `54.4%`, `libdispatch` `33.0%`, `BaseBoardUI` `30.6%`, `libobjc`/`libobjcMsgSend` `28.7%` (`50` leaf), `Gestures` `13.6%`, `ChronoUIServices` `13.1%`.
   - Top active private-framework frames (`<redacted>` in `a2s`): `UpdateCycle+0xbf4` (`58.3%`), `UIKitCore+0x6a5f8 / +0x6a398` (`57.3%`), `SpringBoardHome+0x1619c` (`34.0%`), `BaseBoardUI+0x1950 / +0x1790 / +0x1904` (`28.2%`), `SpringBoardHome+0x112eac` (`27.7%`), `SpringBoardHome+0x309db0 / +0x4e2a8 / +0x30a888 / +0x30fbc0 / +0x4fb6c` (`22–26%`), `QuartzCore+0xd5908 / +0x1bcc8 / +0xd5af8 / +0xd4e10` (`23%`).
   - Top leaf hotspots: `objc_msgSend` (`7.3%`), `madvise` (`6.3%`), `libsystem_malloc` (`5.3%`), `__sysctl` (`1.5%`), `getxattr` (`1.5%`), `SwiftUICore $s7SwiftUI6_GlassV9DiffusionVMa` (`0.5%`).
4. **Why naive `bigcore=255` and idle-only `bigcore=511` both failed to win default (see `docs/learnings/perf.md`):**
   - **`bigcore=255` (`r27-115`, bits `64|128`):** Cut `SpringBoard` >`11.1 ms` bursts `68 -> 32` and lifted fast-flick active-motion `1v` from **`69.5%` → `84.1%`** (`3+v 18.8% → 7.7%`, best burst `37/37` 1v @ `81.0 fps`), **but regressed 3-round `transition-bench.py`** (`hitch3+ 22.7% → 25.2%`, `4+ 68 → 114`) because `SpringBoard` and `backboardd` `render-server` both target CPU7 (Prime), pushing `render-server` from `14%` → `39%` little-core time and triggering an `8×` A55 pull storm (`307 → 2,570` pulls, `340` expired).
   - **`bigcore=511` (`r27-116`, bit `256` idle-only `appmain`):** Eliminated `render-server` contention (`14%` little vs. `15%` on `bigcore=63`) and the pull storm (`319` pulls, `15` expired), **but washed Home swipes** (slow `88.7%` vs. `89.9%` 1v; fast active `74.6%` vs. `76.0%` 1v) and slightly trailed on `transition-bench` (`hitch3+ 23.9%` vs. `21.5%`, `4+ 75` vs. `60`) because once `backboardd` preempts `SpringBoard` off CPU7 (`185–434×/10 s`) with no pull back, `SpringBoard` finishes `69–78%` of Home swipe CPU on A55s.

## Goal

1. Identify what drives the continuous `30 Hz` idle Home screen ticks and resolve the top redacted `SpringBoardHome` / `BaseBoardUI` / `UIKitCore` / `QuartzCore` fast-flick CPU hotspots.
2. Cut `SpringBoard` fast-flick CPU bursts (> `11.1 ms`) and active-motion `app_rate` hitches—either by eliminating unnecessary userland work / 30 Hz idle ticks or via a non-thrashing big-core placement/AMP rule (e.g., long-burst promotion or native AMP/Edge pset topology)—**without** regressing `backboardd` `display`/`render-server` little-core share or 3-round `transition-bench.py`.

## Steps

1. Resolve the redacted Objective-C selectors for the top `SpringBoardHome`, `BaseBoardUI`, `UIKitCore`, and `QuartzCore` offsets in `pf:scratch/DSP-04/sb-fast-tsample.txt` (using DSC tooling / `ipsw` or on-phone `imgdump methods`) and capture a `sweet-prof.py` profile on `SpringBoard` during idle and fast Home flicks.
2. Trace the source of the continuous `30 Hz` (`33.4 ms`, `0.03–0.08 ms` GPU) idle Home screen ticks (e.g., widget / `ChronoUIServices` / `PosterBoard` / `CADisplayLink` / status bar / Liquid Glass animation) and check whether they are avoidable or an expected iOS 27 Home feature.
3. Evaluate targeted fixes:
   - Userland/config fix if a runaway timer, `madvise`/`getxattr` churn, or widget/poster loop is causing avoidable `SpringBoard` work.
   - Scheduler refinement if CPU work is inherent to iOS 27 `SpringBoardHome` (e.g., burst-threshold A55→big pull only when a big core is idle AND `SpringBoard` has already run ≥`2–4 ms` on A55 with rate limiting, or native AMP/Edge cluster scheduling so `SpringBoard` migrates cleanly without thrashing `render-server`).
4. A/B benchmark on paired slow/fast Home swipes (reporting both raw and `GPU >= 0.5 ms` active-motion `1v`/`3+v`) and 3-round `transition-bench.py` against `r27-116` (`bigcore=63`, `rebal=7`), confirming `display` ≤ `2%` little and `render-server` ≤ `15%` little.

## Done when

- **verified (userland):** Root cause of the `30 Hz` idle Home ticks and top `SpringBoardHome`/`BaseBoardUI` fast-flick CPU stacks recorded via `pa27 learn`; fast-flick active-motion `1v` % and `SpringBoard` >`11.1 ms` burst count measurably improved on `r27-116+` with zero regression on `backboardd` little-core % or 3-round `transition-bench.py` `hitch3+` / `4+v`.
- **human-verified:** Owner confirms fast Home flicks feel smoother with no regression in CC/NC/App Switcher transitions.

## Stop and report if

- `SpringBoard` fast-flick CPU is purely inherent iOS 27 SwiftUI/Liquid Glass work on A55s and cannot be promoted safely without native AMP/Edge pset support (document exact threshold and link to AMP topology task).

## Result log
- 2026-12-18 17:24 DSP-06/antigravity [r27-124 (1F11DC27)]: started DSP-06: read perf L1-L25 (esp L7, L8, L24, L25), display L7-L9, userland L12-L14; next: inspect DSP-04 SpringBoard tsample/a2s stacks, resolve private-framework selectors, trace 30 Hz idle Home ticks
- 2026-12-18 17:51 DSP-06/antigravity [r27-126 (CE66694B)]: r27-126 verified (defaults bigcore=767, rebal=7, app_pull_us=2000; panic 0, CRASH 0, merge-check ok); awaiting owner hands-on check of fast Home flicks and transitions before merging task/DSP-06
- 2026-12-18 17:57 DSP-06/antigravity [r27-126 (CE66694B)]: merged: task/DSP-06 (a28b7b42) into main. Verified (userland) on r27-125 A/B (fast 140 ms flicks active 1v 61.6% -> 73.7%, 4+v 8.8% -> 3.4%, SpringBoard >11.1 ms bursts 88 -> 35 -60%; touch-active 3-round transition-bench 4+v 168/166 -> 119 -29%, display 2% / rs 13% little, SpringBoard 61% big) and r27-126 (CE66694B, 396 s uptime, panic 0, CRASH 0, defaults 767/7/2000). Human-verified: owner confirmed 'it's significantly better' and approved merge; filing DSP-07 for remaining intermittent crawl/hitching.
