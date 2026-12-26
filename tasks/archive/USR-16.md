# USR-16: Fix non-GPU phone userland concurrency, truncation, and safety bugs (SweetHaptics, SweetFPS, sweetctl, sctl, sweet_cb_barrier)

| | |
|---|---|
| State | done |
| Owner | unassigned |
| Branch | `task/USR-16` (worktree `~/wt27/USR-16`) |
| Priority | tier 2 of 4 |
| Value / complexity | 4/5 (fixes concurrent `NULL` deref `SIGSEGV` and flashlight/env bugs in `SweetHaptics.dylib`, dynamic sysctl & log-locking bugs in `SweetFPS.dylib`, silent >256 KiB file truncation in `sweetctl`, CPU0-wedging unbounded `sctl -a` walks, and concurrent barrier drops in `sweet_cb_barrier.dylib`) / 2/5 |
| Phone use | light (deploy rebuilt dylibs/tools via `pa27` after host build and run targeted on-device smoke checks) |
| Owner needed | no (optional quick hands-on haptic/flashlight feel check if desired) |
| Depends on | nothing |
| Related | SYS-03, DSP-02, USR-04 |
| Learnings | `audio`, `stability`, `userland` |
| Visual check | no |
| Kernel changes | none |

## Problem

Read-only audit of non-GPU `phone/` sources on `main` (`dfd12d0`) identified five verified bugs:

1. **High — `phone/haptics/SweetHaptics.m` `orig` race, async `st_level`, and `SWEET_HAPTICS=0` early return:**
   - `SH_HOOK0`, `impactOccurred`, `impactOccurredWithIntensity:`, and `notificationOccurred:` capture `__block orig = NULL` inside the replacement block and assign `orig = method_setImplementation(...)` AFTER installing the hook, creating a concurrent `NULL` function-pointer dereference (`SIGSEGV`) window.
   - `st_apply()` updates `st_level` asynchronously on the main queue when called off-main, so immediate off-main reads of `flashlightLevel` observe stale values.
   - `SWEET_HAPTICS=0` returns at the top of `sh_init()` before `unsetenv("DYLD_INSERT_LIBRARIES")` and before `st_hook()`, leaking insertion into child processes and disabling Control Center flashlight in SpringBoard.
2. **Medium — `phone/fps/SweetFPS.m` stale `sf_mode` checks and unlocked `sf_file` writes:**
   - `setFrameInterval:` and `addToRunLoop:forMode:` check init-time `sf_mode & 1` instead of dynamic `sf_active_mode()`.
   - `sf_log()` writes to and flushes `sf_file` across threads without a mutex.
3. **Medium — `phone/sweetctl/sweetctl.c` silent >256 KiB truncation:**
   - `slurp_at()` stops reading at `MAXF` (256 KiB) with no error; `kv()` / `backup_once_at()` / `cat` can silently truncate larger files or mistake read failures for absent files.
4. **Medium — `phone/tools/sctl.c` unbounded `-a` OID walk wedges CPU0 (`stability L5`):**
   - `list_all()` accepts empty/unbounded prefixes (`sctl -a ""`, `sctl -a kern.`), calls `get()` before checking `CTLFLAG_RD` / `CTLTYPE_NODE`, and has no unsafe-OID denylist.
5. **Low — `phone/ios27-shims/sweet_cb_barrier.c` global `cb_stuck` skips concurrent barriers:**
   - A single `atomic_bool cb_stuck` set for the duration of any in-flight `_sendBarrier` causes concurrent `_sendBarrier` calls from other threads to skip waiting even when `bluetoothd` is healthy.

## Goal

Fix all five non-GPU userland bugs cleanly, verify zero-warning arm64 iOS SDK compilation (`-Wall -Wextra -Werror`), and verify rebuilt binaries/dylibs on-device via `pa27`.

## Steps

1. `phone/haptics/SweetHaptics.m`:
   - Capture `method_getImplementation()` BEFORE creating the hook block and calling `method_setImplementation()` in all four UIKit hooks.
   - Track main-queue `st_kvo_level` separately from atomic `st_level` so off-main `st_apply()` publishes `st_level` immediately while preserving main-queue KVO delivery and generation ordering.
   - Move `unsetenv("DYLD_INSERT_LIBRARIES")` and SpringBoard `st_hook()` ahead of the `SWEET_HAPTICS=0` check.
2. `phone/fps/SweetFPS.m`:
   - Use `sf_active_mode()` in `setFrameInterval:` and `addToRunLoop:forMode:`.
   - Guard `sf_file` writes/flushes in `sf_log()` with a `pthread_mutex_t`.
3. `phone/sweetctl/sweetctl.c`:
   - Reject files exceeding `MAXF` in `slurp_at()` with `errno = EFBIG` (both via `fstat` size check and a `MAXF + 1` read check), and propagate non-`ENOENT` errors in `kv()` and `cat` instead of treating them as absent files.
4. `phone/tools/sctl.c`:
   - Require a targeted prefix after `<top>.` for `sctl -a` (unless `-f` is passed), check `oidfmt` (`CTLFLAG_RD` and non-`CTLTYPE_NODE`) before reading, and skip unsafe/side-effecting OIDs via a prefix denylist.
5. `phone/ios27-shims/sweet_cb_barrier.c`:
   - Replace the global `cb_stuck` lock-out with per-thread re-entrancy (`_Thread_local cb_in_thread`), bounded concurrency (`CB_MAX_INFLIGHT = 8`), and a `cb_hung` counter that only short-circuits while a prior barrier has actually timed out and remains wedged in `cb_original`.
6. Cross-compile all 5 targets with `ios-cc -O2 -Wall -Wextra -Werror`, then rebuild and smoke-test on-device via `pa27` (`sctl -a kern.` rejected, `sctl -a kern.sweet_fb` works, `sweetctl` rejects >256 KiB file, SpringBoard haptics/flashlight/FPS/BT barrier healthy).

## Done when

- All 5 C/ObjC sources compile cleanly with `ios-cc -O2 -Wall -Wextra -Werror`.
- Rebuilt `SweetHaptics.dylib`, `SweetFPS.dylib`, `sweetctl`, `sctl`, and `sweet_cb_barrier.dylib` are deployed and verified (userland) on-device with 0 new crashes.

## Stop and report if

- `sctl -a` denylist blocks a sysctl prefix that `sweetmon` or `pa27 snap` relies on (note `pa27 snap` queries explicit OIDs by name, not `-a`).
- Any on-device regression appears in SpringBoard haptics, Control Center flashlight, or `CADisplayLink` pacing.

## Result log
- 2026-12-26 staged (host-only, no phone access): prepared isolated patch `USR-16.patch` (renumbered from `USR-14` after real `USR-14` merged on `main` and `USR-15` started) against `main` (`9a0dd5a`) in `~/redfin27-work/staged-2026-12-26/patches/`. Host-verified: all 5 sources compile cleanly to arm64 iOS objects with `LB_TC=$HOME/redfin27-build/toolchain ios-cc -c -O2 -Wall -Wextra -Werror`, `git apply --check` OK on `9a0dd5a`, `secret-scan.py` 0 findings. On-device userland verification remains for execution under `task/USR-16`.
- 2026-12-26 12:27 USR-16/antigravity [r27-staged-1 (F6541C6D)]: merged: task/USR-16 (b2ded34) as 1d91c32: SweetHaptics.m orig/st_level/SWEET_HAPTICS=0 fixes, SweetFPS.m dynamic sf_active_mode + locked sf_log, sweetctl.c EFBIG >256 KiB guard, sctl.c safe -a walk/denylist, sweet_cb_barrier.c thread-local guard. verified (userland) on r27-staged-1: all 5 binaries deployed via pa27 state put --temp (left on phone), sctl -a safe walk (bare_rc=0), sweetctl cat >256 KiB rejected, SpringBoard/backboardd restarted 0 crashes, UBWC-off panel shot clean.
