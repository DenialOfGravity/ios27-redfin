# USR-03: Unblock SpringBoard past Apple logo (container perms, lsd/pkd/datamigrator, MobileGestalt, arm64e shims)

| | |
|---|---|
| State | doing |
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
