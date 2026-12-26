# CPU-01: CPU performance audit: where cycles, stalls and wakeups go; fix plan

| | |
|---|---|
| State | done |
| Owner | unassigned |
| Branch | `task/CPU-01` (worktree `~/wt27/CPU-01`) |
| Priority | - |
| Value / complexity | ?/5 / ?/5 |
| Phone use | light |
| Owner needed | yes: which plan rows to do, and a boot of the ready kernel |
| Depends on | nothing |
| Related | GPU-32, GPU-33 |
| Learnings | `perf`, `apfs`, `tooling`, `power` (name the topics this task touches in backticks; `pa27 learnings` lists them, `pa27 learnings --task CPU-01` shows them) |
| Visual check | no (yes: screenshots / pixel checks are needed; AGENTS.md "Visual checks": UBWC scanout off while checking) |
| Kernel changes | commits on `task/CPU-01` in `xnu/src` |

## Problem

GPU-32 left the CPU side open: where CPU time, wakeups and scheduling latency go. Measured on r27-gpu32-3 (AF98B793),
2026-12-23, display on. Traces are `logs/traces/cpu01-*`. HakiosMetal changed from GPU-32's to GPU-33's build at 12:46:
only `cpu01-idle2` ran on the newer one.

## Goal

A ranked, evidenced plan; small, safe fixes on the branch.

## Findings, ranked

| # | Finding | Numbers | Level |
|---|---|---|---|
| 1 | The APFS committer (`rw_push_cb`) looks at every resident page of every file with a vnode, about once a second while anything is dirty | kernel_task/260: 21.0 % of a core (A55) while paging Home, 10.5 % of the 33 % total busy on a quiet Home screen, 7.3 % in the first idle trace; mostly on CPU0/1, and CPU0 takes nearly all device interrupts | observed (trace + interrupted PCs) |
| 2 | SpringBoard commits all 21 of its CAContexts in nearly every transaction (631 of 669), mostly 36-64 byte messages | 13,667 messages in 6 s (~39 per displayed frame); 380 ms of SpringBoard's main thread and 263 ms of backboardd's render-server thread in 6 s, tracing cost included | observed; whether a stock iPhone does the same is not known |
| 3 | A collapsed A76 (`kern.sweet_idle` 2) starts a woken thread late | idle >= 2 ms: median 0.71-0.77 ms on a quiet Home screen, p90 up to 0.86. Paging Home, UI threads' summed wait 143 ms/s against 24 with `sweet_idle` 0 (one trace each) | observed; **no visible effect**, see below |
| 4 | backboardd while paging: 353 ms/s of CPU | display thread 40 %, `hakios.metal.defer` 21 % (70 % of it inside `_drawCommon`), render-server 10 % (57 % of it kernel) | observed (2000 Hz sampler, 8 s, fast swipes) |

## Fixed / ready

- **Ready to boot, not booted:** kernel `builds/xnu/task_CPU-01-97a818b70b` (97a818b): `kern.apfs_push_mode`. 0 (default) = as
  before, 1 = skip files known clean, 2 = walk all and count what 1 would have missed (`kern.apfs_push_stats`). It
  compiles and the diff audit passes; nothing about it has run on the phone, so there is no before/after.
  Known gap: an asynchronous pageout that fails after `VNOP_PAGEOUT` returned does not mark the file dirty again.
- `wake-top.sh` called an undefined `pa` and could not read the phone: fixed.
- New tools: `wake-lat.py` (wake cost by how long the core had been idle), `irq-pc.py` (kernel thread profile from
  interrupted PCs), `leg-ab.py` (interleaved sysctl A/B on Home).

## Measured and ruled out

- Core collapse as a cause of late frames or slow touch, on Home paging. ABBA, `sweet_idle` 2 against 0: 2-vsync share 23.1 / 24.7 %
  (legs 16.7-30.3 %) and 14.3 / 15.4 %; touch->latch 46.0 / 45.8 ms. One more run (touch->latch 64.3 / 27.4 ms) had uneven
  gesture pacing and disagreed with itself (medians 20-92 ms), so it is not used. Not tested: app scrolling, app launch.
- UI threads on the wrong cores: the main and display threads ran 100 % on CPU6/7. SpringBoard's 2638 preemptions in 6 s are
  mostly backboardd's render-server thread, woken by SpringBoard's own messages (finding 2).
- CNTVCT traps (tb24) in backboardd: nearly all its kernel samples enter from one library's syscall stubs (inferred
  libsystem_kernel from the address range); at most ~1 % come from QuartzCore. Other processes were not checked.
- `launchd` at 13-16 % in a snapshot: a burst of about one sample every 30 s, 1.3 % on average over the boot. Cause not looked for.

## Plan

| Pri | Step | Expected | Risk | How to verify |
|---|---|---|---|---|
| P1 | Boot the ready kernel with mode 2 for a day of use, then mode 1 if `missed` stays 0 | most of finding 1 back (10-20 % of an A55) | data integrity: a missed file means stale data after a crash. Mode 2 itself writes as today | `missed 0`; dirtyprobe; a forced-reboot test with file hashes before mode 1 becomes a default |
| P2 | Find out why SpringBoard's transactions touch all 21 contexts (QuartzCore `CA::Transaction::commit`; the saved decompile is gone from `re/quartzcore`) | up to ~640 ms per 6 s of paging | may be stock behaviour, then only the IPC path is ours | messages per frame in a trace |
| P2 | Shorten `_drawCommon` / `CommandBuffer::draw` in HakiosMetal (GPU-33's files: coordinate) | part of 74 ms/s | low | sampler, same swipes |
| P3 | Repeat the `sweet_idle` A/B on app scrolling and launch; only if it helps, keep CPU6/7 in WFI while frames flow | unknown | idle power | `leg-ab.py` with another scene |
| P3 | The commit age (1 s) as a sysctl: 5 s would cut the walk about five times | as P1, cheaper | more unsynced data lost in a crash: owner decision | trace |

## Not covered

Display-off idle, lock contention by lock (`hw_lck_ticket_contended` is 5 % of backboardd's kernel samples; which lock is
unknown), page faults and the compressor, cpufreq ramp at touch, DDR votes, the 100-250 MB lost per boot, Wi-Fi scan cost
beyond wifid's CPU (~2.6 % of a core in the quiet trace).

## Pitfalls hit

- The first five paging traces (`cpu01-pg-*`) measured Camera: a left swipe on the Lock Screen opens it. Not used for Home.
- `pa27 swipe` starts ssh, dash and sctl on the phone per gesture; `leg-ab.py` pokes the kernel command server instead.
- A lease refusal did not stop a chained command. The job was killed before its sampler reached the phone. A few light reads
  (a2s lookups, one 0.9 MB pmem read, klog and sysctl reads) ran without the lease.

## Done when

- [x] ranked findings with evidence
- [ ] ready kernel booted and `missed` read
- [ ] owner picks plan rows

## Stop and report if

`kern.apfs_push_stats` shows missed > 0 (mode 2): go back to mode 0.

## Result log
- 2026-12-23 12:51 CPU-01/claude-cpu [r27-gpu32-3 (AF98B793)]: done: CPU audit, findings and plan in tasks/CPU-01.md. Read learnings perf L1-L51, apfs L1-L8, power L1-L5, tooling (part). Verified (driver/trace level): APFS committer walk 7-21 % of an A55, SpringBoard commits 21 contexts per transaction, A76 collapse exit 0.7 ms but no effect on Home pacing or touch latency. Ready, NOT booted: kernel task_CPU-01-97a818b70b with kern.apfs_push_mode (default 0 = as before). No userland changes, no reboot, temp sysctls reverted. / next: owner agrees a boot; mode 2, read kern.apfs_push_stats missed
- 2026-12-23 13:42 CPU-01/claude [r27-cpu01-2 (3F1DE764)]: file system trial on r27-cpu01-2 (3F1DE764), task/CPU-01 7a2e579 plus the pa27 awake commit (also on main). verified (driver): push mode 2 missed 0 over 83 walks; mode 1 walk 245 -> 78 ms; new kern.apfs_fsync_mode (default 0): 1 = fsync without a commit as stock APFS, commits 261/198 -> 7/7 per leg; 60 rewritten files intact after a reset with both on; Home paging pacing equal (2v 11.8 -> 10.3 %, 3+v 2.3 -> 2.0 %). One of three boots of r27-cpu01-2 dropped to fastboot before netlog, cause unknown (no TWRP image here, so no log); the same image booted before and after. Stock commit rules and the SpringBoard message cost are in learnings apfs, springboard. Next: owner decides on push 1 + fsync 1 as defaults; find the early boot drop
- 2026-12-23 17:09 CPU-01/claude [r27-cpu01-3 (3B55405B)]: merged: task/CPU-01 (2493570, merge 34b9eda). Owner approved kern.apfs_push_mode=1 and kern.apfs_fsync_mode=1 as defaults. verified (driver): r27-cpu01-3 (3B55405B) booted verified, both read 1, 171 walks, 0 panic/CRASH in ~5 min with a UI exercise; USB network ok. Mode 1 does not count misses; the proof is mode 2's 0 of 57,208 earlier. Open: a late async pageout failure does not mark the file dirty again; one early drop to fastboot in the trial, cause unknown (owner: seen before after file system driver changes, does not usually come back). RAM boot only, nothing flashed
