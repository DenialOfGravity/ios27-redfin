# USR-02: Cherry-pick HakiOS & sunfish-27 Darwin 27 userland, daemon, and Metal/Arcturus fixes

| | |
|---|---|
| State | done |
| Owner | unassigned |
| Branch | `task/USR-02` (worktree `~/wt27/USR-02`) |
| Priority | tier 2 of 4 |
| Value / complexity | 4/5 (reuses proven Pixel 4a / HakiOS iOS 27 solutions instead of rediscovering quirks) / 3/5 |
| Phone use | light (targeted userland/daemon/Metal verification once `USR-01`/`DSP-01` reach SSH/SpringBoard) |
| Owner needed | no |
| Depends on | USR-01 |
| Related | PAC-01, DSP-01, GPU-01, SYS-01 |
| Learnings | `userland`, `launchd`, `gpu`, `hmetal`, `daemons` |
| Visual check | no (handoff GPU visual checks to `GPU-01`) |
| Kernel changes | minimal or none (targeted IOKit/daemon compatibility fixes only if needed) |

## Problem

`~/ref/hakios-xnu-kernel` (`common`) and `~/ref/hakios_device_google_sunfish` (`sunfish-27`, Pixel 4a SM7150 — our closest Qualcomm sibling with WCN3990, CS35L41 amps, IMX363/IMX355 cameras, and Adreno 618) are actively solving Darwin 27.2/27.3 userland, daemon, IOKit, and Liquid Glass / Metal SPI bugs. Staying on our own `xnu-12377` + `shim/` + `Sweet*` kernel stack does not mean we should ignore those upstream fixes — without a structured audit and cherry-pick pipeline, we risk spending weeks re-debugging solved iOS 27 quirks.

## Goal

Audit `~/ref/hakios-xnu-kernel` and `~/ref/hakios_device_google_sunfish` for high-ROI Darwin 27 userland, daemon, IOKit, and Metal/Liquid Glass fixes, document what applies to Pixel 5 (`24C69` / `D421AP`), and integrate the vetted cherry-picks cleanly (with `CREDITS.md` attribution) without adopting HakiOS's UEFI/loader stack.

## Steps

1. **Userland & daemon audit (`darwin/userland/`, `darwin/tools/`, `sunfish-27/ios27/`):**
   - Inspect HakiOS's Darwin 27 userland helpers (`inj26.sh`, `inject_setup.c`, `inject_bluetool.c`, `mkvarskel.py`, `pacstrip`/`fips26` updates, `install-ipa.sh`, `hakios-lsapps`, `hactivation` / `STOREFRONT=1`, `rc.jobs.*`) and compare against `USR-01`'s `24C69` rootfs.
   - Identify every `24C69` daemon crash/stall (`keybagd`, `launchd`, `installd`, `backboardd`, `SpringBoard`, `bluetoothd`, `audiomxd`, `cameracaptured`) that HakiOS/`sunfish-27` already solved.
2. **IOKit & subsystem quirk audit (`sunfish-27` + `drivers/iokit/`):**
   - Compare `sunfish-27`'s Darwin 27 fixes (e.g., publishing Bluetooth service early before modem boot, `MiniIOMobileFramebuffer` / `MiniIOSurface` iOS 27 property/selector deltas, `WakeLogger` / idle IRQ gating, `installd` ad-hoc IPA container registration) against `DSP-01` and `SYS-01` requirements.
3. **Metal / Liquid Glass delta audit (`graphics/arcturus/` + `sunfish-27` vs `ios-redfin` `HakiosMetal`):**
   - Compare HakiOS's Mesa 26.2.5 / AIR 2.9 / FAT `QuartzCore/default.metallib` / Liquid Glass work (and `graphics/arcturus/` runtime/compiler changes) against our mature Adreno 620 `HakiosMetal` stack in `~/ios-redfin`.
   - Produce a concise pick-list feeding directly into `GPU-01` (what to backport into our A620 `HakiosMetal` vs any `arcturus` components worth adopting).
4. **Integrate & attribute vetted cherry-picks:**
   - Port selected userland tools/tweaks/fixes into `ios27-redfin` on `task/USR-02` with clear attribution in `CREDITS.md`.
   - Verify on live `24C69` boot via `pa27` once `USR-01` reaches SSH.

## Done when

- Written cherry-pick audit table in the result log covering (a) userland/daemons, (b) IOKit/subsystems, and (c) Metal/Liquid Glass (`GPU-01` handoff).
- High-value userland/daemon cherry-picks integrated on `task/USR-02`, attributed in `CREDITS.md`, and verified on Pixel 5 (or explicitly scoped into `DSP-01`/`GPU-01`/`SYS-01`).

## Stop and report if

- A useful upstream change depends on `hakios-xnu-kernel`'s UEFI `loader.efi` conventions or breaks our `pa27` / `shim/` / `D421AP` setup.
- Any upstream file's license or provenance is unclear (never commit Apple/vendor blobs or unattributed `~/ref/` code).

## Result log

### Cherry-pick audit table (2026-12-15, desk audit of `~/ref/hakios-xnu-kernel` & `~/ref/hakios_device_google_sunfish`)

> **Provenance rule:** All code adapted on `task/USR-02` comes strictly from `hakios-xnu-kernel` (APSL-2.0 root / MIT `graphics/arcturus/LICENSE`) with full attribution in `CREDITS.md`. No files were copied from `hakios_device_google_sunfish` (no root `LICENSE`).

#### (a) Userland & daemons (`USR-02` — integrated in `tools/mkios27root-wsl.sh`, `phone/ios27-shims/`, `tools/ios27root/gen-usr02-patch.py`)

| Upstream item | Cause / quirk on Darwin 27 (`24C69`) | Decision & target |
| --- | --- | --- |
| `CA_DISABLE_SECURE_INDICATOR=1` on `backboardd` & `SpringBoard` | Prevents CoreAnimation secure-indicator rendering stalls/crashes without SEP indicator hardware | **Integrated** in `mkios27root-wsl.sh` & `gen-usr02-patch.py` |
| Strip `_Conclave` and `_LimitLoadToDeviceTree` in `launchd.plist` | Prevents jobs from failing to load or trying to bind unavailable Apple Exclave / DT gates | **Integrated** across `LaunchDaemons`/`LaunchAgents`/`LaunchAngels` |
| Delete `com.apple.libEDR.Notification` from `com.apple.backboardd` | Without a CoreBrightness EDR server, launchd holds the Mach port and CoreAnimation blocks ~40 s holding its display lock | **Integrated** in `mkios27root-wsl.sh` & `gen-usr02-patch.py` |
| Drop `ScreenTimeAgent`, `syncdefaultsd`, `osanalytics*`; **keep `bluetoothd`** | `ScreenTimeAgent` burns ~90% CPU in software CA; `syncdefaultsd`/`osanalytics*` add noise; dropping `bluetoothd` causes `audiomxd` to poll `com.apple.bluetooth.xpc` in a tight loop | **Integrated** (`bluetoothd` explicitly retained) |
| Build-stamped plists (`com.apple.migration.plist`, `com.apple.imdsmsrecordstore.plist` + `ByHost`, `MobileTimerFlags.plist`, `com.apple.purplebuddy.plist` `SetupState`/`SetupLastExit`, `com.apple.frontboard.plist`/`com.apple.backboardd.plist` watchdog prefs) | Avoids DataMigrator boot progress screen, Messages migration banner suppression, `MTTimerStorage` error 4 (`core_data=True` required on Darwin 27), SetupAssistant loop, and bring-up watchdog kills (`FBDisableWatchdog`/`BKNoWatchdogs`) | **Integrated** for build `24C69` |
| `/private/var` skeleton dirs & timezone symlinks (`CoreDuet/Knowledge`, `ByHost` mobile+root, `mobile/tmp` `0700`, `hakios-metal-cache` `1777`, `timezone/zoneinfo` → `/usr/share/zoneinfo.default`, `localtime` → `zoneinfo/UTC`) | Avoids daemon sandbox `mkdir` failures (notably `backboardd` recompiling Metal shaders every boot without sticky `/private/var/db/hakios-metal-cache`) | **Integrated** in `mkios27root-wsl.sh` & `gen-usr02-patch.py` |
| `inject_backlight.c` → `phone/ios27-shims/sweet_backlight_shim.c` (APSL-2.0) | Satisfies `BLS CB_DM watchdog` via `didCompleteTransitionToDisplayMode:withError:` and extends `SBBacklightIdleTimer` (+24h); pure ObjC runtime + type-encoding checks | **Integrated** (arm64 dylib, zero hardcoded offsets) |
| `inject_poster.c` → `phone/ios27-shims/sweet_poster_shim.c` (APSL-2.0) | Redirects Metal-only `MercuryPoster` to `CollectionsPoster` while Metal is inactive; auto-disables when Metal is active (`metal=1` or plugin bundle + `IOAcceleratorES`) | **Integrated** (arm64 dylib, zero hardcoded offsets) |
| `cb_barrier.c` → `phone/ios27-shims/sweet_cb_barrier.c` (APSL-2.0) | Caps `-[CBXpcConnection _sendBarrier]` to 100 ms so backgrounded apps do not deadlock when `bluetoothd` has no active controller | **Integrated** (arm64 dylib, frame-offset-independent type check) |
| `inject_mad.c` → `phone/ios27-shims/sweet_mad_shim.c` (APSL-2.0) | Hooks `-[DeviceType should_hactivate]` → `YES` ONLY so `mobileactivationd` short-circuits to Activated; explicitly omits `new_get_state` (27.x returns dictionary state) | **Integrated** (arm64 dylib, `should_hactivate` only) |
| `loader.efi` / `/hakios/` ramdisk layout / `24B119` hardcoded binary offsets | Tied to HakiOS UEFI stack or brittle build-specific addresses | **Skipped** (incompatible with our `shim/` + `pa27` + `24C69` stack) |

#### (b) IOKit & subsystems (`DSP-01` & `SYS-01` handoff)

| Component | Darwin 27 (`24C69`) ABI / quirk | Handoff target |
| --- | --- | --- |
| `IOMobileFramebuffer` (`MiniIOMobileFramebuffer.cpp`) | `SwapEnd` input struct grew to **`0x6e0`** bytes with a **`+0x48`** shift (`SWAP26_SHIFT = 0x48`) ahead of layer masks/params relative to iOS 16 | **`DSP-01`** (`SweetFramebuffer.cpp`) |
| `IOSurface` v403 (`MiniIOSurface.cpp` / `.h`) | Shared state page: use-count atomics (`u32[2]`) at `+0x18`, attachments at **`+0x34`** (`offsetof(minisurf_shared, attachments) == 0x34`); value-request/reply header **`VALUE_HEADER = 12`** bytes; Darwin 26/27 create/lookup result struct **`0xc68`** bytes (`pixelFormat` at `+0x48`); `IOSurfaceClientSetBulkAttachments` request **`0xa0`** bytes; new selectors **sel 54** (`SetCoreVideoBridgedKeys`) and **sel 58** (`QueryTransactionList`); remap **`'&w3r'`** 32-bit XR pixel format so Metal drawables render cleanly | **`DSP-01`** (`SweetSurface.cpp`) |
| Bluetooth / Audio / Setup daemons | Publish Bluetooth service early before modem boot; `audiomxd` requires `bluetoothd` job present; ad-hoc IPA container registration (`installd`) | **`SYS-01`** |

#### (c) Metal / Liquid Glass (`GPU-01` handoff)

| Area | Finding in `hakios-xnu-kernel/graphics/arcturus` (MIT) vs `ios-redfin` `HakiosMetal` | Handoff target |
| --- | --- | --- |
| Mesa / ir3 compiler baseline | `graphics/arcturus` pins **Mesa 25.0.7** (MIT; `a6xx.xml` + `ir3` + `ir3-round-default.patch` checked against 25.0.7 & 26.2.5) with MIT `arcturus` compiler/runtime (`graphics/arcturus/LICENSE`) — matches our `ios-redfin` Adreno 620 Mesa 25.0.7 baseline while adding AIR 2.9 / FAT `default.metallib` handling and `ir3` fixes | **`GPU-01`** (evaluate selective backport into A620 `HakiosMetal` vs Mesa 26.2.5 upgrade) |
| 5 boot-critical iOS 26/27 Metal SPI additions | (1) `-[device targetDeviceArchitecture]` returning `MTLTargetDeviceArchitecture` (`cpuType=0`, `subType=0`, `driverVersion=0`; `MTLLoader` asserts non-nil 117 ms into `backboardd`), (2) `-[commandBuffer setResponsibleTaskIDs:count:]` (no-op; `CA::OGL::MetalContext::start_command_buffer` crashes on frame 1 without it), (3) `-[device supportsSampleCount:]` returning `count == 1 || count == 2` (without recursing to `supportsTextureSampleCount:`; needed by `MercuryPoster` Celosia), (4) `MTLTextureUsage` `0x10000`/`0x10005` (`NoConcurrentAccess`/`BlockWritesOnly`) + memoryless render targets in `newTextureWithDescriptor:`, (5) accounting/lifecycle SPIs (`setOwnerWithIdentity:`, `setProtectionOptions:`, `commitWithDeadline:`, `setThreadgroupPackingDisabled:`) | **`GPU-01`** (`phone/hmetal/`) |
| `featureProfile = 1` (no tile shading) | `featureProfile = 1` advertises `Apple1`/`Apple2`/`Common1` — satisfies `MPSDevice::GetMPSDevice` in `SpringBoard` (Siri orb) while **not** advertising `Apple4+` tile shading (`air.imageblock`), forcing CoreAnimation Liquid Glass to take render-pass blur paths compatible with Adreno 620 | **`GPU-01`** (`phone/hmetal/`) |

### Build & unit verification (2026-12-15)

- `bash phone/ios27-shims/build.sh` compiled and ad-hoc signed (`ldid -Cadhoc -S`, `flags=0x2(adhoc)`) all 4 arm64 iOS dylibs cleanly with `-Wall -Wextra -Werror` against `iPhoneOS27.0.sdk` (linking only `CoreFoundation`, `libobjc.A.dylib`, `libSystem.B.dylib`):
  - `sweet_backlight_shim.dylib` (52 KB)
  - `sweet_poster_shim.dylib` (52 KB)
  - `sweet_cb_barrier.dylib` (51 KB)
  - `sweet_mad_shim.dylib` (50 KB)
- End-to-end synthetic rootfs test of `tools/ios27root/gen-usr02-patch.py --launchd-plist ... --enable-shims` + POSIX `sh apply-usr02.sh` verified backup creation, all `launchd.plist` edits (`LaunchDaemons` + `LaunchAngels`), all 7 `24C69` plists, `/private/var` dirs/modes (`1777` sticky `hakios-metal-cache`, `0700` `mobile/tmp`), timezone symlinks, and all 4 shim installs.
- Note: live deployment onto Pixel 5 via `pa27` + `gen-usr02-patch.py` was completed and verified across `DSP-01`, `GPU-01`, and `USR-03` (`r27-51`, `kern.uuid 7BB5A163-7656-315B-8447-9E019CA4367C`): all `launchd.plist` patches, `24C69` bring-up plists, `/private/var` skeleton dirs, and all 4 `arm64e`-tagged `ios27-shims` dylibs are deployed and running live on Pixel 5 (`SpringBoard` Lock Screen & Home Screen interactive with touch + `HakiosMetal`).
- 2026-12-15 13:10 local [r27-51 (7BB5A163)]: closed: live-verified on Pixel 5 across DSP-01, GPU-01, and USR-03 (r27-51)
