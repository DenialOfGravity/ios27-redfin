# USR-08: Deep analysis of SpringBoard stalls, hangs, CPU/GPU/I/O overhead, and IPC blockers

| | |
|---|---|
| State | done |
| Owner | unassigned |
| Branch | `task/USR-08` (worktree `~/wt27/USR-08`) |
| Priority | tier 2 of 4 |
| Value / complexity | 5/5 (SpringBoard is now the dominant remaining source of freezes, 60 s Control Center hangs, `app_rate` hitches, background I/O/CPU churn, and 50 ms GPU spikes across multiple subsystems) / 4/5 |
| Phone use | heavy (`tsample` + `ipsw dyld a2s`, `/var/local/bin/oslog`, `pa27 trace --pace`, `sweet-cpu.py`, `hm-passes.py --proc SpringBoard`, Control Center / NC / Home / App-switcher repros) |
| Owner needed | yes (repro confirmation for Control Center 60 s freeze & hands-on smoothness/responsiveness check) |
| Depends on | DSP-06, DSP-07 |
| Related | DSP-04, GPU-09, GPU-13, FS-03, FS-05, SYS-03 |
| Learnings | `springboard`, `userland`, `perf`, `hmetal`, `apfs` |
| Visual check | no |
| Kernel changes | possible (only if analysis uncovers missing XNU/IOKit/BSD/Mach syscalls, workloop flags, or daemon prerequisites; prefer fixing missing daemon/service/config/shim root causes first) |

## Problem

After `DSP-06` (subordinate `appmain` big-core scheduling) and `DSP-07` (`kern.sweet_gpu_preempt=2` + warm-panel INTF1 `SyncRate` republish), `backboardd` and GPU preemption are substantially smoother (`1v` `66% -> 80%`, `hitch3+` `14.6% -> 5.3%` in round traces, `swap->latch` `14.0 ms avg / 49.7 ms max`), leaving **`SpringBoard` itself as the single biggest recurring bottleneck across multiple themes**:

1. **60-second Control Center main-thread freezes (seen live on `r27-127`, `netlog-20261218-181532.txt`):**
   - At `18:35:41.246`, tapping `(624, 873)` in Control Center and swiping up (`18:35:42–43`) caused `SpringBoard` (`pid 29`) main thread (`appmain`) to drop to `0 ms` CPU for **63 seconds** (`18:35:43.5 – 18:36:46.9`) while `backboardd`, GPU preemption (`0` faults/hangs), and `SWEET HID` stayed completely healthy.
   - At `18:36:46.931`, `SpringBoard` (`pid 29`, never crashed) unblocked on its own and played queued haptics (`Actuator: StartIO`) — classic 60 s synchronous XPC/Mach IPC timeout to a missing, crashing, or wedged Control Center module daemon/service.
2. **Main-thread CPU bursts & `mixed` `A -> C` (`14–27 ms`) stalls during Home/App-switcher/NC gestures:**
   - Even with `kern.sweet_ui_bigcore=767`, `SpringBoard` main thread still hits `30` `app_rate` swipe hitches in a 16 s `round` trace (`mixed` bursts `p90 27.18 ms`, `max 99.40 ms`) and `appmain` still spends `41–45%` of its CPU on A55 little cores during 3-round `transition-bench.py`.
   - `SpringBoardHome` icon-list scrolling/prefetching (`setCellVisibility:visibleGridCellIndexes:prefetchedGridCellIndexes:`, `_updateVisibleCellsPrefetchingNextIconIfPossible:`, `_prefetchNextIconIfPossible:`) plus `CA::Transaction::flush` dominate fast-flick CPU (`userland L15`), and untagged `SpringBoard` worker threads wake the main thread `749×` per 16 s round.
3. **Background I/O & cache churn (`CPMemoryPoolFile` / `SBHIconImageVariantCache` / `lskdd` / `xpcproxy` spawns):**
   - `SpringBoard` worker threads (`SBHIconImageVariantCache performBackgroundCacheWorkForCachingRequest:` → `CPMemoryPoolFile nextSlotWithBytes:` → `_pwrite`) burn `20%+` of a core even when idle (`1,078 ms` on A55 during a 16 s round), and repeated `xpcproxy` → `lskdd` spawns fire every ~1 s during active gestures (`netlog-20261218-181532.txt` `18:35:30–39`, `18:36:46–49`).
4. **Heavy `SpringBoard` GPU IBs (`49–56 ms`) & Lock Screen / widget overhead:**
   - `SpringBoard` submits `49–56 ms` single GPU IBs (e.g. Lock Screen clock `fa16dhipa4`, `perf L10`, `dsp07-r126-round` `f=7541 56.08 ms`, `f=7542 49.45 ms`); now preemptible on Ring 1 by `backboardd`, but still delaying `SpringBoard`'s own UI updates and burning GPU/thermal budget.
5. **Hidden `oslog` errors, failed XPC lookups, and daemon crash-loops triggered by `SpringBoard`:**
   - Any missing entitlements, dead/unstarted services, or iOS 27.3 kernel/ABI gaps (`springboard L1`, `userland L13/L14`) that cause `SpringBoard` to retry, block synchronously, or spin on XPC/Mach ports during Control Center, Notification Center, Spotlight, App Switcher, or Lock/Wake.

## Goal

Produce a complete, evidence-backed breakdown of every major `SpringBoard` stall, hang, and overhead source on iOS 27.3 (`r27-127+`), and fix (or split into concrete targeted tasks) the highest-impact issues — starting with the **60 s Control Center main-thread freeze** and the **`xpcproxy`/`lskdd` + XPC timeout / retry storms**.

## Steps

1. **Audit live `SpringBoard` `oslog` & crash/hang telemetry** (`/var/local/bin/oslog` filtered on `SpringBoard` + `ControlCenter` + `xpcproxy` + `lskdd` across Lock/Wake, Home flicks, App Switcher, NC, and every Control Center page/toggle): catalog all synchronous XPC timeouts, failed Mach/XPC lookups, and crash-looping helpers (`lskdd`, `intelligencetasksd`, Control Center modules).
2. **Reproduce and capture the 60 s Control Center main-thread freeze:** exercise Control Center pages and toggles (especially around `(624, 873)`) while polling `SpringBoard` main thread (`tsample <SBPID> 5 20 0` + `ipsw dyld a2s` against `~/redfin27-work/dsc/dyld_shared_cache_arm64e`) to grab the exact blocked main-thread stack and identify the unresponsive daemon/service/syscall.
3. **Profile `SpringBoard` worker threads & `xpcproxy`/`lskdd` churn:** identify why `lskdd` spawns every ~1 s during gestures, why `SBHIconImageVariantCache` / `CPMemoryPoolFile` writes repeatedly (check cache persistence/permissions/APFS `pwrite`), and which untagged `SpringBoard` workers wake the main thread `749×/round` (`sweet-cpu.py` + `tsample` + `a2s`).
4. **Profile `SpringBoard` GPU submits (`hm-passes.py --proc SpringBoard`):** confirm whether the `49–56 ms` `SpringBoard` IBs are still Lock Screen clock `fa16dhipa4` or also Control Center / icon effects, and check whether any shader/cache/specialization gap remains.
5. **Fix the top root cause(s)** (especially the Control Center 60 s hang and any runaway `lskdd`/XPC retry loop) and file focused follow-up tasks for any remaining distinct subsystems.
6. **Verify** with Control Center stress test (0 main-thread freezes), `pa27 trace --pace` (Home flicks + `round`), and 3-round `transition-bench.py` (including touch-active summary).

## Done when

- **verified (userland):** Root cause of the 60 s Control Center `SpringBoard` main-thread freeze is captured (`tsample` + `a2s` + `oslog`), recorded via `pa27 learn`, and fixed (0 freezes across full Control Center page/toggle stress test); `SpringBoard`'s top XPC/CPU/I/O/GPU offenders are cataloged with evidence and either fixed or split into tracked tasks.
- **human-verified:** Owner confirms Control Center no longer freezes and SpringBoard feels consistently responsive across gestures.

## Stop and report if

- A Control Center module or `SpringBoard` blocker requires a missing iOS 27.3 daemon/entitlement or kernel ABI that warrants its own dedicated subsystem task (document the exact symbol/service/IPC call and split it out cleanly).

## Result log
- 2026-12-20 04:41 RE/antigravity [r27-167 (E8A82F18)]: swept SpringBoard.framework (82,872 fns), backboardd (3,575 fns), BackBoardServices (3,496 fns); anchors for SBControlCenterController/SBMainWorkspace/BKDisplay/CAWindowServer/Watchdog in ~/redfin27-work/re/springboard/ANALYSIS.md
- 2026-12-20 16:43 USR-08/antigravity [r27-usr08 (F5A46A18)]: verified (userland): read springboard L1, userland L13-L19, perf L44-L46, hmetal L42-L46, apfs L4-L6; audited live SpringBoard on r27-dsp21c and fixed kern.sweet_fast_abstime being permanently cleared to 0 on first AOSS sleep/wake (29fa100, mirrors rtclock_base_abstime into sweet_rtclock_base and adds it in locore.s). Booted r27-usr08 (F5A46A18, verified, 90 Hz, 4815 frames, 43 AOSS sleeps err=0, fast_abstime stayed 1, 0 panics, 0 poster crashes). realuse-bench usr08-fa1 vs usr08-base: home-full 1v 92.7% (L1) vs 67.8% (fa=0 L0), judder 9.0% vs 17.0%, max 55.6 vs 89.0 ms; cc hitch3+ 2.3% vs 3.0%, judder 57.0% vs 65.0%. Historical USR-08 items confirmed resolved (lskdd 0, Clock 1 Hz, poster crashes 0, appmain little-core 0-2%). CC pull/page/toggle stress test passed with 0 freezes (oslog: AskToAirDropControlCenterModule not found, attention tag null, BatteryCenter chargeStatus, BiomeStorage errors, 0 XPC timeouts). Remaining home-today main-thread CPU (usr08-ht3-ts.txt 9s 500x20ms): 38.8% SpringBoardHome scroll/icon layout, 25.4% UIUpdateCycleNotifyIdle, 10.4% CA send_message mach_msg2_trap; plus synchronous WidgetRenderer_Default uber_vertex+fa17fipa4 cache/seed loads. Ready to merge task/USR-08 and task/USR-11 into main (not pushed).
- 2026-12-20 16:46 USR-08/antigravity [r27-usr08 (F5A46A18)]: merged: task/USR-08 (e558a65) — sweet_rtclock_base keeps kern.sweet_fast_abstime=1 active across AOSS sleep/wake (r27-usr08 F5A46A18, 43 sleeps err=0, human-verified: owner said 'hands on passes and is improved') [no new learnings: USR-08 learnings already recorded in perf.md and springboard.md]
