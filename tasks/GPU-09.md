# GPU-09: Compositor frame pacing: backboardd little-core placement, long single IBs, swap-chain depth, and perf tooling gaps

| | |
|---|---|
| State | paused |
| Owner | GPU-09/claude |
| Branch | `task/GPU-09` (worktree `~/wt27/GPU-09`) |
| Priority | tier 2 of 4 |
| Value / complexity | 4/5 (the remaining ~7-9% of transition frames at 3+ vsyncs and a ~24 ms median frame at only ~25% GPU busy) / 3/5 |
| Phone use | heavy (transition-bench A/B runs, per-thread CPU-cluster telemetry, IB timing) |
| Owner needed | no |
| Depends on | GPU-07 |
| Related | GPU-06, GPU-07, GPU-08, SYS-03 |
| Learnings | `perf`, `hmetal`, `display` |
| Visual check | yes (Lock/Home Celosia still renders; UBWC scanout off only while checking) |
| Kernel changes | likely `osfmk/kern/sweet_ui_sched.c`, `bsd/dev/sweet_gpu.c`, cpufreq meter |

## Problem

These findings come from GPU-07 testing on `r27-68` and `r27-70`. Sources: `pf:logs/transition-bench.tsv` and `netlog-20261216-041542.txt`. With GPU-07's poster pacing on, the poster is no longer the main source of hitches. The rest:

1. **backboardd runs mostly on little cores during transitions.** In one 5 s window, the display thread ran 545 ms on gold, 279 ms on prime and 2517 ms on little cores, while the big cores were idle. The render-server thread shows the same pattern. So GPU-06 big-core pinning (`kern.sweet_ui_bigcore`) is not effective. This likely explains the ~24-33 ms median frame while GPU busy is only ~25%.
2. **Long single IBs that cannot be preempted.** backboardd and SpringBoard submit 65-100 ms IBs. The single A6xx ring cannot preempt them, so every one is a 4-6 vsync hitch. SpringBoard also submits one 65-90 ms IB about once a minute even when idle (likely the clock/RenderBox redraw).
3. **Swap-chain depth reaches 8**, and swap→latch peaks at 80-195 ms. Frames queue up instead of being dropped.
4. **The first IB after a GMU wake takes ~350 ms.** GPU-07 pre-wake hides part of this. The a6_wake itself still costs ~285 ms. With the display off, background clients still wake the GMU every few seconds.
5. **Shaders are specialised synchronously.** iconservicesagent and SpringBoard log `specialise (waited for)` for uber_vertex+fa16/fa17, 2-5 ms each. The GPU-08 format-8 seed does not cover these variants.
6. **The `SWEET CPUFREQ: busy` meter always reads 0.** The cpufreq governor and the telemetry are blind to load.
7. **Thermal caps on gold and prime** were hit during the bench runs. This may hide or mimic scheduler effects.
8. **Perf tooling gaps:**
   - `pa27 fpsbench` v4 panics the kernel (`kern.sweet_pace_trace 13`; see perf learning L4).
   - `pa27 trace` needs `/var/local/bin/sweettrace`, which is not installed.
   - `pa27 shot` cannot read UBWC scanout.
   - The sources for sctl, sweettrace and pmem-dump are not in this repo.
   - Interim tool: `tools/agent/transition-bench.py`.

## Goal

Get transition frames down to ≤3% at 3+ vsyncs and the median under 20 ms, with UBWC on and the poster visible.

## Steps

1. Find out why `kern.sweet_ui_bigcore` does not keep backboardd's display and render-server threads on gold/prime. Possible causes: thread naming changed on 27.3, QoS, or the clutch bucket. Fix it, then A/B with `transition-bench.py`.
2. Fix the cpufreq `busy` meter, then check that the governor ramps up during transitions.
3. Profile the 65-100 ms IBs (which layers, which blur/material passes). Decide between splitting the IB in HakiosMetal and chunking submissions with `sweet_gpu.c`.
4. Cap swap-chain depth: drop or skip frames instead of queueing 8.
5. Extend the GPU-08 seed to cover the uber_vertex+fa16/fa17 specialisations, or prewarm them.
6. Fix or replace fpsbench's pace trace and install sweettrace.

## Done when

- `transition-bench.py` shows ≤3% of active frames at 3+ vsyncs and a median p50 under 20 ms, over 5 rounds, with UBWC on.
- Zero SMMU faults or GPU resets, and zero state drift.

## Stop and report if

- Hitting the goal needs multi-ring preemption on the A6xx (ring 1/2). That would be a separate kernel task.

## Result log
- 2026-12-16 15:26 GPU-09/claude [r27-73 (002308F4)]: read learnings perf L1-L6, hmetal (L8-L10 headlines), display L1-L4, ios16/gpu L35+L37 (P-cluster pbind needs __AMP__; iOS 27 is one SMP pset since KRN-02). Cause of step 1: Clutch shared run queue makes the 1041 big-core choice only an IPI target and the 1163 rebal hold/pull was a weak no-op stub. Done: ported 1163 into sweet_ui_sched.c + 7 sched_prim.c callouts (5938d5f), default off. Next: build, RAM-boot, A/B transition-bench rebal 0/1/3
- 2026-12-16 16:39 GPU-09/claude [r27-76 (87A389DA)]: Steps 1-2 done on task/GPU-09 (fe18a13), r27-76 (87A389DA) RAM-booted, verified: kern.sweet_ui_rebal hold+pull ported (default 3), bigcore default 63 (bit 64 tags poster exts/daemons on iOS 27.3; new bit 128 = SpringBoard only), real sweet_cpu_idle_abs (busy meter, driver-verified). Same-boot 5-round transition-bench r27-76: old (rebal 0/bc 127) 3+v 10.4% median 24.3ms display 80% little -> new 6.6% median 16.9ms display 9% little; r27-74 3-round ABBA 16.6/10.7% -> 7.7/7.3%. Boot-to-boot variance large (new config 6.6-9.9% on r27-76). 0 SMMU faults/GPU resets; Lock+Home Celosia visually ok (UBWC off for shots, restored to RGBA UBWC); state diff 0 drift vs branch manifest; xnu-diff-audit PASS. Learnings perf L7-L9 + contradict L3. Not yet: goal <=3% 3+v; in-app scroll not benched with bit 64 off. Next: step 3 long IBs (65-130 ms single IBs), step 4 swap-chain depth 8, step 5 seed, step 6 fpsbench/sweettrace
- 2026-12-16 16:45 GPU-09/claude [r27-76 (87A389DA)]: merged steps 1-2 into main (fde752b); task stays doing. Next: graphics/CPU profiling toolchain on iOS 27 (owner request: see slow draws/shaders/functions in GPU and CPU pipelines, later every call in a frame), then step 3 long IBs
- 2026-12-16 17:15 GPU-09/claude [r27-76 (87A389DA)]: ir3sweep works on iOS 27 host (5d3887d; QuartzCore 201/249, glass_background_sdf 2.3-2.8k instrs 2-8 waves, 7 spillers); docs/gpu-perf-guide.md (per-tool iOS 27 status) + tasks/GPU-10.md per-call frame capture (c592bcf). Phone unreachable since 17:03:45 link loss (No route to host); waiting on owner fastboot reset. Next: pa27 boot r27-76, revert HM_PERF temp, verify 3b-3e on device, merge.
- 2026-12-16 18:53 GPU-09/claude [r27-80 (7F8B7903)]: Read learnings: tooling (trace volume), userland L4/L6 (locationd spin), usb L1, ios16/boot L2. On r27-80 (SYS-02's boot): pa trace fixed (85d3dd5, partial pull), HM_PERF bits 1-4 + hm-passes verified userland (trace gpu09-p3), tsample works (unsymbolicated). Kernel sampler was dead: KRN-02 poke stub in sweet_usb.c; fixed 81725db, merged main (433a5af), kernel built, queued in pa train (not booted: USR-06 on the phone). Next: train boot, kprof + HM_PERF 0xf counters + HM_TRACE per-draw with a lease, then merge.
- 2026-12-16 22:49 GPU-09/claude [rtr-0002 (AE258D37)]: merged profiling-tool work into main (cef462c): every ladder step in docs/gpu-perf-guide.md now verified on rtr-0002 (USR-06+GPU-09 train kernel): ir3sweep (host), pa trace (sweettrace 3 + LZ4 + summary wait), HM_PERF 0xf per-pass counters via hm-passes (verified userland), HM_TRACE per-draw + drawcost (/var/tmp dir), tsample, kernel PC sampler (poke runner restored 81725db). Not run: mosaic/perfrun/texmatrix/abshots/stagedis on device, fpsbench still panics. Temp HM_* overrides reverted; state diff: only the train kernel. USB wedged once on a 27 MB pull, recovered via Wi-Fi reattach. Next: GPU-09 steps 3-6; GPU-10 per-call capture.
- 2026-12-17 00:52 GPU-09/claude [r27-83 (98FB04F9)]: Read learnings: perf L1-L9, hmetal L1-L12, display L1-L4, ios16/hmetal L2 (GammaLUT). On rtr-0007: hm-passes --slow (new) + HM_TRACE per-draw show SpringBoard's 75-130 ms IBs during Lock->Home are RenderBox uber_vertex+fa16jbipa4 (Lock Screen clock, 722x276): 37 ms/draw, 41 stp+12 ldp per-fiber pvtmem (320 MB UCHE writes per pass, ALU 2%) - verified (userland, counters). backboardd's 100 ms A3Xghfc draws of gpu09-d1 not reproduced on this boot (worst 22-30 ms). Fix df179f9: HM_SCRATCH_PROMOTE (constant-offset scratch -> SSA), host hm-seed over 810 phone manifests 16 pvt stages -> 0. Next: build hmetal-mesa, deploy as temp, A/B transitions + Lock clock visual check, regenerate seed
- 2026-12-17 01:09 GPU-09/claude [r27-84 (FFA23322)]: Built hmetal-mesa task/GPU-09 df179f9 (host tests 223/0 failed; host hm-seed over 810 phone manifests: stages with stp/ldp 16 -> 0, the 5 heavy RenderBox ones 0 pvt and 30-40% fewer words, verified host-only). Installed HakiosMetal as a temp put at 00:58, but on TEL-01's r27-84, not rtr-0007. The new stage key made every stage recompile (~5 s each, 20-40 at once). USB link wedged at 01:03 (host rx_errors 1; r27-84 has no USB-01 auto-reattach; no Wi-Fi), so no device A/B yet and the warm-up trace never ran. New-key seed built (scratch-gpu09/seed27, 810 stages). Learnings hmetal L13, tooling, perf. BLOCKED on owner: link recovery. Then: revert temp state (HakiosMetal put, HM_PERF/HM_TRACE overrides) or A/B on a GPU-09 kernel; Lock clock visual check; deploy the seed
- 2026-12-17 01:13 GPU-09/claude [r27-84 (FFA23322)]: Link recovered ~01:10 (host re-enumerated). All temp state reverted on r27-84 (HakiosMetal d716d31d, no overrides, frames moving, metal all on hm); lease released for TEL-01. Fix df179f9 still verified host-only. Next session: on a GPU-09-owned boot with a held lease: put the df179f9 bundle + seed27, warm, transition-bench A/B HM_SCRATCH_PROMOTE 0/1, hm-passes --proc SpringBoard --slow, Lock clock visual check (UBWC off only for shots)
- 2026-12-17 01:48 GPU-09/claude [r27-85 (BEF18867)]: Host-only research while TEL-01 holds the phone (no phone actions). Learnings read: display L2, perf L4, hmetal L1/L10/L12/L13. Step 4 (swap-chain depth): no cap needed. 'chain 2-8' is CA's surface reuse distance, not queued frames (queue overflow 1 in 98 windows). Deep chains follow late fences: swap->fence average up to 40 ms in long-IB windows (display learning, inferred). The fix is the long IBs (step 3). Step 6: kern.sweet_pace_trace panic root-caused statically. sweet_krn04_stubs.c defined sweet_pace_sched and sweet_pace_tick_abs as functions in __TEXT_EXEC, and the sysctl stores into them. 8d42d1c ports the ios-redfin pace accounting into sweet_ui_sched.c with a guarded thread_dispatch callout (kernel task_GPU-09-8d42d1c357 builds; llvm-nm shows both now in __DATA; xnu-diff-audit PASS). Not booted: fix unverified on the phone. Step 5: the seed covers 41 of 421 live disk stages (no manifests). e0d4128 adds HM_CACHE_MANIFEST_BACKFILL (host test passes, 447/0). Next, on a GPU-09 boot with a lease: put e0d4128 on the old key and warm up to backfill manifests, pull, hm-seed with the new key, then A/B HM_SCRATCH_PROMOTE; boot 8d42d1c and run pa27 fpsbench once.
- 2026-12-17 02:38 GPU-09/claude [r27-86 (93A756AF)]: r27-86 (93A756AF) RAM-booted from task/GPU-09 f880c40 (main incl. TEL-01 + 8d42d1c): cycle ok, panic 0. Step 6 verified on the phone (driver + tool): kern.sweet_pace_trace 13 + pace_dump work (SpringBoard pid 29 main thread found, ring dumped), and pa27 fpsbench gpu09-r86-base ran start to finish with no panic (bench-pace.tsv rows, 2046 per-frame ring records). New display learning: CA never takes IOMFB vsync notifications on iOS 27, so the 1114 tick classes are all 'off'. Step 5: e0d4128 on the phone (temp put) with HM_SCRATCH_PROMOTE=0 backfilled manifests 1443->1817; host seed86 = 1450 stages under the promote key, added to cache-seed (new files only; list /var/local/scratch/gpu09-seed-added.txt). Promote=1 restart compiled only 2 stages. Transition-bench A (promote 0) 3+v 5.8% vs B (promote 1, 54 stages compiled during the run) 7.7%, both median p50 16.8 ms. ABBA in progress. Found: main's pa lacks '--swipe round' (unmerged on task/GPU-09), so pa27 trace --swipe round silently idled.
- 2026-12-17 03:21 GPU-09/claude [r27-86 (93A756AF)]: Correction: the ABBA (r86-promote0/1) changed HM_SCRATCH_PROMOTE for backboardd only (a bare env key is backboardd-only, hmetal learning). SpringBoard ran promote-key stages in all 4 runs; the transition bench showed no difference. Seed gap 2: manifests dropped the fold mask, the linked functions and FunctionConstant.more, all of which stageCacheName hashes, so hm-seed and the pre-warm filed CA and RenderBox specialisations under names the phone never looks up. Fixed: 3638b83 (FOLD), 873e26a/658e402 (LNK1, MOR1), ed4df4e (test kernel). Host check on r27-86 manifests: with FOLD, all 90 CA A2X/A3X specialisations match the phone's names; RenderBox fa16 needed LNK1. 4326d52: promote also handles 16-bit scratch (uber_vertex 3968w 67 stp/51 ldp -> 3616w 0) with key bit 32. Host tests 449/0. Next: put ed4df4e, warm with promote 0 (bb+SB) so manifests get LNK1, check hm-seed names match, build the promote seed, flip promote on for bb+SB, measure fa16 draws and seed hits.
