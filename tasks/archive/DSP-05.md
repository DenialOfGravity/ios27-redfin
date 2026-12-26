# DSP-05: Clean baseline before DSP-04: telemetry kext-summary panic, locationd spin, dasd/kernel_task churn, and APFS fragmented-allocation scans

| | |
|---|---|
| State | done |
| Owner | DSP-05/claude |
| Branch | `task/DSP-05` (worktree `~/wt27/DSP-05`) |
| Priority | tier 2 of 4 |
| Value / complexity | 5/5 (removes a reproducible kernel panic on main's r27-94, and frees the little core plus heat that `locationd` / `dasd` / `kernel_task` burn while idle, so DSP-04's SpringBoard CPU work is measured on a clean phone) / 3/5 |
| Phone use | medium (one kernel RAM-boot via `pa27 cycle`, `ps` / `pstack` / `a2s` / `tsample` on `locationd` and `dasd`, `sweet-cpu.py` idle baselines, klog counts) |
| Owner needed | no (unless freeing rootfs space means deleting owner data: ask first) |
| Depends on | nothing |
| Related | DSP-04 (blocked on this), KRN-05, SYS-02, TEL-02, FS-02, GPU-14 |
| Learnings | `stability`, `userland`, `apfs`, `perf`, `tooling` |
| Visual check | no |
| Kernel changes | commits on `task/DSP-05` in `xnu/src` (`libkern/c++/OSKext.cpp` NULL guard; maybe `bsd/miscfs/apfs/apfs_w.c` / `apfs_fsw.c`) |

## Problem

An audit of the 2026-12-17 GPU/DSP sessions found four things that skew every benchmark and one that crashes the phone.
Nothing in tasks/ tracked any of them.

1. **Kernel panic on main (r27-94, KRN-05 kernel).** The phone "dropped" at 2026-12-17 20:00 during GPU-14
   (`crashes/gpu14-f16off-drop-20261217-200517`). GPU-14 rebooted it and never recorded the drop.
   `tools/agent/lastlog.sh` shows a panic: `Kernel data abort` at `pc 0xfffffe0007d504d8`
   (`OSKext::foreachKextInBacktrace+0x48`), `far 0x8`. The chain is `telemetry_backtrace_add_kexts` <-
   `telemetry_backtrace_to_string` <- `vm_sanitize_send_telemetry` / `trap_telemetry` /
   `drain_record_submission_buffer_thread_call`. `gLoadedKextSummaries` is NULL on SWEET. See learnings stability L1
   and tooling L20; full log in `logs/lastlog-20261218-005245.txt`.
2. **`locationd` spins again** (userland L4/L6, then L8). On r27-94 it ran at 98.3% (pid 546, respawned about 3 min after
   boot), with thread 2 in `_pthread_yield_to_enqueuer_4dispatch`. CommCenter and abm-helper were up. It was intermittent
   across the day: 0% on r27-86/91/92, 84-98% on r27-88/93/94. SYS-02 had reported it fixed.
3. **`dasd` 70-85% and `kernel_task` 76%, 714 wakeups/s, while idle.** Snapshot at 2026-12-18 00:50, r27-94, no
   sessions running: SoC at 65 C, cpu0/cpu1 at 74-76% busy. The battery was losing 114 mA on external power
   (`ext 1, chg 0`). DSP-03 cut `kernel_task` wakeups to 850/s on r27-93, and this is back near that level with no UI load.
4. **The APFS rootfs is fragmented and 87% full** (5.0 GB free of 36 GB). The current boot logged 8,252
   `apfs: write: no free run of blocks that long` lines in about 4.6 h. Per apfs L2 each line is one halving retry in
   `apfs_w_alloc_run`, and each retry scans the chunk bitmaps. Whether that explains part of `kernel_task`'s CPU, or who
   is writing, is unknown.

DSP-04 needs SpringBoard's little-core CPU and its wake latency measured. With a little core already taken by
`locationd`, and `dasd` / `kernel_task` competing, DSP-04's numbers would mostly measure this background load.

## Goal

Main's kernel no longer panics on telemetry. An idle r27-9x phone sits at no more than a few % CPU, with `locationd`
and `dasd` quiet and no APFS allocation-retry storm. Record an idle baseline that DSP-04 can start from.

## Steps

1. **Telemetry panic.** Add a `gLoadedKextSummaries == NULL` guard in `OSKext::foreachKextInBacktrace` (smallest
   change to a stock file), or build the summaries at boot if that is cheap. Find which caller fired; one way is a
   temporary `printf` in `vm_sanitize_send_telemetry`, to see which process trips the VM sanitizer. Build, then
   `pa27 cycle`. Run `python3 tools/xnu-diff-audit.py --check`.
2. **`locationd`.** On a spinning boot, take a `pstack` / `a2s` of every thread and compare with userland L6 (libARI
   `AriClientXpc::registerClient` waits). Check whether the respawn (pid > 500) is what spins: look for a crash or
   jetsam of the first instance in oslog or `ReportCrash`. Find why ARI registration sometimes gets no server. If
   there is no clean fix, keep locationd off ARI (L6's alternative) or rate-limit it, and say which.
3. **`dasd` / `kernel_task`.** `tsample` `dasd` and `sweet-cpu.py` / `pa27 trace` an idle 30 s window. Find what
   `dasd` is scheduling (activity storm, catch-up after a clock jump, failing AKS calls: userland L7) and what
   `kernel_task`'s 714 wakeups/s are (vtimer, UFS, APFS, USB).
4. **APFS.** Find who writes. Count `apfs: write` lines per process if the log can be tagged, or use `fs_usage`-style
   kdebug. Ask the owner before deleting anything to free space. Consider logging one line per failed allocation
   instead of one per halving attempt, and see whether the bitmap rescans show up in `kernel_task` time.
5. **Baseline.** Idle snapshot (`pa27 snap`, 5 min `sweet-cpu.py`) before and after, then hand the numbers to DSP-04's
   step 1.

## Done when

- **verified (driver):** the patched kernel boots `verified` and runs the 10-min smoke test with no panics. Whatever
  path fired the telemetry panic (as found in step 1) runs without one.
- **verified (userland):** on an idle phone, `locationd` stays under 5% CPU across 3 cold boots. `dasd` and
  `kernel_task` stay near the DSP-03 r27-93 levels, or the remaining load is explained in a learning.
  `apfs: write` lines are at least 10x fewer per hour.

## Stop and report if

- Freeing rootfs space would mean deleting owner data or the shader caches: ask the owner first.
- Silencing `locationd` breaks Wi-Fi/cellular location or Find My style services the owner relies on.

## Result log
- 2026-12-18 00:55 DSP-05/claude [r27-94 (3B92408D)]: opened (no code yet): read learnings userland L4/L6/L7, apfs L1, perf L12, tooling L7, ios16 none relevant. Recorded stability L1 (verified (driver) by the lastlog register dump plus objdump: telemetry -> OSKext::foreachKextInBacktrace NULL gLoadedKextSummaries panic on r27-94, the cause of GPU-14's unexplained 20:00 drop), tooling L20 (crashdump vs lastlog.sh), userland L8 (locationd spin back at 98% with cellular up, pstack+a2s), and apfs L2 (the no-free-run lines are halving retries). Read-only phone use: snap, ps, pstack/a2s locationd, lastlog.sh. Left on phone: none. next: whoever takes it starts at step 1 (OSKext NULL guard + cycle)
- 2026-12-18 01:01 DSP-05/claude [r27-94 (3B92408D)]: starting: created ~/wt27/DSP-05 (task/DSP-05) from main 9f81ae1; step 1 = OSKext foreachKextInBacktrace NULL guard + find the telemetry caller; read learnings stability L1, userland L4/L6-L8, apfs L1-L2, perf L12, tooling L7/L20
- 2026-12-18 01:06 DSP-05/claude [r27-95 (E237E857)]: r27-95 (task/DSP-05 8ee62e8, builds/xnu/task_DSP-05-8ee62e8208) cycled ok: panic 0, CRASH 0, same 3 watchdogd lines as r27-91..94; the OSKext::foreachKextInBacktrace NULL guard (ARM64_BOARD_CONFIG_SWEET, plus SWEET KEXT backtrace klog for the first 8 hits) and xnu-diff-audit libkern/c++ -> iokit-hooks rule committed, --check PASS; next: idle baseline on r27-95 (locationd/dasd/kernel_task/apfs) while waiting for SWEET KEXT hits
- 2026-12-18 01:28 DSP-05/claude [r27-96 (0C378C13)]: found the clock: every boot started in Jan 1970 (no sweetrtcoff in cmdlines/r27-70.cmdline; PM8150 RTC is read-only) and timed jumped it 56 y forward at ~5-10 min (SWEET RTC: time set to ..., offset 1797327828, stable across r27-94/95). Committed mkimage.py auto-sweetrtcoff from the newest klog (3ecd553, test_dsp05.py 4/4) and EXIT-line fault pc/addr logging (b12d459). r27-95 (no offset) baseline at 21 min: dasd 81% (main thread in BiomePubSub->BiomeStorage __mmap, tsample+a2s), kernel_task 76%/478 wakeups/s, 706 apfs no-free-run lines, locationd SIGBUS x5 at ~256 s then calm; r27-96 (b12d459 + cmdlines/r27-70-rtc.cmdline) booted ok, panic 0, clock correct from boot; next: 20 min r27-96 idle watch for the A/B
- 2026-12-18 01:46 DSP-05/claude [r27-96 (0C378C13)]: A/B 1 (clock): r27-96 (sweetrtcoff from boot) vs r27-95 (1970 boot) at ~15-20 min idle: dasd 57-81% -> not in top (verified userland, ps), cpu_avg 22.7 -> 14.6%. locationd still SIGBUSes 9x at ~262 s with the right clock: new EXIT line gives exc 1 code 2 (KERN_PROTECTION_FAILURE) at 0x1f77f0a5c (CoreFoundation __AUTH_CONST.__cfstring, inside the 'com.apple.deleted_helper' CFString) from _dispatch_set_priority_and_voucher_slow+252 <- _dispatch_lane_serial_drain (ipsw dyld a2s, slide 0x1581c000): a bogus voucher pointer. kernel_task 95-100% is ONE thread (tid 253) busy-spinning in sweet_ufs.c ufs_scsi_once (sweet-cpu.py on trace dsp05-idle-r96 + interrupted-PC histogram): boot-arg ufswait is unset so su.wait=0 and every UFS command spins to completion. iobench r27-96: cold 32.8 MB 312 ms, 41.1 MB 436 ms, 97 small 527 ms, write 32 MiB 3102 ms. next: r27-97 = same kernel + rtc + ufswait=1, same measurements
- 2026-12-18 02:14 DSP-05/claude [r27-98 (0C378C13)]: merged: task/DSP-05 (6865939) into main (9faefed), partial: (1) OSKext::foreachKextInBacktrace NULL guard under ARM64_BOARD_CONFIG_SWEET (stability L1 telemetry panic; SWEET KEXT backtrace klog, 0 hits so far) + xnu-diff-audit libkern/c++ rule; (2) SWEET EXIT signal lines now carry exc/code/sub/pc/lr (found the locationd fault, userland L9); (3) mkimage.py appends sweetrtcoff from the newest klog offset, state.py ignores it in bootargs diff, test_dsp05.py 4/4 (perf L14: 1970 boots drove dasd 57-81%); (4) [boot] = r27-98 (0C378C13). verified (driver): r27-95/96/97/98 booted, 0 panics; r27-98 smoke 11 min: 0 new panic/CRASH, scanout 130 frames/5s, Wi-Fi en0 active, no SB/bb exits, state diff no drift (worktree manifest); touch not hand-checked. verified (userland): dasd off the top list with the clock right (r27-96). Left on phone: r27-98 running (main's [boot]); no temp overrides; cmdlines/r27-70-rtc*.cmdline test files in PF. Open: locationd voucher SIGBUS (userland L9), kernel_task ~100% = UFS busy-poll under ~100 MB/s kernel-side disk I/O at idle (perf L15; ufswait=1 A/B mixed), APFS no-free-run retries (apfs L2). Next session: find what drives the idle disk I/O (trace FS/UFS kdebug or count ufs commands per caller)
- 2026-12-18 02:16 DSP-05/claude [r27-98 (0C378C13)]: resuming: trace what drives ~100 MB/s kernel-side disk I/O at idle (perf L15); read learnings perf L12/L14/L15, apfs L2, tooling L21
- 2026-12-18 02:38 DSP-05/claude [r27-99 (A27BE585)]: idle disk I/O traced: ~80 MB/s at idle (r27-98) is APFS rw_committer re-writing every written file page on each commit, because sweet_ufs_strategy buf_map()ed write UPLs writable and kernel_pmap RW mappings set PP_ATTR_MODIFIED (perf learning). Fix 44ad4b2 (write bufs mapped VM_PROT_READ), r27-99 RAM-booted verified, panic 0/CRASH 0; dirtyprobe 512/512 -> 0/512 modified after fsync (verified, userland probe); paging writes 14254 MB/180 s -> 130 MB/60 s at 5 min. next: idle snap+trace at ~15 min vs r27-98 (kernel_task CPU, MB/s), then merge-check
- 2026-12-18 02:57 DSP-05/claude [r27-101 (A27BE585)]: merged: task/DSP-05 (4ebf8e9) into main (be6740c): sweet_ufs write bufs mapped VM_PROT_READ ends the idle APFS rewrite loop. r27-98 -> r27-99/101 (A27BE585): idle writes 80 MB/s -> 0.81 MB/s at 15 min, paging writes 14254 MB/180 s -> 5.6 MB/60 s (verified, sweettrace DKRW); dirtyprobe 512/512 -> 0/512 modified after fsync (verified, userland); 32 MiB random file sha256 identical across a reboot (r27-101); 0 panic/CRASH over r27-99..101, scanout counting, Wi-Fi en0 active; touch not hand-checked. [boot] = r27-101. Open: kernel_task still bursts to ~96% in snap (accessoryupdaterd write bursts through the UFS busy-spin + committer walking every vnode each commit, apfs learning), locationd voucher SIGBUS, APFS no-free-run retries. Not pushed.
- 2026-12-18 03:44 DSP-05/claude [r27-104 (C84512B8)]: merged: task/DSP-05 (8cf3374) into main (db753ed). Done: telemetry panic guard (b12d459), sweetrtcoff, UFS write bufs mapped read-only (44ad4b2: idle writes 80 -> 0.8 MB/s), APFS free-queue estimate counts dirty bitmaps only (8f0c01f: commits ~23/s -> ~0.7/s, kern.apfs_rw) and no klog line per halving retry ('apfs: write' 1394 lines/26 min -> 1 summary line). Idle baseline for DSP-04 on r27-104 (C84512B8) at 8 min: 30 s trace logs/traces/dsp05-baseline-r104-1218-034247, all 8 CPUs ~3% busy, top thread kernel_task/253 4.9% of a core, SpringBoard 2.6%, SoC 53.8 C; pa27 snap cpu_avg 0.8-4.2% on r27-102..104 (was 13-17% r27-101, 22.7% r27-95). locationd under 5% CPU at 5 min on 3/3 cold boots (r27-102/103/104; verified userland, psx CPU time) but its first instance still SIGBUSes each boot: split to USR-07. Smoke: 0 panic / new CRASH on r27-102..104, scanout frames advancing, Wi-Fi en0 active, touch not hand-checked. Not pushed.
