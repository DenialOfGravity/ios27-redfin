# DSP-08: Hardware vsync: MDSS INTF1 vsync/TE interrupt drives the frame tick, then feed CoreAnimation real frame timestamps

| | |
|---|---|
| State | todo |
| Owner | unassigned |
| Branch | `task/DSP-08` (worktree `~/wt27/DSP-08`) |
| Priority | tier 2 of 4 |
| Value / complexity | 4/5 (frames latch on the panel's real edge instead of a predicted one; removes the drift-chasing code DSP-02/04/07 kept patching; step 2 lets CoreAnimation's frame clock phase-lock to the panel instead of free-running) / 4/5 |
| Phone use | heavy (`pa27 cycle` RAM boots, `pa27 trace --pace`, `transition-bench.py`, 10-min soaks) |
| Owner needed | no |
| Depends on | nothing |
| Related | DSP-02, DSP-04, DSP-07, KRN-07, FS-06 |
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
6. Once the IRQ tick is default: list (and in a later commit retire) the calibration code it makes dead
   (`measureFcPeriod`, `phaseFrameCount` drift paths, `fFcSmoothNs` republish) - keep `TimingElements` publishing.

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


