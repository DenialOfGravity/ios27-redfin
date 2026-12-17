# Learnings: apfs

Hints from working sessions, not verified documentation: each entry says what was seen, on which image, how (evidence) and how sure. Check before relying on one; add `confirmed` or `CONTRADICTED` under it (`pa27 learn apfs --confirm N` / `--contradict N WHY`) instead of editing it.

### L1 · 2026-12-15 18:42 · AGT-01/antigravity · r27-55 (B371D859) · observed
In-kernel apfs_rw panics on kalloc(Z_NOFAIL) for large buffers (e.g. 1 MiB in rw_clone_tree during directory clonefile) — drop Z_NOFAIL on large allocations. PosterBoard/SpringBoard need MNT_CPROTECT visible to non-root while root/keybagd see unencrypted volume (sweet_vfs_compat.c visflags), and sweet_ufs.c must parse NXSB so UFS tail guard protects APFS volumes.
Evidence: FS-02 r27-52 panic & r27-53 verified APFS cold boots (fb2a0d0, 2652537)

### L2 · 2026-12-18 00:54 · DSP-05/claude · r27-94 (3B92408D) · observed
The klog line 'apfs: write: no free run of blocks that long' is not a failed write by itself. apfs_w_alloc_run() (bsd/miscfs/apfs/apfs_w.c) needs the whole run contiguous inside one spaceman chunk, and both callers in apfs_fsw.c (hole fill around L1052, append around L1096) retry on ENOSPC with the run halved (n = (n+1)/2) down to 1 block. fail() logs every attempt that misses, so one fragmented append can print several lines. A write fails only if a 1-block run also fails. Each missed attempt walks every chunk with ci_free_count >= n and scans its bitmap (chunk_bitmap + bm_find_run), so on a fragmented rootfs a burst of these lines also means repeated bitmap scans in the writer's context. The CPU cost of that is unmeasured. r27-94 printed 8,252 such lines in about 4.6 h (up to 624 per 10 min) with / at 87% (5.0 GB free of 36 GB).
Evidence: xnu/src/bsd/miscfs/apfs/apfs_w.c:858-897 (apfs_w_alloc_run, fail at L12), apfs_fsw.c:1052 and 1096 (halving retry); ~/ios27-redfin-data/logs/mon/klog-206534.txt grep count; pa27 sh df -h / on r27-94
