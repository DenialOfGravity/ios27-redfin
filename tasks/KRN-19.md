# KRN-19: Fix apfs_rw unmount deadlock (Wi-Fi reboot stall), SweetFPKext IOAESAccelerator bugs, and SweetKeyStore non-passcode sel 31 + ReportCrash .ips check

| | |
|---|---|
| State | paused |
| Owner | unassigned |
| Branch | `task/KRN-19` (worktree `~/wt27/KRN-19`) |
| Priority | tier 2 of 4 |
| Value / complexity | 4/5 (fixes `vfs_unmountall(system)` hang during Wi-Fi `sweetctl reboot` / `to-fastboot`, fixes 3 verified `IOAESAccelerator::performAES` crypto bugs in `SweetFPKext.cpp`, wires `kAKSGetConfiguration` sel 31 in non-passcode mode, and verifies post-`KRN-05` `ReportCrash` `.ips` saving) / 2/5 |
| Phone use | light (1 `pa27 cycle` RAM boot, `sweetctl reboot` unmount verification, FairPlay `performAES` / App Store sanity check, `ReportCrash` `.ips` verification, >=5 min uptime watch) |
| Owner needed | no |
| Depends on | nothing (`FS-08` also touches `bsd/miscfs/apfs/apfs_rw.c` — coordinate before merging if `FS-08` is active) |
| Related | KRN-05, KRN-13, KRN-17, KRN-18, FS-08, SYS-03, USR-13 |
| Learnings | `apfs`, `tooling`, `swfp`, `userland`, `stability` |
| Visual check | no |
| Kernel changes | commits on `task/KRN-19` in `xnu/src` (`bsd/miscfs/apfs/apfs_rw.c`, `iokit/Kernel/arm/SweetFPKext.cpp`, `iokit/Kernel/arm/SweetKeyStore.cpp`); optional `phone/sweetctl/sweetctl.c` |

## Problem

A source-verified audit on `main` (`9a0dd5a`) across reboot/unmount logs, `SweetFPKext.cpp`, and `SweetKeyStore.cpp` identified two concrete kernel defect groups plus one partially resolved `SYS-03` carry-over:

1. **Wi-Fi `to-fastboot` / `sweetctl reboot` stalls in `vfs_unmountall(system)` on `/` (`docs/learnings/tooling.md` L6, L52; `xnu/src/bsd/miscfs/apfs/apfs_rw.c:483-490, 2718-2745`):**
   - When USB is wedged and `pa27 to-fastboot` falls back to `/var/local/bin/sweetctl reboot` over Wi-Fi, `phone/sweetctl/sweetctl.c:734` calls `reboot(0)` -> `reboot_kernel(0, NULL)` (`xnu/src/bsd/kern/kern_shutdown.c:218-315`) -> `vfs_unmountall(FALSE)`.
   - Live capture (`netlog-20261224-145512.txt:5880-5886`) shows `unmount(0) /dev` succeeds in <1 ms and `unmount(0) /` (`vfs_subr.c:4303`) hangs indefinitely inside `dounmount(root_mp, MNT_FORCE, 1, ctx)` (`vfs_syscalls.c:3022`) *before* `apfs_rw.c:2734` (`apfs-rw: unmounted: ...`) ever prints.
   - **Verified root causes in `apfs_rw.c`:**
     - `apfs_rw_unmount()` (`apfs_rw.c:2721-2731`) calls `vflush(mp, NULLVP, FORCECLOSE)` *before* stopping `rw_committer` (`rm->rm_stopping = true; wakeup(&rm->rm_dirty); msleep(&rm->rm_committer_on, ...)`).
     - Meanwhile `rw_committer` (`apfs_rw.c:599-628`) calls `rw_commit(rm, true)` -> `vnode_iterate(rm->rm_mp, 0, rw_push_cb, NULL)` (`:486`) without checking `rm->rm_stopping`, `vfs_isforce(rm->rm_mp)`, or `vfs_shutdown_in_progress()`. `vnode_iterate()` acquires `mount_iterate_lock(mp)` and holds `v_iocount` across `ubc_msync()` -> `apfs_rw_pageout()` -> `rw_map()` -> `rw_may_change()`, while `dounmount()` holds `mp->mnt_rwlock` exclusively and `vflush()` contends on `mount_iterate_lock(mp)` / `vnode_drain(vp)`. Furthermore, `apfs_rw_reclaim()` -> `rw_purge()` -> `rw_changed()` during `vflush()` wakes `rw_committer` back up mid-unmount.
   - Companion tooling note: unlike USB UDP `reboot` (`sweet_usb.c:2995-3005`, bounded sync + PSCI reset), `sweetctl reboot` has no `--quick` (`RB_QUICK = 0x400`, `bsd/sys/reboot.h:85`) flag for emergency Wi-Fi recovery if another kernel vnode holder (e.g. `sweet_efs.c` `rmtfs_iovec`) blocks `vnode_drain()`.

2. **3 verified `IOAESAccelerator::performAES` bugs still open in `xnu/src/iokit/Kernel/arm/SweetFPKext.cpp:250-405` (from `USR-13` / 24C69 `IOCryptoAcceleratorFamily` + `AppleS8000AES` RE):**
   - **Bug 2a — Missing IV writeback (`SweetFPKext.cpp:345-397`):** `AppleS8000AES` (`STORE_IV` FIFO op `0x60000000`) writes the final 16-byte IV back into caller's `*iv` whenever `operation < 6 && iv != NULL`. XNU's `aes_encrypt_cbc`/`aes_decrypt_cbc` take `const unsigned char *in_iv` (`xnu/src/libkern/crypto/corecrypto_aes.c:60`), and `SweetFPKext.cpp` discards its local `ivc[16]`, breaking multi-call CBC/CTR chaining.
   - **Bug 2b — `keyFlags` bit 31 (wrapped key) stripped and ignored (`SweetFPKext.cpp:277-325`):** `FairPlayIOKit::encryptWithWrappedKey` passes `keyFlags = 0x80000000` (`field28 = 0x24`, unwrap params at `ks+0x2c..+0x4b`). Line `277` unconditionally masks `kf = keyFlags & 0x7fffffffu`, treating wrapped-key calls as plain keys.
   - **Bug 2c — `keyFlags == 0xbb8` 256-bit key truncation (`SweetFPKext.cpp:286-297`) + unvalidated `keylen`/return codes/zeroing:** the `0xbb8` scrambler path mixes only `ks[0x04..0x13]` and forces `keylen = 16`, discarding `ks[0x14..0x23]` for 256-bit keys. Additionally, `sweet_aes.c:28, 44` rejects any `key_len` outside `{16, 24, 32}` with `CCERR_PARAMETER`, yet `performAES` clamps `keylen` only to `[16, 32]`, ignores `aes_*` / `readBytes` / `writeBytes` return values, leaves `keybuf`/`in`/`out` unzeroed before freeing, and increments `fp_aes_calls` non-atomically.

3. **`ReportCrash` `.ips` save status & `SweetKeyStore.cpp` non-passcode `sel 31` (`tasks/SYS-03.md:51, 57`, `xnu/src/iokit/Kernel/arm/SweetKeyStore.cpp:69, 478-490, 633-637`):**
   - **Verified already fixed on `main` (`9a0dd5a`):** `kAKSGetInternalState = 142` was already wired by `KRN-05` (`0503985`, `docs/learnings/userland.md` L7) in both passcode mode (`:478-482`) and non-passcode mode (`:633-637`), with `logged[256]` (`:696`), and verified returning `0x0` on `r27-94`.
   - **Remaining gaps:**
     - `kAKSGetConfiguration` (`sel 31`, `:69`) is only handled inside `sweet_aks_pc()` (`:483-489`, when `sweet_pc_mode() != 0`); in non-passcode mode (`:562-694`) it falls through to `kIOReturnUnsupported` (`0xe00002c7`, seen on `profiled` in `userland.md` L29).
     - `ReportCrash` `.ips` saving was never re-verified after `KRN-05` fixed sel 142, and `tools/ios27root/gen-launchd-plist.py:42` drops `com.apple.osanalytics*` (`STEP11_DROP_PREFIXES`). A quick live check is needed to confirm whether `.ips` files now save cleanly or if a remaining selector (`sel 57`/`135`), missing directory, or dropped `osanalytics*` daemon still blocks them.

## Goal

1. Eliminate the `apfs_rw_unmount()` / `rw_committer` deadlock so `vfs_unmountall(system)` completes cleanly on `reboot(0)` (making Wi-Fi `sweetctl reboot` / `to-fastboot` reliable).
2. Fix all 3 verified `IOAESAccelerator::performAES` bugs (plus keylen/error/zeroing hardening) in `SweetFPKext.cpp`.
3. Wire `kAKSGetConfiguration` (`sel 31`) in non-passcode `SweetKeyStore.cpp` and verify live `ReportCrash` `.ips` output.

## Steps

1. **Commit 1 — `xnu/src/bsd/miscfs/apfs/apfs_rw.c` (unmount deadlock fix):**
   - In `rw_commit()` (`:483`), guard the `push` `vnode_iterate(rm->rm_mp, 0, rw_push_cb, NULL)` call with `if (push && !rm->rm_stopping && !vfs_isforce(rm->rm_mp) && !vfs_shutdown_in_progress())` so `rw_committer` never contends with `dounmount()` / `vflush()` on `mount_iterate_lock(mp)` or `v_iocount`.
   - In `apfs_rw_unmount()` (`:2718-2735`), move the `rw_committer` stop + join (`rm->rm_stopping = true; wakeup(&rm->rm_dirty); while (rm->rm_committer_on) msleep(...)`) **before** `vflush(mp, NULLVP, (mntflags & MNT_FORCE) ? FORCECLOSE : 0)` (with a bounded diagnostic warning if `apfs-rw-stop` takes >2 s).
   - Add concise phase log lines (`apfs-rw: unmounting (stopping committer / vflush / final commit)`) so if any external vnode holder (e.g. `sweet_efs`) ever stalls `vnode_drain()`, the exact phase is visible in `netlog`.
2. **Commit 2 — `xnu/src/iokit/Kernel/arm/SweetFPKext.cpp` (3 AES bugs + hardening):**
   - **IV writeback (`:345-397`):** Before freeing `in`/`out`, if `iv != NULL && kr == kIOReturnSuccess`: for `operation == 0` (CBC enc) `memcpy(iv, out + length - 16, 16)`; for `operation == 1` (CBC dec) `memcpy(iv, in + length - 16, 16)`; for `operation == 4 || operation == 5` (CTR) `memcpy(iv, ivc, 16)`.
   - **Wrapped-key bit 31 (`:277-325`):** Check `if (keyFlags & 0x80000000u)` *before* masking `kf = keyFlags & 0x7fffffffu`, deriving a deterministic domain-separated unwrapped key from `(gFPgid, ks+0x04..+0x23, ks+0x2c..+0x4b)` (using a distinct domain prefix from `0xbb8`, e.g. `'W','R','A','P'`). Preserve existing `0x89c == gFPgid` behavior so persisted `adi.pb` remains valid!
   - **256-bit `0xbb8` scrambler + `keylen` normalization (`:278-298`):** Snap `keylen` strictly to `16`, `24`, or `32` (never an invalid intermediate value rejected by `sweet_aes.c:28, 44`). For `kf == 0xbb8u && field28 >= 0x20u`, preserve `keylen` (`16` or `32`) and when `keylen > 16` derive 32 bytes across two domain-separated AES blocks folding `ks[0x14..0x23]` as well as `ks[0x04..0x13]` and `ks[0x2c..0x4b]`.
   - Check `src->readBytes(0, in, length) == length`, `dst->writeBytes(0, out, length) == length`, and `aes_*` return codes (`== 0`), `bzero()` `keybuf`/`in`/`out` before returning/freeing, and increment `fp_aes_calls` atomically (`os_atomic_inc`).
3. **Commit 3 — `xnu/src/iokit/Kernel/arm/SweetKeyStore.cpp` (non-passcode `sel 31`):**
   - Handle `case kAKSGetConfiguration:` (`sel 31`) in the non-passcode switch (`:562-694`) matching `sweet_aks_pc()` (`:483-489`), returning `pc_configuration(args)` (`cf=0`, `cpg=0`) for `SWEET_AKS_SYSTEM_HANDLE` / negative handle.
4. **Optional userland follow-up (`phone/sweetctl/sweetctl.c:716-736`):**
   - Add `sweetctl reboot --quick` (`sync(); reboot(RB_QUICK);`) as a safe fallback for Wi-Fi `to-fastboot` when a kernel driver holds a vnode open.
5. **Build & live verification:**
   - Run `python3 tools/xnu-diff-audit.py --check`, cross-compile kernel, RAM-boot via `pa27 cycle`.
   - Test `sweetctl reboot` over SSH (with `kern.sweet_reboot_fastboot=1`) and confirm `apfs-rw: unmounted:` + `vfs_unmountall(system) end` + clean landing in fastboot.
   - Verify FairPlay cold-boot auto-load + `adi.pb` unseal (`performAES` -> `0x0`, App Store/Anisette unaffected).
   - Trigger a harmless userland test crash (e.g. a scratch test binary calling `abort()`) and check `/var/mobile/Library/Logs/CrashReporter/` + `oslogshow ReportCrashService` to confirm `.ips` generation (or record any remaining userland blocker in `docs/learnings/userland.md`).

## Done when

- **verified (driver):**
  - Kernel builds cleanly with 0 new warnings; `python3 tools/xnu-diff-audit.py --check` passes.
  - `sweetctl reboot` completes `apfs-rw: unmounted:` and `vfs_unmountall(system) end` and lands cleanly in fastboot without stalling.
  - `SweetFPKext.cpp` `IOAESAccelerator::performAES` passes FairPlay cold-boot unseal (`0x89c` backward-compatible with `adi.pb`), IV writeback, wrapped-key (`bit 31`), and 256-bit `0xbb8` paths cleanly with 0 panics/errors.
  - `SweetKeyStore` returns `0x0` for `sel 31` in both passcode and non-passcode modes (0 `profiled sel 31 -> 0xe00002c7` lines).
- **verified (userland):**
  - >=5 min uptime with 0 panics and 0 new `CRASH` lines; `ReportCrash` `.ips` behavior confirmed and documented.

## Stop and report if

- `vfs_unmountall(system)` still stalls after fixing `apfs_rw_unmount()` / `rw_committer` (inspect the new phase log line to identify which vnode/driver — e.g. `sweet_efs.c` `rmtfs_vps` or `sweet_adsp.c` `kfrpc_files` — is holding `v_iocount` in `vnode_drain()`).
- Changing `SweetFPKext.cpp` `keyFlags` derivation invalidates the owner's persisted `adi.pb` (confirm `kf == 0x89cu` still maps directly to `gFPgid` without `bit 31` interference).

## Result log
- 2026-12-26 12:27 KRN-19/antigravity [r27-staged-1 (F6541C6D)]: landed apfs_rw_unmount/rw_commit reboot-hang fix, 3 SweetFPKext.cpp AES fixes + error checks/bzero, and SweetKeyStore non-passcode sel 31 on main (1d91c32). verified (driver): 18.6 min clean boot on r27-staged-1, 0 errors. Remaining: live Wi-Fi to-fastboot unmount test + ReportCrash .ips check.
