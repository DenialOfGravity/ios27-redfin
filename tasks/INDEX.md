# Task index

Generated from the task files by `pa tasks` tooling (track.py index) on every state change: do not edit it.
The task file is the truth. Live view with activity and STALE flags: `pa tasks` (`--all` for done ones).

## doing (1)

| Task | Title | Owner | Priority | Value / complexity | Phone | Owner needed | Depends on |
|---|---|---|---|---|---|---|---|
| [AGT-01](AGT-01.md) | Fix pa27 shot/wake/klog and build.sh hmetal-mesa path on ios27-redfin | AGT-01/antigravity | tier 2 of 4 | 4/5 (restores one-command OLED screenshots, screen wake, live klog, and Mesa Metal rebuilds for every agent) / 2/5 | light (verify `pa27 shot`, `pa27 wake`, `pa27 klog` live against `192.168.7.2`) | no (tooling-only edits in `tools/` and `build.sh`) | DSP-01, USR-03 |

## todo (2)

| Task | Title | Owner | Priority | Value / complexity | Phone | Owner needed | Depends on |
|---|---|---|---|---|---|---|---|
| [GPU-02](GPU-02.md) | Fix iOS 27 RenderBox SMMU faults and backboardd Liquid Glass glass_background_sdf resets | unassigned | tier 2 of 4 | 4/5 (unlocks full Adreno 620 GPU acceleration for SpringBoard, iconservicesagent, WidgetRenderer_Default, and SwiftUI/UIKit apps + eliminates heavy Liquid Glass transition resets) / 4/5 | heavy (live `pa27` Metal/SMMU fault debugging, `HM_HANG_DUMP` traces, `metal_procs=` opt-in tests, and OLED screenshot verification) | no (RAM-only boot + `HakiosMetal.bundle` updates via `pa27`) | GPU-01, USR-04 |
| [SYS-01](SYS-01.md) | Port remaining Pixel 5 (SM7250) hardware subsystems from `ios-redfin` (iOS 16) to `ios27-redfin` (iOS 27.3) | unassigned | tier 2 of 4 | 5/5 (brings Pixel 5 iOS 27.3 to hardware parity with `ios-redfin`: sensors/ALS, charger, Wi-Fi, BT, audio, camera, video, cellular, haptics, NFC, Touch ID) / 5/5 | heavy (staged kernel builds, firmware/daemon deployment, and live subsystem verification via `pa27`) | yes (staged hardware checks such as unplugged battery/charger test, Wi-Fi/BT pairing, audio/camera/call/fingerprint tests) | KRN-04, DSP-01, GPU-01, USR-03 |

## done (9)

| Task | Title | Owner | Priority | Value / complexity | Phone | Owner needed | Depends on |
|---|---|---|---|---|---|---|---|
| [DSP-01](DSP-01.md) | Port display, IOSurface, M2Scaler, and touch/keys to reach backboardd & SpringBoard | unassigned | tier 1 of 4 | 5/5 (first interactive iOS 27.3 UI on Pixel 5: `backboardd` + `SpringBoard` + touch/buttons) / 4/5 | heavy (iterative kernel boots, framebuffer inspection via `fb-shot.py`, live touch & button checks via `pa27`) | no (RAM-only boot via `pa27`; no flash writes) | KRN-02, USR-01 |
| [FS-02](FS-02.md) | Migrate Pixel 5 iOS 27.3 rootfs / `/private/var` from HFS+ to in-kernel APFS (`FS-01`) | gemini | tier 1 of 4 | 5/5 (native APFS semantics for iOS 27.3 `containermanagerd`/`lsd`/`PosterBoard`/`usermanagerd`, drops HFS+ workarounds and `clonefile` errors) / 3/5 | medium (non-destructive image/volume test first, then owner-approved `sda20` cutover and live boot verification via `pa27`) | yes (explicit approval required before formatting or replacing the live `sda20` `ios27` partition; image-backed / RAM testing needs no approval) | FS-01, USR-03 |
| [GPU-01](GPU-01.md) | Port Adreno 620 kernel GPU stack & update HakiosMetal for iOS 27 Liquid Glass | antigravity | tier 1 of 4 | 5/5 (hardware-accelerated Adreno 620 Metal & CoreAnimation Liquid Glass on iOS 27.3) / 5/5 | heavy (kernel GPU bring-up, `hakios-metal-probe`, `hmbench`, live `SpringBoard` Liquid Glass visual checks via `pa27`) | no (RAM-only boot + rootfs userland deployment via `pa27`) | DSP-01, USR-02 |
| [KRN-03](KRN-03.md) | Enforce minimal Apple-file XNU diff hygiene and automated rebase audit | unassigned | tier 1 of 4 | 4/5 (keeps `xnu/src` cleanly rebaseable to future Apple XNU / iOS 28 releases) / 2/5 | none (desk-only tooling + git diff audit; light boot smoke test only if code is refactored) | no | KRN-01, KRN-02 |
| [USR-03](USR-03.md) | Unblock SpringBoard past Apple logo (container perms, lsd/pkd/datamigrator, MobileGestalt, arm64e shims) | local | tier 1 of 4 | 5/5 (takes iOS 27.3 from Apple boot logo/spinner into interactive Lock Screen & Home Screen with live Metal UI) / 3/5 | medium (live `pa27` verification of `containermanagerd`/`lsd`/`pkd`/`datamigrator`/`SpringBoard` + OLED screenshots via `fb-shot.py`) | no (RAM-only boot + rootfs fixes via `pa27`) | DSP-01, GPU-01, USR-02 |
| [USR-04](USR-04.md) | iOS 27.3 SpringBoard, Notification Centre, PosterBoard & First-Party App Stability | USR-04/gemini | tier 1 of 4 | 5/5 (turns bootable Lock Screen/Home Screen into a stable, usable daily-interactive iOS 27.3 UI with working apps & wallpapers) / 3/5 | heavy (live `pa27` crash capture, `pstack`/`oslog` inspection, touch/gesture tests, and OLED screenshot verification) | no (RAM-only boot + rootfs userland updates via `pa27`) | USR-03 |
| [FS-01](FS-01.md) | Port HakiOS in-kernel R/W APFS VFS module for iOS 27 /private/var & rootfs | unassigned | tier 2 of 4 | 4/5 (native APFS semantics on `/private/var`, drops HFS+ workarounds) / 4/5 | light (kernel boot + APFS mount/persistence test on a non-destructive image/volume) | yes (explicit approval required before any partition table change; image-backed / RAM testing needs no approval) | KRN-02, USR-01 |
| [KRN-04](KRN-04.md) | Port remaining ios-redfin core platform, power/thermal, watchdog, and diagnostic kernel modules | unassigned | tier 2 of 4 | 4/5 (prevents `watchdogd` panics, restores SM7250 cpufreq/thermals, enables stall/perf diagnostics for Phase 3 & 4) / 3/5 | light (boot + sysctl/telemetry smoke checks via `pa27`) | no | KRN-02, KRN-03 |
| [USR-02](USR-02.md) | Cherry-pick HakiOS & sunfish-27 Darwin 27 userland, daemon, and Metal/Arcturus fixes | unassigned | tier 2 of 4 | 4/5 (reuses proven Pixel 4a / HakiOS iOS 27 solutions instead of rediscovering quirks) / 3/5 | light (targeted userland/daemon/Metal verification once `USR-01`/`DSP-01` reach SSH/SpringBoard) | no | USR-01 |
