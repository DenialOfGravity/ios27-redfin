# DSP-21: Align hardware button bezel animations with Pixel 5 right-edge buttons

| | |
|---|---|
| State | done |
| Owner | DSP-21/antigravity |
| Branch | `task/DSP-21` (worktree `~/wt27/DSP-21`) |
| Priority | - |
| Value / complexity | ?/5 / ?/5 |
| Phone use | none / light / heavy |
| Owner needed | no |
| Depends on | nothing |
| Related | - |
| Learnings | - (name the topics this task touches in backticks; `pa27 learnings` lists them, `pa27 learnings --task DSP-21` shows them) |
| Visual check | no (yes: screenshots / pixel checks are needed; AGENTS.md "Visual checks": UBWC scanout off while checking) |
| Kernel changes | commits on `task/DSP-21` in `xnu/src` |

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
- 2026-12-20 14:21 DSP-21/antigravity [rtr-0015 (02CCE120)]: Read: none relevant (display/springboard/tooling searched for ButtonRects/button-location/MKIMAGE_ADT). Added 24-byte <6I Pixel 5 right-edge button-location helper to tools/mkadt.py (--pixel5-buttons) and tools/agent/mkimage.py (MKIMAGE_ADT_BUTTONS), committed on task/DSP-21 (edbe40c). Built r27-dsp21 (sha256 a51d4d1c) based on rtr-0014 and verified exact ADT bytes inside payload (/product/*-button-location 24B edge=1, /buttons/opposed-power-vol-buttons=0). Waiting for SYS-06 active train boot rtr-0015 to clear before RAM-booting r27-dsp21.
- 2026-12-20 14:22 DSP-21/antigravity [rtr-0015 (02CCE120)]: Confirmed live MG baseline on rtr-0015 via mgask: VolumeUp (x=0.0, y=0.20594, h=0.08189), VolumeDown (x=0.0, y=0.30625, h=0.08189), UserIntentPhysicalButton (x=1.0, y=0.23505, h=0.12399) — exact bit-for-bit match to D421AP ADT. Image r27-dsp21 (sha256 a51d4d1c, built on rtr-0014 with MKIMAGE_ADT_BUTTONS=1) is ready, not yet booted because SYS-05/SYS-06/KRN-13 are actively on rtr-0015 (11s idle).
- 2026-12-20 14:59 DSP-21/antigravity [r27-dsp21b (C2BA1911)]: Rebased task/DSP-21 onto main e31b71d (a53d6da), built r27-dsp21b on rtr-0018 (sha256 76ca1c8d), RAM-booted verified (kern.uuid C2BA1911, uptime 179s, panic 0, CRASH 0). Verified 24B edge=1 ADT props in IODeviceTree. Rotated MobileGestalt cache (backup .pre-dsp21) and respawned SpringBoard (PID 29->554); regenerated plist preserves x=1.0 for all three keys: Power [0.309..0.371], VolUp [0.429..0.505], VolDown [0.509..0.585]. Ready for owner hands-on visual check of right-edge animations vs physical Pixel 5 buttons (and fine-tuning offsets/lengths if needed).
- 2026-12-20 15:07 DSP-21/antigravity [r27-dsp21c (C2BA1911)]: Shifted Pixel 5 button coords up from r27-dsp21b rail photo (be6da49 on task/DSP-21), rebuilt r27-dsp21c on rtr-0018 (sha256 48d0ec49), cleared MobileGestalt cache pre-reboot, RAM-booted verified (kern.uuid C2BA1911, panic 0, CRASH 0). Cache regenerated on first boot; live mgask confirms all three right-edge (x=1.0): Power [0.209..0.292], VolUp [0.373..0.449], VolDown [0.452..0.528]. Ready for owner visual check.
- 2026-12-20 15:09 DSP-21/antigravity [r27-dsp21c (C2BA1911)]: merged: task/DSP-21 (be6da49) into main (1697660); 24-byte edge=1 Pixel 5 button ADT helper (Power [0.209..0.292], VolUp [0.373..0.449], VolDown [0.452..0.528], opposed=0). Booted r27-dsp21c on rtr-0018 (kern.uuid C2BA1911, panic 0, CRASH 0); verified (userland) via mgask after MG cache regen; human-verified by owner ('all good').
