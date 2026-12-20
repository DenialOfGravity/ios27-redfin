# GPU-26: Port cross-project stutter, frame-pacing, Metal, and scheduling fixes from iDroid and XNU ports

| | |
|---|---|
| State | doing |
| Owner | GPU-26/antigravity |
| Branch | `task/GPU-26` (worktree `~/wt27/GPU-26`) |
| Priority | tier 1 of 4 |
| Value / complexity | 5/5 (ports the highest-leverage stutter, frame-pacing, Metal CPU/GPU, and AMP scheduling fixes proven across `iDroid` v0.11.0, `ios-guacamole`/Project Relish, `hakios`/`arcturus`, and `UniXNU` directly onto Pixel 5's `GPU-25` bottlenecks) / 4/5 |
| Phone use | heavy (`pa27 cycle` RAM boots, `realuse-bench.py`, `transition-bench.py`, `pa27 trace --pace`, `pa27 framecap`, `sweet-cpu.py`, `tsample`, UBWC-off `pa27 shot`) |
| Owner needed | yes (hands-on smoothness confirmation across Home, App Library, App Switcher, Settings, and Control Center after landing) |
| Depends on | GPU-25 (coordinate or rebase after `GPU-25` merges before editing `SweetFramebuffer.cpp` / `sweet_clpc.c` / `HMPlugin*`) |
| Related | GPU-25, DSP-18, GPU-24, GPU-23, KRN-07, USR-08 |
| Learnings | `display`, `perf`, `hmetal`, `tooling` |
| Visual check | yes (UBWC scanout OFF `pa27 shot` checks required for `HakiosMetal` slab zeroing, scissored scratch-clear clipping, `CA_VIBRANT_CLAMP_LIMIT`, and 1 Hz Clock icon hook; restore UBWC ON before any benchmark) |
| Kernel changes | commits on `task/GPU-26` in `xnu/src` (`osfmk/arm64/locore.s`, `machine_routines.c`, `cpu.c`, `iokit/Kernel/arm/SweetFramebuffer.cpp`, `SweetAccelerator.cpp`, `osfmk/kern/sweet_clpc.c`, `sweet_ui_sched.c`, `sched_clutch.c`, `bsd/dev/sweet_fb_sysctl.c`) |

## Problem

Cross-auditing all other iOS 27 ports — **bare-metal XNU ports** (`~/ref/hakios-xnu-kernel` `e0a081a` + `graphics/arcturus`, `~/ref/hakios_device_google_sunfish` `1d686b6`, `~/ref/ios-guacamole` `59eafe8`, `~/ref/relish-xnu-sm8150` `6c141d1`, and `UniXNU`) and **Android/Linux `iDroid`** (`v0.10`/`v0.11.0+`, which reduced missed refreshes to 1.6% on Pixel 9 and 281/72,004 = ~0.4% on Xiaomi 17 120 Hz drags) — surfaced a concrete set of proven stutter, frame-pacing, Metal CPU/GPU, and scheduling fixes that `ios27-redfin` does **not** yet have.

Each item maps directly onto the remaining Pixel 5 (`r27-161`) bottlenecks documented in `GPU-25`, `DSP-18`, `display L14/L15/L20/L21`, `perf L35/L43`, and `hmetal L28`:

1. **Full `svc #0x80` trap cost on every `tb24` timestamp read (`perf L35`):** `ios27-redfin` lacks `ios-guacamole`'s `locore.s` fast EL0 clock-trap shortcut (`sweet_fast_abstime`). Under `tb24=1` (`USER_TIMEBASE_NONE`), every `mach_absolute_time` / `mach_continuous_time` / `CACurrentMediaTime` / `steady_clock::now` call takes a full exception + AST + kdebug trap (~7% of `Deferrer::run` busy samples, plus `backboardd` CA display thread and `SpringBoard` animation loops; cut 12–19% of `backboardd` CC CPU on `ios-guacamole`).
2. **CoreAnimation phase-lock overhead vs free-running drift (`DSP-18`, `display L14/L15/L20`):** `SweetFramebuffer.cpp:3876-3885, 11425-11488, 12462-12472` advertises all 9 `IOMobileFramebufferFrameInfo` keys (`0x1ff`) over mode-0 async notifications (`sendAsyncResult64` type 3) with raw/fixed shift, no monotonic floor, no deadband smoothing, and no `Requested_presentation`. `GPU-25` proved phase-locking (`kern.sweet_frame_info=3 shift_us=3000`) cuts App Switcher `hitch3+` `14.0% -> 7.5%` (-46%) and `stalls>=100ms` `13 -> 5` (-62%), while `iDroid` `#2617` + `#3356` avoided the `DSP-18` regression by advertising only **2 keys** (`Presentation_time`, `Requested_presentation`), using **mode 1 (`IOSharedDataQueue`, `0x4000` B)**, applying a **15-sample median lead with `period/16` deadband**, enforcing monotonic `when >= told`, and adapting lead with `FramePhase`.
3. **`SpringBoard` main-thread P-core eviction under `SWEET_AMP=1` (`perf L43`, `GPU-25`):** `xnu/src/osfmk/kern/sweet_clpc.c:674` zeroes `sweet_ui_bigcore=0` at boot, disabling `TH_SFLAG_SWEET_UI_APPMAIN`, while `sched_clutch.c:1567,5876` (`kern.sweet_edge_p_pin=3`) only pins `backboardd`'s `TH_SFLAG_SWEET_UI_MASK`. During Home/Switcher swipes, `WidgetRenderer_Default` (886 ms) and `MTLCompilerService` (295 ms) steal P-cores c6/c7 and spill `SpringBoard` onto A55 E-cores (8–21% CPU, 452–461 ms per 10–13 s trace). Meanwhile `phone/hmetal/bench/plugin/HMPluginResources.m:2475-2479` creates non-urgent `hakios.metal.specialise` queues at `QOS_CLASS_USER_INITIATED` instead of `UTILITY`/`BACKGROUND` (`iDroid` `#3226`, `#3623`, `#3668`).
4. **Unconditional 256 KB write-combined slab `memset` + tiny `kRecentSurfaces=4` in `HakiosMetal` (`hmetal L28`):** `phone/hmetal/upstream/src/command.cpp:514` zeroes every reused 256 KB WC slab unconditionally (`arcturus` skips `memset` with `zero=false` when all bytes are overwritten), and `command.cpp:577` sets `kRecentSurfaces = 4` (vs `arcturus`'s `16`), causing extra `SweetAccelerator` surface lookup/map/unmap churn on multi-surface Home/Switcher/CC frames.
5. **`backboardd` Metal frontend & defer-thread CPU overhead (`hmetal L28`):**
   - `phone/hmetal/bench/plugin/HMPluginSpec.m:555-567` (`hm_caller_is_quartzcore`) calls `dladdr(ra, &info)` unconditionally *before* checking the cached `base`.
   - `phone/hmetal/bench/plugin/HMPluginEncoders.m:1156-1412` forwards every `setVertexBuffer`/`setFragmentBuffer`/`setTexture`/`setSampler` without encoder-local unchanged-slot skipping (`ios-guacamole` `adrenometal-bindcache.diff` + `adrenometal-uploadpool.diff`).
   - `phone/hmetal/upstream/src/render.cpp` lacks `arcturus`'s compact 8-byte `Mirror`, raw-slab `groupWords()` (eliminating `shared_ptr` refcount atomics after WC writes), and per-pass `StaticGroup` caching (`render.cpp:3297-3455`), while ~70% of defer-thread time is in draw encoding (`hmetal L28`).
6. **Per-4 KB-page `getPhysicalSegment()` loop in `SweetAccelerator.cpp`:** `xnu/src/iokit/Kernel/arm/SweetAccelerator.cpp:1112-1122` makes 1,024 virtual calls per 4 MB BO instead of stepping through each returned contiguous physical segment (`ios-guacamole` `xnu12377-gpu-map-wait.diff`).
7. **Active 250 µs polling in `sweet_scan_thread` (`display L21`):** `SweetFramebuffer.cpp:10225-10256` still polls `INTF_FRAME_COUNT` / `MDP_CTL_FLUSH` every 250 µs during active animations (~580 wakeups/s, 7,575 ctxsw / 206–248 ms E-core CPU per 10–13 s trace, plus 4–6 flip misses).
8. **Scissored Liquid Glass scratch-clear / multi-attachment fetch audit (`iDroid` `#2496` Part 2, `#3375`):** `render.cpp:2081, 2389, 4127` / `render_encode.cpp:1271` leave clear/render areas full-target on sysmem passes even when a discarded scratch color attachment is drawn only under a tight scissor union; `#3375` also flagged a multi-attachment fetch hazard (reading color 0 while writing color 1, then fetching both) and light-mode Settings Back-button highlight (`CA_VIBRANT_CLAMP_LIMIT=1`).
9. **Idle Home Screen Clock icon 11.2 Hz wakeups (`iDroid` `#2808`, `display L26`):** `SBHClockApplicationIconImageView` emits ~57 idle frames per 5 s on the Home Screen, adding idle CPU and thermal baseline heat before swipes (`iDroid` `#2808` cut idle Home presents `10.02 -> 1.04 fps` and CPU `20.5% -> 11.0%` by switching to `_resetTickTimer`).

### Explicitly Excluded (Already Implemented or Not Applicable on `ios27-redfin`)

Do **not** re-implement any of these — verified already present or N/A on `main`:
- GPU fence IRQ (INTID 332) + `sweet_scan_gpu_kick()` (`sweet_gpu.c:438-570`)
- SMMU 2 MB/64 KB block maps (`kern.sweet_gpu_bigmap`) + per-VA `TLBIVA` (`kern.sweet_gpu_tlbva`) + slice-only PTE writes (`sweet_a6xx.c:1661-1838`)
- Dual-ring Adreno 620 `CP_SW` preemption (`kern.sweet_gpu_preempt=2`) + `*Poster*`/`WidgetRenderer*` pacing (`sweet_gpu.c:3832`, superseding HakiOS `gpu_fair_ms=30`)
- Batched `pmap_clear_refmod_range_options` (`kern.sweet_pmap_refmod_range=1`, `GPU-24`)
- Disjoint framebuffer-fetch rect tracking (`HM_FETCH_ORDER=3`, 64×16 exact rects — finer than `iDroid` `#2496` Part 1's 4×8 grid) + `HM_CULL_SPLIT=1` (`GPU-24`)
- Persistent format-8 shader cache + seed + `@"failed"` permanent-failure caching (`HMPluginResources.m:2305-2327`, superseding `iDroid` `#3439`/`#3663`)
- Unconditional lock/unlock `sweetsurfclean` (`ios-guacamole`), 1-pset SMP bitmask hacks (`big-first2`/`avoid-little`), and Android/Turnip-only patches (ADPF, `VkPipelineCache`, `reims-vgpu`, CPU software rendering)

## Goal

Implement, same-boot A/B verify, and land the highest-ROI cross-project stutter fixes in clean, isolated stages (kernel fast paths & frame pacing, AMP scheduling, `HakiosMetal`, and `SweetFPS`), keeping every risky behavior behind a `kern.sweet_*` or `HM_*` toggle until verified and retiring dead branches cleanly.

## Steps

### Stage 0 — Baseline & Coordination
1. Start the session with `pa27 start GPU-26 --agent <you>` from `~/wt27/GPU-26`, read `pa27 learnings --task GPU-26`, and check `GPU-25` / `DSP-18` status so there is no overlap on `SweetFramebuffer.cpp` or `sweet_clpc.c`.
2. Capture a clean pre-change baseline on current `main` (thermal `L0`, UBWC ON) with `realuse-bench.py --cases home-full,home-today,home-flicks,switcher,cc,settings-top` and `transition-bench.py --rounds 3`.
3. Run two 1-minute read-only diagnostic checks before deciding whether to include them in Stage 4:
   - **`deviceaccessd` CPU check (`iDroid` `#3553`):** inspect `deviceaccessd` CPU while Settings is open (`pa27 snap` / `top`) — if it burns CPU like iDroid's 38.7%→0.4%, split/feed directly into `USR-08` or fix its launchd demand mode.
   - **Deceleration-tail clock check (`relish-xnu-sm8150/bsd/dev/sweet_cpufreq.c:140-196`):** verify in `home-flicks` traces whether `SwapEnd` framehold (`perf L40`) already keeps P-core clocks up across full deceleration tails or drops early (if it drops early, add frame-renewed touch boost within 2 s of last touch).

### Stage 1 — Fast, Low-Risk Kernel Wins (1 RAM-boot A/B)
4. **Fast EL0 `tb24` clock-trap shortcut (`sweet_fast_abstime`):**
   - Port `~/ref/ios-guacamole/xnu/ios27/xnu12377-fast-clock-trap.diff` (`~/ref/relish-xnu-sm8150/osfmk/arm64/locore.s:980-1030`) to `xnu/src/osfmk/arm64/locore.s` (`el0_synchronous_vector_64_long:982`), `machine_routines.c`, `cpu.c`, and expose `kern.sweet_fast_abstime` (default 1; auto-cleared in `cpu_timebase_init` if `rtclock_base_abstime != 0`).
   - Intercept `ESR_EC_SVC_64` (`imm=0x80`, `x16 == -3 || -4`), compute `floor(CNTVCT_EL0 * 5 / 4)` (+ `mach_absolutetime_asleep` for `-4`), preserve all non-return registers/flags, and `eret`.
   - Same-boot ABAB (`kern.sweet_fast_abstime=0` vs `1`) on `realuse-bench.py --cases cc,switcher,home-full` + `tsample` confirming `_mach_absolute_time_kernel` / `clock_gettime_nsec_np` disappear from `backboardd` `Deferrer::run` and CA display thread.
5. **One-pass contiguous physical-segment walk in `SweetAccelerator.cpp`:**
   - Update `xnu/src/iokit/Kernel/arm/SweetAccelerator.cpp:1112-1122` (`~/ref/ios-guacamole/xnu/ios27/xnu12377-gpu-map-wait.diff`) to step across each returned contiguous `seg` length in an inner loop (guarding `seg < 4096`, `n < SWEET_V2_PAGEBUF`, `off < bo->bytes`).
   - Verify 0 GPU/SMMU faults and measure `BoMap` latency in `sweet-trace.py`.

### Stage 2 — CoreAnimation Phase-Lock (`IOMobileFramebufferFrameInfo` v2) & Active `sweet_scan_thread` IRQ
6. **Upgrade `IOMobileFramebufferFrameInfo` (`SweetFramebuffer.cpp:3876-3885, 11425-11488, 12462-12472`, `sweet_fb_sysctl.c`) following `iDroid` `#2617` + `#3356`:**
   - Add selectable **2-key table** (`"Presentation_time"`, `"Requested_presentation"`, mask `0x3`) with a 64-slot `swap_id -> Requested_presentation` ring.
   - Add **mode 1 (`IOSharedDataQueue`, `0x4000` B)** delivery option alongside mode 0 async notifications so we can directly A/B eliminate `backboardd` async notification callback overhead (also closing `DSP-18`'s open hypothesis).
   - Add **15-sample median lead smoothing with `period/16` deadband**, clamp `when <= now`, enforce monotonic `when >= told`, and implement an opt-in **`FramePhase` adaptive lead** (32-sample window, 2nd-slowest `sorted[30]` + `max(period/5, p90-p10)` jitter margin, clamped `[period/8, measured]`, 3/4 EWMA, `period/12` max slew per 8-frame update, reset after `> 6 * period` gap).
   - Same-boot interleaved ABAB across: (a) baseline `sweet_frame_info=1`, (b) 2-key mode 0 + `shift_us=3000`, (c) 2-key mode 1 `IOSharedDataQueue` + `shift_us=3000`, (d) 2-key mode 1 + `FramePhase` adaptive lead. Verify on **both** `realuse-bench.py` (`home-full`, `home-today`, `home-flicks`, `switcher`, `cc`, `settings-top`) AND `transition-bench.py --rounds 3` (ensuring `transition-bench` does **not** regress as in `DSP-18`), plus `CA 0x000` vs `VSYNC` phase lock in `sweet-trace.py`.
7. **Replace active 250 µs `sweet_scan_thread` polling (`SweetFramebuffer.cpp:10225-10256`, `display L21`):**
   - Wire MDP latch/PP0-done/autorefresh-done IRQ (MDP top INTR bit 8 / INTF_TEAR bits 0–3, `display L12`) or accurately phased `RD_PTR_IRQ` wakeup instead of 250 µs polling while `flipping != NULL`.
   - Verify `sweet_scan` ctxsw drops sharply (~7,575 → ~1,000 per 10–13 s trace) while `cc` `s2l - fence` stays `<= 7.3 ms` (must not repeat `display L19`'s +4.9 ms coarse-sleep regression).

### Stage 3 — AMP P-Core Protection for `SpringBoard` & Background Compiler Demotion
8. **Protect `SpringBoard` main thread without displacing `backboardd` (`iDroid` `#3226`, `#3623`, `#3668` + `relish-xnu-sm8150` tiering):**
   - In `phone/hmetal/bench/plugin/HMPluginResources.m:2475-2479`, demote non-urgent `compiling[]` queues from `QOS_CLASS_USER_INITIATED` to `QOS_CLASS_UTILITY` (keep `urgentCompiling[]` at `QOS_CLASS_USER_INTERACTIVE`), and audit secondary `HMPlugin*` workers for accidental default-QoS blocking (`UniXNU` worker-QoS lesson) and `Deferrer::drain`/`wait` (`c_api.cpp:140-165`) for lost-handoff hangs.
   - In `xnu/src/osfmk/kern/sweet_clpc.c` / `sweet_ui_sched.c` / `sched_clutch.c`: keep `MTLCompilerService` and `WidgetRenderer_Default` off P-preferred UI groups during active touch/transitions, and add a **strictly subordinate** P-core preference for `SpringBoard` main thread (either subordinate `TH_SFLAG_SWEET_UI_APPMAIN` below `TH_SFLAG_SWEET_UI_MASK`, and/or `#3668`-style touch-down → first `SwapBegin` / 80 ms P-pin that never preempts `backboardd` and never inherits across thread spawn).
   - Verify with `sweet-cpu.py` (`backboardd` `display`/`render-server`/`defer` stays **0%** E-core; `SpringBoard` main E-core drops from 8–21% toward 0%; `WidgetRenderer_Default` & `MTLCompilerService` stay on A55) and same-boot ABAB `realuse-bench.py` (`home-flicks`, `home-today`, `switcher`) checking `h2s` p50/p95, `app_rate` hitches, and `stalls>=100ms`.

### Stage 4 — `HakiosMetal` CPU/GPU Wins & `SweetFPS` 1 Hz Clock Icon (`phone/hmetal`, `phone/fps`)
9. **Low-risk `HakiosMetal` memory & frontend wins (`arcturus` + `ios-guacamole`):**
   - `phone/hmetal/upstream/src/command.cpp:285-305, 512-528, 577`: add `bool zero = true` to `takeBuffer`/`takeSlab`/`piece` (pass `zero = false` ONLY where every byte is overwritten before GPU read; never `kPoolApp` or sparse tables), and raise `kRecentSurfaces` from `4` to `16`.
   - `phone/hmetal/bench/plugin/HMPluginSpec.m:555-567`: add a lock-free 32-slot atomic PC cache (or image-range check) *before* calling `dladdr(ra, &info)` in `hm_caller_is_quartzcore()`.
   - `phone/hmetal/bench/plugin/HMPluginEncoders.m:1156-1412`: add encoder-local bind-state deduplication for slots 0..31 (`setVertexBuffer`/`setFragmentBuffer`/`setTexture`/`setSampler`/`setBufferOffset`; reset on `setBytes`, end, and invalidation); audit `HMPluginDevice.m` `newBufferWithBytes:` for unpooled `<= 64 KB` upload churn.
   - Run host `fake_gpu` unit tests, deploy, run UBWC-off `pa27 shot` visual checks (Home, Switcher, CC, Settings), then UBWC-ON `HM_TRACE` + `realuse-bench.py` A/B.
10. **Scissored scratch-clear clipping & multi-attachment fetch audit (`iDroid` `#2496` Part 2, `#3375`):**
    - Audit `phone/hmetal/upstream/src/{render.cpp,render_encode.cpp}` (`HM_CLEAR_DCE=2` at L2081, 2389, 4127; render area at L1271): check in `pa27 framecap` on `cc` and `home-applib` whether sysmem passes with a discarded scratch color attachment + tight scissor union still emit full-frame clears; if so, clip scratch clears to tile-aligned scissor union under `#2496`'s safety guards (`samples == 1`, no depth/stencil/resolves, retained colors load, scratch discarded).
    - Audit `HM_FETCH_ORDER=3` (`render.cpp:2222`) for `#3375`'s stale color-1 hazard (fetch reading color 0 while writing color 1, then fetching both without a barrier). Check light-mode Settings Back-button press highlight; test `CA_VIBRANT_CLAMP_LIMIT=1` in `HMPluginEnv.m` if washed out.
    - Mandatory UBWC-off `pa27 shot` check on Today View, App Library corners, CC, popovers, and Settings Back press (light + dark), plus paired `pa27 framecap`.
11. **`arcturus` draw-state grouping (`Mirror` + raw-slab `groupWords` + `StaticGroup`) — if `backboardd` `def_on` still limits `cc`/`switcher`:**
    - Port `~/ref/hakios-xnu-kernel/graphics/arcturus/src/render.cpp:3297-3455` (`Mirror` 8-byte `{value, gen}`, raw-slab `groupWords()`, `StaticGroup` per-pass caching) into `phone/hmetal/upstream/src/render.cpp`.
    - Pass full host `fake_gpu` suite, UBWC-off visual check, then measure `def_on` p50/p90 and `start->submit` on `cc` and `switcher` via `sweet-trace.py --pace`.
12. **Idle Home Screen Clock icon 1 Hz hook (`iDroid` `#2808`):**
    - In `phone/fps/SweetFPS.m` (gated on `SpringBoard` only + `kern.sweet_fps` bit + exact ObjC method type encoding check), swizzle `SBHClockApplicationIconImageView -_resetDisplayLink` to invalidate `CADisplayLink` and call `-[self _resetTickTimer]`.
    - Verify visually (UBWC-off or hands-on) that the Clock second hand ticks cleanly at 1 Hz across background/foreground and time changes, and confirm idle `SWEET SCANOUT` frames/5 s drop from ~57 to ~5 with lower idle CPU/temp.

### Stage 5 — Optional Follow-up (Only If Evidence Demands It)
13. **Bounded spare large GPU buffers (`~/ref/hakios-xnu-kernel/drivers/iokit/BoardGPU.cpp:656-720`, commit `e0a081a`):** ONLY implement (tightly capped at 32–48 MiB with immediate jetsam/pressure drain, given Pixel 5's `mem_free_mb` headroom) if `gem-new` allocation stalls still appear in Stage 1–4 traces.

### Stage 6 — Verification, Merge & Close-out
14. Run final paired before/after `realuse-bench.py` (all cases, `CLEAN L0`, UBWC ON) and `transition-bench.py --rounds 3`, plus a >=5-minute uptime stability watch (0 panics, 0 new CRASH lines, Wi-Fi/display/touch healthy) and `python3 tools/xnu-diff-audit.py --check`.
15. Record learnings (`pa27 learn`), run `pa27 merge-check GPU-26`, merge locally into `main` (do not push), and request owner hands-on smoothness confirmation (`OWNER ACTION`).

## Done when

- **verified (userland + driver):** Every kept fix from Stages 1–4 has a same-boot ABAB measurement on `realuse-bench.py` and `transition-bench.py` showing improvement or neutral-with-CPU/thermal savings (zero regressions on `cc`, `switcher`, `home-full`, `home-today`, `home-flicks`, `settings-top`, and `transition-bench`), and `python3 tools/xnu-diff-audit.py --check` passes.
- **verified (userland):** UBWC-off `pa27 shot` screenshots confirm clean rendering with zero artifacts across Home, Today View, App Library, App Switcher, Control Center, Settings (light + dark), and 1 Hz Clock icon; UBWC scanout is restored ON afterward.
- **verified (driver):** `sweet_fast_abstime` removes `_mach_absolute_time_kernel` hotspots in `tsample`; `backboardd` stays 0% E-core while `SpringBoard` E-core spill drops substantially; `CA 0x000` vs `VSYNC` stays phase-locked if `sweet_frame_info` mode 1/adaptive-phase lands as default.
- **human-verified:** Owner confirms hands-on UI smoothness across Home, App Library, App Switcher, Settings, and Control Center (quote owner confirmation in the result log).

## Stop and report if

- `GPU-25` has already landed overlapping edits in `SweetFramebuffer.cpp`, `sweet_clpc.c`, or `HMPluginResources.m`: rebase and drop/update already-solved items before duplicating work.
- Any `IOMobileFramebufferFrameInfo` mode 1 (`IOSharedDataQueue`) or `FramePhase` variant still regresses `transition-bench` or causes CA throttling: record exact `frame_info_callback` evidence and coordinate with `DSP-18` before enabling by default.
- Any `SpringBoard` P-core rule causes `backboardd` `display`/`render-server`/`defer` E-core spill (`>0%`) or raises `s2l - fence`: stop and tighten subordination before continuing.
- Any `HakiosMetal` `zero=false`, scissored scratch-clear, or bind-cache change produces pixel glitches, black regions, or SMMU faults: revert that sub-change immediately and report with screenshots.

## Result log
- 2026-12-20 03:29 GPU-26/antigravity [r27-164 (0A8E6889)]: Stage 0 done on r27-164 (0A8E6889, CLEAN L0, UBWC ON; read learnings display L14/L15/L20/L21/L22, perf L35/L40/L43/L44, hmetal L28/L37/L38/L39, tooling L22-L34): (1) GPU-25 (59ee6ad) already landed item 3 P-pin (kern.sweet_edge_p_pin=7, bg_gpu_yield=3) and item 7 phased latch sleep (kern.sweet_scan_latch_irq=1), verified live via sctl; (2) deviceaccessd is 0.0% CPU (0:00.42 total, +0.00s/5s with Preferences open); (3) cf_framehold=95 (300ms) already holds Gold 2208/Prime 2304-2400 MHz during home-flicks (4.7/5s) — its stalls100=16..18 include the 10x750ms pauses + Clock icon; (4) idle Home Page 1 Clock icon confirmed at 56-58 frames/5s (11.2-11.6 Hz); (5) clean baseline gpu26-base-r164: home-full 1v 90.2%/h3+ 4.2%, home-today 1v 98.1%/h3+ 0.2%, home-flicks 1v 69.7%/h3+ 7.2%, switcher 1v 70.5%/h3+ 4.7%, cc 1v 54.0%/2v 46.0%/h3+ 0.0% (Tmax 64.7C), settings-top 1v 97.4%/h3+ 0.6%, transition-bench(3r) active 1771 2v 17.7%/h3+ 5.1%/4+ 61 (display/rs 0% little, appmain 1%); (6) NEW LEAD: pri-92 ud_rp_thread (SWEET REPLAY late max 96-651ms, SWEET HID dt max 101-656.8ms, p5=0.0ms catch-up bursts) and SWEET SCANOUT (stalls>=100ms max 578.7-656.6ms) stall simultaneously to within 0.2ms mid-drag on home-today/home-full/settings-top/switcher while INTID 115 VIRQ stays flat at 11.1ms (max 223-321us). Next: trace one 100-650ms stall with kdebug/sweet-trace, then Stage 1 (sweet_fast_abstime + SweetAccelerator contiguous seg walk).
- 2026-12-20 03:38 GPU-26/antigravity [r27-164 (0A8E6889)]: Root cause of 100-657ms freezes FOUND & PROVEN (verified driver+userland): sweet_power.c:227,249,436 mixes 24 MHz mach_absolute_time() with 19.2 MHz SWEET_BC QTimer under tb24=1, pushing broadcast timer CVAL +0.25x uptime (~510s at 35m) into the future. Live proof gpu26-idle0-proof (kern.sweet_idle=0, restored to 2): SWEET REPLAY late p50/p99/max dropped from 50/25600/476377-651294us to 50/100/74-90us across all 4 cases (8640 samples, dt 5.5/5.5/5.5/5.6ms); settings-top & switcher hit hitch3+ 0.0% / 4+v 0 / stalls100=0(0ms) / max 22.2-22.3ms; home-full hitch3+ 4.2->2.1%, stalls100 11->5. Also note state/redfin.toml has a pre-existing TOML duplicate key at line 130 (did not touch). Next: fix sweet_bc_program_locked() to convert live delta (min - now_abs)*4/5 onto cnt (+expose bc_fires/bc_kicks in sweet_idle_stats) alongside Stage 1 (sweet_fast_abstime + SweetAccelerator seg loop).
- 2026-12-20 04:00 GPU-26/antigravity [r27-165 (8990739E)]: Stage 1 verified on r27-165 (8990739E, task/GPU-26 eacfa44/82ebe89/555f2cf, >12 min uptime, panic 0, CRASH 0, sgfsr 0, kern.sweet_idle=2 ON, bc99040/101020 err0): (1) sweet_power.c tb24 broadcast timer fix (eacfa44) cut SWEET REPLAY late max from 96-651ms to 221-448us across all 15 runs (30,560 samples) WITH kern.sweet_idle=2 ON; vs gpu26-base-r164: settings-top 1v 97.4->99.6% h3+ 0.6->0.0% stalls100 2->0 max 77.9->22.2ms, switcher 1v 70.5->71.5-74.1% h3+ 4.7->0.1-0.3% stalls100 7->0 max 77.8->32.6ms, home-full 1v 90.2->91.9% h3+ 4.2->1.9% stalls100 11->7, cc 1v 54.0->56.7%; transition-bench(3r) active frames 1771->3892 (+120%), touch-active 2v 17.7->7.6% (-57%) 3v 1.8->1.0% 4+v 3.3->1.8% h3+ 5.1->2.8% (-45%), key->display on 504->119ms (-76%), swap->latch 15.2/50.1->13.2/36.5ms; (2) sweet_fast_abstime (82ebe89) ABAB (fa1 vs fa0): cc 1v 56.7-57.3 vs 54.6-57.0% tot p50 25.8 vs 26.4ms, switcher h3+ 0.1-0.3 vs 0.3-0.4%, home-full tot p95 68.6 vs 85.7-89.0ms; (3) SweetAccelerator contiguous seg walk (555f2cf) clean, 0 SMMU/GPU faults. Verified (driver + userland). Next: owner decision to merge Stage 1 (r27-165) or continue directly to Stage 2 (HakiosMetal kRecentSurfaces=16 + slab zero=false + dladdr cache + bindcache + compiling[] UTILITY QoS + 1 Hz Clock icon).
- 2026-12-20 04:26 GPU-26/antigravity [r27-165 (8990739E)]: Stage 2 verified (userland + UBWC-off shots) on r27-165 + HakiosMetal 55b3f2c (464/0, 18/0, 230/0 host tests) + SweetFPS 73e61e9: (1) Clock icon 1 Hz hook active on SpringBoard (26153->26163 frames in 10s = 1.00 Hz, -91% vs 11.4 Hz); (2) UBWC-off linear shots gpu26-s2-vis-{home,switcher,cc,settings} all clean, zero artifacts, UBWC restored ON; (3) UBWC-ON gpu26-s2 vs r165: cc 1v 59.4% (new best, even L1 75.7C!), switcher h3+ 0.0% stalls100=0 s2l p95 14.9ms (vs 18.6ms), home-flicks 1v 87.2% h3+ 4.8% 4+v 8 s2l p50 7.4ms, settings-top 1v 99.4% h3+ 0.1%, transition-bench(3r) p95max 44.5ms (vs 89.1ms) 4+ 46 (vs 166) key->display 103ms. (Note: owner saw cyan UBWC stripe photo at 04:19:24 from temporary sctl kern.sweet_ubwc_disp=0 mismatch before sweetctl render restarted backboardd with HM_UBWC_DISPLAY=0.) Next: RAM-boot r27-166 (Stage 3: 3d5af2d RelbufInfo type 9 + FrameInfo v2) and A/B test.
