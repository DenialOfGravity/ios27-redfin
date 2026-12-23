# GPU-32: Performance and Metal driver audit: unmeasured limits (memory bus, kernel_task, memory pressure, driver CPU), new tooling, fix plan

| | |
|---|---|
| State | paused |
| Owner | unassigned |
| Branch | `task/GPU-32` (worktree `~/wt27/GPU-32`) |
| Priority | - |
| Value / complexity | ?/5 / ?/5 |
| Phone use | none / light / heavy |
| Owner needed | no |
| Depends on | nothing |
| Related | - |
| Learnings | - (name the topics this task touches in backticks; `pa27 learnings` lists them, `pa27 learnings --task GPU-32` shows them) |
| Visual check | no (yes: screenshots / pixel checks are needed; AGENTS.md "Visual checks": UBWC scanout off while checking) |
| Kernel changes | commits on `task/GPU-32` in `xnu/src` |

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
- 2026-12-23 07:58 GPU-32/claude [r27-gpu32-3 (AF98B793)]: done: apfs run search, GPU wake 300->30 ms, lean kernel config, PMU + memlat tools, bench display-state fix; plan in tasks/GPU-32.md. Read learnings perf L1-L43, hmetal L1-L49, display L1-L28, apfs L1-L6. Levels: apfs + syscall verified (userland), GPU wake verified (driver) + bench; no frame-pacing gain claimed. r27-gpu32-3 (AF98B793) is RAM-running, no panic/CRASH. No userland changes. / next: owner frees disk (dsc-alt 6 GB), Wi-Fi check (never joined, same on base), hands-on, then merge
- 2026-12-23 08:10 GPU-32/claude [r27-gpu32-3 (AF98B793)]: done: kernel_task 96% snaps explained (system sleep flapping, 98 of 122 wakes from USB; 2.0% when awake and idle, verified driver level); next: owner frees disk, Wi-Fi smoke, hands-on, merge
