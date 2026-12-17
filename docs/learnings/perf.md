# Learnings: perf

Hints from working sessions, not verified documentation: each entry says what was seen, on which image, how (evidence) and how sure. Check before relying on one; add `confirmed` or `CONTRADICTED` under it (`pa27 learn perf --confirm N` / `--contradict N WHY`) instead of editing it.

### L1 · 2026-12-15 23:49 · DOC/mcp · r27-55 (B371D859) · observed
On r27-55, kern.sweet_ui_bigcore, sweet_ui_rebal, sweet_ui_pbind, and sweet_defer_pbind all default to 0, leaving backboardd (display*, render-server*, hakios.metal.defer*), SpringBoard, and foreground main threads unpinned on 1.8 GHz A55 cores (hid->submit p95 82-195 ms, 10x-100x wall-vs-CPU pipeline/specialisation inflation). Meanwhile kern.sweet_bl_trace=3, 32 MB GPU pool boundary prints (577 lines/90 s), and unconditional hm_print() /dev/console writes serialize on console/netlog mid-gesture.
Evidence: r27-55 sctl dump & netlog-20261215-223245.txt L5469, L8875, L17929-19000 (SWEET HID: real & SWEET TOUCH)

### L2 · 2026-12-15 23:49 · DOC/mcp · r27-55 (B371D859) · observed
During Lock/Home/NC swipes on r27-55, MercuryPosterExtension (3D Celosia wallpaper) submits up to 71 IBs / 5 s (1204 ms GPU time, ~17 ms/IB) on the single non-preemptible Adreno 620 ring alongside backboardd (97 IBs / 2518 ms), pushing 5 s GPU busy to 75.9% (75.5 ms max IB) and synchronous SpringBoard 1125x2436 IOSurfaceLock waits up to 27.0 ms (21 waits / 217.3 ms in kern.sweet_surf_coh_stats). Also kern.sweet_gpu_slumber=1 costs 282-286 ms per GMU wake (36 wakes) on first touch after idle.
Evidence: r27-55 netlog-20261215-223245.txt L18972, kern.sweet_surf_coh_stats, kern.sweet_gpu_slumber_stats

### L3 · 2026-12-16 00:46 · GPU-06/antigravity · r27-56 (7D94AF52) · observed
Ported big-core UI scheduler hooks (kern.sweet_ui_bigcore=127) from ios-redfin into osfmk/kern/sweet_ui_sched.c (replacing sweet_krn04_stubs.c weak no-ops) and quieted hot-path klog/console spam (sweet_bl_trace=0, sweet_gpu_pool_log=0, HM_TRACE-gated linked/CA pipeline logs); swipe hid->submit dropped from p50 25-52/p95 127-155 ms to p50 3.8-16.8/p95 48.8-112.4 ms
Evidence: GPU-06 5a6f409; r27-56 (7D94AF52) A/B swipe benchmark
- CONTRADICTED 2026-12-16 16:15 by GPU-09/claude on r27-75 (17DA5EB2): Only the 1041/1106/1121/1164 tagging and choose_processor placement were ported: kern.sweet_ui_rebal (1163) and sweet_cpu_idle_abs stayed weak no-op stubs, and on the one-pset Clutch kernel the placement alone left tagged CA threads 76-89 % on A55s (perf L7). Fixed on task/GPU-09.

### L4 · 2026-12-16 03:59 · USR-05/claude · r27-68 (0295B52C) · observed
On r27-66 kernels, fpsbench v4 (sctl kern.sweet_pace_dump 1 then kern.sweet_pace_trace 13) panics the phone into fastboot within ms, and pa trace needs /var/local/bin/sweettrace (not installed): use tools/agent/transition-bench.py (GPU-07) which only drives pa27 swipe/key and parses the 5 s SWEET GPU/SCANOUT netlog lines.
Evidence: logs/crashes/fpsbench-pace-r66-20261216-033149 (netlog ends at the 3rd sctl)

### L5 · 2026-12-16 04:33 · GPU-07/claude · r27-70 (376FC232) · observed
GMU slumber wake (~285 ms a6_wake) can be pre-kicked from SweetHID key/touch-down while display is off (sweet_gpu_prewake -> DCVS thread); needs a 1 s slumber hold or the DCVS idle counter re-slumbers right after the kick. Cut key-down->GPU-ready 372->251 ms on r27-70; the a6_wake itself still costs ~285 ms.
Evidence: task/GPU-07 1cc1e81; transition-bench.tsv ab-off-r70-2 vs ab-on33-r70-2

### L6 · 2026-12-16 04:33 · GPU-07/claude · r27-70 (376FC232) · observed
Kernel pacing of background renderers (MercuryPoster*/WidgetRenderer*) in sweet_gpu_submit_v2 while backboardd submitted <150 ms ago (own-fence wait + 33 ms min interval, kern.sweet_bg_gpu_pace_ms) halves poster GPU time during transitions (7.0->3.7-5.8 s per 90 s bench) and cuts 3+vsync active frames ~13%->10%; the remaining hitches come from single non-preemptible 65-100 ms IBs (backboardd/SpringBoard), not the poster. IOSurfaceLock waits (surf_coh) did not reproduce on r27-68/70.
Evidence: transition-bench.tsv r70 rows; kern.sweet_bg_gpu_pace_stats paced 448 depth waits 216

### L7 · 2026-12-16 16:14 · GPU-09/claude · r27-75 (17DA5EB2) · observed
On the iOS 27 kernel (one homogeneous SMP pset, Clutch scheduler, no __AMP__ since KRN-02) the idle CPU6/7 that sweet_ui_choose_processor returns is only an IPI target: the thread waits in the pset-shared clutch run queue and an A55 already in thread_select takes it first, so tagged CA threads ran 76-89 % of their CPU time on A55s despite ~4700 idle-big placements per 5 s. Only binding works: kern.sweet_ui_rebal (ios-redfin 1163) hold = bound_processor on the chosen idle big core for one enqueue (clutch bucket run count taken out while bound), pull = CPU6/7 about to WFI preempts the longest-running tagged A55 thread. ios16/gpu L37's thread_bind_cluster_type P-cluster bind does not apply here (it needs two psets). Read placement from the SWEET UI bigcore2 5s line (ms gold/prime/little), now also in transition-bench rows.
Evidence: r27-74 transition-bench rb0/rb1/rb3 rows (logs/transition-bench.tsv): display little 76-80 % -> 58 % (hold) -> 24 % (hold+pull); 3+ vsync frames 16.6/10.7 % -> 7.7/7.3 %; rebal 5s hold 154669 on-target 154114 elsewhere 0; task/GPU-09 5938d5f

### L8 · 2026-12-16 16:15 · GPU-09/claude · r27-75 (17DA5EB2) · observed
iOS 27.3 RunningBoard gives darwin role TASK_FOREGROUND_APPLICATION (tep_role 1) not only to the frontmost app but to UI-hosting extensions and daemons: MercuryPosterExtension and the other poster extensions (PhotosPosterProvider, WeatherPoster, GradientPosterExtension, PridePosterExtension, AmbientPhotoFrame, SimpleClockPoster), WidgetFaceExtension, WidgetRenderer_Default, InputUI, AccessibilityUIServer, PosterBoard, kbd and systemstatusd; they flap between role 1 and 2/6. So kern.sweet_ui_bigcore bit 64 (1164 'foreground app main thread') tags all their main threads and puts them on CPU6/7 beside backboardd's compositor threads. On the Lock/Home/NC/CC transition bench mask 63 (bit 64 off) beat 127, and 255 (new bit 128: SpringBoard only) was no better than 127; in-app scrolling was not measured.
Evidence: netlog-20261216-041542 and r27-75 netlog 'SWEET UI: tagged thread ... (app main: role, pid P, role 1 ...)' lines; transition-bench rb3-bc63/bc127/bc255 rows on r27-74/75

### L9 · 2026-12-16 16:15 · GPU-09/claude · r27-75 (17DA5EB2) · observed
The 'SWEET CPUFREQ: busy' per-CPU % (bsd/dev/sweet_cpufreq.c cf_busy) comes from sweet_cpu_idle_abs(cpu) = recount_processor_usage(&processor_array[cpu]->pr_recount) idle time; on iOS 27 before GPU-09 only sweet_krn04_stubs.c's weak stub (returns 0) existed, so busy always read 0 and cf_gov_tick saw no load. The governor itself is off by default (no SWEET GOV lines, cf_gov_on 0): silver/gold/prime sit at their top states (1804/2208/2400 MHz) and only the 0964 thermal caps move them, dropping gold to 2092 and prime to 2188 MHz for 1-2 s at 64-67 C during transition benches. So CPU frequency is not what holds the ~24 ms median transition frame.
Evidence: r27-74 netlog: 'busy 0 0 0 0 0 0 | 0 | 0 %' with gold 7=2208 prime 7=2400; r27-75 (task/GPU-09 248db48) 'busy 93 82 72 51 35 26 | 25 | 21 %'; CPUFREQ gold index 6 / prime index 5 lines 15:52-15:53

### L10 · 2026-12-17 01:08 · GPU-09/claude · r27-84 (FFA23322) · observed
On rtr-0007 (GPU-07 pacing + GPU-09 rebal), the 60-130 ms single IBs that still cost 4-8 vsyncs during Lock->Home and once a minute on the Lock Screen are SpringBoard's, not backboardd's: one CB of 5 render passes at ~722x276 with depth (the Lock Screen clock, RenderBox): two uber_vertex+fa16jbipa4 passes of 37 ms each (per-fiber scratch traffic, hmetal L13) and one fa16dhipa4 pass of 25-45 ms whose 64-word draw is texture-bound (TP L1 miss 94 %, 177 MB read for 200 k pixels). backboardd's longest encoder in the same rounds was 22-30 ms (full-screen CA passes). The 100 ms single A3Xghfc draws of backboardd seen in the 2026-12-16 gpu09-d1 per-draw trace did not reappear on rtr-0007; they coincided with gem-new calls of 106-123 ms in the same frames.
Evidence: rtr-0007 logs/traces/gpu09-s3-1217-003619 and gpu09-s4-1217-003905 (hm-passes --slow, --proc SpringBoard); logs/hmt/gpu09-s4-sb.hmt; logs/hmt/gpu09-d1.hmt H 498-504 events; netlog-20261217-001116 SWEET GPU 5s 00:36-00:39

### L11 · 2026-12-17 13:50 · DSP-02/gemini · r27-88 (F67B3C99) · observed
Under boot-arg tb24=1 (cmdlines/r27-70.cmdline), mach_absolute_time() ticks at 24 MHz (24,000 ticks/ms) rather than SM7250's raw 19.2 MHz CNTPCT (19,200 ticks/ms). Dividing mach_absolute_time() by hardcoded 19200 in xnu/src/bsd/dev/sweet_ufs.c inflates klog [ts] and alt_ramoops timestamps by 1.25x relative to absolutetime_to_nanoseconds() stamps emitted by SWEET PACE (kern.sweet_pace_dump), causing tools/agent/bench-pace.py to discard all pacing-ring frames because [lo, hi] phase markers sit 1.25x above frame t values (sweet_ufs.c must divide by sweet_tb24 ? 24000 : 19200). Also tools/flame-cmd.py opening relative ../../logs/usb-live.log raises FileNotFoundError when redfin-fpsbench.sh runs with REPO=~/wt27/<ID> while netlog-rx.py holds UDP 5140; resolving $PF/logs/usb-live.log via pf_env.get_pf() only when rx binds 5140 prevents worktree benchmark aborts.
Evidence: r27-86 klog-141560.txt [ts]/F1 ratio 1.2500 (0 frames parsed before fix) vs r27-88 (F67B3C99) dsp02-r88-90hz-134032 (3548 frames parsed, 0 incomplete, FileNotFoundError=0); task/DSP-02 2916f58 & b696441
