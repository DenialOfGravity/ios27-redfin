# SYS-08: Cut keyboard and touch sound/haptic latency (ADSP queue, amp wake/fade-in, SE9 I2C, CLPC audio/InputUI placement)

| | |
|---|---|
| State | doing |
| Owner | SYS-08/antigravity |
| Branch | `task/SYS-08` (worktree `~/wt27/SYS-08`) |
| Priority | - |
| Value / complexity | ?/5 / ?/5 |
| Phone use | none / light / heavy |
| Owner needed | no |
| Depends on | nothing |
| Related | - |
| Learnings | - (name the topics this task touches in backticks; `pa27 learnings` lists them, `pa27 learnings --task SYS-08` shows them) |
| Visual check | no (yes: screenshots / pixel checks are needed; AGENTS.md "Visual checks": UBWC scanout off while checking) |
| Kernel changes | commits on `task/SYS-08` in `xnu/src` |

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
- 2026-12-26 13:08 SYS-08/antigravity [r27-staged-1 (F6541C6D)]: read learnings (audio L1, hid L1, display L24/L28, ios16/audio L1/L2/L4); diagnosed 160 ms ADSP queue + 682 ms idle_pause silence backlog + 98 ms cold amp wake/fade-in + 100 kHz shared SE9 I2C; committed initial kernel fixes on task/SYS-08; next: build and RAM-boot
- 2026-12-26 13:16 SYS-08/antigravity [r27-sys08-2 (651B7BE2)]: r27-sys08-2 (task/SYS-08 54537be) RAM-booted verified (panic 0, CRASH 0, merge-check ok) and left running for owner hands-on keyboard feel/sound/haptic check; driver+userland verified: 256x3 (16 ms) ADSP periods 0 underflows/0 short reads under 91-100% CPU, idle_pause silence backlog eliminated, Speaker::startIO pre-warm + CS35L41 HW soft-ramp cut amp ON 99->14 ms and OFF 29->9 ms, SE9 400 kHz + direct DRV2624 writes cut haptic drive 2-><0.5 ms, CLPC uitypes=0x9e places audiomxd Audio IO workgroups on P; undo: boot r27-staged-1 or revert via kern.sweet_snd_frames/periods/fade_ms/quiet_ms, kern.sweet_se9_khz, kern.sweet_clpc_uitypes
