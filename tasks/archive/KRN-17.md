# KRN-17: Fix Critical/High kernel memory-safety, UAF, OOB, and privilege-hardening bugs (SweetM2Scaler, SweetSurface, Wi-Fi ioctls, Watchdog, SweetACM, IOHIDResource, btbridge)

| | |
|---|---|
| State | done |
| Owner | unassigned |
| Branch | `task/KRN-17` (worktree `~/wt27/KRN-17`) |
| Priority | tier 1 of 4 |
| Value / complexity | 5/5 (closes 4 Critical and 5 High verified kernel heap OOB, UAF, unprivileged DoS/hijack, and credential-leak defects across `SweetM2Scaler`, `SweetSurface`, `redwood_apple80211`/`redwood_net`, `SweetWatchdog`, `SweetACM`, `IOHIDResource`, and `sweet_btbridge`) / 4/5 |
| Phone use | medium (1–2 `pa27 cycle` RAM boots, IOSurface/M2Scaler/SharedEvent/Wi-Fi/Touch ID/BT smoke & negative bounds tests, UBWC-off `pa27 shot` for M2Scaler/Surface paths, >=5 min uptime watch) |
| Owner needed | no |
| Depends on | nothing (`GPU-48` touches `SweetSurfaceCoh.cpp`/`SweetAccelerator.cpp`; `SYS-04` touches `SweetM2Scaler.cpp` `0x1b0` offsets; `PWR-03` touches `redwood_apple80211.c` `POWERSAVE` — coordinate before merging if those branches are active) |
| Related | KRN-11, KRN-18, FS-08, GPU-48, SYS-04, PWR-03 |
| Learnings | `surface`, `display`, `wifi`, `bluetooth`, `hid`, `stability`, `userland` |
| Visual check | yes (verify M2Scaler/IOSurface rendering via UBWC-off `pa27 shot --panel` after `SweetM2Scaler`/`SweetSurface` changes) |
| Kernel changes | commits on `task/KRN-17` in `xnu/src` (`iokit/Kernel/arm/SweetM2Scaler.cpp`, `iokit/Kernel/arm/SweetSurface.cpp`, `bsd/dev/redwood_apple80211.c`, `bsd/dev/redwood_net.c`, `iokit/Kernel/arm/SweetWatchdog.cpp`, `iokit/Kernel/arm/SweetACM.cpp`, `iokit/Kernel/arm/hid/IOHIDResource.cpp`, `bsd/dev/sweet_btbridge.c`) |

## Problem

A verified read-only kernel/driver audit on `main` (`dfd12d0`, deduplicated against `tasks/INDEX.md`, `GPU-48/51/54`, `SYS-04/06`, `PWR-03`, `TEL-04/07`, `DSP-18/20`, `FS-07`, and closed `KRN-08..16`) identified 4 Critical and 5 High memory-safety, concurrency, and privilege-hardening bugs:

### Critical (4)

1. **`SweetM2Scaler.cpp` 32-bit unsigned overflow -> kernel heap OOB write + unchecked `srcX16/Y16` underflow (`xnu/src/iokit/Kernel/arm/SweetM2Scaler.cpp:716, 725-733, 812-823, 933, 972, 1280-1284, 1919-1929`):**
   - `externalMethod` selector 1 checks `dstX + dstW > dg.w` (`:1924`) and `dstY + dstH > dg.h` (`:1927`) using 32-bit unsigned arithmetic. Inputs such as `dstX = 1, dstW = 0xffffffff` wrap to `0 <= dg.w`, fail the hardware ratio check, and fall through into `m2_cpu_fallback()`, writing up to 16 GiB past `dstBase` (`:1309, :1344, :1425, :1528, :1581`).
   - The same 32-bit wrap occurs in `m2_fill_rect_cpu()` (`:716, :727-732`), `m2_apply_border_fill()` (`:812-823`), and `m2_cpu_fallback()` (`:1284`).
   - Unchecked `srcX16`/`srcY16` can exceed `sg->w`/`sg->h` and underflow `sg->h - srcYInt` / `sg->w - sXInt` in `m2_try_hw()` (`:933, :972`). *(Independent of `SYS-04`, which only updated 24C69 `0x1b0` struct offsets.)*

2. **`SweetM2Scaler.cpp` unpinned IOSurface memory UAF + `SweetSurface.cpp` purge/pin lock mismatch (`SweetM2Scaler.cpp:1886-1965`, `SweetSurface.cpp:634-646, 1756-1834`):**
   - `SweetM2Scaler` reads/writes `src->kernelAddress()` and `dst->kernelAddress()` without pinning backing memory via `sweet_surface_pin_memory()`; a concurrent `IOSurfaceSetPurgeable(Empty)` or memory-pressure purge can destroy `s->memory`/`s->kernelMap` mid-copy, causing kernel UAF / data abort.
   - Independently, `sweet_surface_set_purgeable(Empty)` checks `s->pinCount > 0` under `sweet_owner_lock` (`:1756`), keeps `sweet_owner_lock` held, and then acquires `sweet_surface_lock` (`:1817`) to null `s->memory` without rechecking `s->pinCount`. Because `sweet_surface_pin_memory()` increments `s->pinCount` under `sweet_surface_lock` only (`:634`), a concurrent pin can race into the window between `:1756` and `:1817` and observe a freed backing store.

3. **`SweetSurface.cpp` unretained `SweetSurfaceRef*` UAF (`xnu/src/iokit/Kernel/arm/SweetSurface.cpp:2040-2047, 2117-2123, 2203-2216, 2407-2437`):**
   - `IOSurfaceRootUserClient::addRef()` drops `fLock` (releasing the caller ref on new entries at `:2215`) and returns a raw, unretained `SweetSurfaceRef*`. `returnSurface()` (`:2407-2437`) then dereferences `ref->dataAddr`/`ref->data`/`ref->state` unlocked while a concurrent `trapRelease()` or `clientClose()` frees `ref`.

4. **`SweetSurface.cpp` `ipc_port_t` UAF in Shared Events (`xnu/src/iokit/Kernel/arm/SweetSurface.cpp:1395-1398, 1505-1566, 3295-3325, 3345-3405`):**
   - `sweet_event_signal()` (`:1544-1561`) and `kSweetSurfaceEventNotify` (`:3345-3405`) copy `asyncRef` (containing `wakePort`), unlock `sweet_event_lock`, and call `sendAsyncResult64()` without holding a Mach port send-right reference. This races `releaseNotificationPort()` in `RemoveListener` (`:3325`), listener overwrite (`:3309`), or `clientClose()` (`:1395-1398`).

### High (5)

5. **Unprivileged `SIOCGA80211` unbounded `kalloc_data` OOM/panic, unauthenticated `SIOCSA80211`, and `ap_ifp` detach UAF (`xnu/src/bsd/dev/redwood_apple80211.c:537, 850+, 1281-1297, 1339`, `xnu/src/bsd/dev/redwood_net.c:411-432, 553-563`, `xnu/src/bsd/net/if.c:3790-3807`):**
   - `ifioctl()` forwards unknown ioctls (`SIOCGA80211`/`SIOCSA80211`) to `ifnet_ioctl` without `proc_suser()`. Any unprivileged process can:
     - (a) trigger `kalloc_data(request->req_len, Z_WAITOK | Z_ZERO)` (`redwood_apple80211.c:1287`) via `STATION_LIST` (type 42) on `en0`/`ap1` with a huge `uint32_t req_len` -> kernel OOM/panic;
     - (b) invoke mutating `SIOCSA80211` ioctls (radio power, join/leave, SoftAP start/stop/delete, cipher keys) unauthenticated;
     - (c) race `VIRTUAL_IF_DELETE` -> `redwood_ap_net_delete()` (`redwood_net.c:553-563`), which calls `ifnet_detach(ap_ifp); ifnet_release(ap_ifp);` *before* clearing `ap_ifp = NULL` with no synchronization against `redwood_ap_net_input()` / `redwood_ap_net_link_state()`.

6. **Unprepared `IOMemoryDescriptor` hang + 64-bit length truncation + unvalidated planar `bytesPerRow` OOB (`SweetSurface.cpp:1104-1121, 2456-2478, 2960-2970`, `SweetWatchdog.cpp:85-90`):**
   - `SweetSurface::create()` (`:2466`), `kSweetSurfaceSetBulkAttachments` (`:2964`), and unprivileged `SweetWatchdog::externalMethod()` (`:88`) call `readBytes()`/`writeBytes()` without `prepare()`/`complete()` (known Pixel 5 hang, cf. `SweetABP.cpp:350`).
   - `SweetWatchdog` also loops 8 B/iter over an unbounded `getLength()` (CPU DoS), and `SweetSurface::create()` truncates 64-bit `getLength()` to `uint32_t` before its bounds check.
   - `sweet_surface_layout()` (`:1104-1121`) does not validate per-plane `bytesPerRow`/`size` against `width`/`height`/`bpe`, allowing crafted planar surfaces to bypass `m2_get_geom()` and OOB in `m2_cpu_fallback()`.

7. **`SweetACM.cpp` wall-clock TTL underflow, unzeroed plaintext passcode heap leak, and missing privilege check (`xnu/src/iokit/Kernel/arm/SweetACM.cpp:208-214, 250, 289, 384-387, 444-455, 770-773, 854-858`):**
   - `acm_now()` (`:211-215`) uses wall-clock `clock_get_system_microtime()` for `ACM_TTL_S` / `ACM_BIO_ARM_S` (same NTP backward-step underflow fixed in `sweet_passcode.c` by `KRN-11` M31, missed here).
   - `externalMethod()` zeroes `in` before freeing, but calls `IOFreeData(out, out_cap)` (`:858`) without `bzero()`, leaving unwrapped plaintext passcodes (`cmd 41` key 7) and boot secret `gKey13` (key 13) in the kernel heap.
   - `AppleCredentialManagerUserClient` has no privilege/entitlement check (unlike `SweetMesa.cpp:2697`), allowing any unprivileged process to trigger passcode lockout or consume `gBioArmedAt` within 5 s of Touch ID unlock. Also has unlocked reads of `c->serial`/`pwok`/`pwlen` and 64-bit `getLength()` truncation (`:771-773`).

8. **`IOHIDResource.cpp` `_device` UAF, NULL-lock `free()`, and `IOMemoryDescriptor` refcount leak (`xnu/src/iokit/Kernel/arm/hid/IOHIDResource.cpp:1185-1269, 1303`):**
   - `getService()` (`:1224`) and `setProperties()` (`:1239`) dereference `_device` unlocked and unretained while `terminateOwnedDevice()` (`:1192`) clears and releases it -> UAF. `_createDevice()` (`:1303`) checks `_device != NULL` unlocked; `free()` (`:1212`) locks `_reqLock` even if `initWithTask()` failed with `_reqLock == NULL`.
   - `clientMemoryForType()` (`:1265`) calls `md = _queue->getMemoryDescriptor(); md->retain();` — `IOSharedDataQueue::getMemoryDescriptor()` (`IOSharedDataQueue.cpp:157-166`) already returns +1 retained, leaking 1 ref per mapping. `stop()` releases `_notifyPort` without clearing `_queue->setNotificationPort(MACH_PORT_NULL)`.

9. **`sweet_btbridge.c` ring `head/tail` uint32 underflow (4 GiB loop/wedge) + unprivileged Skywalk nexus hijack (`xnu/src/bsd/dev/sweet_btbridge.c:86-141, 467-502, 557, 1165, 1239`):**
   - `ring_to_uio()` (`:86-110`), `uio_to_ring()` (`:112-141`), and `br_ctl_drain()` (`:467-502`) drop `br_lock` across `uiomove()` / `ctl_enqueuedata()` and then unconditionally execute `r->tail += run` / `r->head += run`. Concurrent `br_ctl_connect()` / `br_sk_ctl_connect()` (which zero `head = tail = 0`) or concurrent `read()`/`write()` can leave `tail > head` (or `head - tail > BR_RING`), wrapping `ring_used()` / `ring_space()` to ~4 GiB.
   - Both `com.apple.uart.bluetooth` and `com.apple.uart.sk.bluetooth` omit `CTL_FLAG_PRIVILEGED` (and `/dev/cu.bluetooth` is `0666`): any unprivileged process can call `setsockopt(BT_SK_OPT_SETUP)` -> `br_sk_instance_free_locked()`, tearing down `bluetoothd`'s active Skywalk nexus and hijacking HCI.

## Goal

Close all 9 verified Critical/High kernel memory-safety, UAF, OOB, and privilege-hardening bugs in small, logically grouped commits on `task/KRN-17` without regressing display/IOSurface, M2Scaler/video, Wi-Fi, Touch ID/passcode, HID, or Bluetooth functionality, and with zero regressions in `tools/xnu-diff-audit.py --check`.

## Steps

1. **Commit 1 — `SweetM2Scaler.cpp` & `SweetSurface.cpp` (Findings 1, 2, 3, 4, 6a/6c):**
   - Use 64-bit / overflow-safe bounds checks for `dstX + dstW`, `dstY + dstH`, and `srcX16`/`srcY16` across `externalMethod` sel 1, `m2_fill_rect_cpu()`, `m2_apply_border_fill()`, `m2_try_hw()`, and `m2_cpu_fallback()`.
   - Pin `src` and `dst` surfaces via `sweet_surface_pin_memory()` / unpin on exit around M2Scaler accesses; recheck `s->pinCount > 0` under `sweet_surface_lock` in `sweet_surface_set_purgeable(Empty)` before tearing down `s->memory`.
   - Hold a safe ref or copy out `SweetSurfaceRef` fields under `fLock` so `returnSurface()` never dereferences a freed `SweetSurfaceRef*`.
   - Retain/copy the notification Mach port send right under `sweet_event_lock` before unlocking for `sendAsyncResult64()`, and release it afterwards, in both `sweet_event_signal()` and `kSweetSurfaceEventNotify`.
   - Wrap `IOMemoryDescriptor::readBytes()`/`writeBytes()` in `prepare()`/`complete()` and check 64-bit `getLength()` before `(uint32_t)` narrowing in `SweetSurface::create()` and `kSweetSurfaceSetBulkAttachments`; validate per-plane `bytesPerRow`/`size` against `width`/`height`/`bpe` in `sweet_surface_layout()`.
2. **Commit 2 — `redwood_apple80211.c`, `redwood_net.c`, `SweetWatchdog.cpp` (Findings 5, 6b):**
   - Bound `STATION_LIST` `request->req_len` to a safe maximum (e.g., actual `2056` B / capped struct size) before `kalloc_data()`; gate mutating `SIOCSA80211` commands on root / `proc_suser()` (confirming stock `wifid`/`sharingd` UID/entitlements on device first).
   - Synchronize `redwood_ap_net_delete()` against `redwood_ap_net_input()` / `redwood_ap_net_link_state()` (clear `ap_ifp = NULL` under lock / barrier before `ifnet_detach`/`ifnet_release`, or take an `ifnet` ref while active).
   - In `SweetWatchdog::externalMethod()`, require appropriate privilege or cap `getLength()` (check 64-bit length before narrowing, bound copy size) and wrap descriptor access in `prepare()`/`complete()`.
3. **Commit 3 — `SweetACM.cpp`, `IOHIDResource.cpp`, `sweet_btbridge.c` (Findings 7, 8, 9):**
   - Switch `acm_now()` in `SweetACM.cpp` to monotonic uptime seconds; `bzero(out, out_cap)` before `IOFreeData(out, out_cap)`; check 64-bit `getLength()` before narrowing; serialize `c->serial`/`pwok`/`pwlen` accesses; add caller privilege/entitlement gating matching `SweetMesa.cpp` (confirming which stock daemons open `AppleCredentialManagerUserClient` — e.g., `SpringBoard`, `keybagd`, `localauthd`, `biometrickitd`, `akd`, `Security` — so no legitimate client is blocked).
   - In `IOHIDResource.cpp`, protect `_device` access/retain in `getService()`, `setProperties()`, `_createDevice()`, and `terminateOwnedDevice()` with the lock; guard `if (_reqLock != NULL)` in `free()`; remove the extra `md->retain()` in `clientMemoryForType()`; call `_queue->setNotificationPort(MACH_PORT_NULL)` before releasing `_notifyPort` in `stop()`.
   - In `sweet_btbridge.c`, serialize ring consumers/producers or track a ring reset generation counter across `br_lock` drops in `ring_to_uio()`/`uio_to_ring()`/`br_ctl_drain()` so `head`/`tail` never underflow/wrap; add `CTL_FLAG_PRIVILEGED` to `com.apple.uart.bluetooth` and `com.apple.uart.sk.bluetooth` (and tighten `/dev/cu.bluetooth` perms if `bluetoothd` runs as `_bluetooth`/root — verify live UID/GID first).
4. Build kernel, verify `python3 tools/xnu-diff-audit.py --check`, RAM-boot via `pa27 cycle`, and run targeted driver + userland verification (including UBWC-off `pa27 shot --panel` and >=5 min uptime watch).

## Done when

- **verified (driver):**
  - Kernel builds cleanly with 0 new warnings; `python3 tools/xnu-diff-audit.py --check` passes.
  - Bounds/negative checks confirm: M2Scaler rejects `dstX + dstW` overflow & OOB `srcX16/Y16`; `SweetSurface` rejects malformed planar `bytesPerRow`; `SIOCGA80211` `STATION_LIST` rejects oversized `req_len` and unprivileged `SIOCSA80211` returns `EPERM`; `SweetACM` uses monotonic clock and zeroes output buffer; `IOHIDResource` and `sweet_btbridge` pass stress/reconnect without leaks or wedges.
- **verified (userland):**
  - >=5 min uptime with 0 panics and 0 new `CRASH` lines.
  - Display/UI rendering clean on UBWC-off `pa27 shot --panel`, Wi-Fi (`en0` HTTPS 200) and SoftAP path unaffected, Bluetooth (`bluetoothd` HCI/Skywalk) unaffected, Touch ID / passcode / ACM clients (`keybagd`/`SpringBoard`/`biometrickitd`) unaffected, and HID/touch/sensors unaffected.

## Stop and report if

- Enforcing `proc_suser()` on `SIOCSA80211`, adding privilege/entitlement checks to `SweetACM.cpp`, or adding `CTL_FLAG_PRIVILEGED` to `sweet_btbridge.c` blocks a non-root stock iOS 27.3 daemon (record the exact process name, UID, and entitlements and adjust the check to allow that stock daemon).
- `SweetSurface::create()` or `kSweetSurfaceSetBulkAttachments` encounters an already-prepared `IOMemoryDescriptor` where nested `prepare()`/`complete()` needs refcount awareness.
- `GPU-48`, `SYS-04`, or `PWR-03` has overlapping unmerged edits in `SweetSurface.cpp`, `SweetM2Scaler.cpp`, or `redwood_apple80211.c`.

## Result log
- 2026-12-26 12:27 KRN-17/antigravity [r27-staged-1 (F6541C6D)]: merged: task/KRN-17 (b2ded34) as 1d91c32 (r27-staged-1 verified 18.6 min, panic 0, CRASH 0): all 9 Critical/High kernel memory-safety & privilege fixes (SweetM2Scaler overflow/pin, SweetSurface ref/event/prepare/planar, SweetWatchdog, redwood_apple80211/redwood_net, SweetACM monotonic/zeroing/entitlements, IOHIDResource, sweet_btbridge ring wrap + br_ctl_authorized). human-verified Touch ID & Bluetooth; verified (userland) Wi-Fi nettest HTTP 200, pdp_ip0, 0 ACM/BTBR/SIOCSA80211 denials, UBWC-off panel shot clean.
