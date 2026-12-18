# KRN-07: AMP scheduling on SM7250: __AMP__ + Edge scheduler with E (A55) / P (A76) clusters, plus a vsync-interrupt investigation

| | |
|---|---|
| State | todo |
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
SMP pset with one shared Clutch run queue for all 8 cores (perf L7), although SM7250 has 6x Cortex-A55 (CPU0-5, "silver"),
1x A76 "gold" (CPU6) and 1x A76 "prime" (CPU7) (`tools/mkadt.py` cpu nodes). iOS 27.3 userland expresses where work belongs through QoS, which Apple's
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
   xnu-12377 uses for AMP), E = CPU0-5, P = CPU6-7 (gold and prime in one P cluster for now), booting `verified`, stable, and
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

- **verified (driver):** an AMP kernel boots `verified` with two psets (E: CPU0-5, P: CPU6-7), no panic or CRASH lines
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


### 2026-12-18 · KRN-07/claude · prototype pass 1 (task/KRN-07 7bb0bfc, image r27-134 928BF012)

**Investigation.** `__AMP__` (= `__ARM_AMP__`, per-SoC in pexpert) turns on Clutch+Edge, one pset per cluster,
`hw.nperflevels` and recount per-kind; nothing it touches needs Apple-only hardware. The KRN-02 blocker (recount
kind-count overflow) is already fixed in `recount.c`, and the sweetamp topology code in `machine_routines.c` was still
there. Edge chooses a pset per clutch bucket group from `scbg_preferred_pset`, which only CLPC (`sched_perfcontrol_*`)
sets; with no CLPC everything defaults to the boot pset (E). `sweet_cpufreq.c` needs `sweet_clpc_*` symbols under
`SWEET_AMP` (stubbed, inactive).

**Prototype.** `SWEET.h` `__ARM_AMP__`; `sched_clutch.c`: default preferred pset per bucket (FIXPRI + SHARE_FG → P,
`kern.sweet_edge_p_buckets`, boot-arg `sweetedgep`), kernel/system (TG id ≤ 6) and EFFICIENT groups → E, E→P
`weighted_spill`; `kern.sweet_edge_psets` report. `xnu-diff-audit.py --check` PASS (sched_clutch.c 102 lines, advisory).

**Boots.** r27-132 (stock E→P no_spill): six A55 at 100% for 60-200 s, A76s 26-76%, two 0x8badf00d scene-create kills.
r27-133 (E→P spill) and r27-134: two psets (pset0 E 0x3f, pset1 P 0xc0, `hw.nperflevels` 2), boot storm at parity
with main, 0 8badf00d, no panic, no CRASH lines over two r27-134 boots (~7 + ~11 min), netlog alive. **verified
(driver)**; the full 10-min single-boot soak was not run.

**A/B (same session, 3 rounds each, %s of frames):**

| run | hitch3+ | 4+ | touch-active 4+v | display on A55 | render-server on A55 | appmain on A55 |
|---|---|---|---|---|---|---|
| main r27-131 (rules 767/7) | 22.9% | 7.9% | 4.3% | 3% | 14% | 44% |
| r27-134 Edge, rules off | 23.8% | 7.0% | 5.6% | 26% | 58% | n/a |
| r27-134 Edge, rules 767/7 | 24.8% | 9.1% | 4.6% | 18% | 45% | 25% |

Parity within noise, not better. **Not done:** render-server lands on the A55s far more than on main. The sweet_ui
rules cannot help across psets (`sweet_ui_choose_processor` only returns CPUs in the thread's own pset); placement has
to come from Edge's preferred pset per thread group, i.e. a CLPC (ios-redfin SweetCLPC 1181/1182).

**Vsync answer.** The kernel takes no MDSS interrupt. The vsync tick is a self-re-arming workloop timer
(`SweetFramebuffer.cpp` ~2340-2410) placed from polled `INTF_FRAME_COUNT` / `INTF_TEAR_INT_COUNT`, and it runs the
frame latch (`sweet_gpu_flip_poll`), swap queue, pacing and wake-frame latch. `MDP_INTR_STATUS` (MDP+0x1014) is
polled only for WB2. `sweet_spi_attach` can take any SPI. The MDSS line is GIC SPI 83 (INTID 115) on the sibling
SDM845/SM8150/SM8250, unconfirmed on SM7250 (no lito DT locally). CA does not use kernel vsync (display L6/L10);
it free-runs `CADisplayTimer`. Recommendation: worth doing as its own DSP task, independent of AMP: (1) take the
MDP INTF1 vsync/TE interrupt so the latch tick is the panel edge and the DSP-02/04/07 drift-chasing code can go, then
(2) feed FrameInfo / `add_timing` with those timestamps so CA's timer phase-locks. Not prototyped here.

**Next:** port SweetCLPC (thread-group/work-interval preferred pset, frame-driven), then re-A/B; decide the fate
of `sweet_ui_sched.c` under AMP; demote background extensions (MercuryPoster) to E.
