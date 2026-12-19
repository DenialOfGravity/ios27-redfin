# DSP-19: Fix iOS 27.3 display brightness slider and Auto-Brightness (CoreBrightness 16.16 nits properties & retire sweetblmin=512)

| | |
|---|---|
| State | doing |
| Owner | DSP-19/gemini |
| Branch | `task/DSP-19` (worktree `~/wt27/DSP-19`) |
| Priority | - |
| Value / complexity | ?/5 / ?/5 |
| Phone use | none / light / heavy |
| Owner needed | no |
| Depends on | nothing |
| Related | - |
| Learnings | - (name the topics this task touches in backticks; `pa27 learnings` lists them, `pa27 learnings --task DSP-19` shows them) |
| Visual check | no (yes: screenshots / pixel checks are needed; AGENTS.md "Visual checks": UBWC scanout off while checking) |
| Kernel changes | commits on `task/DSP-19` in `xnu/src` |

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
- 2026-12-19 03:11 DSP-19/gemini [r27-148 (5B97438C)]: starting: read learnings display L2, ios16/display L27 (plus ios-redfin SEN-01); verified CoreBrightness _DisplayCreateWithCapabilitiesAndID loads user-accessible-max-nits and digital-dimming-min-nits via CBIORegistryParser::loadFixedFloat (16.16 fixed-point), collapsing 500/2 to 0.007629/0.000031 nits; patched SweetFramebuffer.cpp on task/DSP-19 and started xnu build; next: RAM-boot r27-149 and test slider + Auto-Brightness with kern.sweet_bl_min=4
