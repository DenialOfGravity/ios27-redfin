# GPU-54: Kernel 4-ring GPU priority, cross-process MTLSharedEvent, idle BO reclaim, L3/thermal balance, and HM_SHOWN expansion (G1.3, G1.4, G4.1-G4.4, Perf #11, #13)

| | |
|---|---|
| State | todo |
| Owner | unassigned |
| Branch | `task/GPU-54` (worktree `~/wt27/GPU-54`) |
| Priority | tier 3 of 4 |
| Value / complexity | 4/5 (isolates foreground apps from background GPU jobs across 4 A620 rings, adds real GPU-ring cross-process `MTLSharedEvent` sync, reclaims idle daemon GPU memory, adds per-PID hang tracking, balances L3/GPU thermals, and brings Camera/daemons into `HM_SHOWN`) / 4/5 |
| Phone use | heavy (multiple `pa27 cycle` RAM boots, 4-ring preemption & hang stress tests, cross-process event tests, memory/thermal soaks, Camera/daemon jetsam checks) |
| Owner needed | optional (hands-on Camera / thermal feel check if `Camera` `HM_SHOWN` or thermal policy changes) |
| Depends on | `GPU-48` (kernel GPU locking & coherency fixes); coordinate `Camera`/`cameracaptured` `HM_SHOWN` with `SYS-04` |
| Related | `docs/gpu-driver-audit-2026-12.md`, `GPU-48`, `GPU-43`, `GPU-44`, `SYS-04` |
| Learnings | `hmetal`, `surface`, `perf`, `power`, `camera`, `stability` |
| Visual check | yes (UBWC-off `pa27 shot --panel` for cross-process compositor handoff and Camera/CoreImage output; restore UBWC afterward) |
| Kernel changes | commits on `task/GPU-54` in `xnu/src` (`bsd/dev/sweet_gpu.c`, `bsd/dev/sweet_a6xx.c`, `bsd/dev/sweet_thermal.c`, `iokit/Kernel/arm/SweetAccelerator.cpp`, `SweetGPUABI.h`, `SweetSurface.cpp`, `SweetSurfaceCoh.cpp`) plus `phone/hmetal/` |

## Problem

Six kernel-level GPU scheduling, cross-process sync, memory-reclaim, thermal/bus, and process-allowlist gaps separate Pixel 5 from Apple's `IOGPUFamily` / `AGX` architecture (`docs/gpu-driver-audit-2026-12.md`):

1. **Per-queue GPU priority ignored (`G4.1` / `Perf #11`):**
   - `phone/hmetal/bench/plugin/HMPluginCommandBuffer.m:336-365` stores `setGPUPriority:` / `setBackgroundGPUPriority:` in ObjC ivars only; `SweetAccelerator.cpp:1428-1432` (`CreateQueue`) always returns `1`; `sweet_gpu.c:3939, 4101` routes only `backboardd` to Ring 0 and lumps foreground apps (`Maps`/`Safari`/`SpringBoard`) together with background posters/widgets/ML daemons on Ring 1, even though Adreno 620 CP supports 4 hardware priority rings.
2. **Cross-process `MTLSharedEvent` & `IOSurfaceSharedEvent` GPU sync missing (`G1.4`):**
   - `HMPluginResources.m:53-155` and `HMPluginDevice.m:3139-3144` implement `HakiosMetalEvent` purely with in-process `NSCondition` CPU wait/signal; `newSharedEventHandle` returns `nil`, and `newSharedEventWithHandle:` / `WithMachPort:` / `WithOptions:` are missing. Kernel `SweetSurface.cpp:89-98, 1282-1476` already has `SweetSharedEvent` plumbing, unbridged to GPU rings.
3. **No kernel-side idle GPU memory unwiring / reclaim (`G4.2`):**
   - `SweetAccelerator.cpp:945-1055`, `HMPluginDevice.m:657-695`: BOs stay wired in SMMU + GPU pool until `BoFree` or userland's 5s `HM_PURGE` timer, which cannot run in suspended apps or throttled background daemons (`mediaanalysisd`, `photoanalysisd`, `WebKit.GPU`).
4. **No per-PID GPU restart / hang isolation accounting (`G4.3`):**
   - `SweetAccelerator.cpp:1382-1388`, `sweet_gpu.c:4227-4252`: only a global `gpu.recoveries` counter exists; misbehaving apps/WebGL pages repeatedly hanging Ring 1 are not blamed or throttled per PID (unlike Apple `IOGPUFamily`'s per-app restart tracking).
5. **L3/DDR bus voting, CLPC GPU reporting, and thermal policy blind spot (`G4.4`, `Perf #13`):**
   - L3 frequency stays fixed (1209.6/1516.8 MHz) while CA/`SpringBoard` are L3-latency bound at 0.3–0.67 IPC (`perf` L51); `gpu_bus_vote_level` (`sweet_gpu.c:372-406`) pins DDR high whenever display is on; `sweet_gpu.c:870-1040` does not report GPU deadlines to `CLPC` (`IOPerfControlClient`); `xnu/src/bsd/dev/sweet_thermal.c:258-296` leaves `sweettcap` bit 1 (GPU thermal cap) OFF (`ts_tcap = 1`) and omits `t_gpu` from `hot = max(t_gold, t_prime, t_cpuss, t_camera)` while throttling Gold/Prime CPU early at 75/80 C.
6. **`HM_SHOWN` excludes `Camera`, `cameracaptured`, `chronod`, `routined` (`G1.3`):**
   - `HMPluginDevice.m:317-379` returns `nil` device for these processes (`chronod` 98 MB jetsam, `routined` 40 MB jetsam, `Camera`/`cameracaptured` untested), causing CoreImage to produce black images silently (`hmetal` L80).

## Goal

Bring kernel GPU scheduling, cross-process event synchronization, idle memory reclaim, per-PID hang accounting, thermal/L3 policy, and `HM_SHOWN` daemon coverage up to iOS 27.3 system architecture standards without destabilizing Ring 0 preemption.

## Steps

1. **4-ring per-queue GPU priority (`G4.1` / `Perf #11`):**
   - Pass queue priority in `NativeAdrenoAbiSubmit` / `CreateQueue` (`SweetGPUABI.h`, `SweetAccelerator.cpp:1428-1432`, `HMPluginCommandBuffer.m:336-365`).
   - Enable all 4 Adreno 620 hardware priority rings in `sweet_a6xx.c` / `sweet_gpu.c:3939, 4101` (Ring 0 `backboardd`, Ring 1 foreground app / `SpringBoard` / high-priority, Ring 2 normal/app-default, Ring 3 background/poster/widget/snapshot) behind a `kern.sweet_*` switch for A/B.
   - Extend fence encoding (`ring` bits) and `SweetSurfaceCoh` / `SweetM2Scaler` `cohWriteFence[]` / `gpuWriteFence[]` arrays from 2 rings to 4 rings!
2. **Cross-process `MTLSharedEvent` <-> `SweetSharedEvent` GPU sync (`G1.4`):**
   - Implement `newSharedEventHandle`, `newSharedEventWithHandle:`, `newSharedEventWithMachPort:`, and `IOSurfaceSharedEvent` interop in `HMPluginResources.m` / `HMPluginDevice.m`, backed by kernel `SweetSharedEvent` and GPU-ring wait/signal fences in `SweetAccelerator`.
3. **Idle BO reclaim & per-PID hang tracking (`G4.2`, `G4.3`):**
   - Add purgeable/evictable BO state + idle reclaim sweep in `SweetAccelerator` under pool pressure (unmapping SMMU & freeing pages cleanly, failing or re-backing cleanly on next use).
   - Track per-PID GPU hang/fault attribution on non-Ring-0 timeouts in `sweet_gpu.c:4227-4252`, exposing counts via sysctl and throttling repeat offenders.
4. **L3 boost prototype, CLPC hints, and thermal policy balance (`G4.4`, `Perf #13`):**
   - Prototype dynamic L3 boost during active UI/render bursts (`perf` L51) and measure `transition-bench.py` / `realuse-bench.py` + power/temperature A/B.
   - Audit `sweet_thermal.c:258-296` (`t_gpu` inclusion in `ts_policy()` and sustained 3D/Maps soak balance) and wire GPU utilization/deadline hints to `CLPC` if beneficial.
5. **Expand `HM_SHOWN` safely (`G1.3`):**
   - Trim Metal init footprint / lazy-load compiler resources so tight-jetsam daemons (`chronod` 98 MB, `routined` 40 MB) stay well under jetsam limits (`footprint -p`), then test enabling `chronod`, `routined`, and (coordinated with `SYS-04`) `Camera` / `cameracaptured`.

## Done when

- **host tests:** `transport_test`, `e2e`, and upstream host tests pass; `python3 tools/xnu-diff-audit.py --check` passes.
- **verified (driver):** 4-ring preemption stress test shows Ring 0 (`backboardd`) and Ring 1 (foreground) preempting Ring 2/3 background GPU load with 0 ring hangs or `cohWriteFence` corruption; cross-process `MTLSharedEvent` test passes between two processes; idle BO reclaim frees wired pool memory under simulated pressure; per-PID hang test attributes and isolates Ring 2/3 hangs without crashing Ring 0.
- **verified (userland):** UI transitions stay smooth under concurrent background GPU work (`MercuryPosterExtension`/Maps/compute); `chronod`/`routined` stay below jetsam limits with Metal enabled and zero CoreImage black outputs; UBWC-off `pa27 shot --panel` is clean (UBWC restored afterward); >=5 min uptime with 0 panics or new CRASHes.

## Stop and report if

- A620 4-ring preemption increases `R1 -> R0` preemption latency noticeably over the current 2-ring 345–495 us (`perf` L27) or triggers TrustZone/GMU faults.
- Enabling `Camera`/`cameracaptured` in `HM_SHOWN` conflicts with paused `SYS-04` work — leave those two gated until `SYS-04` resumes.

## Result log

- 2026-12-25 (audit): Created from `docs/gpu-driver-audit-2026-12.md` (Gaps `G1.3`, `G1.4`, `G4.1`–`G4.4`; Perf #11, #13; `HMPluginCommandBuffer.m:336-365` per `#18`).
