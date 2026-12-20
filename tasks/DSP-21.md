# DSP-21: Align hardware button bezel animations with Pixel 5 right-edge buttons

| | |
|---|---|
| State | doing |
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
