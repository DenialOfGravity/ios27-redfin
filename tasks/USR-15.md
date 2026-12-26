# USR-15: Fix multi-tile (>512px) HEIC grid distortion in AppleM2ScalerCSCDriver

| | |
|---|---|
| State | doing |
| Owner | USR-15/gemini |
| Branch | `task/USR-15` (worktree `~/wt27/USR-15`) |
| Priority | - |
| Value / complexity | ?/5 / ?/5 |
| Phone use | none / light / heavy |
| Owner needed | no |
| Depends on | nothing |
| Related | - |
| Learnings | - (name the topics this task touches in backticks; `pa27 learnings` lists them, `pa27 learnings --task USR-15` shows them) |
| Visual check | no (yes: screenshots / pixel checks are needed; AGENTS.md "Visual checks": UBWC scanout off while checking) |
| Kernel changes | commits on `task/USR-15` in `xnu/src` |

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
- 2026-12-26 04:38 USR-15/gemini [r27-usr13-p1 (CC32A0DE)]: Starting USR-15 (multi-tile >512px HEIC distortion in AppleM2ScalerCSCDriver). Read learnings: display L37 L38, surface L9, userland L75, ios16/display L5 L7. Confirmed root cause on 24C69 IOSurfaceAccelerator via zword: TransformSurfaceData expanded to 0x1b0 (+8B dstRect shift to +0x60..+0x6c, alpha/border/writeOnly shifted to +0xa8..+0xd2, WriteOnlyMode bit 49) and IOSurfaceAcceleratorCreate/SetProperty call sel 10 (0xa, 0x18B) logging 'Failed to set client property for: AppleM2ScalerCSCDriver' when unsupported; task/SYS-04 already had e682ba3a/a52fbe4/787d843 unmerged from main. Next: reproduce before-fix multi-tile HEIC PNG + oslog/klog on r27-usr13-p1, audit full SweetM2Scaler.cpp tile path, build & verify.
