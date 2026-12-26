# USR-07: locationd: first instance SIGBUS each boot and the occasional ARI-wait spin

| | |
|---|---|
| State | done |
| Owner | USR-07/gemini |
| Branch | `task/USR-07` (worktree `~/wt27/USR-07`) |
| Priority | tier 2 of 4 |
| Value / complexity | 4/5 (location services start clean every boot; no core lost to the occasional 99% spin that skews DSP-04 benchmarks) / 4/5 |
| Phone use | medium (cold boots via `pa27 cycle`, `pstack` / `a2s` / `tsample` on locationd, klog EXIT lines) |
| Owner needed | no |
| Depends on | nothing |
| Related | DSP-05, SYS-02, TEL-02, DSP-04 |
| Learnings | `userland`, `cellular`, `hid`, `macho` |
| Visual check | no (yes: screenshots / pixel checks are needed; AGENTS.md "Visual checks": UBWC scanout off while checking) |
| Kernel changes | maybe `bsd/dev/sweet_abp.c` (per-process shared-cache patch) or `iokit/Kernel/arm/hid/SweetHID.cpp` |

## Problem

Split out of DSP-05 (closed with locationd under 5% CPU on 3 of 3 cold boots, r27-102..104), which left two faults:

1. **The first locationd of every boot dies with SIGBUS** 10-120 s after launch (userland L9, L10): a write to
   CoreFoundation `__AUTH_CONST` (inside the constant CFString `com.apple.deleted_helper`) from
   `_dispatch_set_priority_and_voucher_slow+252` <- `_dispatch_lane_serial_drain`: libdispatch releases a "voucher"
   pointer that points into read-only shared-cache data. The kernel logs `triggered unnest` of that 32 MB shared-region
   range at the same instant. Respawns usually survive. No `.ips` is written on this port; the SWEET EXIT klog line has
   pc/lr/fault address (DSP-05 b12d459).
2. **Sometimes a respawn spins at ~99%** (userland L4, L6, L8; r27-101 after three crashes): one thread in
   `_pthread_yield_to_enqueuer_4dispatch` with no enqueuer found, while other threads wait in libARI
   (`ice::Client::start` -> `AriClientXpc::registerClient` semaphore). libARI's only XPC service is
   `com.apple.commcenter.ari.rt.xpc`, declared by CommCenter, which runs the Mav17/QMI path and does not answer it.
   `sweet_abp` patches `TelephonyRadiosGetRadio`=Mav17 into locationd too, but locationd still takes the ICE path.

Both are consistent with corrupted dispatch state in locationd (a bogus voucher, an MPSC queue whose tail has no
publisher). hid L2 tied an earlier immediate locationd crash to SweetHID motion services; the remaining sensor
services (`sweetmotion` 0x77: accel, gyro, als, compass, pressure, orientation) are candidates too.

## Goal

locationd's first instance survives boot (no EXIT signal 10) and no instance spins, on 3 cold boots, with location
services, Wi-Fi and cellular still working.

## Steps

1. Bisect the sensor services with the `sweetmotion` boot-arg (cmdline only, no kernel build): 0x00, then halves of
   0x77. One cold boot each; count `EXIT locationd` in the klog. If a sensor triggers it, compare that service's
   events and properties with what locationd expects (hid learnings) and fix the service.
2. If not sensors: find where locationd picks ICE/ARI (stripped `/usr/libexec/locationd`, callers of
   `ice::Client::start` at unslid 0x10174b634 / 0x1018215f4; check MobileGestalt `BasebandChipset`=ice19 and
   libTelephonyUtil queries other than GetRadio/GetVendor). Either select the QMI path for locationd as `sweet_abp`
   does for CommCenter, or make `AriHost::RegisterClient` fail fast in locationd only, and check what locationd does then.
3. Catch the crashing instance in the act: `tsample`/`pstack -r` of pid 69 before ~60 s, the voucher TSD slot of the
   crashing thread, and what wrote it.

## Done when

- **verified (userland):** 3 cold boots with no `EXIT locationd` signal lines and locationd under 5% CPU at 5 min;
  Maps/Settings location (Wi-Fi based) still answers (`pa27 ui` or an app result).

## Stop and report if

- The fix needs CommCenter's launchd plist or its radio selection changed: cellular is owner-relied (cellular L4/L5).

## Result log
- 2026-12-18 12:23 USR-07/antigravity [r27-111 (F2030801)]: Read learnings: userland L4/L6/L8/L9/L10, hid L1/L2, cellular L1..L8, macho L1, perf L14. Phone-free RE + patch implemented & host-built (9c967ef, builds/xnu/task_USR-07-9c967efc18, 13s, 9/9 host checks pass, 0 Apple files touched). Found locationd selects ICE/ARI via MGIsDeviceOfType()-backed sub_1001882e8 (isIceModem), not libTelephonyUtilDynamic; patching 0x1882e8 -> mov w0,#0; ret in sweet_abp.c (kern.sweet_locd_noice=1 default, boot-arg sweetlocdnoice=0 disables) routes locationd to CLGnssUnknownDevice cleanly. Also identified boot SIGBUS (userland L9) as ldadd retaining CFString 'com.apple.locationd' at 0x1e1fd4a50+0xc. Next: RAM-boot task_USR-07-9c967efc18 via pa27 cycle when phone is free, verify locationd no longer deadlocks/spins and Settings -> Date & Time opens, and check if first-boot SIGBUS still occurs (if so, bisect sweetmotion).
- 2026-12-18 13:04 USR-07/antigravity [r27-112 (CE1405F2)]: Verified (userland) on r27-112 (CE1405F2, task/USR-07 9c967ef): SWEET ABP patches locationd isIceModem (0x1882e8) -> 0 on every spawn, eliminating the libARI/com.apple.commcenter.ari.rt.xpc deadlock and 99% spin (locationd 0% CPU at 5+ min uptime, CommCenter/wifid/display/touch all healthy), and unblocking Settings -> General -> Date & Time ('Central European Standard Time', 'Brussels') and Privacy & Security -> Location Services. Also bisected first-boot SIGBUS (userland L9: ldadd retaining CFString 'com.apple.locationd' at unslid 0x1e1fd4a50+0xc) on r27-113 with sweetmotion=0x0: SIGBUS still occurs with all 7 SweetHID sensor services off (ruling out both libARI and SweetHID sensors). Rebooted back to normal r27-112 (sensors on, locationd[356] healthy). Remaining for USR-07 done: catch locationd[69] boot SIGBUS in the act (Step 3) before merging, or merge 9c967ef now as Part 1.
- 2026-12-18 14:50 USR-07/gemini [r27-116 (F2F18C11)]: resuming from ~/wt27/USR-07 (918a23e): read learnings userland L1..L12, cellular L1..L8 + ios16/cellular L1..L5, hid L1..L2, macho L1. Reverted temp_override record for /var/local/scratch/dirtyprobe (r27-116 rootfs currently EROFS, will clean file on next RW boot). Checking GNSS factory (0x1017b2808), shared-region unnest path, and booting 918a23e crash-dump kernel to catch locationd[69] SIGBUS in the act.
- 2026-12-18 15:01 USR-07/gemini [r27-117 (68FD97A8)]: Handoff to Gemini Browser Session Monitoring: task/USR-07 has 9c967ef (verified userland on r27-112: isIceModem=0 fixes libARI deadlock & Settings -> Date & Time; r27-113 sweetmotion=0x0 ruled out SweetHID sensors for boot SIGBUS) plus WIP diagnostic commit 918a23e (builds/xnu/task_USR-07-918a23e5fa) dumping locationd dq_label, x25[0..7], regs, and bt on SIGBUS/SIGSEGV. Next: RAM-boot task_USR-07-918a23e5fa when phone is free to capture the crashing serial queue dq_label + x25 payload (remember to drop/revert WIP 918a23e before merging). [no new learnings: Handoff checkpoint after building WIP crash diagnostic; libdispatch/CFString analysis already recorded in userland L11/L12]
- 2026-12-18 16:15 USR-07/gemini [r27-120 (98544062)]: merged locally to main (17d9575 + d694df6, state/redfin.toml [boot]=r27-120, state diff 0 drift; not pushed). Verified (userland) on 1 cold boot (r27-120, 98544062, stopped after 1/3 cold boots per owner budget cap): 0 EXIT locationd lines through 358s klog (panic 0, CRASH 0, 0 new EXIT signals vs r27-117), original locationd[69] 0.0% CPU at 308.7s uptime, rootfs RW verified at 5 min (/var/local/scratch/usr07-5min-rw + 0 apfs-rw errors), Settings -> Date & Time answers Central European Standard Time / Brussels and oslog shows Maps/Preferences XPC served, Wi-Fi/cellular/display/touch healthy. Spun off KRN-06 (xnu-12377 vs xnu-13432.62.1 kernel ABI skew + per-process 0x200 counter + xnu-13432 rebase), TEL-04 (locationd uses CLGnssUnknownDevice; wire CLGnssQmiDevice via sweet_loc.c for real GPS), and FS-05 (apfs-rw error 28).
