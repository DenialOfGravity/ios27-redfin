# GPU-33: Glass, icon and composite passes: same pixels, less GPU time

| | |
|---|---|
| State | paused |
| Owner | unassigned |
| Branch | `task/GPU-33` (worktree `~/wt27/GPU-33`) |
| Priority | - |
| Value / complexity | ?/5 / ?/5 |
| Phone use | none / light / heavy |
| Owner needed | no |
| Depends on | nothing |
| Related | - |
| Learnings | - (name the topics this task touches in backticks; `pa27 learnings` lists them, `pa27 learnings --task GPU-33` shows them) |
| Visual check | no (yes: screenshots / pixel checks are needed; AGENTS.md "Visual checks": UBWC scanout off while checking) |
| Kernel changes | commits on `task/GPU-33` in `xnu/src` |

## Problem

(what is wrong or missing, with the evidence)

## Goal

## Steps

1. 

## Done when

(say how each item is checked: human-verified = the owner confirmed it; verified (userland) = seen working from iOS;
verified (driver) = probe/sysctl/klog only. AGENTS.md "Verification levels")

## Stop and report if

## Result log
- 2026-12-23 12:57 GPU-33/claude [r27-gpu32-3 (AF98B793)]: read: hmetal L23 L24 L27 L51, ios16/gpu L30 L31. Done: framecap input records, repeats.py, hmetal build 10 min -> 80-155 s with the same host tests (464/18/230). Found 2.6 ms of 11-15 ms a frame repeated in App Library swipes (driver-level captures). No rendering change made; merged driver deb9a90a restored on the phone. Next: owner's go for pass reuse, then steps 2-5
- 2026-12-23 15:53 GPU-33/claude [r27-cpu01-2 (3F1DE764)]: HM_REUSE done on 396bca8d0f, waiting for the owner. verified (userland): check mode 1,740 + 1,502 repeats compared, 0 differing (pages, App Library, Control Center, Spotlight, app switcher; NOT a wallpaper change); screenshots reuse on vs off 0 px apart in App Library and Home. A/B in one process (r27-cpu01-2 3F1DE764): App Library swipes GPU 12.4 -> 10.8 ms a frame (2 runs), 2-vsync frames 51 -> 40 %; Control Center no change. Shader tuning: identical sums, no gain in captured scenes. Host 475 tests, 0 failed. On the phone now (temp): driver 396bca8d0f, env HM_REUSE=1, seed /var/local/hmetal/cache-seed-f9. next: OWNER ACTION hands-on, incl. changing the wallpaper; then default and merge
