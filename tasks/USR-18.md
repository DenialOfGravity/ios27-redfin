# USR-18: Audit and resolve stubbed/missing Apple services driving post-boot daemon CPU and retry storms

| | |
|---|---|
| State | todo |
| Owner | unassigned |
| Branch | `task/USR-18` (worktree `~/wt27/USR-18`) |
| Priority | tier 2 of 4 |
| Value / complexity | 4/5 (cuts the 2–4 min post-boot 50–73% A55 E-core CPU storm and 80–84 °C thermal level 2 throttling caused by stock daemons retrying missing/stubbed Apple hardware, IOKit, Gestalt, or cloud/FairPlay services, improving early-boot responsiveness and battery life) / 3/5 |
| Phone use | medium (cold-boot `oslog` / `sweet-cpu` / `klog` profiling of top post-boot daemons, iterative kernel/DT/IOKit/shim fixes, cold-boot A/B comparison of cumulative daemon CPU and peak temperature) |
| Owner needed | no (unless any fix would require a stock iOS userland change, which requires explicit owner approval) |
| Depends on | `SYS-09` (done — `sweetfpcd` 5 s storm removed so Apple daemons are now cleanly isolated), `GPU-56` (done) |
| Related | `USR-17`, `USR-13`, `KRN-19`, `KRN-20`, `PWR-03` |
| Learnings | `userland`, `perf`, `stability`, `swfp`, `power` |
| Visual check | no |
| Kernel changes | commits on `task/USR-18` in `xnu/src` (device-tree properties, IOKit stubs/services, sysctls/entitlements/MobileGestalt presentation as needed; **never** modify stock Apple userland plists/binaries without owner approval) |

## Problem

Cold-boot CPU profiling on `r27-sys09-2` (`t = 0..330 s`, after `GPU-56` shader caching and the `SYS-09` `sweetfpcd` fix) shows that while steady-state idle settles to **~5.1% CPU / 48.4 °C**, the first **3–4 minutes after boot** saturate all 6 Cortex-A55 E-cores at **50–73% busy**, driving the SoC to **83.3 °C (thermal level 2, capping the 2 A76 P-cores to 1.8 GHz)** and degrading early-boot keyboard/Spotlight/wallpaper responsiveness.

Top cumulative CPU consumers observed during `t = 0..330 s` on `r27-sys09-2`:
- `nsurlsessiond`: **71.5 s**
- `modelcatalogd`: **32.9 s** (Apple Intelligence / ML model catalog polling without ANE)
- `mobileassetd`: **28.4 s** (OTA/system asset catalog checks & retries)
- `chronod`: **24.0 s** (widget timeline/reload work; see also `USR-17`)
- `dasd`: **23.1 s** (Duet Activity Scheduler policy/scoring)
- `locationd`: **18.8 s**
- `amsengagementd`: **15.4 s** (Apple Media Services / engagement retry/auth loops)
- `searchd`: **14.8 s** (Spotlight indexing)
- `biomed`: **13.6 s** (Biome streams / duet telemetry)

While part of this wall-clock duration is simply Cortex-A55 E-core IPC relative to Apple silicon E-cores running normal one-time post-boot housekeeping, a substantial share comes from daemons hitting **stubbed or missing Apple services** — missing IOKit drivers/selectors, missing device-tree / MobileGestalt capabilities (e.g. ANE, SEP/FairPlay Absinthe, hardware crypto/attestation), failed XPC lookups for dropped/unbooted Apple daemons, or repeated TLS/cloud/asset retry loops that back off only after burning tens of seconds of CPU.

## Goal

1. Build a complete, evidence-backed inventory of **stubbed or missing Apple services** on Pixel 5 iOS 27.3 (`24C69`) that cause post-boot daemons to spin, retry, error-loop, or crash.
2. Separate normal one-time iOS housekeeping from avoidable failure/retry loops.
3. Fix the highest-impact root causes **strictly on the kernel / device-tree / IOKit / non-invasive presentation side** (honoring `AGENTS.md`: *kernel only, never modify stock Apple userland plists, preferences, caches, or binaries without asking the owner first*).
4. Measurably reduce post-boot E-core saturation, total `t = 0..330 s` daemon CPU time, and thermal level 2 excursions without breaking any working iOS feature (App Store, Apple Account, Spotlight, widgets, notifications, location, cellular).

## Steps

1. **Inventory stubbed/missing services on current `main` (live cold-boot capture):**
   - Capture one clean cold boot (`t = 0..360 s`) collecting per-process cumulative CPU snapshots (at `t = 60, 120, 180, 240, 300, 360 s`), `oslog` errors/faults for the top 10 daemons (`nsurlsessiond`, `modelcatalogd`, `mobileassetd`, `chronod`, `dasd`, `locationd`, `amsengagementd`, `searchd`, `biomed`, `duetexpertd`), `SWEET` IOKit unsupported-selector / missing-service klog lines, and any respawned/exited daemons (`SWEET EXIT`).
   - Cross-reference against `tools/ios27root/gen-launchd-plist.py` (which daemons are intentionally omitted from rootfs) and existing kernel stubs (`SweetKeyStore`, `SweetFPKext`, `SweetAppleKeyStore`/SEP, `IOUserClient` stubs, DT properties).
   - Produce a ranked table in the task `Result log` classifying each daemon's post-boot CPU into: (a) genuine retry/error loop against a missing/stubbed service, (b) missing DT/Gestalt capability causing futile work (e.g. `modelcatalogd` probing unavailable ANE/Siri assets), or (c) normal one-time iOS housekeeping.
2. **Design and implement kernel/DT/IOKit fixes for ranked Category (a) & (b) items:**
   - For missing IOKit selectors / properties / capabilities causing retry loops: return clean, spec-accurate `IOReturn` codes or accurate non-capable DT/IOKit properties (so daemons cleanly skip unsupported hardware paths like ANE/Absinthe instead of retrying or crashing).
   - For any dropped Apple service whose absence causes an active client daemon to spin on XPC reconnects: evaluate whether supplying the missing kernel prerequisite allows the stock daemon to run cleanly, or document the exact userland tradeoff for the owner before touching anything outside the kernel.
   - Keep `python3 tools/xnu-diff-audit.py --check` passing and all Apple-file edits thin and guarded.
3. **Cold-boot A/B verification:**
   - Measure cold-boot `t = 0..330 s` cumulative CPU per daemon, peak SoC temperature, time spent in thermal level >= 2, and time-to-idle (<10% CPU) before vs. after fixes.
   - Verify no regressions in Apple Account, App Store downloads, Spotlight, widgets, location, Wi-Fi, cellular, or notifications.

## Done when

- **verified (driver):**
  - Clean inventory of all stubbed/missing Apple services causing daemon retries/errors is recorded in the Result log and key mechanisms are added to `docs/learnings/userland.md` (`pa27 learn`).
  - Kernel builds cleanly with `python3 tools/xnu-diff-audit.py --check` passing; >=5 min clean uptime (`panic 0`, `CRASH 0`).
- **verified (userland):**
  - Measurable reduction in post-boot (`t = 0..330 s`) cumulative daemon CPU and/or peak thermal throttling on cold boot, with no regressions to working iOS services (App Store, Spotlight, widgets, location, cellular, Wi-Fi).

## Stop and report if

- Silencing a major CPU consumer (e.g. `modelcatalogd` or `amsengagementd`) cannot be achieved cleanly through kernel/DT/IOKit presentation and would require disabling or modifying a stock iOS `launchd` plist or userland binary — ask the owner explicitly before making any userland change.
- A daemon's retry loop is caused by Apple server-side auth (e.g. FairPlay Absinthe/SEP attestation) that cannot be satisfied without real SEP hardware — document the exact failure chain and stop rather than spoofing blindly.

## Result log

- 2026-12-26: Created from `r27-sys09-2` cold-boot daemon CPU audit (`nsurlsessiond` 71.5 s, `modelcatalogd` 32.9 s, `mobileassetd` 28.4 s, `chronod` 24.0 s, `dasd` 23.1 s, `locationd` 18.8 s, `amsengagementd` 15.4 s, `searchd` 14.8 s, `biomed` 13.6 s driving 50–73% E-core load and 83.3 °C thermal level 2 for 3–4 min post-boot).
