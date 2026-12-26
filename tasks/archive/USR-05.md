# USR-05: Eliminate background BlastDoor/XPC crash loops and resolve state/redfin.toml unknown provenance

| | |
|---|---|
| State | done |
| Owner | unassigned |
| Branch | `task/USR-05` (worktree `~/wt27/USR-05`) |
| Priority | tier 3 of 4 |
| Value / complexity | 4/5 (stops 35+ `ReportCrashService` background CPU spikes per 30 min and gives every file in `state/redfin.toml` reproducible `PF/builds/` provenance) / 3/5 |
| Phone use | medium (inspect crash reports on `r27-55`, test shim/launchd fixes, and verify `state.py apply` / `state diff` with 0 `unknown` provenance entries) |
| Owner needed | no |
| Depends on | USR-04, GPU-04 |
| Related | USR-02, USR-03, USR-04, GPU-03, GPU-04 |
| Learnings | `userland`, `shims`, `macho`, `state` |
| Visual check | no |
| Kernel changes | none expected (unless a missing sandbox/sysctl stub in `sweet_amfi.c` is cleaner than userland configuration) |

## Problem

Two userland hygiene & background-CPU issues surfaced during `GPU-03` / `GPU-04` telemetry and `state/redfin.toml` adoption on `r27-55`:

1. **Background XPC crash churn (`pf:logs/netlog-20261215-223245.txt` spawn/exit audit):**
   - Over ~30 minutes of uptime, `ReportCrashService` spawned **35 times** alongside **449 `xpcproxy` spawns**, stealing CPU time during UI gestures:
     - `MessagesBlastDoorService`: `8x` `signal 5` (`EXC_BREAKPOINT` / `SIGTRAP`)
     - `IDSBlastDoorService`: `4x` `signal 5` (`EXC_BREAKPOINT` / `SIGTRAP`)
     - `terminusd`: `3x` `signal 5`
     - `fitcored`: `2x` `signal 5`
     - `WeatherWidget` (`3x signal 9 code 0x3e9`), `StocksWidget` (`3x signal 9 code 0x3e9`), `KonaSynthesizer` (`2x signal 9`)
2. **14 `source = "unknown"` entries + `scratch/pmem-dump` in `state/redfin.toml` (`pa27 state summary`):**
   - `state/redfin.toml` currently pins SHA-256 hashes with `source = "unknown"` for `/System/Library/xpc/launchd.plist`, `/var/local/bin/{dash,dropbearmulti,lsreg,oslog,prefs,pstack,psx,sctl,toybox}`, and `/var/local/lib/ios27-shims/sweet_{backlight,cb_barrier,mad,poster}_shim.dylib`, plus `source = "scratch/pmem-dump"` for `/var/local/bin/pmem-dump`.
   - Without `PF/builds/` (or `PF/agent/stage/`) provenance, `pa27 state apply` cannot reinstall or roll back those 15 files if one drifts.

## Goal

Diagnose and stop the remaining `BlastDoor` / `terminusd` / `fitcored` background `EXC_BREAKPOINT` crash loops so `ReportCrashService` stays quiet during normal operation, and wire reproducible `localbuild` (`userland` / `shim` / `stage`) artifacts so `pa27 state summary` reports **0 `unknown provenance`** items.

## Steps

1. Pull and inspect the `.ips` crash reports on `r27-55` (`/var/mobile/Library/Logs/CrashReporter/` and `/Library/Logs/DiagnosticReports/`) for `MessagesBlastDoorService`, `IDSBlastDoorService`, `terminusd`, and `fitcored` to identify the exact `EXC_BREAKPOINT` frame (e.g. BlastDoor sandbox profile / container check, missing directory, or disabled companion daemon).
2. Fix the root cause (via `phone/ios27-shims/`, `tools/ios27root/gen-usr02-patch.py`, or minimal kernel sandbox stub if required) and verify across a 10+ minute window in `netlog` that `ReportCrashService` and `BlastDoor` crash spawns drop to `0`.
3. Add/update `tools/agent/localbuild/build.sh` targets (e.g. `ios27-shims` / `userland` tools + `SHA256SUMS` or `PF/agent/stage/` indexing for prebuilt bootstrap binaries `dash`/`dropbearmulti`/`toybox` and generated `launchd.plist`) so `state.py index` resolves all 15 items.
4. Re-index and update `state/redfin.toml`, run `pa27 state diff` + `pa27 state summary`, verify `unknown provenance: 0` and `no drift`, and merge into `main`.

## Done when

- `MessagesBlastDoorService`, `IDSBlastDoorService`, `terminusd`, and `fitcored` no longer crash-loop in `netlog` (`0` `ReportCrashService` spawns during idle + UI walkthrough).
- `pa27 state summary` reports `0` `unknown provenance` entries (and no `scratch/` source paths) and `pa27 state diff` reports zero drift.
- All repo validation checks (`validate-repo.py`, `secret-scan.py`, `xnu-diff-audit.py --check`) pass.

## Stop and report if

- A crashing daemon depends on SEP/IDS/cellular hardware services scheduled for `SYS-01` and should be cleanly disabled in `launchd.plist` (`gen-usr02-patch.py`) until its `SYS-01` stage lands (confirm before disabling user-visible services).

## Result log
- 2026-12-16 03:59 USR-05/claude [r27-68 (0295B52C)]: read learnings userland L1, shims L1, macho L1, state L1. Root causes: BlastDoor fatalError 'cannot run unsandboxed' (sandbox_check NULL ignores exec-time profile entitlements) + terminusd NECP priv 10004 denied -> 9492bc7 sweet_amfi.c; r27-68 (kern.uuid 0295B52C): 0 BlastDoor/terminusd exits in 11 min (was ~15+3). Provenance: build.sh ios27-userland (shims bit-identical, gen-launchd-plist.py byte-exact, pinned bootstrap imports) -> 0 unknown. Remaining: locationd SIGBUS bursts (7/11 min) + chronod SIGABRT at boot keep ReportCrashService at ~15 spawns; both SYS-01 location stack -> SYS-03; state diff drift = SYS-01's 431 unmanaged fw/hexagon files + 6 temps
- 2026-12-16 03:59 USR-05/claude [r27-68 (0295B52C)]: merged: task/USR-05 (90c5ff6) BlastDoor+terminusd crash loops fixed (kernel sweet_amfi.c), 0 unknown provenance (build.sh ios27-userland). Not met: ReportCrashService still ~15 spawns/11 min from locationd SIGBUS + chronod SIGABRT, and state diff drift from SYS-01's unmanaged files: both handed to SYS-03
