# GPU-32: Performance and Metal driver audit: unmeasured limits (memory bus, kernel_task, memory pressure, driver CPU), new tooling, fix plan

| | |
|---|---|
| State | done |
| Owner | unassigned |
| Branch | `task/GPU-32` (worktree `~/wt27/GPU-32`) |
| Priority | - |
| Value / complexity | ?/5 / ?/5 |
| Phone use | heavy |
| Owner needed | yes: disk space (P0), merge decision |
| Depends on | nothing |
| Related | - |
| Learnings | `apfs`, `perf`, `hmetal`, `build`, `tooling` (name the topics this task touches in backticks; `pa27 learnings` lists them, `pa27 learnings --task GPU-32` shows them) |
| Visual check | no (yes: screenshots / pixel checks are needed; AGENTS.md "Visual checks": UBWC scanout off while checking) |
| Kernel changes | commits on `task/GPU-32` in `xnu/src` |

## Problem

Frame-level tuning (GPU-16..31) had stopped finding large wins, and nobody had measured what sits under it: the kernel
build itself, the file system, CPU stalls, and the GPU's power-up path. All numbers: Pixel 5,
`tools/agent/transition-bench.py`, `phone/tools/memlat.c`, `tools/agent/pmu.py`; base image r27-sys05-13 (7B239F18).

## Found and fixed on this branch

| Finding | Before | After | Level |
|---|---|---|---|
| `apfs_w_alloc_run` scanned every chunk bitmap bit by bit, again for each halving, under the volume lock (98% full, fragmented rootfs) | `kernel_task` 100% of an A55 at all times; idle CPU 14-16%; ssh hung with the display off | thread 11%; idle CPU 1.0%, `kernel_task` 2.8% at 15 min; ssh < 1 s | verified (userland) |
| GPU slumber wake sat out waits that cannot succeed (200 ms RSC ack without a sleep sequence, 3 x 10 ms clock branches before the GDSC) | 291-304 ms, key to GPU 278-288 ms | 28-40 ms, key to GPU 35-53 ms | verified (driver) + bench; 18 wakes, 0 faults |
| Daily kernel was a full DEVELOPMENT build (mach_assert, lock_stats, sched_hygiene, iotracking, precise user/kernel time) | null syscall 980 ns, Mach call 1342 ns, trapped CNTVCT 722 ns | 595 / 862 / 361 ns | verified (userland, memlat) |
| `transition-bench.py` toggled the power key blindly: a run started with the panel dark sent all swipes to a dark screen | 60-333 frames counted | ~3500 | host + phone |

**No gain in frame pacing is claimed.** 2-vsync share was 19.0% (base), 20.0% (gpu32-2), 12.5% and 11.9% (gpu32-3), but
12.0% on gpu32-3 with the old slow wake too: the difference is between boots.

## Measured and ruled out

- L3 clock (never voted, 1209.6 of 1516.8 MHz): A55 L3 latency -11%, but backboardd IPC only 0.735 -> 0.755 (ABBA).
- Core power collapse between frames (`kern.sweet_idle` 2 against 0): about 2% IPC (ABBA).
- Branch-predictor flush on context switch: none found in our path. GPU clock: 625 MHz is the stock maximum.
- wave64 for more shaders: already measured, regresses (hmetal L35).

## Where the frame time goes now

- GPU: on Home page swipes that animate the wallpaper blur a frame costs 10.3-15.1 ms at 625 MHz against 11.1 ms, so
  frames alternate 11/22 ms. Of CB 4's 15.1 ms (`gpu32-pg` framecap): RGBA16Float blur at 576x1280 4.5, glass 3-5,
  final composite of the blurred wallpaper 1.4, wallpaper colour conversion 1.2, icons 1.9.
- CPU: the big cores run at IPC 0.61-0.67 while paging (40% front-end, 32% back-end stalls, L3 ~14 misses per 1000
  instructions; kernel code alone ~100 L1i misses). Latency bound: less code and fewer hand-offs help, clocks do not.

## Plan

| Pri | Step | Why / expected | Risk |
|---|---|---|---|
| P0 | **Owner:** free disk space. `/var/local/dsc-alt` (SYS-05's second dyld cache) is 6.0 GB; free fell 8.3 GB -> ~0.7 GB on 2026-12-23. Then find why every boot loses 100-250 MB (`/var/db/diagnostics` 2.1 GB, `uuidtext/dsc` holds two caches) | A full volume stops writes; fragmentation stays | owner decision |
| P1 | Merge this branch after a Wi-Fi check and an owner hands-on run | the table above | lean kernel drops asserts; `validation_disables=0` restores part of the checks |
| P1 | APFS committer: push only vnodes that may be dirty (flag set by `cluster_write`, writable mmap, aborted pageout) instead of walking every file's pages each commit | the remaining 11-13% of an A55 while writing | data integrity: needs a crash/power-cut test before merging |
| P1 | Blur chain: microbenchmark the A620's filter rate for RGBA16F, RG11B10F, RGB10A2; only if clearly faster, serve opaque blur intermediates in the cheaper format | up to ~2 of the 4.5 ms; **the half-rate assumption is unproven** (narrow_blur_19 reaches ~5 samples/clk) | banding, alpha, extended range |
| P1 | Static wallpaper: skip pass 0 (full-size colour conversion) when its inputs equal the last frame's and its result was kept | 1.2 ms a frame | invalidation bugs; memory for the kept target |
| P2 | tb24: CNTVCT_EL0 reads trap (361 ns each now); find the hot EL0 readers, move HakiosMetal's to mach_absolute_time (63 ns) | small, cheap | low |
| P2 | L3 and DDR votes: raise L3 with the big cores, drop L3/DDR when idle or display off (`kern.sweet_rpmh_sw=0` pins DDR at the top) | ~2-3% IPC, idle power | medium |
| P2 | Wi-Fi scans back to back and never joins (also on the base image: 621 scans) | idle power, connectivity | separate task |
| P3 | Uncontended LSE acquire/release on the A55 costs 37-39 ns against 12 ns for LDAXR/STLXR: check CPUECTLR's atomic policy | kernel locks | EL3 may forbid the write |

## Done when

- [x] fixes built, booted verified (r27-gpu32-3, AF98B793), no panic or CRASH line in 10 min; host allocator test identical to the old one
- [ ] Wi-Fi, and the owner's hands-on check
- [ ] merged, follow-up tasks opened for the plan rows the owner wants

## Stop and report if

The volume goes read-only, or a slumber wake logs FAILED (`kern.sweet_gpu_wake_fast=0` restores the old waits).

## Result log
- 2026-12-23 07:58 GPU-32/claude [r27-gpu32-3 (AF98B793)]: done: apfs run search, GPU wake 300->30 ms, lean kernel config, PMU + memlat tools, bench display-state fix; plan in tasks/GPU-32.md. Read learnings perf L1-L43, hmetal L1-L49, display L1-L28, apfs L1-L6. Levels: apfs + syscall verified (userland), GPU wake verified (driver) + bench; no frame-pacing gain claimed. r27-gpu32-3 (AF98B793) is RAM-running, no panic/CRASH. No userland changes. / next: owner frees disk (dsc-alt 6 GB), Wi-Fi check (never joined, same on base), hands-on, then merge
- 2026-12-23 08:10 GPU-32/claude [r27-gpu32-3 (AF98B793)]: done: kernel_task 96% snaps explained (system sleep flapping, 98 of 122 wakes from USB; 2.0% when awake and idle, verified driver level); next: owner frees disk, Wi-Fi smoke, hands-on, merge
- 2026-12-23: the `kernel_task` 96-99% `pa27 snap` readings on r27-gpu32-3 with `debug.noidle=0` are sleep flapping, not
  the allocator. With the display off the phone slept 113 times in ~780 s (asleep 95% of it), awake ~0.3 s per cycle;
  `kern.sweet_syssleep_stats`: usb 98, wlan 19, alarm 5 of 122 wakes. Awake with the display off and `noidle=1`:
  `kernel_task` 2.0%, `cpu_avg` 1.1%; the APFS lock was never held longer than 62 ms. The 19 Wi-Fi wakes belong to PWR-03.
  One APFS commit took 5.0 s (average 16 ms); its cause was not found.
- 2026-12-23 10:29 GPU-32/claude [r27-gpu32-3 (AF98B793)]: merged: task/GPU-32 (66638a2) into main (c598f0c), local only. Owner approved merging without the Wi-Fi join check (same failure on the base image) and deleting the phone's logs (2.1 GB of closed tracev3 in /var/db/diagnostics). r27-gpu32-3 up 2.7 h, no panic; chronod and IOMFB_bics_daemon crashes as on earlier images. No owner hands-on result recorded. Not done: the P1-P3 plan items in this file
- 2026-12-23 12:02 GPU-32/claude [r27-gpu32-3 (AF98B793)]: Blur made about twice as fast with bit-identical pixels (HakiosMetal 3e78a5fe8f: ir3-tex-burst.patch + wave64/12 regs for narrow_blur). Bench: narrow_blur_11..27 -43..-56 % GPU cycles, variable blur -36 %, 13 passes with equal checksums. Live framecaps (verified, userland): blur in the heaviest frames 5.4 -> 2.7 ms. Frame pacing: no change shown (2v 22.9 % old, one run; 16.1-22.7 % new). Home, switcher and CC screenshots look right; no panic or CRASH. On the phone as temp overrides (HakiosMetal, cache-seed.key) with the new cache-seed; old seed kept as cache-seed.pre-gpu32, old driver as HakiosMetal.st-prev. merge-check ok. Next: owner's go for the merge and a hands-on look; then the non-blur part of heavy frames (9.4-11.5 ms)
