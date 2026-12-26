# DSP-18: Per-frame timestamps to CoreAnimation: bring back frame info (Presentation_time) once it helps pacing

| | |
|---|---|
| State | paused |
| Owner | unassigned |
| Branch | `task/DSP-18` (worktree `~/wt27/DSP-18`) |
| Priority | tier 3 of 4 (future improvement / optimisation: the mechanism is built and merged, only off by default) |
| Value / complexity | 3/5 (CoreAnimation's frame clock phase-locked to the panel instead of free-running on the published rate; could cut 2v/3v hitches if CA's pacing stops penalising it) / 3/5 (mostly reverse engineering CA's response, then live A/B; no new kernel plumbing) |
| Phone use | heavy (`transition-bench.py` A/B, `pa27 trace --swipe round`) |
| Owner needed | no (a hands-on feel check before turning sends on by default) |
| Depends on | DSP-08 (done: IRQ vsync tick default on; frame-info plumbing merged in main 6fa93b8) |
| Related | DSP-08, DSP-07, GPU-18, GPU-26, GPU-47, `docs/gpu-driver-audit-2026-12.md` |
| Learnings | `display` (L10, L14, L15), `perf`, `tooling` |
| Visual check | no |
| Kernel changes | commits on `task/DSP-18` in `xnu/src` (`iokit/Kernel/arm/SweetFramebuffer.cpp`: `AppleCLCD::frameInfo`, IOMFB sel 73/74; `bsd/dev/sweet_fb_sysctl.c`) |

## Problem

> **2026-12-25 audit note (`docs/gpu-driver-audit-2026-12.md`):** This task predates `GPU-26` (`cf01e2e`, `display` L28), which enabled `kern.sweet_frame_info = 51` and `kern.sweet_frame_info_shift_us = 2500` by default in `SweetFramebuffer.cpp:3934-3936` paired with `backboardd:CA_DISABLE_THROTTLE=1` (`OPT[216]`). However, `state/redfin.toml:644-712` drifted and omitted `CA_DISABLE_THROTTLE=1` (causing `hitch3+` / `4+v` regressions). **`GPU-47` now tracks restoring `CA_DISABLE_THROTTLE=1` in `state/redfin.toml` and re-verifying pacing** — re-check whether `DSP-18` should be closed once `GPU-47` lands.

DSP-08 step 5 built per-frame timestamps for CoreAnimation, and they work mechanically. They stay **off by default**
because CA paced animations worse with them, not because they are broken. They can come back once that is
understood.

What exists (main, see display L14):
- IOMFB sel 74 offers CA's 9 frame-info keys (mode 0, async notification). backboardd then registers notification
  type 3 and enables mask 0x1ff through sel 73.
- With `kern.sweet_frame_info` bit 2, each direct-scanout latch sends `[mask 1, swap id, Presentation_time]`.
  Presentation_time is the panel TE edge, derived from the DSP-08 IRQ. CA's `frame_info_callback` passes it to
  `IOMFBDisplay::add_timing`.
- Live knobs, no reboot needed: `kern.sweet_frame_info` (default 1 = keys offered, no sends; 3 = sends; 7 = sends
  with TE = the first TE after the flush) and `kern.sweet_frame_info_shift_us` (a signed phase offset). The
  `SWEET FINFO 5s` klog line counts what was sent.

What was measured (display L15, r27-142/143):
- **The phase locks (verified userland):** CA 0x000 (the CADisplayTimer fire) sits flat ~0.5 ms after the kernel
  tick for 15 s. With sends off it sweeps ~0.1 ms/s.
- **Pacing gets worse:** transition-bench hitch3+ ~28% with sends (8 runs) vs ~23% off (4 runs), and 4+v ~10% vs ~7%.
  This held at every phase shift tried (0, 2.5, 5.57 and 8 ms). It also held with Presentation_time one frame
  earlier (11140 µs), which makes CA see its 3-period frames as on time.
- So neither the lock phase nor CA's late flag (kdebug 0x31ca01e0, trace `CA 0x078`) alone explains the cost.

## Goal

Find what CA does differently once frame info arrives. Then turn sends on by default only if transition-bench is
equal or better than with sends off and the owner feels no regression. If no way exists, record why as a learning
and close.

## Steps

1. Read display L10, L14, L15 and DSP-08's result log. Reproduce the A/B on the current image (IRQ tick default on):
   `kern.sweet_frame_info` 1 vs 3, `transition-bench.py --rounds 3`, interleaved, at least 2x each. Hold a perf
   lease and set the knob back to 1 when done. Watch for the stale "left at N" message from `pa27 revert` (tooling).
2. Reverse engineer what `CA::WindowServer::IOMFBServer::frame_info_callback` (QuartzCore 24C69 0x184342cc0) does
   per frame beyond `add_timing`: `forward_frame_info_callback`, `collect_gpu_data`, `set_throttle_reason` /
   `update_throttle`, and the late path (stack slot `sp+0xdc`). Also how `timing_reference` / `timer_callback` use
   add_timing's frame count and mean period. Does CA throttle the frame rate, or deepen its pipeline, once it has
   feedback?
3. Compare traces 1 vs 3 per frame (`tools/agent/prof/bb-frame.py`): CA start → submit, idle before frame start,
   which frames turn 2v/3v. Is the cost CPU on backboardd's render thread (the callback's own work) or scheduling
   (when CA starts frames)?
4. Try the cheap variants the findings suggest, for example:
   - send the other keys CA reads (`Requested_presentation`, `Last_Fence_or_Event_Time`);
   - send only every Nth frame (enough for the phase lock, less per-frame work);
   - a Presentation_time that never trips the late path;
   - delivery mode 1 (IOSharedDataQueue) instead of async notifications.
5. If a variant is equal or better: soak it, get the owner's hands-on check, and only then make it the default.

## Done when

- **verified (userland):** with sends on, transition-bench hitch3+ and 4+v are equal or better than with sends off
  (at least 2x3 rounds each, same boot), and the CADisplayTimer phase stays locked (perfetto `CA 0x000` vs `VSYNC`).
- **human-verified:** the owner confirms scrolling and transitions feel no worse (better) with sends on, before the
  default changes.
- Or: a learning that explains why CA paces worse with frame info on this port and what it would take, and the
  task closes with sends still off.

## Stop and report if

- Every variant still costs pacing after step 2's findings have been tried: record the mechanism and close.
- A fix would need changing QuartzCore/backboardd behaviour outside what the kernel can feed (say so; don't patch
  Apple binaries).

## Result log
- 2026-12-26 12:27 DSP-18/antigravity [r27-staged-1 (F6541C6D)]: landed kernel seqlock + reqT shift + opt-in bits 256/512 (TE-PLL + req=pres) on main (1d91c32) and completed 24C69 QuartzCore RE (~/redfin27-work/re/quartzcore/ANALYSIS.md). verified (driver) on r27-staged-1: kern.sweet_frame_info 51->819->51 clean at 90 Hz. Remaining: transition-bench.py A/B to decide default.
