# USR-04: iOS 27.3 SpringBoard, Notification Centre, PosterBoard & First-Party App Stability

| | |
|---|---|
| State | done |
| Owner | USR-04/gemini |
| Branch | `task/USR-04` (worktree `~/wt27/USR-04`) |
| Priority | tier 1 of 4 |
| Value / complexity | 5/5 (turns bootable Lock Screen/Home Screen into a stable, usable daily-interactive iOS 27.3 UI with working apps & wallpapers) / 3/5 |
| Phone use | heavy (live `pa27` crash capture, `pstack`/`oslog` inspection, touch/gesture tests, and OLED screenshot verification) |
| Owner needed | no (RAM-only boot + rootfs userland updates via `pa27`) |
| Depends on | USR-03 |
| Related | FS-02, GPU-01, SYS-01 |
| Learnings | `springboard`, `userland`, `hmetal`, `shims`, `backboardd` |
| Visual check | yes (verify Notification Centre, Control Centre, Settings, first-party apps, and Lock/Home wallpapers via `/var/local/bin/pmem-dump`) |
| Kernel changes | minimal (only if crashes trace back to missing Darwin 25/27 syscalls, IOKit properties, or `HakiosMetal` Metal SPIs) |

## Problem

With `USR-03` merged (`r27-51`), iOS 27.3 boots to the interactive Liquid Glass Lock Screen and Home Screen with working touchscreen and 60 FPS Adreno 620 rendering. However, several UI stability and polish gaps were observed during live testing:

1. **Notification Centre pull-down crash:** Pulling down the Notification Centre from the top of the screen crashes `SpringBoard` (or causes a respring / kernel/GPU fault — exact crash log / stack needs capture).
2. **First-party app rendering & launches:** Tapping Settings (`Preferences.app`) opened its white launch screen during `USR-03` smoke testing; full app render, Settings navigation, Safari/Notes/Clock/Photos/Calculator launches, and app-switcher transitions need verification and any missing shims/entitlements/Metal SPIs fixed.
3. **`PosterBoard` wallpaper rendering:** Lock Screen and Home Screen currently render over a black background (no active wallpaper drawn behind the Liquid Glass clock/icons) while `MercuryPosterExtension` / `PosterBoard` extensions time out or exit (`Provider tracker invalidated`).
4. **ObjC runtime shim effectiveness & idle timer:** Verify `sweet_backlight_shim.dylib`, `sweet_poster_shim.dylib`, `sweet_cb_barrier.dylib`, and `sweet_mad_shim.dylib` actually hook their target selectors on iOS 27.3 (`SBBacklightIdleTimer` stayed at 6 s on `r27-50`, and `sweet_cb_barrier` did not catch `CoreBluetooth` before we temp-disabled `bluetoothd`).
5. **Background daemon noise:** `wifip2pd`, `fileindexerd`, `securityresearchdevice-init`, and `IDSBlastDoorService`/`MessagesBlastDoorService` emit periodic crash/respawn churn in netlog.

## Goal

Capture and fix the Notification Centre pull-down crash, get core first-party apps (Settings, Clock, Notes, Photos, Safari) launching and rendering smoothly, bring up `PosterBoard` wallpaper rendering, verify/update the iOS 27.3 ObjC shims, and quiet noisy crash-looping background daemons.

## Steps

1. **Reproduce and fix Notification Centre pull-down crash:**
   - Capture crash report (`.ips` under `/var/mobile/Library/Logs/CrashReporter/`), `oslog`, and `netlog` when pulling down Notification Centre and Control Centre.
   - Symbolize against the local `24C69` DSC and fix the root cause (missing IOKit property, `HakiosMetal` shader/SPI, `SweetSurface` / `SwapEnd`, or `SpringBoard` plist/shim).
2. **Verify and fix first-party app launches & rendering:**
   - Test tapping and navigating **Settings**, **Clock**, **Notes**, **Calendar**, **Photos**, and **Safari**, plus swipe-up-to-Home and App Switcher gestures.
   - Fix any crashes, hangs (e.g., `CoreBluetooth` / `CoreTelephony` / `Metal` SPIs), or blank white launch screens.
3. **Debug `PosterBoard` / `MercuryPosterExtension` wallpaper rendering:**
   - Inspect `PosterBoard` and `MercuryPosterExtension` `oslog` / `HakiosMetal` logs to see why the Lock/Home wallpaper stays black (e.g., `metal_all=1` device visibility for poster extensions, missing Metal SPI/pixel format, or `sweet_poster_shim.dylib` selector mismatch).
   - Capture OLED screenshots showing live Liquid Glass over rendered wallpaper.
4. **Audit `phone/ios27-shims/` selectors on `24C69` & quiet background crash churn:**
   - Confirm each shim's ObjC class/selector/type-encoding against `24C69` binaries/DSC and fix any silent no-ops (e.g. `CBXpcConnection`, `SBBacklightIdleTimer`).
   - Update `tools/ios27root/gen-usr02-patch.py` with any vetted daemon/plist fixes.
5. **Verify & audit:**
   - Run full gesture walkthrough (Lock → Unlock → Notification Centre → Control Centre → Settings → Home → Sleep/Wake) with zero crashes and zero GPU faults.
   - Pass `xnu-diff-audit.py --check`, `validate-repo.py`, `secret-scan.py --staged`, and `pa27 merge-check USR-04`.

## Done when

- Pulling down Notification Centre and Control Centre works smoothly without crashing `SpringBoard` or `backboardd`.
- Core first-party apps (Settings, Clock, Notes, Calendar, Photos) launch, render, and return to Home Screen cleanly.
- `PosterBoard` renders a visible Lock Screen & Home Screen wallpaper behind Liquid Glass (or any remaining `HakiosMetal`/AIR 2.9 gap is cleanly documented and fixed).
- Zero `SpringBoard`/`backboardd` crashes during interactive walkthrough, verified visually via screenshots.
- All repo audits and `pa27 merge-check USR-04` pass.

## Stop and report if

- A crash traces to an architectural `HakiosMetal` / Mesa ir3 compiler gap (e.g., missing AIR 2.9 intrinsic or tile-shading requirement) that warrants a dedicated `GPU-02` follow-up task.
- A fix requires modifying >100 lines in a stock Apple XNU file (check `KRN-03` hygiene rules first).

## Result log
- 2026-12-15 16:56 local [r27-53 (F309515B)]: starting: inspect live phone state, capture Notification Centre crash, test first-party apps, debug PosterBoard, and audit shims
- 2026-12-15 17:18 USR-04/gemini [r27-54 (F309515B)]: OWNER ACTION: r27-54 RAM-boot did not enumerate on USB; check screen (early boot/panic/off) and hold Power + VolDown to return to fastboot
- 2026-12-15 17:25 USR-04/gemini [r27-54 (F309515B)]: resumed: r27-54 live on 192.168.7.2, capturing SIGSYS and shim diagnostics
- 2026-12-15 17:33 USR-04/gemini [r27-55 (B371D859)]: NC & CC fixed on r27-55 (pid_hibernate #435 + kern.sweet_exec_inject live, SpringBoard PID 29 zero crashes); testing first-party apps next
- **Notification Centre & Control Centre `SIGSYS` fix (`xnu/src/bsd/kern/syscalls.master`, `kern_proc.c`):**
  - Added `kern.sweet_exec_inject` + `nosys()` / bad-Mach-syscall diagnostics (`xnu/src/bsd/dev/sweet_exec_inject.c`, adapted from HakiOS `kern.exec_inject`) to catch exact unimplemented syscalls and inject `DYLD_INSERT_LIBRARIES` into `SpringBoard`/`PosterBoard`/`mobileactivationd` (iOS 27 `launchd` strips `DYLD_*` from job plists).
  - Reproduced NC pull-down crash: `SpringBoard[29]` called unimplemented BSD syscall `#435` (`pid_hibernate`, gated behind `#if CONFIG_EMBEDDED` in `syscalls.master`).
  - Enabled `#435 pid_hibernate` on `ARM64_BOARD_CONFIG_SWEET` (`r27-55`); NC and CC pull-downs now work cleanly with zero `SpringBoard`/`backboardd` crashes.
- **First-party app launches verified live on `r27-55`:**
  - Verified **Settings** (`Preferences.app`), **Calendar** (`MobileCal.app`), **Photos** (`Photos.app`), **Clock** (`MobileTimer.app`), **Notes** (`MobileNotes.app`), and **Safari** (`MobileSafari.app`) launch, render Liquid Glass UI, switch cleanly via App Switcher, and return to Home Screen with `SpringBoard` staying at PID `29`.
- **PosterBoard / `MercuryPosterExtension` 3D Celosia wallpaper on Adreno 620:**
  - Ported HakiOS `HM_SHOWN` / `hm_listed()` / `hm_shown()` process visibility (`phone/hmetal/bench/plugin/HMPluginDevice.m`) for `HM_POSTERS` + `SBRendererService` (plus `metal_procs=` / `metal_all=1` / `metal_not=` boot-args) and `kBGR10A2Unorm` over `'BGRA'` IOSurface mapping (`phone/hmetal/upstream/src/texture.cpp`).
  - Lowered default `HM_DENY_WORDS` (`phone/hmetal/bench/plugin/HMPluginSpec.m`) from `24576` to `12288` so iOS 27 RenderBox `15424`-word uber shaders (`uber_vertex+fa*`) specialise on first draw instead of hanging until `HM_HANG_BLAME` triggers.
  - Verified live cold boot on `r27-55`: `MercuryPosterExtension` compiles/links `celosia::vertexShader+celosia::fragmentShader` with zero hangs and renders the full 3D Celosia wallpaper behind Liquid Glass on Lock Screen, Home Screen, NC, and CC (with crisp Weather/Calendar widgets and all 18 Home/Dock icons).
  - **Follow-up (`GPU-02`):** iOS 27 RenderBox clients (`SpringBoard`, `iconservicesagent`, `WidgetRenderer_Default`, SwiftUI/UIKit apps) still trigger SMMU cb1 translation faults (`fsr 2`) in RenderBox GPU buffers even after `uber_vertex` specialisation, so they remain on CPU fallback by default (`HM_SHOWN = HM_POSTERS ",SBRendererService"`); `backboardd`'s heavy 46-pass Liquid Glass transition also hit 2 recoverable resets in `sdf_filter_vert_lph+glass_background_sdf_cr_lph` (`fsw 3968`).
- **ObjC shims audited & noisy daemons quieted:**
  - Updated all 4 shims in `phone/ios27-shims/` to log one-line init status to `/dev/console` and confirmed all 4 hooks on cold boot (`24C69`): `SBBacklightIdleTimer` (+24h), `BLSHOSDisplayInterface` (`v@:qd@?`), `CBXpcConnection _sendBarrier` (100 ms cap), `DeviceType should_hactivate` (`B@:`), and `sweet_poster_shim` auto-disabling when Metal is active.
  - Added 6 crash-looping daemons (`com.apple.watchdogd`, `com.apple.wifip2pd`, `com.apple.spaceattributiond`, `com.apple.SepUpdateTimer`, `com.apple.prngseedd`, `com.apple.securityresearchdeviceinit`) to `DROP_LABELS` in `tools/ios27root/gen-usr02-patch.py` and applied to the phone (0 respawns on cold boot vs 500+ prior).
- **Verification:**
  - `HakiosMetal` `a620` host tests (`MESA=1`): 446 unit + 18 transport + 222 e2e tests, 0 failures.
  - Full cold-boot gesture walkthrough on `r27-55` (Lock → Unlock → Home → CC → NC → Settings → Home → Sleep/Wake) with 0 `SpringBoard`/`backboardd` crashes; `kern.sweet_ubwc_disp=1` restored.
  - Audits passed: `tools/xnu-diff-audit.py --check`, `tools/validate-repo.py`, `tools/agent/secret-scan.py --staged`, `pa27 merge-check USR-04`.
- 2026-12-15 18:14 USR-04/gemini [r27-55 (B371D859)]: merged task/USR-04 into main: pid_hibernate (#435) fixes NC/CC SIGSYS, kern.sweet_exec_inject, 6 first-party apps verified, PosterBoard 3D Celosia wallpaper on Adreno 620, HM_DENY_WORDS=12288, 4 shims verified on 24C69, 6 crash-looping daemons quieted (r27-55)
