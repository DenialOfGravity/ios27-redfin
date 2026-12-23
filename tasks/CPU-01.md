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
- 2026-12-23 13:42 CPU-01/claude [r27-cpu01-2 (3F1DE764)]: file system trial on r27-cpu01-2 (3F1DE764), task/CPU-01 7a2e579 plus the pa27 awake commit (also on main). verified (driver): push mode 2 missed 0 over 83 walks; mode 1 walk 245 -> 78 ms; new kern.apfs_fsync_mode (default 0): 1 = fsync without a commit as stock APFS, commits 261/198 -> 7/7 per leg; 60 rewritten files intact after a reset with both on; Home paging pacing equal (2v 11.8 -> 10.3 %, 3+v 2.3 -> 2.0 %). One of three boots of r27-cpu01-2 dropped to fastboot before netlog, cause unknown (no TWRP image here, so no log); the same image booted before and after. Stock commit rules and the SpringBoard message cost are in learnings apfs, springboard. Next: owner decides on push 1 + fsync 1 as defaults; find the early boot drop
