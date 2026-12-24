# GPU-42: Fancy default wallpaper flashes in places at random

| | |
|---|---|
| State | done |
| Owner | GPU-42/claude |
| Branch | `task/GPU-42` (worktree `~/wt27/GPU-42`) |
| Priority | - |
| Value / complexity | ?/5 / ?/5 |
| Phone use | heavy |
| Owner needed | yes: when and where it flashes, and the final look |
| Depends on | nothing |
| Related | GPU-22, GPU-33 |
| Learnings | `hmetal`, `perf` (name the topics this task touches in backticks; `pa27 learnings` lists them, `pa27 learnings --task GPU-42` shows them) |
| Visual check | yes (yes: screenshots / pixel checks are needed; AGENTS.md "Visual checks": UBWC scanout off while checking) |
| Kernel changes | commits on `task/GPU-42` in `xnu/src` |

## Problem

Owner, 2026-12-23: with the fancy default wallpaper (not the solid colour one) the wallpaper flashes a bit in places,
typically at random. **Not a regression of GPU-33's pass reuse** (`HM_REUSE`): it was there before. Not reproduced or
captured by an agent yet, and the cause is not known.

## Goal

The default wallpaper is steady: no part of it flashes, at rest or while swiping.

## Steps

1. Find which process draws this wallpaper now (`hm-passes`, `pa27 learnings hmetal`). MercuryPosterExtension (GPU-22,
   3D Celosia) is a guess: it has its own lines in `/var/local/hmetal/env` (`HM_MSAA_FALLBACK=2`, `HM_UBWC_RT=1`,
   `HM_RT_CACHE=32`, `HM_GMEM=0`).
2. Catch it: ask the owner when and where it flashes (lock screen, Home, while waking, while swiping), then repeated
   screenshots or a frame capture (`pa27 framecap`) of a flash. A screenshot that never shows it points at scanout.
3. Bisect with switches, one at a time: `HM_REUSE=0` (to confirm the owner's word), the poster's `HM_UBWC_RT`,
   `HM_MSAA_FALLBACK`, `HM_RT_CACHE`; then backboardd's `HM_UBWC_RT`, `HM_CULL`, `HM_BARRIER_LIGHT`, `HM_FETCH_LIGHT`,
   `HM_CLEAR_DCE`; UBWC scanout.
4. Fix the cause in the driver or kernel. No change to iOS files.

## Done when

(say how each item is checked: human-verified = the owner confirmed it; verified (userland) = seen working from iOS;
verified (driver) = probe/sysctl/klog only. AGENTS.md "Verification levels")

The owner uses the default wallpaper for a day and sees no flash (human-verified).

## Stop and report if

- a fix needs a change to iOS userland

## Result log
- 2026-12-24 04:50 GPU-42/claude [r27-gpu42-3 (03675C14)]: Cause found and fixed, not merged: waits for the owner's look. Flash: backboardd (GPU ring 0) sampled the wallpaper while MercuryPosterExtension (ring 1) was still drawing it; pictures show black and missing petals. Kernel: kern.sweet_gpu_xring 2 holds the job, surface fences per ring; driver bf7cfd2bbf: posters wait for their own drawing. Verified (userland) with scapburst on lock/wake: fix off 4 flashes in 65 s, on 0 in 65 s. Owner on r27-gpu42-1: no flickers or broken petals, but the light shifts about 1 s after wake = wallpaper throttle (3 steps, 540 ms apart), now 37-43 frames per wake. Running r27-gpu42-3 (RAM) + driver as temp override. Boots: 1 of 5 wedged at 48 s (CPU 1+3, known, stability L2), 1 reset before the log started, cause unknown. Read hmetal L2 L53, perf L6 L23 L27, ios16/stability L2. Next: owner check of the light after wake and return to Home, then merge
- 2026-12-24 05:00 GPU-42/claude [r27-gpu42-3 (03675C14)]: merged: task/GPU-42 as 82aa97d. human-verified: owner on r27-gpu42-1 'no flickers or broken petal', then 'lgtm' to the summary of r27-gpu42-3 (light after wake, swipes). r27-gpu42-3 runs from RAM (boot slot untouched), driver bf7cfd2bbf is in the manifest and on the phone. Open: one reset during boot of r27-gpu42-2 left no log, cause unknown; TWRP image is now in the data folder for the next one
