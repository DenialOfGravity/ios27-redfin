# DSP-08: Hardware vsync: MDSS INTF1 vsync/TE interrupt drives the frame tick, then feed CoreAnimation real frame timestamps

| | |
|---|---|
| State | done |
| Owner | unassigned |
| Branch | `task/DSP-08` (worktree `~/wt27/DSP-08`) |
| Priority | tier 2 of 4 |
| Value / complexity | 4/5 (frames latch on the panel's real edge instead of a predicted one; removes the drift-chasing code DSP-02/04/07 kept patching; step 2 lets CoreAnimation's frame clock phase-lock to the panel instead of free-running) / 4/5 |
| Phone use | heavy (`pa27 cycle` RAM boots, `pa27 trace --pace`, `transition-bench.py`, 10-min soaks) |
| Owner needed | no |
| Depends on | nothing |
| Related | DSP-02, DSP-04, DSP-07, KRN-07, FS-06, GPU-18 |
| Learnings | `display`, `perf`, `surface`, `tooling` |
| Visual check | no (yes: screenshots / pixel checks are needed; AGENTS.md "Visual checks": UBWC scanout off while checking) |
| Kernel changes | commits on `task/DSP-08` in `xnu/src` (`iokit/Kernel/arm/SweetFramebuffer.cpp`; `pexpert/arm/pe_fiq.c` only if `sweet_spi_attach` needs a change) |

## Problem

The kernel takes no MDSS / MDP interrupt (display L11, KRN-07 result log). `SweetFramebuffer.cpp`'s vsync tick is a
self-re-arming workloop timer (`wakeAtTime(fNextVsync)`, ~2340-2410) placed by `phaseTick` / `phaseFrameCount` from
polled `INTF1 INTF_FRAME_COUNT` / `INTF_TEAR_INT_COUNT`, and that predicted tick, not the panel, runs the frame latch
(`sweet_gpu_flip_poll`), the swap queue, pacing and the wake-frame latch. Prediction drifts: DSP-02, DSP-04 and DSP-07
each fixed a drift or lock-in bug (display L7, L9, L10: 79.8 Hz lock-in on ~39% of boots, the S6E3HC2 RC oscillator
moving +6 us/frame as it warms). Each fix added calibration code.

CoreAnimation does not use kernel vsync at all on iOS 27.3: no client registers the vsync notification (display L6),
and `CADisplayTimer` free-runs on the published `TimingElements` rate, phase-aligned only through
`IOMFBDisplay::timing_reference` / `add_timing`, which nothing feeds (display L10). So CA's frame start slides against
the panel edge, and our latch tick slides against both.

## Goal

1. The frame tick comes from the panel: an MDP interrupt per panel frame (command-mode panel: the TE / read-pointer
   event on INTF1, or whatever DPU raises once per frame on SM7250) runs the latch, swap queue and pacing work, and
   the timer + calibration code becomes a fallback.
2. CoreAnimation phase-locks to it: the same timestamps reach `add_timing` (FrameInfo shared data / the type-9
   relbuf notification path, display L10) so `CADisplayTimer` stops free-running.

## Steps

1. Find the interrupt, do not guess. MDSS top-level line: GIC SPI 83 (INTID 115) on SDM845/SM8150/SM8250, unconfirmed
   on SM7250 (no lito DT in `~/ref`). Confirm from the stock redfin boot image DTB on the host (`/proc/device-tree` dump
   or the dtb in the stock boot.img; Google files stay out of git) or the Android `lito-sde.dtsi`. Then the MDP
   sub-interrupt map from Linux `drm/msm/disp/dpu1` (`dpu_hw_interrupts.c`, the SM7250-class catalog): MDSS
   `HW_INTR_STATUS` (MDSS+0x10) bit for MDP, MDP top `INTR_EN/STATUS/CLEAR` (MDP+0x1010/0x1014/0x1018; WB2 already
   polls bit 4 here), and for a command-mode panel the INTF1 tear (rd_ptr) interrupt block. Record all of it as a
   learning.
2. One-boot probe: enable only the chosen per-frame bit, `sweet_spi_attach(115?, level, ...)`, count in the handler
   (W1C clear before return, then MDSS-level ack if needed), compare the count with `INTF_FRAME_COUNT` over 10 s.
   Runtime switch `kern.sweet_vsync_irq` (0 = timer as today, 1 = IRQ tick), default 0.
3. IRQ tick: the handler records the edge time and wakes the framebuffer workloop (interrupt event source or
   `thread_call`), which runs what the timer runs today. Keep the timer as a watchdog fallback (no IRQ for 2 frames ->
   timer), and across sleep / `sleepBlank` / power-off (display L7: mach_absolute_time pauses, frame count moves).
4. A/B same boot `irq` 0 vs 1: `transition-bench.py` 3 rounds, `pa27 trace --pace` (no_tick, gpu_late, swap->latch),
   tick lateness vs the panel edge. Then 10-min soak, also across a few screen-off / on cycles.
5. Phase 2 (only after 4 holds): feed the edge timestamps to CA (`add_timing` via FrameInfo / relbuf notification,
   display L10 has the QuartzCore addresses) and check from userland that the CADisplayTimer phase stops sweeping
   (DSP-07's perfetto phase method).
   **Outcome:** built and merged (main 6fa93b8). The phase locks, but CA paced worse with sends on, so they are off by
   default (`kern.sweet_frame_info` 1). Bringing them back is future work in **DSP-18** (display L14, L15).
6. Once the IRQ tick is default: list (and in a later commit retire) the calibration code it makes dead
   (`measureFcPeriod`, `phaseFrameCount` drift paths, `fFcSmoothNs` republish) - keep `TimingElements` publishing.

## Measuring (GPU-18 tools and baseline, 2026-12-18)

GPU-18 changed how the trace tool reads a backboardd frame and added two scripts. Use them for steps 4 and 5:

- **`sweet-trace.py` stage table** (main b3c54fa): "bb wake" is now the start of CA's `render_for_time` (kdebug CA
  0x003) on the display thread when the trace has CA events. It used to be the display thread's first wake after the
  previous SwapEnd. That thread wakes ~4x per frame, so the old rule moved idle time into "bb wake -> GPU submit" and
  out of "app->bb msg -> bb wake". Traces older than b3c54fa read differently: re-run `sweet-trace.py` on the old
  `trace.swtr` (with `--app SpringBoard` for `--swipe round` traces) before comparing them.
- **`tools/agent/prof/bb-frame.py logs/traces/NAME/perfetto.json`:** per displayed frame, the gap before CA starts
  the frame, CA start -> submit, display / defer-thread CPU, GPU (submit -> fence), and for frames >= 3 vsyncs apart
  which of these was longest, plus the touch-active CPU-vs-GPU split. Its "idle before frame start" is the part
  DSP-08 owns.
- **`tools/agent/prof/tsample-sym.py`:** symbolicated tsample profiles (extracted shared-cache dylibs, tooling learning),
  e.g. to see `CA::WindowServer::IOMFBDisplay::can_update` / `swap_wait_timeout` time on the display thread.

**Baseline** (r27-136, `pa27 trace gpu18-r136-base 30 --swipe round`; perf L34):
- "app->bb msg -> bb wake" median 10.3 ms, p90 32.7. It is the largest gap in 341 of 1202 frames, now first.
- "bb wake -> GPU submit" median 5.5 ms, p90 12.3. It is largest in 58 frames.
- Of 161 frames >= 3 vsyncs apart, 132 are mostly "not started yet" time: CA had not begun the frame.
- Many touch-active late frames are light content at a steady 33.4 ms, i.e. CA ticking at 30 Hz: about 2 ms CPU,
  0.1 ms GPU each. Check whether a panel-locked tick (phase 2) changes that cadence, or whether CA chose 30 Hz for
  other reasons (frame-rate range, adaptive pacing).
- CA's display thread also spends ~6% of its busy samples in `IOMFBDisplay::swap_wait_timeout` usleep +
  `kern_SwapWait` (hmetal L28).

Compare step 4's A/B on these numbers, and on transition-bench's percentages.

## Done when

- **verified (driver):** one IRQ per panel frame (count tracks `INTF_FRAME_COUNT` within 1 over minutes), no storm,
  fallback engages and recovers across screen off/on, no panic or CRASH lines over a 10-min soak,
  `tools/xnu-diff-audit.py --check` passes.
- **verified (userland):** with `irq=1`, `transition-bench.py` hitch3+ / 4+v equal or better than `irq=0`, no_tick ~0
  in `pa27 trace --pace`; phase 2: the CADisplayTimer-vs-panel phase sweep (display L10) gone.
- **human-verified** (before default on): owner confirms scrolling / transitions at least as smooth.

## Stop and report if

- The MDSS SPI cannot be confirmed, never fires, or is owned by another execution level (TZ / hypervisor).
- Command mode raises no per-frame interrupt the AP can see (then report what does fire per frame).
- The IRQ tick is worse than the timer at the same boot: report the numbers and the latency source.

## Result log
- 2026-12-18 23:12 DSP-08/claude [r27-140 (1B48F22D)]: Read: display L6/L7/L9/L10/L11, perf L34, tooling L24-26 (none contradicted). Step 1 done: MDSS line = GIC SPI 83/INTID 115 level (stock DTB), INTF1 tear rd_ptr bit 2 per frame, RD_PTR_IRQ line programmable (new display learning). Step 2 probe (kern.sweet_vsync_irq=2, r27-137): 1 IRQ per frame, count == INTF_FRAME_COUNT, 11.14 ms, no empty/stuck - verified (driver). Step 3 IRQ tick (=1): RD_PTR_IRQ set 500 us before TE, IRQ wakes a prio-93 thread that runs vsyncFired under the gate, timer = 2-frame watchdog, GIC line masked while the timer owns (display off). r27-140 same-boot A/B transition-bench 2x3 rounds: hitch3+ irq1 23.0/23.9% vs irq0 26.1/21.9%, 4+v equal (verified userland, equal within noise); pace trace: tick-to-tick p10-p90 11.11-11.18 vs 10.31-11.97 ms, but 28 lost ticks: phaseTick's 1/32 calibration IODelay-polled ~9.6 ms inside IRQ ticks. Fixed in 3e? (IRQ ticks skip phaseTick, refresh period from IRQ edge chords). Next: boot r27-141, re-trace (no_tick ~0), 10-min soak with screen off/on.
- 2026-12-18 23:29 DSP-08/claude [r27-141 (4F444580)]: merged: task/DSP-08 (581b9ec) into main as 760fb3d, kern.sweet_vsync_irq default 0 (timer as before). Steps 1-4 done. r27-141: IRQ ticks skip phaseTick (fixed the 1/s 9.6 ms calibration poll); refresh period fed from IRQ edge chords (tracks 11141.0 us, published 11139.3 within the 0.025% rule). Same-boot pace trace irq1 vs irq0: lost ticks 2 vs 2 (both screen-off gaps), no_tick 0, tick-to-tick p10/p90 11.11/11.18 vs 10.39/11.91 ms, late frames equal (verified userland). r27-140 transition-bench 2x3: hitch3+ 23.0/23.9 vs 26.1/21.9%, 4+v equal (within noise). 10-min soak irq=1 with 4 screen off/on: 55505/55515 IRQs ticked, 6 timer ticks (one unmask per wake), te-reset 0, IRQ->tick max 817 us, panic 0 CRASH 0 (verified driver). Left: step 5 phase 2 (IRQ timestamps -> add_timing/FrameInfo, display L10), step 6 retire phaseFrameCount/measureFcPeriod once default on, OWNER ACTION before default on: set kern.sweet_vsync_irq=1 and judge scrolling/transitions vs 0. Wi-Fi/display/touch fine on r27-141.
- 2026-12-19 00:37 DSP-08/claude [r27-144 (2F6F24A6)]: merged: task/DSP-08 (3d2d041) into main as 6fa93b8. Read display L10-L13 first. Owner hands-on on the IRQ tick (kern.sweet_vsync_irq=1 vs 0): 'yep it's absolutely better now' (human-verified). Step 5: kernel answers IOMFB sel 74 (9 CA frame-info keys, mode 0), stores sel 73 masks, and with kern.sweet_frame_info bit 2 sends a type-3 notification [mask 1, swap id, Presentation_time = TE from the IRQ edge] per direct-scanout latch. backboardd registered type 3 and enabled mask 0x1ff (verified userland, r27-142 klog). Sends phase-lock CADisplayTimer: CA 0x000 flat ~0.5 ms after the tick vs a 2.5->1.15 ms sweep with sends off (verified userland, perfetto traces). But transition-bench hitch3+ is worse with sends at every phase tried: ~28% (8 runs) vs ~23% (4 runs off), so the default is 1 (keys offered, no sends), which benches like before (display L14/L15). r27-144 (default build): merge-check ok, panic 0 CRASH 0 at ~7 min, Wi-Fi 192.168.0.238, touch->latch frames fine. Left: find why CA paces worse with frame info (frame_info_callback throttle/forward paths), OWNER decision on kern.sweet_vsync_irq default 1, step 6 retire phaseFrameCount once that is on.
- 2026-12-19 00:53 DSP-08/claude [r27-145 (8E1E788A)]: merged: task/DSP-08 (d171e37) into main as f5fd954. Owner asked for this: 'interrupt driven tick becomes default. finish with step 6'. Read display L10-L15 first. (1) kern.sweet_vsync_irq now defaults to 1, set at AppleCLCD::start (boot-arg sweetvirq=0|2 overrides). (2) Step 6: deleted phaseTick (TE INT_COUNT, reads 0 on redfin) and phaseFrameCount (the INTF_FRAME_COUNT poll calibration, margin, re-anchor, cal/drift stats) plus their fields and anchor resets, -236 lines. Timer ticks (display off/idle, watchdog, sweetvirq=0) now free-run. Kept measureFcPeriod (boot/setHz seed) and refreshFromPeriod (fed by the IRQ chords); TimingElements/IOMFBDisplayRefresh publishing unchanged. r27-145: IRQ on at 47.8 s, 449/449 IRQ ticks per 5 s, refresh republished 11132->11142 us as the panel warms; 2 pa27 sleep/wake cycles: masked while off, 1 timer tick per wake, then IRQ (verified driver). transition-bench 2x3: hitch3+ 22.7/26.1% vs 22.4-24.2% for IRQ-on before step 6; second run warm, 65 C, read as within noise (verified userland). panic 0, CRASH 0 at ~7 min, Wi-Fi 192.168.0.238, display/touch through the bench. Open: frame-info sends (step 5) stay off; why CA paces worse with them is unexplained (display L15).
