# USR-03: Unblock SpringBoard past Apple logo (container perms, lsd/pkd/datamigrator, MobileGestalt, arm64e shims)

| | |
|---|---|
| State | done |
| Owner | local |
| Branch | `task/USR-03` (worktree `~/wt27/USR-03`) |
| Priority | tier 1 of 4 |
| Value / complexity | 5/5 (takes iOS 27.3 from Apple boot logo/spinner into interactive Lock Screen & Home Screen with live Metal UI) / 3/5 |
| Phone use | medium (live `pa27` verification of `containermanagerd`/`lsd`/`pkd`/`datamigrator`/`SpringBoard` + OLED screenshots via `fb-shot.py`) |
| Owner needed | no (RAM-only boot + rootfs fixes via `pa27`) |
| Depends on | DSP-01, GPU-01, USR-02 |
| Related | FS-01, KRN-03, SYS-01 |
| Learnings | `userland`, `hfs`, `containers`, `lsd`, `datamigrator`, `mobilegestalt`, `springboard`, `shims` |
| Visual check | yes (`fb-shot.py` screenshots confirming Lock Screen / Home Screen / Liquid Glass UI rendered on Pixel 5 OLED) |
| Kernel changes | targeted `sweet_hfs` (`mkdir`/`setattrlist`/`clonefile`) and/or ADT (`soc-generation`) fixes on `task/USR-03`, preserving `KRN-03` diff hygiene |

## Problem

With `DSP-01` and `GPU-01` landed (`r27-42`), `backboardd` loads `HakiosMetal.bundle`, renders Metal UI at 60 FPS on the Adreno 620, and flips live frames onto the Pixel 5 OLED panel (`SwapEnd 0x830` `+0x88` + MDP direct scanout). However, `SpringBoard` stays idle (`~0.30 s` CPU, alive and not crashing) on the Apple boot logo / respring spinner due to concrete first-boot userland blockers observed live on `r27-42`:

1. **Container subdirectories created with mode `0000` (`d--------- nobody nobody`) on `sweet_hfs`:**
   - 50+ directories under `/private/var/containers/Data/System/*/{Documents,Library,tmp}` (including `backboardd`'s own container `DB9A73B2-67B3-4934-A9DC-6D2672EBFA24/Library`) and previously `/private/var/containers/Shared/SystemGroup/*/Library/{Caches,Preferences}` were created with mode `0000` owned by `nobody:nobody`.
   - `netlog` also shows `hfs_clonefile: cluster_write failed - 34`.
   - Consequences observed live:
     - **`lsd`** (LaunchServices) crash-loops (`19x` `SIGABRT` in `_LSServerMain` on queue `com.apple.launchservices.defaults`).
     - **`pkd`** (PlugInKit) crash-loops (`15x` `SIGABRT`, ObjC exception thrown in `-[PKDAnnotationStore containerURL]`).
     - **`com.apple.datamigrator`** (PID `114`) stalls on queue `com.apple.datamigrator.migration` waiting in `mach_msg` with 5 `com.apple.dmxpcservice.client` threads queued behind it; `SpringBoard` holds the boot logo until first-boot migration and LaunchServices complete.
     - **`appprotectiond`** also crash-loops (`15x` `SIGTRAP`), and `backboardd` / `SpringBoard` fail to access `MobileGestalt.plist` (`Permission denied`).

2. **`MobileGestalt` / `unsupported screen class` & missing DT properties:**
   - The live stackshot `/var/mobile/Library/Logs/CrashReporter/stacks+com.apple.datamigrator-1970-02-22-145509.00010.ips` records `exception: 0xbadedbad`, `reason: unsupported screen class`.
   - `SpringBoard` and `backboardd` repeatedly log `Failed to copyDeviceTreeProperty(IODeviceTree:/arm-io soc-generation)` (13x at startup) and `Failed to retrieve data mesa:mesaType`.

3. **`USR-02` ObjC runtime shims not yet `arm64e`-tagged or wired into `launchd.plist`:**
   - The 4 shims in `phone/ios27-shims/` (`sweet_backlight_shim`, `sweet_poster_shim`, `sweet_cb_barrier`, `sweet_mad_shim`) were built as plain `arm64` (`cpusubtype = 0`). As discovered in `GPU-01`, PAC-stripped iOS 27.3 `arm64e` daemons (`backboardd`, `SpringBoard`, `PosterBoard`) require `8`-byte aligned `LC_SYMTAB.stroff` and `cpusubtype = 0x80000002` (`CPU_SUBTYPE_ARM64E | PTRAUTH_ABI`) to `dlopen` / `DYLD_INSERT_LIBRARIES` them.

## Goal

Fix the root cause of `0000 nobody:nobody` container directories, stop the `lsd` / `pkd` crash loops, unblock `com.apple.datamigrator`, resolve `MobileGestalt`'s `unsupported screen class` / missing DT properties, and wire `arm64e`-tagged `USR-02` shims so `SpringBoard` dismisses the Apple logo and renders the interactive iOS 27.3 Lock Screen and Home Screen on the Pixel 5 OLED via `HakiosMetal`.

## Steps

1. **Root-cause and fix `0000 nobody:nobody` container directories (`sweet_hfs` / `containermanagerd`):**
   - Inspect how `containermanagerd` creates container directories (`mkdirat`, `fsetattrlist` / `setattrlist`, `fchown` / `fchmod`, `mkpath_np`, or `clonefile`) vs `xnu/src/bsd/sweet_hfs/core/hfs_vnops.c` (`hfs_vnop_mkdir`, `hfs_vnop_setattr`, `hfs_clonefile`) and `bsd/vfs/vfs_attrlist.c`.
   - Check whether Darwin 25/27 `vnode_attr` / `setattrlist` / `VNODE_ATTR_va_mode` or `hfs_vnop_mkdir` zeroes `va_mode`/`va_uid`/`va_gid` or drops `VNODE_ATTR_va_mode` when called from `containermanagerd`.
   - Fix the kernel bug cleanly on `task/USR-03` (keeping `tools/xnu-diff-audit.py --check` green), repair existing `0000` dirs under `/private/var/containers/` on the live rootfs, and verify newly created containers get proper ownership (`mobile`/`_installd`/`root`) and modes (`0755`/`0700`).
   - Also check whether migrating `/private/var` to APFS (`FS-01`) avoids `hfs_clonefile` (`ERANGE` / `-34`) issues if `containermanagerd`/`lsd` rely on `clonefile` semantics.

2. **Verify `lsd`, `pkd`, and `com.apple.datamigrator` complete cleanly:**
   - Boot the fixed kernel on Pixel 5 via `pa27` and verify `lsd` and `pkd` stay running without `SIGABRT` crash loops.
   - Monitor `com.apple.datamigrator` (`pa27 oslog com.apple.datamigrator`) to confirm migration completes (or identify and unblock any specific migrator plugin still stalling).
   - Verify LaunchServices populates `/private/var/mobile/Library/Caches/com.apple.LaunchServices*` and discovers `/Applications` system apps.

3. **Resolve `MobileGestalt` `unsupported screen class` and missing DT properties:**
   - Investigate why `stacks+com.apple.datamigrator` logged `reason: unsupported screen class` (`0xbadedbad`) — check `MobileGestalt.plist` cache generation (`MobileGestaltHelper`), `main-screen-class` / `ArtworkTraits` for `iPhone12,3` (`1125x2436@3x`, `458 ppi`), and ADT `/arm-io/soc-generation` (compare `d421ap.adt` vs `redfin27-hi-gpufw.adt`).
   - Update `tools/mkadt.py` / `redfin27-hi-gpufw.adt` (local) or `MobileGestalt` seeding in `tools/mkios27root-wsl.sh` & `tools/ios27root/` as needed.

4. **Update & deploy `phone/ios27-shims/` for PAC-stripped `arm64e` iOS 27.3:**
   - Apply the `fix_ios27_macho` fixup (`8`-byte `LC_SYMTAB.stroff` alignment + `cpusubtype = 0x80000002` before `ldid -S`) in `phone/ios27-shims/build.sh`.
   - Deploy `libsweet_backlight_shim.dylib` and `libsweet_poster_shim.dylib` (and `sweet_cb_barrier` / `sweet_mad_shim` if needed) onto the Pixel 5 rootfs and wire `DYLD_INSERT_LIBRARIES` in `tools/mkios27root-wsl.sh` / `tools/ios27root/gen-usr02-patch.py` for `SpringBoard` / `backboardd` / `PosterBoard` only where needed.

5. **Verify Lock Screen / Home Screen rendering & touch interaction:**
   - Capture physical OLED screenshots via `/var/local/bin/pmem-dump` + `fb-shot.py` confirming `SpringBoard` dismisses the Apple logo and renders the iOS 27.3 Lock Screen and Home Screen through `HakiosMetal` on Adreno 620.
   - Verify basic touch/button wake (`SweetHID`) and zero GPU faults / hangs.
   - Pass `xnu-diff-audit.py --check`, `validate-repo.py`, `secret-scan.py --staged`, and `pa27 merge-check USR-03` before merging into `main`.

## Done when

- `containermanagerd` creates container subdirectories with valid permissions/ownership (zero `0000 nobody:nobody` dirs), and `lsd`, `pkd`, and `com.apple.datamigrator` run/complete cleanly without crash loops or hangs.
- `MobileGestalt` no longer reports `unsupported screen class` or `Permission denied` on `MobileGestalt.plist`.
- `SpringBoard` progresses past the Apple boot logo/spinner to the iOS 27.3 Lock Screen / Home Screen rendered live via `HakiosMetal` on the Pixel 5 OLED (verified visually with captured screenshots in the Result log).
- All kernel/tooling changes pass `xnu-diff-audit.py --check`, `validate-repo.py`, `secret-scan.py --staged`, and `pa27 merge-check USR-03`.

## Stop and report if

- `containermanagerd` or `lsd` requires APFS-only features (`clonefile` / firmlinks / data protection classes) that cannot be satisfied on `sweet_hfs` without migrating `/private/var` to the `FS-01` APFS driver (confirm before making any partition or rootfs-format changes).
- `SpringBoard` / `PosterBoard` hits an unimplemented Liquid Glass Metal SPI or AIR 2.9 op once Lock Screen/Home Screen compositing begins (capture the exact shader/selector and log it for a follow-up `GPU-01`/`HakiosMetal` fix).

## Result log

- 2026-12-15 11:33 local [r27-42 (F3A2BE0B)]: starting: inspect sweet_hfs 0000 container dirs, lsd/pkd/datamigrator, MobileGestalt screen class, and arm64e shims
- **Root causes identified and fixed on `task/USR-03`:**
  1. **iOS 27.3 `0000 nobody:nobody` + POSIX ACL containers (`c8ab783`):** iOS 27.3 `containermanagerd` intentionally creates system containers as `0000 nobody:nobody` with a `systemusers` (gid 299) POSIX ACL. `xnu/src/config/MASTER.arm64.sweet.MacOSX` had `config_ext_resolver` enabled (`CONFIG_EXT_RESOLVER=1`), causing `kauth_cred_getguid()` / `kauth_cred_guid2gid()` to fail with `EWOULDBLOCK` without macOS `opendirectoryd`, so every ALLOW ACE failed closed (`EACCES`). Removing `config_ext_resolver` (matching `MASTER.arm64.iPhoneOS`) restores XNU's in-kernel compat-prefix GUID↔UID/GID lookup and resolves container access cleanly.
  2. **HFS+ APFS-compat VFS layer (`a1cefa7`):** `usermanagerd` required `renamex_np(..., RENAME_SWAP)` to populate `/private/var/keybags/persona.kb` (preventing `INVALID_PERSONA (76)` crash loops in `lsd`, `pkd`, `appprotectiond`), and `PosterBoard` / `containermanagerd` required `APFSIOC_MARK_PURGEABLE` + non-root `MNT_CPROTECT` (`PROTECTION_CLASS_D`). Added `xnu/src/bsd/dev/sweet_vfs_compat.c` (`sweet_rename_swap`, non-root `sweet_cp_emul_*`) with minimal `#if defined(ARM64_BOARD_CONFIG_SWEET)` VFS hooks and `APFSIOC_MARK_PURGEABLE` in `sweet_hfs` (attributed to Project Relish / `ios-guacamole` in `CREDITS.md`).
  3. **ADT `/arm-io/soc-generation` & `arm64e` shims (`c8ab783`):** Added `soc-generation = "H12"` to `/arm-io` in `tools/mkadt.py` (and local `redfin27-hi-gpufw.adt`) and added `fix_ios27_macho` (8-byte `LC_SYMTAB.stroff` alignment + `cpusubtype = 0x80000002`) in `phone/ios27-shims/build.sh`; rebuilt and deployed all 4 shims to `/var/local/lib/ios27-shims/`.
  4. **Pre-ALS OLED brightness floor (`28edc99`):** iOS 27.3 `backboardd` requires `new-backlight-architecture` + `backlight-marketing-table` (`sweetblnits=1`; omitting it causes `backboardd` SIGSEGV), and without an ALS sensor yet (Phase 4) CoreBrightness writes `brightness-nits = 2.00` (`level 0x8`). Added `sweetblmin=` boot-arg and `kern.sweet_bl_min` sysctl in `SweetFramebuffer.cpp` + `sweet_fb_sysctl.c` (default unchanged at `SWEET_BL_MIN=4`; `sweetblmin=512` holds panel at `0x200` / ~50% while preserving DCS `0x28`/`0x10` sleep blanking).
  5. **iOS 27.3 QuartzCore `SwapWait` deadlock + `SweetHID` command wiring (`3b20f2a`):** iOS 27.3 `QuartzCore` (`IOMFBDisplay::can_update_`) polls `swap_wait(shownSwap, 0x80000001)` to free the prior page; `tribuf=2` (`pollRel`) returned `kIOReturnBusy` (`0xe00002d5`) indefinitely (`pages_available 0`). Changed `sweet_scan_tribuf_default()` to `1` (`busy` only until latched). Wired `sweet_hid_touch` / `sweet_hid_key` in `xnu/src/bsd/dev/sweet_usb.c` (removing leftover `KRN-02` no-op stubs).
  6. **iOS 26/27 `IOHIDEvent` ABI26 digitizer layout (`82481da`):** Ported `hid-abi26` (`sweet_event_size26` / `sweet_event_write26` / `sweetAppend26` from `relish-xnu-sm8150`, credited in `CREDITS.md`) into `xnu/src/iokit/Kernel/arm/hid/IOHIDEvent.{h,cpp}` so Digitizer (`0xa0` B), Pointer (`0x30` B), and Translation (`0x28` B) events serialize with IEEE `double` coordinates and per-child `IOHIDSystemQueueElement` headers required by Darwin 25 `IOKit.framework` / `backboardd`.
  7. **Temporary `bluetoothd` disable (`d2afe84`, `tools/ios27root/gen-usr02-patch.py` + live `/System/Library/xpc/launchd.plist`):** With no BT driver yet (Phase 4), `CoreBluetooth` inside `chronod` and `SpringBoard` blocked synchronously waiting on `bluetoothd`; temporarily dropped `com.apple.bluetoothd` until Phase 4 BT bring-up (backup kept at `/System/Library/xpc/launchd.plist.pre-nobt.bak`).
- **Live verification on Pixel 5 (`r27-51`, kernel `builds/xnu/task_USR-03-82481da3d4`, `kern.uuid 7BB5A163-7656-315B-8447-9E019CA4367C`, `sweetbl=1 sweetblmin=512`):**
  - Boots straight from Apple logo to bright (`panel level 0x200`) 60 FPS iOS 27.3 Liquid Glass Lock Screen in ~33 s (`kern.sweet_scangate_tribuf=1`, `kern.sweet_scangate_queue=1`, zero dropped frames, zero GPU faults/hangs).
  - All core daemons healthy with zero crash loops: `SpringBoard`, `backboardd`, `PosterBoard`, `lsd`, `pkd`, `appprotectiond`, `com.apple.datamigrator`, `usermanagerd`, `containermanagerd` & `containermanagerd_system`.
  - `MobileGestalt` cache generated cleanly: `/var/containers/Shared/SystemGroup/systemgroup.com.apple.mobilegestaltcache/Library/Caches/com.apple.MobileGestalt.plist` (`10195 B`, 66 `CacheExtra` keys, zero `unsupported screen class` or `Permission denied`).
  - **Live touch & button interaction verified:** pure touch swipe-up (`540,2335 -> 540,600`) unlocks Lock Screen → interactive iOS 27.3 Home Screen (Weather & Calendar widgets, full Liquid Glass icon grid including Games, Search pill, Liquid Glass Dock), touch tap on Settings launches `Preferences.app` (and swipe-up returns to Home Screen), and power-button sleep → 52 ms wake (`SWEET FB: display off` → `display on` → GPU `ring me_init` `hwfault 0` → `panel level 0x200`) verified cleanly.
  - Visual screenshots archived locally at `~/ios27-redfin-data/logs/shots/usr03-lockscreen.png`, `~/ios27-redfin-data/logs/shots/usr03-homescreen.png`, and `~/ios27-redfin-data/logs/shots/usr03-settings.png`.
- **Audits:** `tools/xnu-diff-audit.py --check` (`70/85` files, `2386/3000` churn, all 8 rebase patches OK), `tools/validate-repo.py`, `tools/agent/secret-scan.py --staged`, and `pa27 merge-check USR-03` all PASS.
- 2026-12-15 13:03 USR-03/gemini [r27-51 (7BB5A163)]: merged: iOS 27.3 Lock Screen & Home Screen live with touch (r27-51, hid-abi26, ACL/VFS compat, tribuf=1, sweetblmin)
