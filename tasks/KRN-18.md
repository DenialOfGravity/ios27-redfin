# KRN-18: Fix secondary kernel locking, Mach port leak, BCL polling cadence, concurrency/bounds bugs, and stale Wi-Fi RSSI comment

| | |
|---|---|
| State | done |
| Owner | unassigned |
| Branch | `task/KRN-18` (worktree `~/wt27/KRN-18`) |
| Priority | tier 2 of 4 |
| Value / complexity | 3/5 (closes cross-client audio `stopIO` underflow and `doIO()` races, stops `SweetFramebuffer` `FRAMEINFO` Mach port send-right leak, restores 1 s PM7250B BCL brownout polling independent of `sweetchgpol=0`/boot-20s, fixes 4 secondary concurrency/bounds bugs in `sweet_spmi`/`sweet_amfi`/`SweetABP`/`sweet_mic`, and cleans stale `redwood_apple80211.c:331` RSSI layout comment) / 2/5 |
| Phone use | medium (1 `pa27 cycle` RAM boot, audio/mic/BCL/framebuffer/SPMI/ABP smoke checks, >=5 min uptime watch) |
| Owner needed | no |
| Depends on | nothing (`DSP-18`/`DSP-20` touch `SweetFramebuffer.cpp`; `SYS-06` touches `sweet_mic.c`; `PWR-03` touches `redwood_apple80211.c` — coordinate before merging if those branches are active) |
| Related | KRN-17, FS-08, DSP-18, DSP-20, SYS-06, PWR-03 |
| Learnings | `audio`, `display`, `power`, `cellular`, `wifi`, `stability` |
| Visual check | no |
| Kernel changes | commits on `task/KRN-18` in `xnu/src` (`iokit/Kernel/arm/SweetAudio2.cpp`, `iokit/Kernel/arm/SweetFramebuffer.cpp`, `bsd/dev/sweet_charger.c`, `bsd/dev/sweet_thermal.c`, `bsd/dev/sweet_spmi.c`, `bsd/kern/sweet_amfi.c`, `iokit/Kernel/arm/SweetABP.cpp`, `bsd/dev/sweet_mic.c`, `bsd/dev/redwood_apple80211.c`) |

## Problem

A verified read-only kernel/driver audit on `main` (`dfd12d0`) identified 4 Medium concurrency/resource/timing defects plus 1 verified stale documentation comment:

1. **`SweetAudio2.cpp` cross-client `stopIO` underflow + unlocked `doIO()` vs `startIO`/`stopIO`/`performConfigChange` race (`xnu/src/iokit/Kernel/arm/SweetAudio2.cpp:950-1045, 1148-1365, 1590-1616`):**
   - `kIOA2SelStopIO` (`:1596`) and `kIOA2SelStopIOWithFlags` (`:1610`) call `fDev->stopIO()` even when `fClientIOStarts == 0`, letting one client stop another client's active audio/mic/voice IO. `fClientIOStarts` is also mutated without locking.
   - `IOAudio2Device::doIO()` (`:1186-1365`) accesses `fBB` and `fHaptic` unlocked while `startIO()`, `stopIO()`, and `performConfigChange()` (`:1148`) `bzero`, close, or reset them under `fLock`.

2. **`SweetFramebuffer.cpp` Mach port send-right leak in default `FRAMEINFO` mode (`xnu/src/iokit/Kernel/arm/SweetFramebuffer.cpp:12651-12676`):**
   - `IOMobileFramebufferUserClient::registerNotificationPort(SWEET_FB_NOTIFY_FRAMEINFO)` with `fFrameInfoShq` (default since `GPU-26`) passes `port` directly to `fFrameInfoQueue->setNotificationPort(port)` without storing the port or calling `releaseNotificationPort()` on overwrite or in `clientClose()`, leaking a Mach port send right on every re-registration or client close (e.g., `backboardd` restart).

3. **PWR-10 BCL brownout throttling runs every 5 s (not 1 s), skips the first 20 s of boot / `sweetchgpol=0`, and races sysctls (`xnu/src/bsd/dev/sweet_charger.c:284-385, 407`, `xnu/src/bsd/dev/sweet_thermal.c:330-355`):**
   - `bcl_tick()` (whose 3-tick hysteresis assumes 1 s polling) is called inside `sweet_charger_tick()` (`sweet_charger.c:407`), which `ts_thread()` (`sweet_thermal.c:339-355`) only invokes every 5th 1 s tick (`ticks++ % 5`), only after `elapsed >= 20000` (`dumped`), and never when `sweetchgpol=0` (`ts_chg == 0`).
   - `bcl_tick()`, `sysctl_sweet_bcl_throttle()`, `sysctl_sweet_bcl_test()`, and `sysctl_sweet_bcl_state()` read/mutate `bcl_level`, `bcl_cool_ticks`, `bcl_throttle`, and `bcl_test_lvl` without a lock.

4. **Secondary concurrency and bounds bugs (`sweet_spmi.c:132-161`, `bsd/kern/sweet_amfi.c:939-954`, `SweetABP.cpp:369, 491, 566-573, 855, 1260-1267, 1450-1515`, `sweet_mic.c:1001, 1112-1140`):**
   - `sweet_spmi.c` (`sweet_spmi_init()`): checks and sets `sp_attempted`/`sp_ready` unlocked across concurrent early-boot callers, risking a double MMIO map or spurious `-1` failure.
   - `bsd/kern/sweet_amfi.c`: increments `sweet_priv_logged_count` unlocked (`:945-948`), allowing concurrent callers to push it past `SWEET_PRIV_LOG_MAX` (64) and cause a 1-slot OOB read/write.
   - `SweetABP.cpp`: truncates 64-bit `IOMemoryDescriptor::getLength()` to `uint32_t` across selector paths (`:369, :855, :990, :1276, :1388, :1450-1451`), loops in 256 B chunks over unbounded output descriptors on unknown `ipa_method()` selectors (`:1510-1514`), and lazy-allocates `abb_ready_tc` unlocked (`:566, :1260`).
   - `sweet_mic.c`: `ios_wants` (`:1001, :1114-1139`) behind `0666` `/dev/redwood-mic` is a non-refcounted boolean, so any stray open+close clears `ios_wants = 0` and kills an active recording.

5. **Stale Wi-Fi `RSSI_CHANGED` layout comment (`xnu/src/bsd/dev/redwood_apple80211.c:331`):**
   - `struct apple80211_rssi_changed` was already updated to `0x250` (592 B, enforced by `_Static_assert` at `:210`), but the comment at `:331` still says `0xb4-byte layout` (and `docs/learnings/wifi.md` L2 carries the same stale note — record a `pa27 learn wifi --contradict 2` entry during task close-out rather than editing `docs/learnings/` directly).

## Goal

Fix all 4 verified Medium kernel concurrency/port-leak/BCL/bounds defects and update the stale `redwood_apple80211.c:331` comment in clean, per-subsystem commits on `task/KRN-18`, with zero regressions in `tools/xnu-diff-audit.py --check`.

## Steps

1. **Commit 1 — `SweetAudio2.cpp` & `SweetFramebuffer.cpp` (Findings 1, 2):**
   - Protect `fClientIOStarts` with a lock and only invoke `fDev->stopIO()` when decrementing from `> 0`; synchronize `doIO()` access to `fBB`/`fHaptic` with `fLock` (or lock-safe snapshots/refcounts without blocking real-time audio deadlines).
   - Store the `FRAMEINFO` notification `ipc_port_t` on `IOMobileFramebufferUserClient` when `fFrameInfoShq` is active, release any prior port on overwrite, and clear `fFrameInfoQueue->setNotificationPort(MACH_PORT_NULL)` + `releaseNotificationPort()` in `clientClose()`.
2. **Commit 2 — `sweet_charger.c` & `sweet_thermal.c` (Finding 3):**
   - Export `sweet_bcl_tick()` from `sweet_charger.c` and invoke it on every 1 s `ts_thread()` iteration in `sweet_thermal.c` independently of `ticks % 5`, `dumped` (20 s boot delay), and `ts_chg` (`sweetchgpol=0`).
   - Add a dedicated `bcl_lock` around `bcl_tick()`, `sysctl_sweet_bcl_throttle()`, `sysctl_sweet_bcl_test()`, and `sysctl_sweet_bcl_state()`.
3. **Commit 3 — `sweet_spmi.c`, `sweet_amfi.c`, `SweetABP.cpp`, `sweet_mic.c`, `redwood_apple80211.c` (Findings 4, 5):**
   - Serialize `sweet_spmi_init()` (atomic one-time init / spinlock or mutex around `sp_attempted`/`sp_ready`).
   - Use atomic compare-exchange / lock around `sweet_priv_logged_count` in `bsd/kern/sweet_amfi.c` so index `< SWEET_PRIV_LOG_MAX` is strictly enforced.
   - Check 64-bit `getLength()` before narrowing in `SweetABP.cpp`, bound unknown `ipa_method()` selector copies, and allocate `abb_ready_tc` under a lock (or once at `start()`).
   - Reference-count `ios_wants` (per-open/active counter or atomic refcount) in `sweet_mic.c` so unrelated opens/closes cannot kill an active recording.
   - Update the stale `0xb4-byte layout` comment at `redwood_apple80211.c:331` to `0x250-byte layout` (592 B, matching `:207-210`).
4. Build kernel, run `python3 tools/xnu-diff-audit.py --check`, RAM-boot via `pa27 cycle`, and run driver + userland smoke checks (plus record `pa27 learn wifi --contradict 2` for the stale 180 B vs 592 B learning note).

## Done when

- **verified (driver):**
  - Kernel builds cleanly with 0 new warnings; `python3 tools/xnu-diff-audit.py --check` passes.
  - `kern.sweet_bcl_state` updates at 1 s cadence immediately after boot even with `sweetchgpol=0`; toggling `kern.sweet_bcl_test` 0->1->2->0 and `kern.sweet_bcl_throttle` concurrently produces clean state transitions without races.
  - Restarting `backboardd` repeatedly leaks 0 Mach ports on `IOMobileFramebufferUserClient` `FRAMEINFO` registration.
  - `SweetAudio2` rejects/ignores unmatched `stopIO` calls (`fClientIOStarts == 0`); `sweet_mic` keeps recording active across a concurrent open/close of `/dev/redwood-mic`.
- **verified (userland):**
  - >=5 min uptime with 0 panics and 0 new `CRASH` lines; audio playback/mic, display/UI, Wi-Fi, cellular/ABP, and battery/charger telemetry remain healthy.

## Stop and report if

- Holding `fLock` in `IOAudio2Device::doIO()` causes lock contention or audio glitches under live playback/voice calls (switch to a dedicated lightweight audio IO lock or atomic/RCU snapshot instead).
- Calling `sweet_bcl_tick()` in the first 20 s of boot triggers false brownout throttling before PM7250B fuel-gauge/ADC settles (verify live `kern.sweet_bcl_state` `v=`/`i=` values at boot).

## Result log
- 2026-12-26 12:27 KRN-18/antigravity [r27-staged-1 (F6541C6D)]: merged: task/KRN-18 (b2ded34) as 1d91c32 (r27-staged-1 verified 18.6 min, panic 0, CRASH 0): SweetAudio2 stopIO/fIOLock, SweetFramebuffer FRAMEINFO port leak fix, 1 s sweet_bcl_tick + bcl_lock, sweet_spmi/sweet_amfi/SweetABP/sweet_mic races, stale redwood_apple80211.c:331 comment. verified (driver): kern.sweet_bcl_throttle=1 (bcl=en:80,v:4434mV), SWEET SOUND 1942/1942 periods 0 underflows, UBWC-off panel shot clean.
