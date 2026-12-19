# KRN-08: Harden APFS R/W free-queue/clonefile safety and fix kernel locking, CLPC, UFS, and diagnostic races

| | |
|---|---|
| State | done |
| Owner | unassigned |
| Branch | `task/KRN-08` (worktree `~/wt27/KRN-08`) |
| Priority | tier 1 of 4 |
| Value / complexity | 5/5 (closes an APFS rootfs free-queue non-idempotency / EROFS-latch hazard, a `task_lock()` -> `vm_map_read_user()` deadlock, a panic-time UFS DMA race, and live KRN-07 CLPC / scheduler / sysctl races) / 3/5 |
| Phone use | medium (1–2 `pa27 cycle` RAM boots, APFS write/clone churn stress test, `klog` / sysctl smoke checks, 5-min uptime watch) |
| Owner needed | no |
| Depends on | nothing |
| Related | FS-05, KRN-07, DSP-05, FS-06 |
| Learnings | `apfs`, `perf`, `stability`, `tooling` |
| Visual check | no |
| Kernel changes | commits on `task/KRN-08` in `xnu/src` (`bsd/miscfs/apfs/apfs_w.{h,c}`, `apfs_rw.c`, `apfs_fsw.c`, `osfmk/kern/sweet_task_helpers.c`, `sweet_wakeprof_kern.c`, `sweet_clpc.c`, `sweet_ui_sched.c`, `bsd/dev/sweet_ufs.c`, `sweet_exec_inject.c`, `pexpert/arm/pe_fiq.c`, `libkern/crypto/corecrypto_rand.c`) |

## Problem

A static codebase audit (`~/redfin27-scratch/gpu-audit-report.md`, validated against `main` `2b92983`) identified several confirmed kernel correctness, data-integrity, and concurrency defects in active iOS 27.3 paths:

1. **APFS `fq_flush()` non-idempotency and commit wakeup races (Audit M8 — High):**
   - `xnu/src/bsd/miscfs/apfs/apfs_w.c:473-501, 543-570, 1349-1364`: Under deferred I/O (`apfs_rw.c:2493`), `apfs_w_io_done()` ignores `fq_flush()` return values. If `fq_flush(w, APFS_SFQ_MAIN)` fails on entry `k > 0` (e.g., transient `chunk_bitmap()` error), it returns early without updating `q->count = kept` or rolling back entries `0..k-1`. The next `apfs_w_commit()` retries `fq_flush()` (L1380), hits already-freed entry `0`, fails with `"a block freed twice"`, and latches `rm_broken = true` (`EROFS`).
   - `xnu/src/bsd/miscfs/apfs/apfs_rw.c:405-406, 479, 1794-1795`: `rw_changed()`, `rw_commit()`, and `apfs_rw_pageout()` mutate `rm_dirty`/`rm_commit_now` and call `wakeup(&rm->rm_dirty)` without holding `rm_wake`, allowing missed immediate wakeups.
2. **APFS `rw_clone_node()` stale `st`, unsigned underflow, and `Z_NOFAIL` (Audit M22 — Medium):**
   - `xnu/src/bsd/miscfs/apfs/apfs_rw.c:1129, 1132-1156` (and `apfs_fsw.c:496`): `rw_clone_node()` reads `st` via `apfs_fs_stat()`, then calls `rw_may_change(rm, (st.alloced - st.sparse) / 4096)`. If `rw_may_change()` drops `rm_lock` to commit, `st` can become stale across the lock drop. `st.alloced - st.sparse` is unclamped against corrupted `SPARSE_BYTES > alloced_size`, and L1129 uses `Z_WAITOK | Z_NOFAIL`.
3. **`vm_map_read_user()` called while holding `task_lock()` (Audit H3 — High):**
   - `xnu/src/osfmk/kern/sweet_task_helpers.c:121, 133-159`: `sweet_sample_task()` holds `task_lock(task)` across `vm_map_read_user()`, risking lock-order inversion/deadlock with `vm_map` locks and faults, and does not check `map == NULL`.
4. **Unlocked panic-time UFS DMA race (Audit H4 — High):**
   - `xnu/src/bsd/dev/sweet_ufs.c:3158-3202`: `sweet_ufs_crash_flush()` skips `sweet_ufs_lock` and only polls `REG_UTRLDBR != 0`, racing with another CPU inside `ufs_scsi_once()` preparing `su.dma` before ringing `REG_UTRLDBR`.
5. **Unlocked `static used[]` and missing `acquire` in wakeup/IRQ profiler (Audit H5 — High):**
   - `xnu/src/osfmk/kern/sweet_wakeprof_kern.c:142, 148, 164, 174, 184, 207`: Concurrent sysctl reads race on shared `static uint8_t used[]`; `e->ready` is read plainly instead of `os_atomic_load(..., acquire)`; `snprintf` return is unclamped.
6. **Unlocked RW sysctl buffer read during `execve` (Audit H6 — High):**
   - `xnu/src/bsd/dev/sweet_exec_inject.c:41, 105, 166`: `sweet_exec_inject_conf` (4 KiB RW sysctl) is read unlocked in `sweet_exec_inject_env()`, risking torn reads during concurrent `sysctl -w`; matches overflowing the 512 B buffer are silently dropped.
7. **`sweet_cpu_idle_abs()` bounds mismatch and `sweet_ui_sched.c` / `sweet_clpc.c` races (Audit H7, M16, M9 — High latent / Medium):**
   - `xnu/src/osfmk/kern/sweet_ui_sched.c:612`: checks `cpu >= MAX_SCHED_CPUS` (64) instead of `MAX_CPUS` (8) before indexing `processor_array[cpu]`; unlocked lazy init (`abs_200us`/`abs_2ms`), torn `sweet_pace_wake_*` reads, and unlocked stats resets.
   - `xnu/src/osfmk/kern/sweet_clpc.c:255-277, 615-626`: unsynchronized `clpc_need[]`/`clpc_until[]` updates/reads across CPUs, and `clpc_mask = v` published before `sched_perfcontrol_register_callbacks()`.
8. **GIC `GICD_ICFGR` RMW / `RWP` spin, `cc_rand_generate()` truncation, and unmasked `ufs_async` (Audit M10, M15 — Medium):**
   - `xnu/src/pexpert/arm/pe_fiq.c:87-117`: unlocked RMW on `GICD_ICFGR` in `sweet_spi_attach()` and unbounded `sweet_gicd_rwp()` spin.
   - `xnu/src/libkern/crypto/corecrypto_rand.c:645`: `(unsigned int)outlen` truncates `> UINT_MAX`; `xnu/src/bsd/dev/sweet_ufs.c:2331`: `kern.sweet_ufs_async` lacks `& 3` validation.

## Goal

Eliminate these kernel data-integrity, deadlock, and concurrency hazards in clean, independently revertible commits while keeping `tools/xnu-diff-audit.py --check` passing and zero regressions on Pixel 5 iOS 27.3.

## Steps

1. **Commit 1 — APFS `fq_flush` + `rm_wake` (M8):**
   - Add optional `uint64_t *done_out` to `mark_main()` (`apfs_w.c:473-501`) and compact flushed entries in `fq_flush()` (`apfs_w.c:543-570`) before returning any error so retries never double-free blocks.
   - Change `apfs_w_io_done()` (`apfs_w.h:171`, `apfs_w.c:1349-1364`) to return `int` and check it in `rw_commit()` (`apfs_rw.c:500-506`), failing closed (`rm_broken = true` with log) on non-zero `fq_err`.
   - Guard `rm_dirty`/`rm_commit_now` transitions and `wakeup(&rm->rm_dirty)` with `rm_wake` in `rw_changed()` (L405-406), `rw_commit()` (L479), and `apfs_rw_pageout()` (L1794-1795) (preserving lock order `rm_cmtx -> rm_lock -> rm_wake`).
2. **Commit 2 — APFS `rw_clone_node` (M22):**
   - Drop `Z_NOFAIL` at `apfs_rw.c:1129`, extract `rw_may_change_ex(..., bool *committed)`, clamp `st.alloced > st.sparse ? (st.alloced - st.sparse) / 4096 : 0`, re-stat `src` if `rw_may_change_ex()` dropped `rm_lock`, and clamp `o->sparse <= o->alloced` in `apfs_fsw.c:496`.
3. **Commit 3 — Kernel locking, CLPC, UFS, and diagnostics (H3, H4, H5, H6, H7, M9, M10, M15, M16):**
   - `sweet_task_helpers.c`: snapshot thread FP/PC/LR under `task_lock`, take a `vm_map_reference` (checking `map != NULL`), drop `task_lock`, then call `vm_map_read_user()`.
   - `sweet_ufs.c`: add an atomic in-flight counter around `su.dma` setup in `ufs_scsi_once()` and check it / `lck_mtx_try_lock(&sweet_ufs_lock)` in `sweet_ufs_crash_flush()`; validate `kern.sweet_ufs_async` to `0..3` via `SYSCTL_PROC`.
   - `sweet_wakeprof_kern.c`: move `used[]` onto the stack, load `e->ready` with `acquire`, and clamp `snprintf` lengths.
   - `sweet_exec_inject.c`: synchronize `sweet_exec_inject_conf` reads/writes (RW lock or mutex snapshot) and log once on 512 B truncation.
   - `sweet_ui_sched.c` & `sweet_clpc.c`: fix `cpu >= MAX_CPUS` bound; guard `clpc_need[]`/`clpc_until[]` and register callbacks before publishing non-zero `clpc_mask` with atomics; fix lazy-init ordering, `sweet_pace_wake_*` tearing, and atomic stats resets.
   - `pe_fiq.c` & `corecrypto_rand.c`: spinlock `GICD_ICFGR`/`sweet_spi[]` updates and bound `sweet_gicd_rwp()`; loop `cc_rand_generate()` in `UINT_MAX`-capped chunks.
4. Run `python3 tools/xnu-diff-audit.py --check`, build kernel, RAM-boot via `pa27 cycle`, and run verification checks.

## Done when

- **verified (driver):** `tools/xnu-diff-audit.py --check` passes; kernel builds with zero new warnings; `sweet_sample`, `kern.sweet_wake_top` / `kern.sweet_irq_top`, `kern.sweet_clpc*`, and `kern.sweet_ufs_async` bounds checks succeed on live boot.
- **verified (userland):** Heavy APFS write/unlink/rename/`clonefile(2)` stress test on `/private/var` completes with zero `apfs-rw: ... failed` klog lines and clean remount; >=5 min uptime with 0 panics, 0 new `CRASH` lines, display/touch and Wi-Fi working.

## Stop and report if

- Adding `rm_wake` locking in `apfs_rw.c` triggers any lock-order warning or stall under write pressure.
- Any fix to stock Apple files (`pe_fiq.c`, `corecrypto_rand.c`) pushes `xnu-diff-audit.py` over a hard check.

## Result log
- 2026-12-18 22:53 KRN-08/antigravity [r27-139 (1DB6EC7B)]: read learnings (apfs L1-L6, stability L1-L2) and audit notes; committed 3 reversible commits (e863e54 apfs fq_flush+rm_wake, 245d25a apfs rw_clone_node, 8272afa kernel locking/CLPC/UFS/diag); xnu-diff-audit --check PASS; building xnu (pid 1691938)
- 2026-12-18 22:55 KRN-08/antigravity [r27-139 (1DB6EC7B)]: kernel build ok: builds/xnu/task_KRN-08-3560fdd7f0 (3560fdd, 9s, ISA check ok, zero non-baseline warnings); added #include <limits.h> to corecrypto_rand.c; waiting for DSP-08 perf lease (~118s) before RAM-boot verification
- 2026-12-18 23:00 KRN-08/antigravity [r27-140 (1B48F22D)]: rebuilt with sweet_ufs_crash_flush lock-retry polish: builds/xnu/task_KRN-08-e8acaa9fa0 (e8acaa9, 10s, ok); waiting ~175s for DSP-08 perf lease to expire before RAM-boot verification
- 2026-12-18 23:08 KRN-08/antigravity [r27-140 (1B48F22D)]: host done: 3 commits (e863e54, 245d25a, e8acaa9), xnu-diff-audit --check PASS, kernel built ok (builds/xnu/task_KRN-08-e8acaa9fa0, 10s, ISA ok, zero new non-baseline warnings). Paused waiting for phone: DSP-08/claude holds active renewing perf lease on r27-140 (pa trace dsp08-r140-irq0). Next when phone is free: pa27 cycle r27-141 task/KRN-08 r27-136, verify sysctls (sweet_sample, sweet_wake_top/sweet_irq_top, sweet_clpc*, sweet_ufs_async bounds), APFS write/unlink/rename/clonefile stress test, and 5-min uptime watch.
- 2026-12-19 01:18 KRN-08/antigravity [rtr-0008 (1979D8DD)]: merged: task/KRN-08 (65182b2) verified (driver+userland) on rtr-0008 (10m+ uptime, 0 panics, 0 CRASH): ufs_async bounds rejected -1/4, concurrent wake_top/irq_top & tsample OK, 150x APFS clonefile+sparse COW+rename+unlink stress committed 10 tx with 0 apfs-rw errors; display/touch & Wi-Fi healthy
