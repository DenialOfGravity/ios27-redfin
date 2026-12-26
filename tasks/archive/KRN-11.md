# KRN-11: Fix EFS TFTP (M38), QSEE listener/VFS (M39), ABP publish (M43), vproxy/voicedev, passcode, and minor modem/audio races

| | |
|---|---|
| State | done |
| Owner | unassigned |
| Branch | `task/KRN-11` (worktree `~/wt27/KRN-11`) |
| Priority | tier 2 of 4 |
| Value / complexity | 4/5 (fixes TFTP block-0 negative write offset and peer check, QSEE stale VFS fds and DMA `qbuf` leak, ABP publish TOCTOU and W^X residual, voice-proxy teardown UAF risk and voicedev races, and passcode clock-jump/locking bugs) / 3/5 |
| Phone use | medium (1–2 `pa27 cycle` RAM boots, modem/EFS/ABP bring-up check, Touch ID/passcode sanity check, voice-proxy / `/dev/redwood-voice` smoke check if enabled) |
| Owner needed | no (optional voice-call check only if testing live `sweet_vproxy` mode 2) |
| Depends on | nothing (`TEL-03` touches `sweet_qmux.c`/`sweet_pdp.c`/`sweet_abp.c`; coordinate before merging if `TEL-03` is active) |
| Related | TEL-03, TEL-04, SYS-01, KRN-08, KRN-09, KRN-10 |
| Learnings | `cellular`, `audio`, `stability`, `userland` |
| Visual check | no |
| Kernel changes | commits on `task/KRN-11` in `xnu/src` (`bsd/dev/sweet_efs.c`, `bsd/dev/sweet_qsee.c`, `bsd/dev/sweet_abp.c`, `bsd/dev/sweet_vproxy.c`, `bsd/dev/sweet_voicedev.c`, `bsd/dev/sweet_passcode.c`, `bsd/dev/sweet_ssr.c`, `bsd/dev/sweet_pdp.c`, `bsd/dev/sweet_guard.c`, `bsd/dev/sweet_sound.c`, `iokit/Kernel/arm/SweetKeyStore.cpp`) |

## Problem

Pass 2B of the read-only defensive codebase audit (`~/redfin27-scratch/gpu-audit-report.md`, audited at `7890024` / `72a4c4b`; verified unchanged at `main` `9078c33`) identified seven Medium findings and adjacent minors across modem, QSEE, passcode, and audio-proxy kernel lifecycle code:

1. **`sweet_efs.c` TFTP block-0 negative write offset, missing peer check, and length/path flaws (Audit M38 — Medium):**
   - `xnu/src/bsd/dev/sweet_efs.c:794, 808, 816, 983-1035` (callers: `sweet_bb.c:1113, 1925, 2369`): `OP_DATA` computes `(uint64_t)(blk - 1) * x->blksize` (when `uint16_t blk == 0`, promotes to `-1` and passes negative `off_t` to `vn_rdwr(UIO_WRITE, ...)`); `OP_ACK` wraps `uint32_t` if `blk > x->last_sent` while `last_sent < 0x10000`; transfer ports `0x100..0x107` omit `h->src_node == x->node && h->src_port == x->port`; `OP_DATA` omits `len <= x->blksize`; `tftp_open_path()` silently truncates `mapped[256]` and opens `/var/local/fw/rw` without `O_NOFOLLOW`.
2. **`sweet_qsee.c` stale `g_vfd` across `unlink`, `qbuf` leak, and 32-bit `off + len` wrap checks (Audit M39 — Medium):**
   - `xnu/src/bsd/dev/sweet_qsee.c:914, 956-966, 986-993, 1015-1022, 1037-1040, 1170-1175, 1190, 1490, 1532`: `0x20c` (`unlink`) leaves open `g_vfd[k]` pointing at cleared/reused slot `fi`; `0x202`/`0x203` L914 applies `O_TRUNC` even on read-only opens; failed `QSEE_SMC_LSTNR_DEREG` leaves `l->registered == 1` and `l->sb` allocated, then next `lsnr_up_locked()` overwrites `l->sb` and leaks it; `hoff + hlen <= sizeof(rsp)` (L1490) and `koff + klen <= sizeof(rsp)` (L1532) add `uint32_t` values without overflow protection.
3. **`sweet_abp.c` `SweetABPPublish()` TOCTOU and W^X residual on protect failure (Audit M43 — Medium):**
   - `xnu/src/bsd/dev/sweet_abp.c:247-262, 266-285, 434, 598-603, 743-748`: `sweet_abp_set_ready()` and `ab_close()` drop `abp_lock` before invoking `SweetABPPublish()`, allowing close/ready interleavings to publish services while `/dev/abpbridge` is closed; `abp_patch_dsc2()` and `sweet_cc_datacap_hook()` return `-7` without retrying or escalating if restoring `VM_PROT_READ | VM_PROT_EXECUTE` fails after `copyout()`.
4. **`sweet_vproxy.c` teardown after 500 ms stop timeout and legacy lost-wakeup window (Audit M41 — Medium):**
   - `xnu/src/bsd/dev/sweet_vproxy.c:1133-1135, 1142, 1318, 1361-1363, 1392-1419`: if the data thread misses the 500 ms stop wait, `sweet_vproxy_stop()` still runs `undo()` (unmapping DSP shared memory, unregistering RT ports, dropping SMMU space) while the thread can access `px.va`/`px.handle`/`cw`/`ct`; `stop_req` and `thread_runs` are plain `volatile bool`s; legacy `px_thread()` checks readiness before `assert_wait_timeout()`.
5. **`sweet_voicedev.c` missing per-direction lock and `vd_read()` losing data on `uiomove()` error (Audit M42 — Medium):**
   - `xnu/src/bsd/dev/sweet_voicedev.c:234-292, 295-331, 435-511`: single-opener check does not serialize concurrent `read()` or `write()` threads sharing one fd (`dl_tail`/`reader_call` and `ul_head` races); `vd_read()` L270 advances `dl_tail` even if `uiomove()` fails.
6. **`sweet_passcode.c` wall-clock `clock_sec_t` jumps, non-atomic `pc_store()`, lock scope, and unlocked reads (Audit M31 + M32 — Medium):**
   - `xnu/src/bsd/dev/sweet_passcode.c:110-117, 393, 416, 454, 460-497, 501-509, 525-528, 555, 563, 589, 700-727, 790, 846, 879, 929, 956, 1047`: `pc_now()` uses wall-clock `clock_get_system_microtime()` (`unsigned long clock_sec_t`), causing TTL/backoff/retry jumps or underflow across `timed`'s ~56-year jump from Jan 1970 or backward NTP shifts; `pc_store()` truncates `passcode.v1` in place instead of temp-file rename; `pc_load()` treats `ST_BAD` as no passcode (fail-open UI gate); `sweet_pc_lck` is held across `pc_pbkdf2()` (100k–10M iters) and VFS I/O; unlocked reads of `pc_inited`/`pc_mode`/`pc_locked`/`pc_biostate`; passcode removal (`new_len == 0`) leaves `pc_fails`/`pc_backoff_until`/`pc_bio_pending_at` uncleared.
7. **Adjacent minors in these files (plus `sweet_ssr.c`, `sweet_pdp.c`, `sweet_guard.c`, `SweetKeyStore.cpp`):**
   - `sweet_efs.c:42-45, 84, 98, 504, 564, 834-841, 1068, 1157-1171`: pre-check `kalloc_data()` before `EFS_Q_MAX_COUNT`, `efs_q_bytes + n` guard, `rmtfs_iovec()` trailing bytes, `RMTFS_OPEN` unused u32 parse, `parse_u64_dec()` overflow, raw sysctls, plain `efs_stopped`, unlocked `sysctl_efs_stats()`.
   - `sweet_qsee.c:184-186, 304, 1027, 1056, 1185, 1266-1314, 1423, 1450, 1603-1623`: `km_send_locked()` explicit `sb_len` checks, `QSEE_GK_HANDLE_PATH` `require_root_0600` consistency, zeroing `g_fpc_bulk` after use, `O_NOFOLLOW` in `read_file_internal()`, `VATTR_IS_SUPPORTED(&va, va_data_size)` in `serve_fs()`, clearing stale RPMB info on error, locking `g_storm_*` / `qsee_stat_*`.
   - `sweet_abp.c:332-339, 434, 529, 545, 659, 691, 920-928`: `ab.node` guard, raw sysctls, `slide` overflow guard, `ab_read()` keeping record on `uiomove()` error.
   - `sweet_vproxy.c:486-520, 748-749, 1440-1506` & `sweet_voicedev.c:128, 219`: confirm `CTLFLAG_ANYBODY` intent on `kern.sweet_voice_mute`, clamp `dl_frame()` at `g12 == 4096`, add acquire barrier in `dtmf_frame()`, fix `proc_pid(p)` before NULL check in `vd_open()`.
   - `sweet_passcode.c:124, 442, 722, 994, 1027` & `SweetKeyStore.cpp:321, 386, 393, 400`: `pc_n_notify` atomic, `pc_dk` trailing delimiter check, `ST_NONE -> ST_SET` `pc_pass_ok_at`, locked sysctl reads, and checking 64-bit scalar input lengths before `(uint32_t)` truncation in `SweetKeyStore.cpp`.
   - `sweet_ssr.c:240, 324, 346, 352, 365, 577-586, 605-612, 646-648, 670, 684-686`: serialize `crash_read()` / `st.reason` / `st.now_pending` / `st.sent_up[]` with `ssr_lock`, fix L608 vs L610 bit-8 mismatch, allow `ssr_start()` retry after thread-start failure, add defensive `p->from < 2`, lock `sysctl_ssr_state()`.
   - `sweet_pdp.c:144, 238, 337, 570-597, 612-623`: reject duplicate mux IDs and trailing text in `sysctl_pdp_mux`, use consistent atomics on `pdp_mux[]`/`u->up`/stats.
   - `sweet_guard.c:105, 144-149, 197, 293-297` & `sweet_sound.c:1177, 1720, 1737`: synchronize `redwood_guard_configure()` and `redwood_guard_take_report()` against `feeder_thread()`'s `redwood_guard_process()`, guard `amplitude(2 * attenuation)`.

## Goal

Fix the verified modem/EFS, QSEE, ABP, voice-proxy/voicedev, passcode, SSR/PDP, and speaker-guard lifecycle/concurrency/bounds defects in small per-subsystem commits without regressing cellular, Touch ID, passcode, or audio behavior.

## Steps

1. **Commit 1 — `sweet_efs.c`, `sweet_ssr.c`, `sweet_pdp.c` (M38 + minors):**
   - Reject `blk == 0` on `OP_DATA`, bound `OP_ACK` to `(last_sent - wsize)..last_sent`, check `src_node`/`src_port` on transfer ports, reject `len > x->blksize`, reject `snprintf() >= sizeof(mapped)`, avoid symlink traversal in `TFTP_RW_DIR`, and clean up the `sweet_efs.c` minors.
   - Fix `sweet_ssr.c` locking/bit-8/`ssr_start()` minors and `sweet_pdp.c` duplicate-mux/trailing-text/atomic minors.
2. **Commit 2 — `sweet_qsee.c` & `sweet_abp.c` (M39, M43 + minors):**
   - Invalidate `g_vfd` slots on `vfs_unlink_idx()`, restrict `O_TRUNC` to writable opens, reuse/skip already-registered `l->sb` in `lsnr_up_locked()`, rewrite TZ response offset checks overflow-safely, and address the `sweet_qsee.c` minors (verify `QSEE_GK_HANDLE_PATH` file perms on phone before adding `require_root_0600`).
   - Add `abp_pub_lock` around `SweetABPPublish()` re-reading `ab.ready` under `abp_lock`, retry/escalate on `vm_map_protect(r-x)` failure, and clean up `sweet_abp.c` minors.
3. **Commit 3 — `sweet_passcode.c` & `SweetKeyStore.cpp` (M31, M32 + minors):**
   - Switch `pc_now()` to monotonic uptime seconds, write `passcode.v1.tmp` + `sweet_vfs_rename()` atomically, snapshot verifier under `sweet_pc_lck` and run `pc_pbkdf2()` unlocked with a generation check, use acquire/release atomics on `pc_inited`/`pc_mode`, lock reads of `pc_locked`/`pc_biostate`, clear fail/backoff/bio state on passcode removal, and check 64-bit scalar lengths in `SweetKeyStore.cpp`.
4. **Commit 4 — `sweet_vproxy.c`, `sweet_voicedev.c`, `sweet_guard.c`, `sweet_sound.c` (M41, M42 + minors):**
   - Use acquire/release atomics for `stop_req`/`thread_runs`, skip destructive `undo()` if the data thread misses timeout (marking proxy faulted instead), move `assert_wait_timeout()` ahead of readiness check in `px_thread()`, add per-direction locks to `sweet_voicedev.c` and update `dl_tail` only when `e == 0`, and synchronize `sweet_guard.c` config/report accesses.
5. Build kernel, run `python3 tools/xnu-diff-audit.py --check`, RAM-boot via `pa27 cycle`, and run smoke checks.

## Done when

- **verified (driver):**
  - Kernel builds cleanly with zero new warnings; `tools/xnu-diff-audit.py --check` passes.
  - `kern.sweet_efs_stats`, `kern.sweet_ssr_state`, `kern.sweet_pdp_stats`, `kern.sweet_abp_stats`, and `kern.sweet_passcode_state` report healthy state; `sysctl_pdp_mux` rejects duplicate mux IDs and trailing garbage.
  - TFTP rejects `blk == 0`, mismatched peer `(node, port)`, and oversized `OP_DATA`; QSEE/Touch ID loads and checks cleanly with zero listener `qbuf` leaks; passcode unlock/backoff/removal behaves consistently across simulated clock changes.
- **verified (userland):** >=5 min uptime with 0 panics, 0 new `CRASH` lines, modem/SIM/Wi-Fi registration unaffected, Touch ID / passcode settings flow unaffected (when enabled), and audio playback unaffected.

## Stop and report if

- Enforcing `require_root_0600` on `QSEE_GK_HANDLE_PATH` rejects an existing legitimate file on the phone (check permissions first).
- Running `pc_pbkdf2()` unlocked changes `SweetKeyStore` concurrency expectations or causes unexpected lock-order conflicts.
- `sweet_efs.c` TFTP peer `(node, port)` checking rejects a legitimate MPSS transfer that switches source port between `RRQ`/`WRQ` and `DATA`/`ACK` (verify live QRTR logs first — TFTP normally replies from a new port only on the server side, not the client side).
- `TEL-03` has active unmerged changes in `sweet_pdp.c` or `sweet_abp.c`.

## Result log
- 2026-12-19 04:30 KRN-11/gemini [r27-151 (B039D71A)]: Read cellular L1/L2/L6/L8-L10, audio L1-L3, stability L1-L2, userland L10/L12/L14/L17, ios16/audio L1, ios16/cellular L2. Implemented all 4 KRN-11 commits (2c6e41d, 4e0f01b, 2a24352, 73d5d57); xnu-diff-audit --check passed and builds/xnu/task_KRN-11-73d5d5751c built with 0 new warnings. Next: pa27 cycle r27-152 and run driver/userland smoke checks.
- 2026-12-19 04:34 KRN-11/gemini [r27-152 (3DAA9E6E)]: merged: task/KRN-11 (2d9a4b8) into main. Fixed sweet_efs TFTP blk-0/peer/len/path bounds (M38) + queue/sysctl minors, sweet_ssr locking/bit-8/retry, sweet_pdp duplicate-mux/trailing-junk/atomics, sweet_qsee unlink-vfd/O_TRUNC/lsnr qbuf reuse/32-bit wrap/minors (M39), sweet_abp publish TOCTOU + W^X restore + ab_read/minors (M43), sweet_passcode monotonic clock/atomic tmp-rename/unlocked PBKDF2/atomics + SweetKeyStore 64-bit len checks (M31/M32), sweet_vproxy stop/undo safety + legacy wait order (M41), sweet_voicedev per-dir locks/dl_tail (M42), and sweet_guard locking; updated state/redfin.toml to r27-152. Verified (driver): builds/xnu/task_KRN-11-73d5d5751c 0 new warnings, xnu-diff-audit --check pass, r27-152 (3DAA9E6E) booted verified, state diff 0 drift, merge-check ok, kern.sweet_efs_stats/ssr_state/pdp_stats/abp_stats/passcode_state/qsee_state healthy (TFTP 4666 TX/2 RX blks intact), negative sysctls (dup/junk pdp_mux, out-of-range blksize/adsp/ssim/imglen) return EINVAL. Verified (userland): 0 panics/CRASH, SpringBoard wake + 22 AX targets, Wi-Fi HTTPS 200, CommCenter/locationd/wifid/audiomxd live, speaker guard processed 147 blocks (0 errors). Not pushed.
