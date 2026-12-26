# KRN-12: Reduce SpringBoard 14.9% `_posix_madvise` CPU via kernel `MADV_FREE_REUSABLE` batching

| | |
|---|---|
| State | done |
| Owner | unassigned |
| Branch | `task/KRN-12` (worktree `~/wt27/KRN-12`) |
| Priority | tier 2 of 4 |
| Value / complexity | 4/5 (targets ~14.9% of `SpringBoard` non-idle CPU samples from xzone `MADV_FREE_REUSABLE` calls across stock processes) / 3/5 |
| Phone use | medium (`pa27 cycle`, `tsample`, `realuse-bench.py`, `transition-bench.py` A/B) |
| Owner needed | no (optional hands-on feel check if UI responsiveness improves noticeably) |
| Depends on | nothing (coordinate with `GPU-26` before editing `osfmk/arm/pmap/` or `vm/`) |
| Related | GPU-24, GPU-26, USR-08 |
| Learnings | `perf` (L38, L39, L42, and `libsystem_malloc` xzone gating), `display`, `tooling` |
| Visual check | no |
| Kernel changes | commits on `task/KRN-12` in `xnu/src` (`bsd/kern/kern_mman.c` / `osfmk/vm/vm_map.c` / `osfmk/arm/pmap/pmap.c`) |

## Problem

`SpringBoard` spends ~14.9% of sampled CPU in `_posix_madvise` ← `__xzm_xzone_madvise_freelist_chunk` (`perf L42`).
Full decompilation of iOS 27.3 `libsystem_malloc.dylib` (`~/redfin27-work/re/libsystem_malloc/ANALYSIS.md`) confirmed:
- `_xzm_xzone_madvise_freelist_chunk` (`0x18054d0d4`) calls `xzm_segment_group_segment_madvise_chunk` (`0x18054d030`) → `mvm_madvise(addr, size, 7 /* MADV_FREE_REUSABLE */, 0, 0)` unless `zone[+0x1a9]` skips it (bit 3 for kind 2 / 16 KB, bit 2 for kind 6 / 128 KB).
- `_xzm_xzone_chunk_madvise_free_slices` (`0x18054ef10`) handles partial-chunk span madvising.
- All xzone tuning env vars (`MallocXzoneMadviseWorkaround`, `MallocXzoneTinyThrashThreshold` / `SmallThrashThreshold` / `DataThrashThreshold`, `MallocDeferredReclaim`, `MallocDeferredReclaimBuffer*`) are gated on `malloc_internal_security_policy == 1` in `___malloc_init` (`0x1805520a4`), so per-process env overrides cannot tune them on stock release processes.
- `GPU-24` already added `kern.sweet_pmap_refmod_range=1` (`pmap_clear_refmod_range_options`), but per-chunk `MADV_FREE_REUSABLE` calls still trap into the kernel repeatedly on every frame's free churn.

## Goal

Understand where the remaining `_posix_madvise` time is spent (syscall/map-lock vs pmap refmod/TLB vs page-reusable bookkeeping), then implement and A/B test the smallest safe kernel-side fix (e.g., per-range/deferred `MADV_FREE_REUSABLE` handling or confirming whether `MallocDeferredReclaim` / `vm.reclaim` can be safely enabled) behind a runtime `kern.sweet_*` toggle.

## Steps

1. Read `~/redfin27-work/re/libsystem_malloc/ANALYSIS.md` and `libsystem_malloc-all.c` around `0x18054d0d4`, `0x18054ef10`, and `0x1805805a8` (`__xzm_xzone_madvise_batch`), plus inspect `MallocAggressiveMadvise` (ungated `getenv()`).
2. Capture a baseline `tsample` of `SpringBoard` (and `backboardd`, which also spends ~8% in `xzone` frees → `posix_madvise`, `hmetal L28`) during `realuse-bench.py` with `kern.sweet_pmap_refmod_range=1`, and count `MADV_FREE_REUSABLE` calls/sec and sizes per process.
3. Evaluate and prototype the cleanest toggleable optimization:
   - Option A: rate-limit / coalesce redundant `MADV_FREE_REUSABLE` work inside the kernel VM/pmap path (respecting memory pressure / jetsam so RSS stays bounded).
   - Option B: investigate why `vm.reclaim.reclaim_buffer_count=0` (`perf L38`) and whether enabling `CONFIG_DEFERRED_RECLAIM` / deferred ring helps without leaking RSS.
4. Same-boot ABAB on `realuse-bench.py` (`home-full`, `home-flicks`, `switcher`, `cc`) + `sweet-cpu.py` + RSS/memory headroom check (`mem_free_mb`) + 5-min uptime watch.

## Done when

- **verified (driver):** Per-call `MADV_FREE_REUSABLE` cost or call rate is measured and reduced with bounded RSS / jetsam safety.
- **verified (userland):** Same-boot ABAB shows lower `SpringBoard`/`backboardd` `_posix_madvise` CPU share in `tsample` with equal or better `realuse-bench.py` pacing, 0 panics, and 0 new CRASH lines.

## Stop and report if

- Suppressing or deferring `MADV_FREE_REUSABLE` causes steady RSS growth or jetsam kills under multi-app switching.

## Result log
- 2026-12-20 18:02 KRN-12/antigravity [r27-tel05 (1AE9F287)]: done (no kernel change needed): read perf L38/L39/L42/L45, verified (userland) on r27-tel05 (kern.sweet_pmap_refmod_range=1, hw.pagesize=16384): home-full realuse-bench 1v 74.8% hitch3+ 5.4%, SpringBoard 500-sample 20ms tsample had 0/500 _posix_madvise (0.0%). Found vm_object.c:2818 size>PAGE_SIZE gate + new hotspots _mach_absolute_time_kernel 14.4% (HangTracer 43/72) and _thread_selfcounts 12.4% (_schedulerStepScheduledMainSectionContinue 62/62). Recorded perf learning.
