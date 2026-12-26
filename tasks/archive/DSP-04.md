# DSP-04: Profile and cut SpringBoard CPU frame budget and app->backboardd wake latency during interactive swipes

| | |
|---|---|
| State | done |
| Owner | unassigned |
| Branch | `task/DSP-04` (worktree `~/wt27/DSP-04`) |
| Priority | tier 2 of 4 |
| Value / complexity | 4/5 (targets the CPU half of UI sluggishness: `SpringBoard` burning 49% of a core on little A55s during swipes, `app->bb msg -> bb wake` as the #1 per-frame gap 147×, and `touch -> app wake` p90 86.7 ms) / 3/5 |
| Phone use | heavy (`pa27 trace`, `sweet-cpu.py`, `tsample` + `a2s`, `sweet-prof.py`, `transition-bench.py` A/B) |
| Owner needed | yes (hands-on confirmation of snappier swipe/touch responsiveness) |
| Depends on | DSP-03, DSP-05 (idle baseline: telemetry panic, locationd spin, dasd/kernel_task, APFS) |
| Related | GPU-09, GPU-13 |
| Learnings | `display`, `perf`, `userland` |
| Visual check | no |
| Kernel changes | possible (`xnu/src/osfmk/kern/sweet_ui_sched.c` or `SweetFramebuffer.cpp` / `SweetHID`) |

## Problem

Even after `DSP-03` eliminated the 78k/s vtimer IRQ storm and thermal throttling, `DSP-03`'s live trace (`logs/traces/dsp03-r91-round-1217-172225/`) and `r27-93` 5-round benchmark show significant CPU-side UI latency:
- **`SpringBoard[29]/321`** burned **5,935 ms of CPU in a 12.1 s round trace (49.0% of a core)**, with **93.6% (`5,553 ms`) running on little A55 cores (CPU0–5)** while CPU6/7 were >70% idle (`kern.sweet_ui_bigcore=63` leaves `SpringBoard` untagged).
- **`app->bb msg -> bb wake`** was the #1 largest per-frame gap (`147×`, median `15.8 ms`, p90 `36.6 ms`), and **`touch -> app wake`** had p90 **`86.7 ms`** (median `5.7 ms`).
- `backboardd`'s `display` thread still ran `12–21%` on little cores during transitions (`rs` `26–36%` on little cores).

## Goal

Identify why `SpringBoard`'s main thread burns ~49% of a core during swipes and why `touch -> app wake` / `app->bb msg -> bb wake` add multi-vsync latency, then reduce CPU-side swipe/touch latency without hurting `backboardd` compositor placement.

## Steps

1. Capture a fresh `r27-93` trace (`pa27 trace dsp04-base 12 --swipe round`), `tsample SpringBoard 200 4000` (symbolicated via phone `a2s`), and `sweet_prof` on `SpringBoard` during active Home/NC/CC swipes to see what `SpringBoard[29]/321` is spending 49% CPU on.
2. Inspect `sweet-trace.py --chain` on the trace to determine why `app->bb msg -> bb wake` takes median `15.8 ms` (commit-to-`CADisplayTimer` phase misalignment vs thread wakeup delay vs `SpringBoard` CPU starvation).
3. Test targeted scheduling improvements in `sweet_ui_sched.c` (e.g., temporary big-core boost for `SpringBoard`/foreground app main thread during active touch windows while keeping CPU6 reserved for `backboardd` display, or tightening `rebal` pull latency) and/or fix any hot `SpringBoard` userland spin/IPC stall found in Step 1.
4. A/B benchmark with `transition-bench.py --rounds 5` and `sweet-trace.py --pace` / `--chain` (`touch->app`, `app->bb`, `SWEET SCANOUT` `touch->latch p95`, 3+v %), and confirm hands-on with the owner.

## Done when

- **verified (userland):** Root cause of `SpringBoard`'s 49% swipe CPU and `app->bb` / `touch->app` latency recorded via `pa27 learn`; `touch->app` p90, `app->bb` median/p90, and `SWEET SCANOUT` `touch->latch` p95 measurably improved on `r27-93+` without regressing `backboardd` little-core %.
- **human-verified:** Owner confirms interactive swipe/touch responsiveness feels noticeably snappier.

## Result log
- 2026-12-18 14:24 DSP-04/gemini [r27-116 (F2F18C11)]: merged: task/DSP-04 (22394e69c2 -> df7a5382aa) into main (local only, not pushed). Verified (userland) on r27-115 (3/3 cold boots 89.8 Hz, 0 lost ticks) and r27-116 (4/4 boot, rebal=7 default, panic 0, CRASH 0, display little 2%, rs little 15%, 3-round transition-bench hitch3+ 21.5% / 4+v 1.7%; bc511 eliminated rs contention at 14% little and pull storm at 319 pulls but washed Home swipes 88.7% vs 89.9% slow and 74.6% vs 76.0% active fast and trailed 23.9% vs 21.5% hitch3+ so default stays bigcore=63). Human-verified: owner tried the phone and approved merge ('I am okay to merge i just tried the phone out and it seems ok').
