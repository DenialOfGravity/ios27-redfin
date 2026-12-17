# DSP-02: Default 90 Hz display refresh with measured INTF1 TimingElements, clean fFcPeriod calibration, scangate_mode=3, and iOS 27 SweetFPS.dylib

| | |
|---|---|
| State | done |
| Owner | DSP-02/mcp |
| Branch | `task/DSP-02` (worktree `~/wt27/DSP-02`) |
| Priority | tier 2 of 4 |
| Value / complexity | 5/5 (unlocks Pixel 5's native 90 Hz OLED refresh rate on iOS 27.3, eliminates 89.75-vs-90.00 Hz TimingElements beat drift, removes routine scangate=1 CPU sleeps, and stops UIKit/app 60 fps requests quantizing to 30/45 Hz) / 3/5 |
| Phone use | heavy (RAM-boot 90 Hz kernel + `SweetFPS.dylib` overlay/deploy, `p fc` / `vsync lock` verification, `transition-bench.py` and `pa27 fpsbench` A/B, and clean visual check) |
| Owner needed | no (RAM-only boot + managed userland deployment via `pa27`) |
| Depends on | DSP-01, GPU-01, GPU-09 |
| Related | GPU-09, GPU-10, GPU-11 |
| Learnings | `display`, `perf`, `shims`, `hmetal` |
| Visual check | yes (verify Lock/Home/CC/Settings rendering after 90 Hz boot via `pa27 shot` with `kern.sweet_ubwc_disp=0` during capture, restored to `1` after) |
| Kernel changes | commits on `task/DSP-02` in `xnu/src` (`SweetFramebuffer.cpp`, `sweet_fb_sysctl.c`, `sweet_exec_inject.c`, `kern_exec.c`) |

## Problem

Pixel 5's Samsung S6E3HC2 OLED panel natively supports **90 Hz** (`DCS 0x53 0x38`, physical TE ~89.75-89.9 Hz), which `ios-redfin` (iOS 16) ran by default. On `ios27-redfin`, the display currently runs at 60 Hz (`sweetfb_hz` omitted from `cmdlines/r27-70.cmdline`, `fHz` defaulting to `60`), and live 60/90 Hz auditing + `24C69` `QuartzCore` disassembly exposed four bugs blocking clean 90 Hz operation on iOS 27.3:

1. **Unwired vsync phase knob & uncalibrated `fFcPeriod` / `setHz()`:**
   - On iOS 27.3 (`24C69`), `CA::WindowServer::AccelServer::AccelServer` (`0x184559124`) hardcodes `[IOMFBServer + 0x61f]` bit 1 to `0` (`CA_FORCE_TIMER` was removed) and paces commits from `_CADisplayTimerCreate` instead of `SWEET_FB_NOTIFY_VSYNC` (type 5).
   - `sweet_vsyncphase` defaults to `7000`, which skips `phaseTick()` in `AppleCLCD::vsyncFired` (`SweetFramebuffer.cpp:2362`), leaving `fFcPeriod = 0` (`cal ok 0`).
   - At boot, `AppleCLCD::start()` sets `fHz = 90` before calling `setHz(90, false)`, so `INTF_TEAR_SYNC_VSYNC` is not scaled from ABL's 60 Hz divider (`0x88` -> `0x5a`). On live `p hz` switches, `setHz()` leaves `fFcPeriod` / `fFcEdge` at the previous rate (`16.69 ms`), breaking 90 Hz tick calibration (`cal ok 0 late 38`).
2. **`TimingElements` (`90.000 Hz`) overrides `IOMFBDisplayRefresh` and causes beat-frequency phase drift:**
   - `AppleInternalDisplay::heartbeat_rate()` (`0x184319a30`) overwrites `IOMFBDisplayRefresh.displayMinRefreshInterval` whenever an active `TimingElements` mode exists (`[disp + 0x2c0] != -1`), computing `65536.0 / PerModeInfo.SyncRate`.
   - `publishModes()` hardcodes `frameRate = hz << 16` (`90.000 Hz` / `60.000 Hz`), while `publishRefresh()` strips 5 of the 6 `IOMFBDisplayRefresh` keys when `sweet_fb_vrr == 0`, causing `CADisplayTimer` to drift continuously against the physical `INTF1` TE clock.
3. **Coarse `kern.sweet_scangate_mode = 1` CPU submit sleeps:**
   - Under `tribuf = 1`, `gate = 1` blocks `backboardd` on the CPU (`8-16 ms` sleeps) whenever chain depth drops to 2, even when rendering into a free 3rd `IOSurface`. Live A/B testing showed `kern.sweet_scangate_mode = 3` (per-surface ID gate, already tagged by `HakiosMetal`) eliminates routine CPU sleeps and overlaps render/latch on ~60-75% of active frames, needing only a guard when `sid == shown` with zero pending flips (`flipping == NULL && next == NULL && laterN == 0`) to avoid a 50 ms self-wait timeout.
4. **UIKit & app `60 fps` quantization to `30/45 Hz` on `D421AP` (`SweetFPS.dylib` missing):**
   - `iPhone12,3` (`D421AP`) has `CADeviceSupportsAPT = 0`, so explicit `60 fps` `CADisplayLink` / UIKit settle animations quantize onto `90 / 2 = 45 Hz` or `90 / 3 = 30 Hz` (confirmed live on `r27-86`: `p50 = 31.5-33.2 ms` during 90 Hz transitions). `ios-redfin`'s `SweetFPS.dylib` and UI-app `exec` injection were not yet ported to `ios27-redfin`.

## Goal

Default `SweetFramebuffer` to **90 Hz** (`sweetfb_hz=60` override kept) with boot `INTF1` tear-check scaling, boot & `setHz()` `fFcPeriod` calibration, measured `16.16` `SyncRate` in `TimingElements` + full 6-key `IOMFBDisplayRefresh`, `sweet_vsyncphase = 0`, `SWEET_FB_NOTIFY_TYPES = 16`, and `kern.sweet_scangate_mode = 3`; and port `SweetFPS.dylib` (`arm64e`, sysctl-backed `kern.sweet_fps` for sandboxed apps, VFS-checked `@ui` injection in `sweet_exec_inject.c`) into `ios27-userland`.

## Steps

1. **Update `SweetFramebuffer.cpp` & `sweet_fb_sysctl.c` for default 90 Hz, measured `TimingElements`, and `scangate_mode = 3`:**
   - Default `hz = 90` (`sweet_fb_hz = 90`) when `sweetfb_hz` is absent; track `fHwHz = 60` (ABL boot state) and call `setHz(90, true)` at boot so `INTF_TEAR_SYNC_VSYNC` scales cleanly (`(cnt * old + hz / 2) / hz`).
   - Default `sweet_vsyncphase = 0`; run `phaseTick()` whenever `(sweet_fbx & SWEET_FBX_SWAPQ) || sweet_vlock`; reset `fFc*` state in `setHz()` and measure `fFcPeriod` across `INTF_FRAME_COUNT` edges before `publishModes()` so `TimingElements` (`SyncRate`, `PreciseSyncRate`, `timingData[14]`) and all 6 `IOMFBDisplayRefresh` keys publish the real panel rate (~89.75-89.9 Hz).
   - Default `kern.sweet_scangate_mode` to `3`, skip the `b == 1` (`shown`) sleep when no flip/next/later swap is pending (`flipping == NULL && next == NULL && laterN == 0`), and bump `SWEET_FB_NOTIFY_TYPES` from `8` to `16`.
2. **Port `SweetFPS.dylib` (`phone/fps/`) & `@ui` VFS-checked kernel injection (`sweet_exec_inject.c`):**
   - Port `phone/fps/SweetFPS.m` + `phone/fps/build.sh` (`arm64e` `0x80000002`, 8-byte `LC_SYMTAB.stroff`, `ldid -Cadhoc -S`), reading `kern.sweet_fps` (`CTLFLAG_ANYBODY`, default `2`) and `kern.sweet_fb_hz` via `sysctlbyname` so sandboxed apps rewrite `[46, hz)` `CADisplayLink` requests to `hz` without needing `/var/local` file-read permissions (while keeping `/var/local/sweetfps` & `SWEET_FPS` overrides).
   - Wire `phone/fps/build.sh` into `tools/agent/localbuild/build.sh` (`build_ios27-userland` -> `/var/local/lib/SweetFPS.dylib`).
   - Extend `sweet_exec_inject.c` (`kern_exec.c` passing `imgp`) with `@ui` matching (`SpringBoard`, `/Applications/*.app/*`, `/private/var/containers/Bundle/Application/*`, excluding `.appex/` / `.xpc/` and processes with pre-existing `DYLD_INSERT_LIBRARIES=`) + `vnode_lookup` existence checks so missing dylibs cannot abort boot, and append `/var/local/lib/SweetFPS.dylib @ui` to `sweet_exec_inject_conf`.
3. **Build & verify `xnu` and `ios27-userland`:**
   - Run `python3 tools/xnu-diff-audit.py --check`, `python3 tools/agent/secret-scan.py --staged`, and build `xnu` + `ios27-userland` from `task/DSP-02`.
4. **Live phone verification & 90 Hz benchmark:**
   - Deploy `/var/local/lib/SweetFPS.dylib` (and promote `GPU-09` `HakiosMetal.bundle` if updating `state/redfin.toml`), RAM-boot the `task/DSP-02` kernel, and verify `kern.sweet_fb_hz = 90`, `p fc` (~89.8-89.9 Hz), `vsync lock 5s` (`cal ok > 0`, `period ~11.12-11.14 ms`), `SweetFPS` `CADisplayLink` rewrite to 90 fps (`actualFPS 90`), `transition-bench.py` / `pa27 fpsbench`, and clean visual check (`pa27 shot` with UBWC toggled off only during capture).

## Done when

- **verified (driver):** Cold RAM-boot of `task/DSP-02` brings up S6E3HC2 at 90 Hz (`DCS 0x53 0x38`, `INTF_TEAR_SYNC_VSYNC` scaled, `p fc` ~89.8-89.9 Hz), `vsync lock 5s` locks `fFcPeriod` (~11.12-11.14 ms) with `cal ok > 0`, `TimingElements` + 6-key `IOMFBDisplayRefresh` match the measured period, `kern.sweet_scangate_mode = 3` runs with 0 timeouts, and `xnu-diff-audit.py --check` passes.
- **verified (userland):** `backboardd` runs on UBWC direct scanout at ~90 Hz (`p50 ~11.2 ms` on active page swipes), `SweetFPS.dylib` loads into `SpringBoard` and UI apps (`Preferences`) rewriting 60 fps `CADisplayLink` requests to 90 fps, visual check (`pa27 shot` Lock/Home/Settings with `kern.sweet_ubwc_disp=1` restored) is clean, and `pa27 state diff` is clean at merge.

## Stop and report if

- `DCS 0x53 0x38` at early `AppleCLCD::start()` races ABL's DSI state or causes blanking across `sleepBlankSend` sleep/wake cycles.
- Injecting `SweetFPS.dylib` into `@ui` apps trips code-signing/sandbox validation in any first-party app.

## Result log
- 2026-12-17 11:40 DSP-02/mcp [r27-86 (93A756AF)]: starting: read learnings display L2-L6, perf L4-L10, shims L1, hmetal L8/L17, ios16/display L10-L11; creating wt27/DSP-02 (task/DSP-02) to default SweetFramebuffer to 90 Hz with measured INTF1 TimingElements, clean fFcPeriod calibration, scangate_mode=3, and iOS 27 SweetFPS.dylib
- 2026-12-17 12:27 DSP-02/mcp [r27-86 (93A756AF)]: committed task/DSP-02 (2916f58): default 90 Hz display + boot/setHz tear-check & INTF1 fFcPeriod calibration + measured SyncRate TimingElements/6-key IOMFBDisplayRefresh + scangate_mode=3 self-wait guard + SweetFPS.dylib (@ui vnode-checked exec inject + kern.sweet_fps) + tb24 klog [ts] scaling + fpsbench open2 fallback; xnu-diff-audit/validate-repo/secret-scan pass; next: build xnu & ios27-userland
- 2026-12-17 12:29 DSP-02/mcp [r27-86 (93A756AF)]: xnu (builds/xnu/task_DSP-02-2944af76d6, ISA check ok, 14 s) and ios27-userland (builds/ios27-userland/task_DSP-02-2944af76d6, SweetFPS.dylib 77412802b7, 18 s) built ok at task/DSP-02 2944af7; next: stage SweetFPS.dylib overlay, RAM-boot DSP-02 kernel, and verify 90 Hz live
- 2026-12-17 13:04 DSP-02/mcp [r27-87 (AB4556AB)]: r27-87 (AB4556AB) RAM-booted & verified at 90 Hz (overlay DSP-02: SweetFPS.dylib 77412802 + GPU-09 HakiosMetal 72eb8450): cold-boot DCS 0x53 0x38 + tear-check 0x180088->0x18005a, measured INTF1 89.80-89.86 Hz in TimingElements + 6-key IOMFBDisplayRefresh, SweetFPS hooked SpringBoard[29] & Preferences[790] (heartbeat 89.80/s, actualFPS 90), transition-bench dsp02-r87-90hz median-p50=11.3ms (was 22.0ms), swap->latch=16.5ms, longest IB=62.7ms, gate3 waits=0, UBWC=0 visual shots clean & UBWC=1 restored; found 2 small polish items (post-sleep fFcEdge re-anchor & flame-cmd.py worktree log path)
- 2026-12-17 13:34 DSP-02/mcp [r27-88 (F67B3C99)]: r27-88 (F67B3C99, task/DSP-02 b696441) verified (driver): cycle result ok (panic 0, CRASH 0); TimingElements & IOMFBDisplayRefresh logged 1x at cold boot (89.827 Hz, SyncRate 0x59d3a6, 0 republishes over 496 s); 2 full sleep/GMU-slumber/wake cycles re-anchored vsync lock 5s cleanly (cal ok 13, late 2-3, lost 0, avg drift 19-25 us vs r27-87's cal ok 0 late 56 wedge)
- 2026-12-17 13:44 DSP-02/mcp [r27-88 (F67B3C99)]: r27-88 (F67B3C99) 90 Hz benchmarks verified (userland): transition-bench dsp02-r88-90hz (0 stage compiles, 3 slumber wakes, gate3 waits=0, peak 346 latches/5s at p50=11.1ms, swap->latch=17.7ms, longest IB=63.7ms) kept vsync lock 5s calibrated post-sleep (cal ok 13-14, late 2-4, lost 0); redfin-fpsbench dsp02-r88-90hz-134032 ran cleanly from ~/wt27/DSP-02 (flame-cmd FileNotFoundError=0, 3548 pace frames, 0 incomplete/lost): fps all 28.8 (pages 23.2, settings 30.9, cc 35.4, GPU 7.58ms/fr, s2l50 17.35ms), settings scroll 708 active frames 81.8% 1v on-time (11.1ms, 8.2 hitch/100, gpu p50/p95/max 7.4/7.6/10.4ms), close 75.2% on-time (8.3 hitch/100); TimingElements logged 1x total over 28.4k klog lines; 0 UBWC/SMMU/panic errors; locks idle
- 2026-12-17 13:51 DSP-02/gemini [r27-88 (F67B3C99)]: recorded learnings display L7-L8 & perf L11; committed state/redfin.toml on task/DSP-02 (f6f2086: [boot] r27-88 F67B3C99 + SweetFPS.dylib 77412802 + GPU-09 HakiosMetal 72eb8450); state diff against git:task/DSP-02:state/redfin.toml: no drift (48 files, 4 bundles, 2 flags, 0 sysctls, 9 processes); pa27 merge-check DSP-02: ok (r27-88 built from b696441a, 24 min uptime, 0 panics/crashes, merge-tree vs main clean); ready to merge task/DSP-02 into main
- 2026-12-17 13:56 DSP-02/gemini [r27-88 (F67B3C99)]: merged: task/DSP-02 (f6f2086) into main (56521d1): default 90 Hz display (measured INTF1 TimingElements + post-sleep fFcEdge re-anchor + 0.2% republish deadband, verified (driver) & verified (userland) on r27-88 F67B3C99), scangate_mode=3, SweetFPS.dylib (@ui vnode-checked exec inject + kern.sweet_fps), GPU-09 HakiosMetal.bundle promoted, tb24 klog [ts] scaling & flame-cmd PF log path; overlay dropped; state diff: no drift (48 files, 4 bundles, 2 flags, 0 sysctls, 9 processes)
