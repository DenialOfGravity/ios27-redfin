# USR-09: Harden setuid sweetctl and fix userland shim/daemon leaks and thread-safety races

| | |
|---|---|
| State | done |
| Owner | unassigned |
| Branch | `task/USR-09` (worktree `~/wt27/USR-09`) |
| Priority | tier 2 of 4 |
| Value / complexity | 4/5 (fixes a confirmed per-call non-ARC semaphore leak + race in `sweet_cb_barrier.c`, a startup NULL-deref window in `SweetFPS.m`, audio daemon lock-held blocking I/O & races, and setuid-root symlink/path-validation flaws in `sweetctl.c`) / 2/5 |
| Phone use | light (userland-only builds and deploys via `pa27`; no kernel reboot required) |
| Owner needed | no |
| Depends on | nothing |
| Related | DSP-02, USR-04, SYS-03 |
| Learnings | `shims`, `audio`, `userland`, `state` |
| Visual check | no |
| Kernel changes | none (userland only: `phone/ios27-shims/`, `phone/sweetctl/`, `phone/fps/`, `phone/haptics/`, `phone/audio/`, `phone/tools/`) |

## Problem

A static codebase audit (`~/redfin27-scratch/gpu-audit-report.md`, validated against `main` `2b92983`) confirmed active leaks, thread-safety bugs, and setuid-root hardening gaps in iOS 27.3 userland components:

1. **Non-atomic `cb_stuck` guard and confirmed non-ARC semaphore leak in `sweet_cb_barrier.c` (Audit H8 — High):**
   - `phone/ios27-shims/sweet_cb_barrier.c:94-109` (`build.sh` compiles with `-fblocks`, no `-fobjc-arc`): `atomic_load(&cb_stuck)` + `atomic_store(&cb_stuck, true)` allows two concurrent callers to overlap `cb_original()`, and `dispatch_semaphore_create(0)` leaks on every call. (Note: releasing `done` only on the waiter after a 100 ms timeout without retaining a reference for the async block would cause a UAF.)
2. **Setuid-root symlink/path-validation flaws and unchecked buffers in `sweetctl.c` (Audit H9 + M20 — High security / Medium):**
   - `phone/sweetctl/sweetctl.c:96-186, 217-223, 294-335, 355-368, 733-811`: `path_ok()` only checks `/var/local/` prefix and `".."` without `O_DIRECTORY | O_NOFOLLOW` traversal; `write_atomic()`, `backup_once()`, and `logchange()` follow symlinks; `note_intent()` sets `/var/local/hmetal/intent` to `0777`; `/var/tmp/sweetctl.{boot,corners}` are exposed to pre-creation in world-writable `/var/tmp`. Also unchecked `malloc()` in `slurp()`/`kv()`/`kill_name()`, fixed 4 KiB buffer in `cmd_get()`, and unbounded `ftruncate()` with unvalidated `strtol()` in `size`/`flag`.
3. **`SweetFPS.m` assigns `__block orig` after `method_setImplementation()` (Audit M17 — Medium):**
   - `phone/fps/SweetFPS.m:140-220`: Installing the swizzled block IMP before assigning `orig` leaves a NULL-dereference window if another thread calls `CADisplayLink` concurrently, and skips ObjC type-encoding validation.
4. **Data races and lock-held blocking I/O in `audio_plugin.c` (Audit M18 — Medium):**
   - `phone/audio/audio_plugin.c:996-1016, 1160, 2116-2120, 2262-2274`: Unsynchronized `mutes[0]`, `rx_last`, and `unknown_told[]`/`unknown_count`; `speaker_tune_start()` executes `open()`/`write()` (up to 200 ms prefill) while holding `lock`, stalling audio property/clock queries.
5. **Thread-safety and defensive fixes in `SweetHaptics.m`, `sweet_poster_shim.c`, and `phone/tools/` (Audit M13, M19, M21 — Medium):**
   - `phone/haptics/SweetHaptics.m:186-256`: `st_level` and KVO mutated from caller threads while the re-arm timer runs on `dispatch_get_main_queue()`.
   - `phone/ios27-shims/sweet_poster_shim.c:51-52, 165-220`: fragile `mercury_descriptor` latching, unsynchronized `replacing` flag, unchecked `CFDictionaryCreateMutableCopy()` result, and per-call `dlsym()`.
   - `phone/tools/pvm.c:23, 36, 58-66`, `pmemsnap.c:170-186, 213`, `dirtyprobe.c:33, 66-67`: negative `top` OOB write, `stride < 4` div-by-zero / overflow, unchecked `malloc()`.

## Goal

Eliminate these userland memory leaks, thread-safety/startup races, and setuid-root path flaws in cleanly separated per-component commits, with zero kernel changes.

## Steps

1. **Commit 1 — `sweet_cb_barrier.c` & `sweet_poster_shim.c` (`phone/ios27-shims/`, H8 + M19):**
   - In `sweet_cb_barrier.c`: use `if (atomic_exchange(&cb_stuck, true)) return;`, check `done == NULL`, pair `dispatch_retain(done)` before `dispatch_async()` with `dispatch_release(done)` inside the block after signaling, and `dispatch_release(done)` on the waiter.
   - In `sweet_poster_shim.c`: synchronize/scope `replacing`, check `CFDictionaryCreateMutableCopy() != NULL`, and cache the `dlsym()` lookup.
   - Build with `bash phone/ios27-shims/build.sh` (`-Wall -Wextra -Werror`).
2. **Commit 2 — `sweetctl` symlink hardening + M20 (`phone/sweetctl/`, H9 + M20):**
   - Add `open_local_parent()` anchored at `"/private/var/local"` walking components with `openat(..., O_RDONLY | O_DIRECTORY | O_NOFOLLOW)`, switch `slurp_at()` / `backup_once_at()` / `write_atomic_at()` / `logchange()` to `*at()` + `O_NOFOLLOW` + `O_EXCL` + `S_ISREG` checks, and tighten `/var/local/hmetal/intent` to `0755` (`0644` files).
   - Move `BOOT_MARK`/`CORNERS_MARK` into root-owned `/var/local/sweetctl/*.mark` (updating `phone/sweetctl/app/main.m`, `state/redfin.toml`, and `tools/agent/state.py` `volatile` list together).
   - Check all `malloc()` returns, adopt `sctl.c`'s `ENOMEM` resize loop in `cmd_get()`, validate `strtol()` endptr/errno, and cap `ftruncate()` at 1 MiB.
   - Build with `bash phone/sweetctl/build.sh` (install via `.new` + `mv`, `chown root:wheel`, `chmod 4755`).
3. **Commit 3 — `SweetFPS.m`, `audio_plugin.c`, `SweetHaptics.m`, and `phone/tools/` (M17, M18, M13, M21):**
   - `SweetFPS.m`: assign `orig = method_getImplementation(m)` *before* `method_setImplementation(m, n)` and validate ObjC type encodings.
   - `audio_plugin.c`: make `mutes[0]` and `rx_last` atomic, guard `unknown_told[]`, and move the 200 ms prefill `write()` outside `lock`.
   - `SweetHaptics.m`: synchronize `st_level` and dispatch KVO onto the main queue.
   - `phone/tools/`: clamp `top >= 0` in `pvm.c`, validate `stride >= 4` and overflow in `pmemsnap.c`, check `malloc()` in `dirtyprobe.c`.

## Done when

- **verified (driver):** All modified userland targets build cleanly (`phone/ios27-shims/build.sh`, `phone/sweetctl/build.sh`, `phone/fps/build.sh`, `phone/audio/build.sh`, `phone/tools/build.sh`).
- **verified (userland):**
  - `sweet_cb_barrier.dylib`: repeated Settings background/resume with silent `bluetoothd` shows no hang, no crash on late completion, and at most one timeout message per process.
  - `sweetctl`: normal `write`/`flag`/`kv-set`/`kv-get`/`cat`/`size`/`boot-apply --once`/`corners` work under `/var/local/`; symlinked parent/leaf/temp targets and out-of-range/non-numeric `size` fail cleanly; `pa27 state diff` stays clean.
  - `SweetFPS.dylib`, `audio_plugin`, and `SweetHaptics`: deployed and smoke-tested live with 0 new `CRASH`es, normal 90 Hz display links, audio playback, and flashlight toggle.

## Stop and report if

- Any non-root consumer on the phone requires write access to `/var/local/hmetal/intent` (currently `m2shim.m` is read-only).
- `SweetFPS.m` type-encoding checks reject a legitimate iOS 27.3 `CADisplayLink` method signature.

## Result log
- 2026-12-18 22:46 USR-09/antigravity [r27-138 (FB10A0DA)]: host done: 3 commits (daa3ac4 ios27-shims, a04c2c1 sweetctl, 3c45beb fps/audio/haptics/tools), all built cleanly with -Wall -Wextra -Werror; read learnings shims L1, audio L1-L3, state L1-L6, tooling/display/ios16 hits / next: deploy and smoke-test on phone once lock clears
- 2026-12-18 22:58 USR-09/antigravity [r27-140 (1B48F22D)]: built builds/ios27-userland/task_USR-09-3c45beb263 (commit 3c45beb) + updated state/redfin.toml provenance (9ee0d5a); host unit tests passed for sweetctl path/symlink hardening and SweetFPS type-encoding matcher / next: deploy and live userland smoke-test once DSP-08/claude releases perf lease (currently cycling r27-138..r27-140 back-to-back, 577s remaining)
- 2026-12-19 01:18 USR-09/antigravity [rtr-0008 (1979D8DD)]: merged: task/USR-09 (a444831) verified (driver+userland) on rtr-0008 (10m+ uptime, 0 panics, 0 CRASH, clean state diff): sweetctl normal ops & leaf/parent symlink + >1MiB/non-numeric rejections passed, boot.mark in /var/local/sweetctl/, 3x Settings bg/resume cycles (sweet_cb_barrier/SweetFPS/SweetHaptics) healthy, torch toggle & avplay audio OK, 90 Hz display & Wi-Fi healthy
