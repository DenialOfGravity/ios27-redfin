# SYS-09: Pin InputUI main thread on P-cores for smooth Spotlight keyboard slide-up and stop CLPC_M_COMPILER P-core leak

| | |
|---|---|
| State | todo |
| Owner | unassigned |
| Branch | `task/SYS-09` (worktree `~/wt27/SYS-09`) |
| Priority | tier 2 of 4 |
| Value / complexity | 4/5 (keeps `InputUI` remote keyboard scene presentation + `usingFence:Y` on A76 P-cores under heavy Spotlight/Messages transitions via `kern.sweet_edge_p_pin` bit 8, and stops `SYS-08`'s `CLPC_M_COMPILER` from permanently promoting `THREAD_GROUP_FLAGS_EFFICIENT` background daemons like `mediaanalysisd` and `iconservicesagent` onto the 2 P-cores) / 1/5 |
| Phone use | light (1 `pa27 cycle` RAM boot, `kern.sweet_clpc_dump=1` + `SWEET UI` verification, live `kern.sweet_edge_p_pin=7|15` A/B check, >=5 min clean uptime) |
| Owner needed | yes (hands-on feel check on Spotlight pulldown keyboard slide-up glide and Messages keyboard responsiveness) |
| Depends on | `SYS-08` (merged), `GPU-56` (`HM_FN_CACHE=1` eliminates runtime `MTLCompilerService` storms so `CLPC_M_COMPILER` is no longer needed) |
| Related | `SYS-08`, `GPU-56` |
| Learnings | `perf` |
| Visual check | no |
| Kernel changes | `xnu/src/osfmk/kern/sweet_ui_sched.c`, `xnu/src/osfmk/kern/sweet_clpc.c`, `xnu/src/osfmk/kern/sched_clutch.c`, `xnu/src/bsd/dev/sweet_cpufreq.c` |

## Problem

1. **Spotlight keyboard popping in instead of gliding up:** Live `kern.sweet_clpc_dump=1` and `InputUI` `oslog` show that `InputUI` already carries `THREAD_GROUP_FLAGS_UI_APP` (`0x102`, `CLPC_M_UI`), so it prefers P-cores when idle, **but** `sweet_ui_sched.c` excludes `InputUI` from `TH_SFLAG_SWEET_UI_APPMAIN` (`kern.sweet_edge_p_pin` bit 4). During a Spotlight pulldown, CPU6 (Gold) and CPU7 (Prime) run at 80%+ with pinned `backboardd` + `SpringBoard` + `Spotlight`, so XNU Edge's 64 µs `P -> E` weighted spill shunts `InputUI` onto the 1.8 GHz A55 E-cores right when it has to present `com.apple.InputUI.keyboard` + its `usingFence:Y` sync fence.
2. **`CLPC_M_COMPILER` leaking `EFFICIENT` background daemons onto the 2 P-cores:** Because `MTLCompilerService` shares its host client's coalition thread group (`perf L63`), `SYS-08`'s `CLPC_M_COMPILER` (overriding `THREAD_GROUP_FLAGS_EFFICIENT`) permanently left background daemons (`mediaanalysisd` tg 306 `flags 0x1`, `iconservicesagent` tg 283 `flags 0x1`) and backgrounded apps (`AppleTV`, `Podcasts`) promoted on our 2 P-cores forever (never cleared on `MTLCompilerService` exit), stealing P-core cycles from `backboardd`/`SpringBoard`/`InputUI`. With `GPU-56` eliminating `MTLCompilerService` from UI/boot (and active UI/foreground coalitions already on P via `CLPC_M_UI`/`CLPC_M_SB`/`CLPC_M_FG_APP`), `CLPC_M_COMPILER` is both redundant and counterproductive.

## Goal

- Add `kern.sweet_edge_p_pin` bit 8 (default `15 = 7 | 8`) to tag `InputUI`'s main thread with `TH_SFLAG_SWEET_UI_APPMAIN` (live-toggleable `7` vs `15` via `sctl`, zero idle cost when `InputUI` is sleeping).
- Remove `CLPC_M_COMPILER` from `sweet_clpc.c` and `sweet_ui_sched.c` so `THREAD_GROUP_FLAGS_EFFICIENT` background daemons (`mediaanalysisd`, `iconservicesagent`) stay strictly on the 6 A55 E-cores.

## Done when

- **verified (driver):** `r27-sys09-1` boots `verified`, `kern.sweet_edge_p_pin == 15`, `SWEET UI: tagged thread ... InputUI`, `kern.sweet_clpc_dump=1` shows `mediaanalysisd` and `iconservicesagent` NOT in P-core UI groups while `backboardd`, `SpringBoard`, `InputUI`, `kbd`, `WI2..WI6`, and foreground app are on P, and >=5 min clean uptime (`panic 0`, `CRASH 0`).
- **human-verified:** Owner confirms Spotlight keyboard glide-up / Messages keyboard feel with zero graphics regression.

## Result log

- 2026-12-26: Created from P-core eligibility audit and `InputUI` `oslog` / `kern.sweet_clpc_dump=1` on `r27-sys08-4`.
