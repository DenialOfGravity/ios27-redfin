# USR-04: iOS 27.3 SpringBoard, Notification Centre, PosterBoard & First-Party App Stability

| | |
|---|---|
| State | doing |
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
