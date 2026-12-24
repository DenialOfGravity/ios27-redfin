# KRN-16: Boot shim: fast payload loading, its log readable in iOS, and our own boot screen

| | |
|---|---|
| State | blocked |
| Owner | KRN-16/claude |
| Branch | `task/KRN-16` (worktree `~/wt27/KRN-16`) |
| Priority | - |
| Value / complexity | ?/5 / ?/5 |
| Phone use | none / light / heavy |
| Owner needed | no |
| Depends on | nothing |
| Related | - |
| Learnings | - (name the topics this task touches in backticks; `pa27 learnings` lists them, `pa27 learnings --task KRN-16` shows them) |
| Visual check | no (yes: screenshots / pixel checks are needed; AGENTS.md "Visual checks": UBWC scanout off while checking) |
| Kernel changes | commits on `task/KRN-16` in `xnu/src` |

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
- 2026-12-24 15:32 KRN-16/claude [r27-krn15-2 (502B0704)]: Host part done, nothing booted yet (ebb3a55). Learnings read: --grep shim, boot, pmem, ios16/boot; none described the shim's loading time. Built: shim + xnu task_KRN-16-ebb3a55ae0, image r27-krn16-1 (MKIMAGE_SHIM). Checked on the PC: copy_wide 1040 cases, the image's payload found by its trailer and copied right from a 3 mod 8 offset, boot screen rendered from shim/bootscreen.c. Next: wait for KRN-15's lease, RAM-boot r27-krn16-1, read kern.sweet_shimlog(_times), compare the banner time with ~46.0 s
- 2026-12-24 15:42 KRN-16/claude [r27-krn16-2 (30D32658)]: Steps 1-4 work on r27-krn16-2 (30D32658, main a846e51 merged in, shim ebb3a55), 2 of 2 boots. verified (driver): shim 816 ms in both, 727 ms of it the copy; kernel banner 21.6 s after reset, was ~46 s. verified (userland), boot 1: Home Screen by pa27 ui, nettest HTTP 200, no new panic/CRASH lines up to 142 s uptime; SSH 31 s after fastboot returned on boot 2, was 54-55 s. Not checked: smoke past 142 s, touch, Volume Up, the error screen, the byte-search fallback. Left on the phone: r27-krn16-2 RAM-booted (undo: boot another image). OWNER ACTION: watch one boot, then one with Volume Up held. Next: owner look, smoke, merge; fish in XNU (step 5)
