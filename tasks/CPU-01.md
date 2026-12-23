# CPU-01: CPU performance audit: where cycles, stalls and wakeups go; fix plan

| | |
|---|---|
| State | paused |
| Owner | unassigned |
| Branch | `task/CPU-01` (worktree `~/wt27/CPU-01`) |
| Priority | - |
| Value / complexity | ?/5 / ?/5 |
| Phone use | none / light / heavy |
| Owner needed | no |
| Depends on | nothing |
| Related | - |
| Learnings | - (name the topics this task touches in backticks; `pa27 learnings` lists them, `pa27 learnings --task CPU-01` shows them) |
| Visual check | no (yes: screenshots / pixel checks are needed; AGENTS.md "Visual checks": UBWC scanout off while checking) |
| Kernel changes | commits on `task/CPU-01` in `xnu/src` |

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
- 2026-12-23 12:51 CPU-01/claude-cpu [r27-gpu32-3 (AF98B793)]: done: CPU audit, findings and plan in tasks/CPU-01.md. Read learnings perf L1-L51, apfs L1-L8, power L1-L5, tooling (part). Verified (driver/trace level): APFS committer walk 7-21 % of an A55, SpringBoard commits 21 contexts per transaction, A76 collapse exit 0.7 ms but no effect on Home pacing or touch latency. Ready, NOT booted: kernel task_CPU-01-97a818b70b with kern.apfs_push_mode (default 0 = as before). No userland changes, no reboot, temp sysctls reverted. / next: owner agrees a boot; mode 2, read kern.apfs_push_stats missed
