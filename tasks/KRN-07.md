# KRN-07: AMP scheduling on SM7250: __AMP__ + Edge scheduler with E (A55) / P (A76) clusters, plus a vsync-interrupt investigation

| | |
|---|---|
| State | paused |
| Owner | unassigned |
| Branch | `task/KRN-07` (worktree `~/wt27/KRN-07`) |
| Priority | tier 1 of 4 (owner: top priority, 2026-12-18) |
| Value / complexity | 5/5 (the scheduler places every thread of every process by its QoS on the right core type, instead of the hand-tagged UI threads only; most of `sweet_ui_sched.c`'s binding/pull rules can then be retired) / 5/5 |
| Phone use | heavy (iterative `pa27 cycle` RAM boots of scheduler changes, `transition-bench.py`, `pa27 trace --pace`, `sweet-cpu.py` placement, 10-min soaks) |
| Owner needed | no |
| Depends on | nothing |
| Related | DSP-04, DSP-06, DSP-07, GPU-06, GPU-09, USR-08, PWR-01, FS-06, DSP-02 |
| Learnings | `perf`, `display`, `stability`, `build` |
| Visual check | no (yes: screenshots / pixel checks are needed; AGENTS.md "Visual checks": UBWC scanout off while checking) |
| Kernel changes | commits on `task/KRN-07` in `xnu/src` (`makedefs/MakeInc.def` / `config/MASTER*` for the SWEET build, CPU topology from the device tree, `osfmk/kern/sweet_ui_sched.c`; vsync part: `iokit/Kernel/arm/SweetFramebuffer.cpp` only after the investigation) |

## Problem

**Scheduler.** The SWEET kernel is built without `__AMP__` (`osfmk/arm/smp.h`: `#define __AMP__ __ARM_AMP__`;
`__ARM_AMP__` comes with Apple's own SoC targets, and SWEET builds with `-mcpu=cortex-a55`). So XNU sees one homogeneous
SMP pset with one shared Clutch run queue for all 8 cores (perf L7), although SM7250 has 4x Cortex-A55 (CPU0-3),
3x A76 (CPU4-6) and 1x A76 prime (CPU7). iOS 27.3 userland expresses where work belongs through QoS, which Apple's
Edge scheduler maps onto E and P clusters. Without that, whichever core asks first takes the next thread, mostly an A55.

Everything since has compensated by hand: `osfmk/kern/sweet_ui_sched.c` (796 lines) tags named UI threads and binds or
pulls them to CPU6/7 (`kern.sweet_ui_bigcore=767`, `kern.sweet_ui_rebal=7`, `kern.sweet_ui_app_pull_us`), tuned across
GPU-06, GPU-09, DSP-04, DSP-06 and DSP-07. Each step moved the problem (perf L25: SpringBoard on big cores starved
render-server; perf L26: SpringBoard made subordinate). SpringBoard's main thread still runs 41-45% on A55s, and
untagged threads (apps, daemons, workers) get no placement at all. ios-redfin (iOS 16) had two psets
(`ios16/gpu` L37-39: `thread_bind_cluster_type(th, 'P')`), so the topology itself is workable.

**Vsync.** `SweetFramebuffer.cpp` drives its vsync tick from a software timer predicted from the INTF1 frame counter and
recalibrated every 8 ticks (0946 / 0995), not from the MDSS vsync interrupt; DSP-02 and DSP-07 fought tick drift and
lost ticks. iOS 27.3 CoreAnimation paces from its own `_CADisplayTimer` (display L7), so the kernel tick may matter
only for flip/latch timing. Whether an interrupt-driven vsync is worth it is an open question.

## Goal

1. A minimal functional prototype: SWEET built with `__AMP__` and the scheduler that goes with it (Edge, or whatever
   xnu-12377 uses for AMP), E = CPU0-3, P = CPU4-7 (prime folded into P for now), booting `verified`, stable, and
   placing QoS user-interactive / UI work on P cores with `sweet_ui_sched.c`'s binding off. Then A/B it against main.
2. A written answer on vsync: where the MDSS vsync / INTF interrupt is, whether XNU can take it
   (`sweet_spi_attach`), and what it would fix given display L7. Prototype only if the answer says it matters.

## Steps

1. Investigate (record in the result log and as learnings): every `__AMP__` / `CONFIG_SCHED_EDGE` /
   `__ARM_AMP__` dependency in xnu-12377; how the topology is built (`ml_get_topology_info`, `cpu_topology.h`,
   DT `/cpus` `cluster-type` / `cluster-id`); what per-cluster hardware AMP code expects (cluster PMU, IPI types,
   CLPC / `perfcontrol` callouts, cluster power, `ml_cpu_signal` deferred); what `sweet_ui_sched.c` hooks assume one pset.
2. Prototype: enable AMP for SWEET only, give the DT clusters, stub or adapt what has no SM7250 equivalent. Boot with
   `sweet_ui_bigcore` / `sweet_ui_rebal` = 0 first (pure scheduler), then with them on.
3. Measure: `transition-bench.py` 3 rounds vs main's r27-131 baseline, per-cluster placement of display /
   render-server / appmain (`SWEET UI bigcore2` line, `sweet-cpu.py`), idle CPU, a 10-min soak.
4. Vsync investigation (desk + one boot at most): find the MDSS INTF vsync IRQ for SM7250 (Linux `dpu` /
   `sde` interrupt map, `mdss` SPI), check whether it reaches XNU's GIC, and list which kernel consumers
   (flip latch, `SWEET SCANOUT`, `scangate`, swap timing) would use it.

## Done when

- **verified (driver):** an AMP kernel boots `verified` with two psets (E: 4 CPUs, P: 4 CPUs), no panic or CRASH lines
  over a 10-min soak, `xnu-diff-audit.py --check` passes.
- **verified (userland):** UI threads (display, render-server, SpringBoard appmain) land on P cores with the
  `sweet_ui_sched.c` binding rules off; `transition-bench.py` hitch3+ / 4+v equal or better than main.
- Vsync: a written recommendation (IRQ worth doing or not, with the evidence) in the result log.
- **human-verified** (before any default change on main): owner confirms smoothness is equal or better.

## Stop and report if

- AMP needs Apple-only hardware the SM7250 lacks (cluster-specific system registers, ACC/CPM, IPI types) with no safe
  stub: name the symbols and the code that needs them.
- The diff blows `xnu-diff-audit.py` structural limits.
- Two psets break something that assumed one (`sweet_ui_sched.c`, `sweet_cpufreq.c` per-CPU stats, `sweet_stall`).

## Done when

(say how each item is checked: human-verified = the owner confirmed it; verified (userland) = seen working from iOS;
verified (driver) = probe/sysctl/klog only. AGENTS.md "Verification levels")

## Stop and report if

## Result log
- 2026-12-18 21:05 KRN-07/claude [r27-131 (3D47B348)]: prototype pass 1 (task/KRN-07 442ca3b, r27-134 928BF012): AMP two psets boot verified (driver), 0 panic/CRASH/8badf00d over two boots (~7+11 min; full 10-min single-boot soak not run). Same-session A/B vs main r27-131: parity within noise (hitch3+ 23.8/24.8% vs 22.9%, 4+ 7.0/9.1% vs 7.9%), not better (verified userland, transition-bench). render-server 45-58% on A55 vs 14% main: needs CLPC-style preferred pset per TG (SweetCLPC 1181/1182), sweet_ui rules can't cross psets. Vsync answer in result log: no MDSS IRQ used, SPI 83 unconfirmed on lito, recommend separate DSP task. Learnings read: perf L7/L24/L25, display L6/L7/L9/L10; wrote perf L30/L31, tooling L24, display (vsync). Phone back on main r27-131, lease released. next: owner decision on SweetCLPC port
- 2026-12-18 21:29 KRN-07/claude [r27-131 (3D47B348)]: pass 2 SweetCLPC (task/KRN-07 8aaad98, r27-135): placement verified by trace (CPU6/7 only SpringBoard/backboardd, background on A55s), 10.4-min soak clean, diff audit PASS. A/B vs main r27-131 same session: parity (hitch3+ 24.0/23.9% vs 22.9%). Stage data: backboardd composition (wake->GPU submit median 8.5 ms p90 25 ms) and commit->bb wake (CA timer, DSP-08) dominate; CPU freq already at top. FREQ has no input (CA uses iOS 27 ops 6/7/8 ABI, 0 NOTIFY). Learnings: perf (CLPC signals on iOS 27, placement not the limiter). Filed DSP-08 (hardware vsync). Phone back on main r27-131, lease released. next: owner decision: merge AMP+CLPC as structural base (hands-on first) vs park; smoothness work -> backboardd composition cost + DSP-08
