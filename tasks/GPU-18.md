# GPU-18: Cut backboardd per-frame CPU cost (CA composition + HakiosMetal encode/PM4 recording) so frames reach the GPU inside the 11.1 ms budget

| | |
|---|---|
| State | paused |
| Owner | unassigned |
| Branch | `task/GPU-18` (worktree `~/wt27/GPU-18`) |
| Priority | tier 1 of 4 |
| Value / complexity | 5/5 (the largest stage of a hitching frame on iOS 27.3 after KRN-07: what a smoother UI now waits on) / 4/5 |
| Phone use | heavy (`pa27 trace`, `tsample` on backboardd, HakiosMetal `HM_TRACE` / `HM_PERF` runs, `transition-bench.py` A/B, hm cache recompiles) |
| Owner needed | no |
| Depends on | nothing |
| Related | KRN-07, DSP-07, DSP-08, GPU-09, USR-08 |
| Learnings | `hmetal`, `perf`, `display`, `tooling`, `surface` |
| Visual check | no (yes: screenshots / pixel checks are needed; AGENTS.md "Visual checks": UBWC scanout off while checking) |
| Kernel changes | mostly none (HakiosMetal / Mesa under `phone/hmetal`); `xnu/src` on `task/GPU-18` only if the cost turns out to be in the submit / surface path (`sweet_gpu.c`, `SweetSurface.cpp`) |

## Problem

KRN-07's stage analysis (trace `krn07-r135-clpc-1218-212438`, r27-135, AMP + SweetCLPC; perf L33) shows where a
hitching frame's time goes once placement and CPU frequency are settled:

- **backboardd wake → GPU submit: median 8.5 ms, p90 25 ms** of an 11.14 ms frame (largest gap in 120 of 416 frames).
  This is backboardd's display thread (`backboardd/1366` in that trace) composing the frame: CoreAnimation's render
  server walking the layer tree, plus HakiosMetal encoding it (Metal → Adreno PM4 recording, state setup, shader
  specialisation lookups) before the kernel submit. It already runs 85% on an A76 at the top frequency (2.4 GHz),
  so neither scheduling nor DCVS will shrink it.
- The second-largest gap, commit → backboardd wake (median 10.6 ms, CA's free-running timer), is DSP-08's.

DSP-07 saw the same stage (`V -> B` 8-11 ms, #1 largest gap 151x) and fixed what lay around it (GPU preemption,
vsync publish) but not the stage itself. On iOS 16, `ios16/gpu` L29 found HakiosMetal's PM4 recording at about 2x
the CA thread's encode time (HM_DEFER), and `ios16/gpu` L27 tied stutter to the number of full-screen passes CA
splits a frame into (~1.6 ms GPU each). `hmetal` L17: halving the longest IBs (scratch promote) did not move 3+v
hitches, so the CPU side is the lever that has not been measured on iOS 27.

## Goal

backboardd's CPU time per frame (wake → GPU submit) at or under ~5 ms median and under one vsync at p90 in
`transition-bench.py` / `pa27 trace --swipe round`, with hitch3+ and touch-active 4+v clearly below the KRN-07
baseline (r27-136: hitch3+ 21.8%, touch-active 4+v 5.7%).

## Steps

1. **Measure before changing anything.** On main (AMP + SweetCLPC), split backboardd's wake → submit into CA
   vs HakiosMetal vs kernel:
   - `tsample` on the backboardd display thread during `transition-bench` rounds, symbolicated with `ipsw dyld a2s`
     (`tsample-top.py` per image: QuartzCore / RenderBox / HakiosMetal / Mesa / libsystem / kernel).
   - HakiosMetal per-frame encode / record timing (`HM_PERF`, `HM_TRACE=2` with `HM_TRACE_DRAW_TS`, `hmetal` L8 / L15
     for env scoping): encoders, draws, passes, full-screen passes and PM4 bytes per frame, split on-time vs late.
   - Whether HM_DEFER-style deferred recording exists / is on in the iOS 27 HakiosMetal, and its thread placement.
   Record the breakdown as a learning before picking a fix.
2. **Pick the largest slice and cut it.** Candidates by where the time lands: HakiosMetal hot paths (state
   re-emission, descriptor / binding rebuilds per draw, PM4 recording, specialisation-cache lookups on the hot path,
   synchronous waits); pass structure (passes merged or kept in GMEM where CA splits them, `ios16/gmem`); CA-side
   work we cause (surface / IOSurface lookups, kernel calls per frame: count syscalls and Mach traps on the display
   thread). Deferring recording to another thread only helps if a second A76 is free: check against KRN-07's
   placement data (two A76s, three bursty UI threads).
3. Each change behind an `/var/local/hmetal/env` switch for a same-boot A/B (no reboot needed for HakiosMetal env
   changes once backboardd restarts; check `hmetal` L18 about cache recompiles before timing).
4. A/B 3 rounds each (`transition-bench.py`, percentages not counts: `tooling` L24), plus one `pa27 trace --swipe
   round` stage breakdown per candidate. Visual check after any rendering-path change (UBWC scanout off for the
   screenshots, back on for the benches).

## Done when

- **verified (userland):** backboardd wake → GPU submit median and p90 measurably down in the trace stage table,
  and transition-bench hitch3+ / touch-active 4+v down against the r27-136 baseline in same-session A/B.
- Breakdown of backboardd's per-frame CPU (step 1) recorded as a learning, whatever the fix.
- **human-verified:** owner confirms transitions feel smoother before any default change ships.
- No rendering regressions (screenshot checks of Home, Lock, Control Center, an app).

## Stop and report if

- The cost is inside QuartzCore / RenderBox itself (Apple code walking its own tree) with nothing on our side to cut:
  report the symbolicated profile; the next levers are then fewer layers / passes (CA env, Liquid Glass settings) or
  DSP-08's timing, not HakiosMetal.
- A change makes rendering wrong anywhere, or needs a full hm cache rebuild that cannot be seeded on the host.

## Result log
- 2026-12-18 22:15 GPU-18/claude [r27-136 (DE49B736)]: step 1 measured on r27-136 (verified userland, trace + tsample): bb CPU start->submit 5.5/12.3 ms (the 8.5 ms stage was a sweet-trace pairing artefact, fixed + merged main b3c54fa); touch frames: GPU-only over 17%, both 22%, CPU-only 3.7% -> backboardd CPU is not the hitch lever; GPU time and CA tick (DSP-08) are. Read: hmetal L1-27, perf L30-33, display L10-11, tooling L24-25, surface L1-2, ios16/gpu L27/29/33. Next: owner decides re-scope (GPU per-frame time or DSP-08 first)
