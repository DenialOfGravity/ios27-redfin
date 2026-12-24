# USB-02: USB networking on a normal start from the flashed slot

| | |
|---|---|
| State | doing |
| Owner | USB-02/claude |
| Branch | `task/USB-02` (worktree `~/wt27/USB-02`) |
| Priority | - |
| Value / complexity | ?/5 / ?/5 |
| Phone use | none / light / heavy |
| Owner needed | no |
| Depends on | nothing |
| Related | - |
| Learnings | - (name the topics this task touches in backticks; `pa27 learnings` lists them, `pa27 learnings --task USB-02` shows them) |
| Visual check | no (yes: screenshots / pixel checks are needed; AGENTS.md "Visual checks": UBWC scanout off while checking) |
| Kernel changes | commits on `task/USB-02` in `xnu/src` |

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
- 2026-12-24 17:05 USB-02/claude [r27-usb02-1 (F2870873)]: Learnings read: usb L1-L7, ios16/usb L2-L4, tooling L52. Fix (06648a70): sweet_usb_probe takes the cold-boot path when ABL left GDSC and clocks on but GEVNTADR and DEVTEN are 0. verified on r27-usb02-1c (sweetusb=3 forces the same path after a fastboot boot): host enumerates, ping 1 ms, 16 MB/s down, to-fastboot over that USB works. r27-usb02-1 (sweetusb=2) RAM-booted: warm path unchanged. Unchecked: the untouched-controller detection on a real start from the flashed slot. Also: pa27 start makes the worktree. OWNER ACTION: pa27 approve flash-boot r27-usb02-1, then flash, check USB, merge.
