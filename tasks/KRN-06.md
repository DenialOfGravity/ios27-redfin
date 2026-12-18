# KRN-06: iOS 27.3 userland vs xnu-12377 (Darwin 25) kernel ABI skew

| | |
|---|---|
| State | done |
| Owner | unassigned |
| Branch | `task/KRN-06` (worktree `~/wt27/KRN-06`) |
| Priority | tier 2 of 4 |
| Value / complexity | 5/5 (prevents subtle synchronization corruption, daemon crashes, and UI hitches caused by Darwin 25 kernel vs iOS 27.3 userland flag/struct skew) / 3/5 |
| Phone use | light (1 boot with per-process `0x200` / skew counters + klog/sysctl readout; mostly host RE) |
| Owner needed | no |
| Depends on | USR-07 |
| Related | USR-07, DSP-05, DSP-06, KRN-03 |
| Learnings | `userland`, `perf` |
| Visual check | no |
| Kernel changes | commits on `task/KRN-06` in `xnu/src` (`bsd/kern/kern_event.c`, `bsd/kern/sys_ulock.c`, `bsd/pthread/*`) |

## Problem

`ios27-redfin` runs open-source `xnu-12377.121.6` (macOS 26.0 / Darwin 25) beneath iOS 27.3 (`24C69`) userland, which shipped against `xnu-13432.62.1` (`~/redfin-work/ipsw-27.3/24C69__iPhone12,3/kernelcache.release.iPhone12,3_5`).

In `USR-07`, `locationd`'s deterministic first-boot `SIGBUS`/`SIGSEGV` turned out to be an undocumented `EVFILT_WORKLOOP` `fflags` modifier bit (`0x00000200`, passed as `0x388 = 0x200 | NOTE_WL_IGNORE_ESTALE | NOTE_WL_DISCOVER_OWNER | NOTE_WL_SYNC_WAKE` at `libdispatch.dylib` `__dispatch_event_loop_wait_for_ownership+0x234`) used when contending on a nested serial lane targeting a workloop. `xnu-12377` ignored `0x200` and treated `0x388` as a parent-workloop `NOTE_WL_SYNC_WAKE`, waking nested `dispatch_sync` waiters before ownership handoff and corrupting stack `dispatch_sync_context_s` entries.

`USR-07` landed a safe compatibility guard (`SWEET_NOTE_WL_INNER_OWNER` in `kern_event.c`), and also noted that iOS 27.3 `libsystem_pthread` passes a `0x3c`-byte `_pthread_registration_data` (`+0x38 = 0x780`) to `_bsdthread_register` where `sweet_libpthread` (`libpthread-514.100.2`) consumes `0x38` bytes. Other kevent/workloop/ulock/workq/pthread flags or turnstile inheritor rules added between `xnu-12377` and `xnu-13432` could affect any multi-queue iOS 27 daemon (including SpringBoard hitches tracked in `DSP-06`).

## Goal

Audit synchronization and pthread/workqueue ABIs between `xnu-12377.121.6` (`sweet_libpthread` `514.100.2`) and the shipped iOS 27.3 kernelcache (`xnu-13432.62.1`), confirm exact `EVFILT_WORKLOOP` `0x200` turnstile/inheritor semantics, measure per-process `0x200` usage live, patch any remaining ABI skews, and prepare for rebasing onto `xnu-13432` once Apple publishes source.

## Steps

1. Disassemble `filt_wlattach` / `filt_wltouch` / `filt_wlupdate` / `filt_wlvalidate_kev_flags`, `kevent_id` / `kevent_qos`, `sys_ulock_wait2` / `ulock_wake`, `workq_kernreturn` / `bsdthread_ctl` / `_bsdthread_register` in `~/redfin-work/ipsw-27.3/24C69__iPhone12,3/kernelcache.release.iPhone12,3_5` (`xnu-13432.62.1`) and diff their flag masks, struct sizes, and turnstile inheritor behavior against `xnu-12377.121.6` and `sweet_libpthread`.
2. Add a temporary per-process `EVFILT_WORKLOOP` `0x200` counter sysctl on a test boot to quantify which iOS 27 processes hit nested workloop sync contention (checking `SpringBoard`, `backboardd`, `coreduetd`, `locationd`, `CommCenter` for links to `DSP-06`), then drop the counter.
3. Update `SWEET_NOTE_WL_INNER_OWNER` (e.g., transient turnstile inheritor push if `xnu-13432` tracks one) and land `SWEET`-guarded compatibility shims for any other `xnu-13432` flags/fields uncovered in step 1, keeping `tools/xnu-diff-audit.py --check` clean.
4. Document the `xnu-12377` -> `xnu-13432` delta table so the port can rebase cleanly onto `xnu-13432` when Apple releases its open-source tarball.

## Done when

- **verified (driver):** Full `xnu-12377` vs `xnu-13432.62.1` ABI audit recorded in learnings (`kevent`/`EVFILT_WORKLOOP`/`ulock`/`workq`/`pthread`), per-process `0x200` usage measured and temporary counter dropped, and `tools/xnu-diff-audit.py --check` passes.
- **verified (userland):** Any compatibility shims booted and verified over >=5 min uptime with zero panics, zero new `EXIT` signals, and `SpringBoard` / `locationd` / `CommCenter` healthy.

## Stop and report if

- `xnu-13432.62.1` requires structural `struct kqworkloop` / `struct turnstile` layout changes that exceed `xnu-diff-audit.py` single-file budgets without extracting into a `sweet_*` helper.

## Result log
- 2026-12-18 16:24 KRN-06/gemini [r27-120 (98544062)]: Read learnings: userland L1..L13. Surveyed HakiOS (hakios-xnu-kernel) & Relish (relish-xnu-sm8150): both also run xnu-12377.121.6 + libpthread-514.100.2. HakiOS already solved EVFILT_WORKLOOP 0x200 as NOTE_WL_DISCOVER_HINT + kqwl_owner_hint (0006-bsd-process.patch), plus work_interval_ctl ops 6/7/8 (0004-mach.patch); Relish has work_interval_ctl op 6, _posix_spawnattr sec_flags=0 remap, and 5 new syscalls (pipe2/fchflagsat/getumask/fsctlat/guarded_ftruncate_np) but not 0x200. Next: disassemble xnu-13432.62.1 kernelcache to verify exact semantics of 0x200, ulock, workq/pthread, work_interval, and syscalls.
- 2026-12-18 16:45 KRN-06/gemini [r27-122 (4B1EB62C)]: merged: task/KRN-06 (ed6c48e13372ab783c6bed727795b1523f3618b7) locally to main (state/redfin.toml [boot]=r27-122, not pushed). Verified (driver): full xnu-12377.121.6 vs xnu-13432.62.1 ABI audit recorded in docs/learnings/userland.md + docs/ios27-bringup.md, live r27-121 0x200 counter measured (only locationd hit touch=1; 0 in SpringBoard/backboardd/CommCenter) and dropped, tools/xnu-diff-audit.py --check PASS. Verified (userland): r27-122 (4B1EB62C) >5 min uptime (326s klog), 0 panics, 0 CRASH, 0 signal EXITs, locationd[69] 0.0%, SpringBoard/backboardd/CommCenter/audiomxd/wifid (192.168.0.238)/display (3263 frames) all healthy.
