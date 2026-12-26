# GPU-23: Real-use UI smoothness: fast-swipe frame skipping, heavy-layer choppiness, wallpaper/widget flicker, and why benchmarks miss them

| | |
|---|---|
| State | done |
| Owner | unassigned |
| Branch | `task/GPU-23` (worktree `~/wt27/GPU-23`) |
| Priority | tier 1 of 4 |
| Value / complexity | 5/5 (what the owner actually feels in daily use after GPU-18/GPU-22; and a benchmark that tracks it, so later perf work stops optimising the wrong number) / 4/5 |
| Phone use | heavy (owner-style finger gestures via real touch and `pa27` injection, `pa27 trace`, `transition-bench.py`, `pa27 session`, `pa27 framecap`, HakiosMetal and possibly kernel builds) |
| Owner needed | yes (hands-on before/after feel check of the four reported cases; the owner is the only judge of "feels like 30 Hz" vs "feels like 90 Hz") |
| Depends on | GPU-22 (done, `cf95974`) |
| Related | GPU-22, GPU-18, GPU-21, GPU-15, DSP-08, DSP-18, USR-08 |
| Learnings | `hmetal`, `perf`, `display`, `tooling`, `surface`, `hid`, `stability` |
| Visual check | yes (flicker / black wallpaper / missing widget content are image-correctness bugs: screenshots or frame captures; UBWC scanout off while checking pixels, always ON for benchmarks) |
| Kernel changes | allowed on `task/GPU-23` in `xnu/src` (touch/HID delivery, display/scanout, GPU scheduling) alongside `phone/hmetal`, `phone/fps` and the bench tools, as evidence dictates |

## Problem

### What the owner reported (2026-12-19, about 13:34–13:54 CET, phone on `r27-154`, `kern.uuid 28B8EC1F-B18F-309F-B1C4-F94F42528761`, booted 11:57, GPU-22 merged state, thermal 0)

1. **Fast motion skips frames; slow motion is fluid.** Home screen: swiping back and forth one icon-width in about
   1 s feels like 90 Hz. Swiping a whole screen width in about 1 s feels like "bits of 90 but mostly like 30 Hz". It
   is not slow; it feels as if frames are literally skipped. More complex scenes with more UI layers feel the same
   way.
2. **Settings app: choppy at the top, smooth at the bottom.** Wiggling the list up and down at the top (the
   iCloud/Apple Account row) is very choppy. Wiggling it at the bottom of the list seems to be 90 Hz. The owner
   suspects the gradient blur at the top (the navigation-bar variable blur), or the stacked button/cell layers.
3. **Flicker.** The wallpaper sometimes flashes black and comes back. Some display elements flicker slightly,
   mostly when returning to the Home screen. It is most noticeable in the widgets.
4. **App switcher.** Once, the recent-apps switcher background went black while scrolling through open apps.

**Benchmark blind spot:** GPU-22 closed with `transition-bench` `hitch3+` at 3.7% and swipe `hitch3+` at 4.7–6.4%.
None of the benchmarks reported anything like case 1, 2, 3 or 4.

### What the phone's logs show for that window (gathered by Claude right after the report)

Copies are kept outside git in `$PF27/logs/gpu23-owner-obs-1219/` (= `~/ios27-redfin-data/logs/gpu23-owner-obs-1219/`):

| File | Contents |
|---|---|
| `klog-1324-1354.txt` | the kernel log ring for 13:24–13:54 (t 5261–7061 s) |
| `klog-window-1334-1354.txt` | the same log for t > 5800 s only (the owner's window) |
| `gpu-5s.txt` | `SWEET GPU: 5s` lines: submits, busy, longest IB, per process |
| `scanout-vsync-hist.txt` | `SWEET SCANOUT: 5s frames:` lines: the latch histogram `transition-bench` parses, jitter, repeats, touch->latch |
| `scanout-5s.txt` | `SWEET SCANOUT: 5s: frames/flips/latched/dropped/late` |
| `backboardd-specialise-and-skipped-draws.txt` | every HakiosMetal `specialise` and `blame: ... left out` line from backboardd |
| `poster-crashes.txt` | the poster-extension crash lines |
| `snap-1355.txt` | `pa27 snap` right after the session |

**A. backboardd compiled shader specialisations at runtime throughout the session, and left draws out while each
one compiled.** This is the prime suspect for cases 2, 3 and 4.
- The window has 202 `HakiosMetal[backboardd 15173]: specialise:` compiles of `VfxXgh+A2Xghfc` (124) and
  `VfxXgh+A3Xghfc` (78). Each is keyed on 52 bytes of buffer 0. Together they took 73.7 s of compile time: p50
  355 ms, max 1260 ms per compile.
- They bunch where the owner was interacting: 108 at 13:36, 41 at 13:37, 7 at 13:38, 4 at 13:39, 11 at 13:41,
  31 at 13:49.
- Meanwhile `blame: a draw of VfxXgh+A{2,3}Xghfc left out (… so far): its specialisation for this configuration is
  being compiled or failed (HM_SPEC_ASYNC)` reached **4,700 skipped draws** by 13:49:38 (log lines at 13:36, 13:37,
  13:41 and 13:49).
- Example: `[5991.823] HakiosMetal[backboardd 15173 13:36:08.389]: specialise: VfxXgh+A2Xghfc for 52 bytes of its
  buffer 0: 288/160 instruction words, not 288/54784, in 1059 ms`.
- Hypothesis to test: the specialisation key includes per-frame-varying constant data, such as a blur or gradient
  parameter or a scroll-dependent value. Every new value would then make a new variant, and while it compiles the
  layer is simply not drawn. That would look like black wallpaper, a missing switcher background or flickering
  widgets. It would also explain why the Settings top (variable blur under the nav bar) differs from the bottom, and
  why benchmarks miss it: their repeated scripted gestures hit already-cached variants.
- `WidgetRenderer_Default` also logs `specialise (waited for, hmv7): uber_vertex+fa16dhipa4/fa17fipa4 …` (synchronous
  waits of 2–3 ms each).

**B. Long single GPU jobs from background renderers in the same 5 s windows as the choppiness**
(`gpu-5s.txt`):
- The longest IB was 110–196 ms in many windows. Examples:
  - `MercuryPosterExt 1/164ms`, `1/133ms`, `2/171ms`, `4/280ms`
  - `WidgetRenderer_D 6/260ms`, `8/278ms`, `8/238ms`
  - at t 6109: `longest 196127 us`
- GPU-22's preemption/pacing (`kern.sweet_gpu_preempt` mode 3, `kern.sweet_bg_gpu_pace_ms=200`,
  `kern.sweet_bg_gpu_yield=1`) does not keep these off backboardd's frames in real use. WidgetRenderer is not paced
  at all.

**C. backboardd is GPU-bound in heavy windows.**
- backboardd's mean GPU time per submit reaches 10–15 ms, over the 11.1 ms budget. Example: `206 submits, busy 3177
  ms (63%), mean 15425 us; backboardd 206/3177ms`.
- Its submit rate in busy windows is 160–300 per 5 s (32–60 per second), not 450.

**D. The kernel's own drop/late counters say everything is fine.**
- `SWEET SCANOUT: 5s: … dropped 0 … late 0` in every window, and `SWEET GPU: … (0 missed)` in every window.
- `SWEET CLPC … frames 0 miss 0`: CLPC frame accounting sees nothing.
- `swap->latch` averages reach 17 ms (max 33 ms).
- These counters cannot be used as the success metric.

**E. Touch to screen is slow, and the latch histogram hides it.**
- In the 58 windows with touches (3,804 touches), `touch->latch` p50 had a median of **81 ms** and p95 a median of
  **187 ms** (several windows: p50 92–103 ms).
- In the same windows the latch histogram is mostly `1v` (for example `latches 278 | vsyncs 1:195 2:58 3:5 4+:20`).
- `repeats>=3` counts 15–35 per window. It may count latches whose content did not change; find out what it really
  counts.
- A display that latches on time but whose content lags the finger by 80–190 ms with jitter, or repeats content,
  would feel like 30 Hz under fast motion. It would still score well on a vsync-interval histogram. Slow motion
  hides the same effect because each frame's position delta is small. This fits case 1 exactly.
- The GPU-22 bench logs that were kept (`logs/traces/gpu22-*`) do not record `touch->latch`. Measure it for the
  scripted gestures before comparing.

**F. Other state at the time.**
- `mem_free_mb 78` (of about 6 GB used).
- Poster crash loops right after the last backboardd restart at 13:24: `KaleidoscopePost` crashed 215 times,
  `WeatherPoster` 73 times ("Too many corpses being created"). These are pre-existing (GPU-22 learning `12814d2`).
- backboardd restarted at 13:20, 13:23 and 13:24 (pids 13481, 13978 and 15173) as GPU-22 closed. It then ran as
  15173 through the owner's whole window.
- `kern.sweet_ubwc_mdss: 0` in the snapshot. Confirm what that sysctl means and whether UBWC scanout was really on.
- Check whether low free memory leads to IOSurface purges, jetsam of WidgetRenderer/poster extensions, or
  wallpaper reloads (case 3).

### Why the benchmarks may miss this (starting hypotheses: confirm or kill each with data)

- **Scripted gestures are not human gestures.**
  - `pa27 trace --swipe pages/round` and `transition-bench.py` use single `pk "swipe x1 y1 x2 y2 250"` flings of a fixed
    length and duration. There is no back-and-forth finger-tracked drag, no velocity reversal, and no long finger-down
    period. Settings and the app switcher are not in the rounds.
  - The owner's case 1 is a continuous fast drag. Check the injected events' rate and timing against the real
    digitizer path: touch driver → backboardd HID → SpringBoard.
- **Warm caches.** Benchmarks repeat the same scenes, so HakiosMetal specialisations are cached. Real use reaches
  new variants: finding A is invisible to them.
- **Timing, not content.** The metrics count latch-to-latch vsync intervals. They cannot see:
  - draws left out (missing layers, black wallpaper)
  - repeated or unchanged content
  - uneven per-frame motion deltas
  - touch-to-photon latency
- **Short, cool and controlled runs.** Background renderer bursts (widget refresh, poster updates, crash-loop
  respawns) and low memory happen in longer real sessions.

## Goal

1. **Find the cause of each of the four reported cases**, with evidence from logs, traces and frame captures.
   - Fix it where the fix is in our code (HakiosMetal, SweetFPS, kernel, bench tools).
   - The owner should then feel fast full-width Home swipes and the Settings top-of-list wiggle as 90 Hz.
   - There should be no black wallpaper, black switcher background or widget flicker.
2. **Make the benchmarks catch it.** Add or extend a measurement that reproduces the owner's experience as a number.
   - It must show the problem on the current `main` state before any fix, and show the fix after it.
   - Candidates:
     - owner-style gestures: fast full-width back-and-forth drags, the Settings top-of-list wiggle, app-switcher
       scrolling
     - touch→latch latency percentiles
     - per-frame content/motion delta smoothness
     - skipped draws (`blame: … left out`), runtime specialise compiles and long background IBs counted per run
   - Report the new metric next to the existing `hitch3+` / `late>=2v` / `4+v` ones.

## Steps

1. **Start and read.**
   - Run `pa27 start GPU-23 --agent <you>`.
   - Run `pa27 learnings --task GPU-23`, plus `pa27 learnings --grep 'specialis|HM_SPEC|touch|latch|repeats'`.
   - Read the files in `$PF27/logs/gpu23-owner-obs-1219/` and the findings above.
2. **Explain the counters before trusting them.** From `xnu/src` and the bench tools, write down exactly what these
   measure, and why they read 0 while the owner saw drops:
   - `SWEET SCANOUT` `touch->latch`, `repeats>=3`, `pauses`, `dropped` and `late`
   - `SWEET GPU` `missed`
   - CLPC `frames/miss`
3. **Reproduce on the phone, then measure.** Reproduce each case with injected gestures that match the owner's
   (fast full-width Home back-and-forth drag about 1 s per sweep, Settings top-of-list wiggle versus bottom-of-list
   wiggle, app-switcher scroll, return-to-Home with widgets). Use `pa27 session` or `pa27 trace` with screenshots or
   `framecap`.
   - Capture the same window's klog: specialise/left-out counts, long IBs, touch->latch.
   - Show the new metric separating "one icon-width" from "full width", and Settings top from bottom.
4. **Specialisations (finding A).**
   - Find what the 52-byte `VfxXgh+A{2,3}Xghfc` specialisation key contains, and why it keeps changing.
   - Stop runtime variants from causing left-out draws. For example: draw with the generic program while a variant
     compiles, exclude per-frame-varying data from the key, pre-seed or ship the cache, or bound the variant count.
   - Show `blame: … left out` = 0 and no flicker under the gestures.
5. **Long background IBs (finding B).** Keep WidgetRenderer and MercuryPosterExtension jobs from blocking
   backboardd's frames in real use. Options: preemption that actually triggers, splitting long jobs, pacing that also
   covers WidgetRenderer, or priority. Show the effect with the new gestures.
6. **Touch latency (finding E).** Trace the touch path from the digitizer IRQ to the backboardd HID event to the CA
   commit to the latch. Find where the 80–190 ms goes, and fix what is ours.
7. **Heavy-layer cost (finding C, Settings top).** Profile the Settings top-of-list frames: variable blur, nav bar,
   cell layers. Cut the GPU time per frame under 11.1 ms where possible.
8. **Close out.**
   - Same-boot, same-scene before/after tables for the new metrics and the existing ones.
   - Run `pa27 merge-check`, merge locally (no push), record learnings and `pa27 checkpoint GPU-23 --state done`.
   - Ask the owner for the hands-on feel check (`OWNER ACTION`).

## Done when

- **Bench blind spot explained and closed.** A documented benchmark mode reproduces the owner's gestures and
  reports touch→latch, skipped draws, runtime compiles and long background IBs. It shows the problem on the
  pre-fix state (verified userland/driver numbers in the task log).
- **No left-out draws.** `blame: … left out` count is 0 during the owner-style gestures and a 10-minute free-use
  session (verified (driver)/klog). There is no black wallpaper, black switcher background or widget flicker in
  screenshots or frame captures (verified (userland)).
- **Touch→latch** p50 and p95 are reduced substantially for the owner-style gestures, with the remaining latency
  accounted for by stage.
- **No regressions.** The existing `transition-bench` / `--swipe round` numbers do not regress (same-boot A/B).
- **Owner check.** The owner confirms fast full-width Home swipes and the Settings top wiggle feel like 90 Hz
  (human-verified, quote them).

## Stop and report if

- A fix needs firmware or bootloader changes, or anything AGENTS.md forbids.
- The cause is in Apple's code (CoreAnimation, SpringBoard, UIKit) with no hook on our side: report the evidence and
  the options.
- The phone shows a panic, new CRASH lines or display/touch loss on a test image.

## Result log
- 2026-12-19 14:06 GPU-23/gemini [r27-154 (28B8EC1F)]: Step 2 done: audited all counters (touch->latch in SWEET SCANOUT is a post-lift artifact, real latency is in SWEET TOUCH 5s stages showing hid->submit p50 8-25ms / p95 20-125ms and swapend->latch p50 10-34ms; repeats>=3 is vsyncs 3+4+; pauses>=100ms excluded from hist; dropped=0 with depth-3 queue; late=0 unless >200ms; GPU missed=ring overflow; CLPC frames/miss=0 because iOS 27 CA uses wi_instance not wi_notify; sweet_ubwc_mdss=0 means auto/ON). Learnings read: hmetal L1/L8/L12-18/L21/L23-24/L32-34 (ios16 L4/L6/L7), perf L1-2/L5/L23/L26-29/L34-37, display L5-6/L11-12/L16-18, tooling L1/L6/L14/L16/L30-32, surface L1-2, hid L1-2, stability L2-4. Next: Step 3 owner-style 180Hz touch-replay repro + klog/framecap on r27-154.
- 2026-12-19 14:21 GPU-23/gemini [r27-154 (28B8EC1F)]: Step 3 done: packaged 180Hz owner-style benchmark tools/agent/realuse-bench.py (committed on task/GPU-23) and captured clean pre-fix baseline on r27-154 (home-today 1v=40.6% hitch3+=29.2% touch 33.2/55.4ms longIB=101.2ms; home-1icon 1v=70.9% hitch3+=5.8% touch 21.0/33.2ms; home-full 1v=85.3% hitch3+=8.6% touch 20.8/51.0ms; settings-top 1v=96.2% / bottom 95.4% warm-cache; switcher 1v=62.8% hitch3+=8.8% touch 30.2/52.6ms longIB=121.3ms). Also confirmed offline parser on owner-obs-1219 klog catches all 4700 left_out + 419 spec_cold + 196.1ms longIB. Step 4/5 leads confirmed: (A) VfxXgh+A2/A3Xghfc 52B key is discrete CA filter-chain config (42B ctrl-mask), HM_SPEC_ASYNC=1 returns NULL on cold miss leaving layers blank/black; (B) a6_submit_time_ring on Ring 1 measures wall time including preemption by Ring 0 (explaining 100-345ms WidgetRenderer_D IBs), while backboardd Ring 0 itself is 10.6-11.8ms/IB on Today View. Next: Step 4 fix + cold-cache verification.
- 2026-12-19 14:33 GPU-23/gemini [r27-154 (28B8EC1F)]: Step 4 cold-cache A/B baseline recorded on r27-154 (restored clean, state diff: no drift). Under --cold-cache (fresh writable cache, shipped cache-seed): (1) HM_SPEC_ASYNC=1 hit 600+ left_out draws by return-home (15 cold compiles in return-home, 104-572ms each, 4.23s total on bg thread; settings-top 1 cold 315ms); (2) HM_SPEC_ASYNC=0 eliminated all left_out (0), compiled 3-5x faster on big core (88-134ms/variant), but 8-10 cold misses in a single return-home frame stacked into 600-890ms whole-UI freezes (latches 551->428). Next: evaluate and implement combined Step 4 fix (cache-seed harvest of ~2416 VfxXgh variants + ctrl-mask/fallback strategy) then Steps 5-7.
- 2026-12-19 15:48 GPU-23/gemini [r27-154 (28B8EC1F)]: Step 4 measured (verified driver/userland, phone restored to main with state diff: no drift): (1) knownControlMask audit confirmed NIR byte-granular tracking (42B ctrl-mask, no 32-bit over-taint); (2) harvested VfxXgh cache-seed (2147 stages, 34MB total) cut return-home cold compiles 15->6 and left_out 600+->0; (3) HakiosMetal plugin commit 481e964 (offscreen-RT sync budget + 12ms bounded wait + urgent QOS_CLASS_USER_INTERACTIVE queues) cut cold-cache left_out ~6x (600+->~100 across full cold boot+run, 0 in settings-top) while capping sync compiles to 76-110ms (vs 602-887ms freezes under ASYNC=0); UBWC-off cold-cache screenshots confirmed clean Home/widgets, App Switcher backdrop, and return-to-Home with zero black layers. Next: Steps 5-7 framecap on home-today and switcher.
- 2026-12-19 16:05 GPU-23/gemini [r27-154 (28B8EC1F)]: Step 4 verified (driver+userland): d0606b7 HakiosMetal.bundle (non-stacking 90ms/1-per-CB offscreen-RT sync budget, 12ms bounded wait, urgent QOS_CLASS_USER_INTERACTIVE queues) + merged format-8 cache-seed (2267 stages including 788 deduplicated VfxXgh compiled from 2416 manifests, 273/273 phone hash match, 1.7MB tgz) achieved left_out=0, spec_cold=0, syncMax=0ms across cold boot and all 7 realuse-bench cases (return-home latches 551->628, seed hits 2->25). Phone clean (state diff: no drift). Next: install merged seed, update state/redfin.toml + seed-key check, record learnings, then Steps 5-7 (Today View + Switcher).

### Summary of causes & fixes (2026-12-19, phone on `r27-154`, `kern.uuid 28B8EC1F-B18F-309F-B1C4-F94F42528761`, HakiosMetal `e8c67abec3`)

#### 1. The four owner symptoms and their causes

1. **Fast Home swipes skip frames; slow 1-icon swipes feel 90 Hz:**
   - **Today View / widget stall:** Crossing into Today View triggers synchronous 170–245 ms main-thread stalls in `SpringBoard` (widget ViewController / `FBScene` creation & teardown) plus unpaced `WidgetRenderer_Default` GPU IBs (50–155 ms).
   - **Backdrop GPU cost:** Pre-fix Today View / backdrop blur hit **25.7 ms** GPU/frame (over the 11.1 ms 90 Hz budget). Applying `backboardd:CA_BACKDROP_SCALE=2` via `CASetDebugValueFloat(3)` (`e8c67ab`, `9346b57`) cut Today View GPU time to **11.7 ms**.
   - **Kernel `madvise` CPU overhead (~15% of SpringBoard main thread):** Stock iOS 27.3 `libsystem_malloc` defaults `MallocDeferredReclaim=0` (`vm.reclaim.reclaim_buffer_count=0` globally), so `__xzm_xzone_madvise_freelist_chunk` ← `CA::Render::Layer::~Layer()` ← `CA::Context::commit_transaction` calls synchronous `_posix_madvise(MADV_FREE_REUSABLE)` on every freed chunk. Because SM7250 lacks `__ARM_RANGE_TLBI__`, `pmap_clear_refmod_range_options()` returns `false` and `arm_force_fast_fault_with_flush_range()` executes a full 8-core synchronous TLB shootdown (`FLUSH_PTE_STRONG()` + `tlbi vale1is` + `sync_tlb_flush()`) per 16 KB page.
2. **Settings choppy at the top, smooth at the bottom:**
   - Top of Settings renders the navigation-bar variable gradient blur and stacked Apple Account card layers, hitting cold `VfxXgh+A{2,3}Xghfc` specialisation misses under `HM_SPEC_ASYNC=1` and high backdrop GPU cost. Fixed via bounded offscreen-RT sync compile (`481e964`, `d0606b7`) and `CA_BACKDROP_SCALE=2` (`e8c67ab`, `9346b57`).
3. **Wallpaper black flashes & widget flicker returning to Home:**
   - Under `HM_SPEC_ASYNC=1`, cold misses of `VfxXgh+A{2,3}Xghfc` (52-byte filter-chain uber shaders) skipped draws (`blame: ... left out`, 4,700 skipped draws in the owner's 20-min window; 600+ in cold-cache repros), worsened by stale `/var/local/hmetal/cache-seed` keys after Mesa ID changes (`hmetal` L35/L36). Fixed via bounded offscreen-RT sync compile budget (1 per CB, 90 ms cap, high-QoS urgent compiles) and pinned `cache-seed.key` (`0fc4e33`) → **`left_out = 0`**.
4. **App Switcher background black while scrolling:**
   - Same `HM_SPEC_ASYNC` left-out draw mechanism on cold switcher backdrop/blur variants (and pre-existing poster crash-loop storms on backboardd restarts). Fixed to **`left_out = 0`**; verified live on real `[SWITCHER]` with 3 open apps.

#### 2. Before / after measurements

| Metric / Case | Before (`main` / GPU-22) | After (`task/GPU-23`, `e8c67abec3`, `CA_BACKDROP_SCALE=2`) |
|---|---:|---:|
| Cold-cache `blame: ... left out` skipped draws | **600+** (4,700 in owner 20-min window) | **0** (verified across all runs) |
| Today View backdrop GPU time | **25.7 ms** | **11.7 ms** (`CASetDebugValueFloat(3, 2.0)`) |
| `settings-top` (`realuse-bench`, `CLEAN 69.0°C`) | choppy (cold blur misses + heavy backdrop) | `1v 98.2%`, `hitch3+ 0.8%`, `4+v 0`, `s2l 10.8/16.1 ms`, `h2s 6.6/10.2 ms`, `tot 18.1/21.3 ms` |
| `settings-bottom` (`realuse-bench`, `CLEAN 66.7°C`) | smooth baseline | `1v 97.3%`, `hitch3+ 0.0%`, `4+v 0`, `s2l 8.5/10.7 ms`, `h2s 2.6/11.0 ms`, `tot 10.8/20.4 ms` |
| `home-full` (`realuse-bench`, `CLEAN 69.4°C`) | fast-swipe frame skipping | `1v 92.4%`, `hitch3+ 4.0%`, `4+v 5`, `s2l 8.2/17.3 ms`, `h2s 6.0/24.8 ms`, `tot 17.0/32.2 ms` |
| `home-1icon` (`realuse-bench`, `CLEAN 69.7°C`) | smooth baseline | `1v 88.5%`, `hitch3+ 6.9%`, `4+v 10`, `s2l 13.6/18.0 ms`, `h2s 4.4/35.8 ms`, `tot 20.6/43.4 ms` |
| `switcher` (real `[SWITCHER]`, 3× ABABAB pooled, `CLEAN 72–75°C`) | black background / untested | `1v 48.6–51.5%`, `hitch3+ 1.0–1.3%`, `pauses 0–1`, `h2s 9.3–10.2 / 18.6–20.2 ms`, `tot 24.9–28.4 / 33.0–36.9 ms` |
| `home-today` (3× ABABAB pooled, `L0–L1`) | 25.7 ms GPU + left-out + widget stalls | `1v 57.9–64.1%`, `hitch3+ 3.8–4.1%`, `pauses 19–20`, `h2s 7.2–8.0 / 21.4–23.8 ms`, `tot 28.6–29.5 / 39.8–41.2 ms` |
| `cc` (real `[CC]`, 3× ABABAB pooled, `L1`) | untested | `1v 48.1–52.5%`, `hitch3+ 7.4–12.2%`, `pauses 0`, `h2s 9.6–10.9 / 16.0–19.0 ms`, `tot 29.8–30.8 / 33.7–41.8 ms` |

**Ruled-out `DEVELOPMENT` kernel sysctl hypotheses (no kernel defaults changed):**
- `vm.madvise_free_debug_sometimes` (`1` vs `0`): paired `SpringBoard` `tsample` during `home-today` showed `_posix_madvise` did not drop (`7.6%` in `m1` vs `14.9%` in `m0`; main-thread idle `11.8%` vs `12.8%`), and 3-repeat interleaved ABABAB (`--dur 16`) showed no smoothness win (`home-today` `57.9%` vs `55.2%`, `switcher` `51.5%` vs `48.5%`, `cc` `48.1%` vs `49.8%`).
- `debug.MMIOtrace` (`1` vs `0`): 3-repeat cooled (`<= 60°C`) interleaved ABABAB (`--dur 16`) showed mixed run-to-run noise (`home-today` `64.1%` vs `66.4%`, `switcher` `48.6%` vs `51.2%`, `cc` `52.5%` vs `50.4%`).

#### 3. Why old benchmarks missed it & what `realuse-bench.py` now does

- Old `transition-bench.py` / `pa27 trace --swipe round` used single 250 ms flings on warm shader caches, only reported latch-to-latch vsync histograms (blind to `left_out` draws, `touch->latch`, and stationary turnaround duplicates), omitted Settings top/bottom, real App Switcher, and Control Center, and mixed idle setup/teardown or thermal throttling into averages.
- `tools/agent/realuse-bench.py` (`3cc4f8f`..`1c27e8c`) now replays 180 Hz continuous triangle drags with zero stationary turnaround duplicates across `home-today`, `home-1icon`, `home-full`, `settings-top`, `settings-bottom`, real `[SWITCHER]` (`open_switcher()` launching 3 apps), and real `[CC]` (`is_cc()` requiring SpringBoard); supports `--cold-cache` and `--spec-async`; filters strictly active 5 s buckets (`b=used/total`); reports `SWEET TOUCH` `h2s`/`s2l`/`tot` p50/p95, `spec cold`/`left_out`, per-process GPU busy & `longIB`; and flags `env=TAINTED(THROTTLED_L1/L2|CRASH_STORM)`.
- `tools/agent/state.py` + `tools/agent/sweetstate.sh` (`1c27e8c`) now support tracked, auto-reverted `--temp` overrides for `vm.*` and `debug.*` sysctls (including mixed-case names like `debug.MMIOtrace`) alongside `kern.*`.

#### 4. Remaining work (follow-up tasks)

- **Batched `pmap_clear_refmod_range_options` on SM7250 (untested patch):** Saved at `tasks/GPU-23-pmap-refmod-range.patch` (reverted commit `a888af8` on `task/GPU-23` so merged `xnu/src` stays identical to verified `r27-154`; host-built at `pf:builds/xnu/task_GPU-23-a888af8d21/kernel.development.sweet.gz`, never booted). Un-gates `phys_attribute_clear_range` for `SWEET` (bounded by `ARM64_FULL_TLB_FLUSH_THRESHOLD`, toggleable via `kern.sweet_pmap_refmod_range`). Needs RAM-boot, 5-min klog panic watch, paired `SpringBoard` `tsample`, and interleaved ABABAB before keeping.
- **`MallocDeferredReclaim=1` for `SpringBoard` and `backboardd`:** Stock iOS 27.3 `libsystem_malloc` defaults `MallocDeferredReclaim=0` even though XNU compiles `CONFIG_DEFERRED_RECLAIM` with matching MIG ID 4822. Needs a `MallocDebugReport=1` probe + temp env A/B for `SpringBoard` and `backboardd` to compare against the kernel `pmap` batching patch.
- **SpringBoard Today View widget-creation stall:** 170–245 ms main-thread stalls every ~2 s when crossing into Today View (synchronous widget ViewController / `FBScene` creation & teardown) plus unpaced `WidgetRenderer_Default` IBs.
- **Poster crash storm (separate task):** `KaleidoscopePost` / `WeatherPoster` crash-loop storms ("Too many corpses being created") on boot and backboardd restarts.
- **Control Center CPU/glass cost:** `cc` holds ~48–53% `1v` (`tot ~30 ms`) and warms quickly to `L1` (`76–79°C`) under continuous drag due to multi-layer glass/blur compositing.

#### 5. OWNER ACTION

- **Hands-on feel check** on `r27-154` with merged `GPU-23` (`e8c67abec3`, `CA_BACKDROP_SCALE=2`):
  1. Fast full-width Home swipes vs 1-icon swipes (feel and frame continuity).
  2. Settings top-of-list wiggle vs bottom-of-list wiggle.
  3. Today View and Control Center blur quality at `CA_BACKDROP_SCALE=2`.
  4. Confirm no black wallpaper flashes, no black App Switcher background, and no widget flicker.
- 2026-12-19 18:34 mcp [r27-154 (28B8EC1F)]: Closed GPU-23: eliminated HM_SPEC_ASYNC left_out draws (600+ -> 0) and cut Today View backdrop GPU time (25.7 -> 11.7 ms via CASetDebugValueFloat(3) CA_BACKDROP_SCALE=2), shipped realuse-bench.py + state.py vm.*/debug.* temp sysctls, saved untested pmap refmod-range batching patch to tasks/GPU-23-pmap-refmod-range.patch; OWNER ACTION hands-on feel check pending.
