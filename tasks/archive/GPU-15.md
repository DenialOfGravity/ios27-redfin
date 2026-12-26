# GPU-15: Optimize SpringBoard Lock Screen RenderBox passes: cold RGBA16Float fbRead GMEM, 2-byte R16Float GMEM, and uber_vertex specialization

| | |
|---|---|
| State | done |
| Owner | GPU-15/gemini |
| Branch | `task/GPU-15` (worktree `~/wt27/GPU-15`) |
| Priority | tier 2 of 4 |
| Value / complexity | 3/5 (cuts the remaining 16.02 ms / 8.09 ms-worst-CB `SpringBoard` Lock Screen RenderBox clock update and eliminates cold-digit `sysmem` `fbRead` overdraw stalls) / 3/5 |
| Phone use | medium (`pa27 framecap --proc SpringBoard --commit --wait 65`, `transition-bench.py` A/B, UBWC-off `pa27 shot`) |
| Owner needed | no |
| Depends on | GPU-14 |
| Related | GPU-10, GPU-11, GPU-12 |
| Learnings | `hmetal`, `perf` |
| Visual check | yes (Lock Screen Liquid Glass clock digits & Home/CC visual verification via `pa27 shot` with `kern.sweet_ubwc_disp=0` during capture, restored to `1` after) |
| Kernel changes | none expected (`phone/hmetal/` only) |

## Problem

In `GPU-14`, live `pa27 framecap` profiling of `SpringBoard` on the Lock Screen across a minute tick (`logs/framecap/gpu14-sb-lock-1217-211108/report.txt`, `4` clock-digit CBs, `335` calls, `16.02 ms` total GPU, worst single CB `8.09 ms`) showed that while `GPU-11`'s `HM_DENY_WORDS=12288` specialization already collapsed `fa16jbipa4` (`37 ms x 2` -> `0.20–1.13 ms/pass`, `320` words / `7` regs) and `fa16dhipa4` (`25–45 ms` -> `64–192` words / `3–4` regs), three concrete `HakiosMetal` bottlenecks remain in RenderBox's 5-pass-per-digit pipeline:

1. **Cold `RGBA16Float` multi-draw `fbRead` passes forced to `sysmem` (Pass 0, `8.33 ms` across 4 CBs; CB 2 P0 alone is `4.72 ms`):**
   - Pass 0 runs `8` `uber_vertex+fa16dhipa4` draws with programmable-blend `fbRead` and heavy overdraw (`437k–1,136k` pixels on `128x268`–`198x272` targets; draw #93 alone is `2,259 us` for `774.5k` pixels on `198x272`). With no bound external textures, `TP:7/TP:6` miss is `96.0–99.6%` purely from `fbRead`.
   - Direct pixel-matched proof inside the same capture (`437,580` `LRZ:17` pixels):
     - **CB 1, P0 (`128x268`, `sysmem`):** `1,392.2 us`, `UCHE:27=206,454`, `UCHE:28=206,258`, `ALU=12%`.
     - **CB 4, P0 (`128x288`, `GMEM(3t)+bin`):** **`966.7 us` (`-30.6%`)**, `UCHE:27=3,508` (**`-98.3%`**), `UCHE:28=3,866`, `ALU=17.8%`.
   - Why CB 1/2/3 P0 stayed in `sysmem` while CB 4 P0 used `GMEM`: under `HM_GMEM=auto` (`phone/hmetal/upstream/src/render.cpp:1798`), `if (gmemAuto_ && last <= 5 && !intFbSmall)` forces any cold target shape (`last == 0`) to `sysmem`, and `intFbSmall` only exempts non-float (`hasIntColor`) targets; furthermore, `CommandQueue::preferGmem()` (`phone/hmetal/upstream/src/command.cpp:739`) always trials `sysmem` first (`runs[0] == 0 -> false`). On a Lock Screen clock digit whose bounding-box shape changes whenever a new digit appears (`198x272`, `128x268`, `96x224`), cold shapes take the slow `sysmem` path first.

2. **2-byte `R16Float` (`fmt=25`) passes rejected from GMEM (Pass 1 + Pass 2, `4.81 ms` — now the #1 single Lock Screen pipeline at `30%` of total GPU):**
   - `8` `uber_vertex+fa16jbipa4` (`320` words, `7` regs, `fbRead`, `memless`) draws across CB 1–4 (`CB 2`: `1,126 + 941 us`; `CB 1`: `670 + 478 us`; `CB 4`: `641 + 494 us`; `CB 3`: `261 + 196 us`) run at `8.3–12.8%` ALU and `23–40%` TP L1 miss.
   - `render::gmemPlan()` (`phone/hmetal/upstream/src/render_encode.cpp:3146-3150`) rejects `R16Float` with `"GMEM takes single-sampled 4- and 8-byte float or integer formats"` because `f.bytesPerPixel == 2` is excluded, even though A620 GMEM/RB supports 2-byte `FMT6_16_FLOAT` (`R16Float`) color attachments (as long as bin pitch/alignment and event-blit granule padding are handled).
   - *(Secondary pass-4 note: Pass 4 odd-sized `RGBA16Float` targets `129x267`, `195x270`, `66x195` totaling `1.40 ms` are also rejected at `render_encode.cpp:3161` due to missing `16x4` event-blit granule padding; verify whether single-draw Pass 4 actually benefits from GMEM or is already faster in sysmem.)*

3. **`uber_vertex` remains completely unspecialized (`3,616` words, `11` regs, heavy scratch `stp/ldp`) on every RenderBox draw:**
   - RenderBox passes the **identical 32-byte control struct** via both `setVertexBytes` (`VS[6]`) and `setFragmentBytes` (`FS[6]`) on every draw (e.g., `gpu14-sb-lock` seq 4 & 5: `020000000000000073f800000c000000070007000300010000001c0000000000`).
   - However, `hakios_metal_program_specialize()` (`phone/hmetal/upstream/src/c_api.cpp:1367-1372`) only specializes the fragment stage (`fsBitcode`) and links it against the unspecialized `base->program->vs`.
   - `compiler.cpp:545` notes `uber_vertex` executes heavy private-memory traffic (`~3,616–3,968` words, `67 stp + 51 ldp`). In `CB 2, P0` alone, RenderBox invokes `uber_vertex` across `64x10 + 63x7 + 64x10 + 63x7` = `2,162+` vertices per clock digit (`tri_strip v=64 i=10`, `tri v=63 i=7`), and `uber_vertex` is also executed across `iconservicesagent` and SwiftUI/RenderBox UI everywhere on iOS 27.3.

## Goal

Reduce `SpringBoard` Lock Screen RenderBox GPU cost (and general RenderBox `uber_vertex` overhead) by:
1. Letting small/medium non-UBWC `RGBA16Float` `fbRead` passes enter `GMEM` immediately (avoiding the cold-shape `sysmem` penalty),
2. Supporting 2-byte `R16Float` (`FMT6_16_FLOAT`) GMEM render targets where beneficial (or proving via A/B counter data whether single-draw `R16Float` `fbRead` wins in GMEM vs sysmem), and
3. Extending specialization (`HM_DENY_WORDS` / `hakios_metal_program_specialize`) to fold `VS[6]` (`uber_vertex`) alongside `FS[6]` when both receive the inline control buffer.

## Steps

1. **Cold `RGBA16Float` `fbRead` GMEM (`render.cpp` / `command.cpp`):**
   - Inspect `HM_GMEM=auto` (`render.cpp:1788-1805`) and `CommandQueue::preferGmem()` (`command.cpp:733-746`). Generalize `intFbSmall` (or add a dedicated `fbRead` rule) so non-UBWC `RGBA16Float` passes with `fbRead` (and/or memoryless depth) either record dual-path or trial GMEM first when `plan.tiles() <= 8` (note: check `backboardd` / `GPU-12` interactions so 1-draw non-overdraw passes don't regress).
   - Add host unit tests in `phone/hmetal/upstream/tests/render_test.cpp`.
2. **2-byte `R16Float` GMEM evaluation (`render_encode.cpp` / `fake_gpu.cpp`):**
   - Check Adreno 620 `RB_MRT_BUF_INFO` / `RB_BLIT_DST_INFO` / GMEM `base` & `binW * 2` alignment requirements for `FMT6_16_FLOAT` (`bytesPerPixel == 2`) in `render_encode.cpp:3146` and Turnip (`tu6_emit_mrt`, `tu_attachment_store`).
   - Add host tests (`render_test.cpp` + `fake_gpu.cpp`) and benchmark `CB 1–4` Pass 1+2 (`fa16jbipa4`, `4.81 ms` baseline) in GMEM vs `sysmem` using `pa27 framecap --proc SpringBoard --commit --wait 65 --ctr overview`. Keep `R16Float` in GMEM only if it beats `sysmem` (Pass 1/2 are 1 draw each with `load/store` + `fbRead`).
3. **`uber_vertex` specialization (`compiler.cpp` / `c_api.cpp` / `HMPluginResources.m` / `HMPluginSpec.m`):**
   - Run `stagedis` / host specialization test on `uber_vertex` with a captured `VS[6]` 32-byte constant buffer from `gpu14-sb-lock-1217-211108` (`020000000000000073f800000c000000070007000300010000001c0000000000`, etc.) to measure word-count, register, and `stp/ldp` scratch reduction before modifying the plugin.
   - If `uber_vertex` collapses cleanly (and `knownControlMask` keeps variant count small), extend `hakios_metal_program_specialize` + stage cache key + `hm-seed` to specialize VS alongside FS when `VS[6]` is bound inline and VS word count exceeds threshold.
4. **Device verification & A/B:**
   - Build `hmetal-mesa`, deploy via `pa27 overlay`, capture paired `SpringBoard` Lock Screen framecaps (`pa27 framecap --proc SpringBoard --frames 4 --commit --wait 65 --ctr overview`) comparing before vs after across `CB 1–4`.
   - Run 5-round `transition-bench.py` A/B to confirm `backboardd` / `SpringBoard` pacing holds or improves with `0` GPU/SMMU faults.
   - Capture UBWC-off `pa27 shot` of Lock Screen, Home, and Control Centre (`kern.sweet_ubwc_disp=0` during capture, restored to `1` immediately after) to confirm zero visual artifacts on Liquid Glass clock digits and icons.

## Done when

- **verified (host):** `phone/hmetal` upstream, transport, and e2e host test suites pass (`0` failed checks) with new unit tests for any enabled `fbRead` GMEM / `R16Float` GMEM / VS specialization paths.
- **verified (userland):** Paired `pa27 framecap --proc SpringBoard --commit --wait 65` shows measurable GPU µs reduction on Lock Screen `CB 1–4` (`< 16.02 ms` total / `< 8.09 ms` worst CB) with lower `UCHE` traffic, `transition-bench.py` holds or improves with `0` faults/resets, and UBWC-off Lock/Home/CC screenshots are visually clean.

## Stop and report if

- `uber_vertex` specialization explodes the stage-cache variant count (e.g. `> 50` unique VS masks on Lock/Home) or causes noticeable first-frame compile hitching (`SPEC_WAIT`), or
- Single-draw `R16Float` GMEM load/store overhead exceeds the `fbRead` savings on Pass 1+2 (keep `R16Float` in `sysmem` for 1-draw passes if so).

## Result log
- 2026-12-18 06:34 GPU-15/gemini [r27-111 (F2030801)]: Branched task/GPU-15 from task/GPU-17 (669d31d4c6). Read learnings hmetal (L13, L16, L22, L24, L25) and perf (L10, L23). Audited all 3 SpringBoard Lock Screen RenderBox bottlenecks in gpu14-sb-lock-1217-211108: (1) render.cpp:1814 intFbSmall excludes float RGBA16Float fbRead targets and preferGmem() trials sysmem first; (2) render_encode.cpp:3162 excludes 2-byte R16Float from GMEM; (3) all 48 setVertexBytes/setFragmentBytes draws in gpu14-sb-lock pass identical 32-byte VS[6]/FS[6] control structs (9 unique payloads), while hakios_metal_program_specialize only specializes FS. Running host uber_vertex specialization probe next.
- 2026-12-18 11:46 GPU-15/gemini [r27-111 (F2030801)]: Ready for owner test on r27-111 (F2030801). Branch task/GPU-15 @ a200f238e6 (branched from task/GPU-17 669d31d4c6), build builds/hmetal-mesa/task_GPU-15-a200f238e6 (460/18/227 a620 host tests, 0 failures); nothing promoted to state/redfin.toml on main and overlay dropped cleanly. Code defaults (all 3 ON): HM_GMEM_FBREAD=1, HM_GMEM_R16F=1, HM_VS_SPEC=1; startup cache-seed verified (backboardd 41.2 MB RSS, VfxXgh+A2/A3Xghfc cached in 1.18-1.55 ms, 0 mass recompile). Verified (userland) on r27-111: (1) 5-arm SpringBoard Lock Screen framecap A/B (UBWC on, exact-matched CB3 198x272 digit): Arm0 base 8104.3 us (UCHE27 806k) -> Arm1 FBREAD 5510.2 us (-32.0%, P0 -50.9%, UCHE27 -88.4%) -> Arm2 R16F 7636.9 us (-5.8%, P1+P2 -18.3%) -> Arm3 VS_SPEC 8127.9 us (+0.3% sysmem, uber_vertex 3616w/11r -> 64-384w/4-7r) -> Arm4 all-on 4820.5 us (-40.5%, P0 -53.2%, P1+P2 -23.9%, P3 -34.4%, UCHE27 -93.5%); total CB2+CB3 34.93 -> 25.02 ms (-28.4%); (2) UBWC-off Lock Screen shots (5-arm + settled same-minute pairs gpu15-rim-base vs fbread at 2:36 and base2 vs all at 2:38): 0.000 mean / max 0/255 bit-exact on DATE + CLK_FULL, 0 GPU/SMMU faults/crashes; (3) same-boot 5-round transition-bench.py A/B (gpu15-r111-all-on-5r vs all-off-5r): gpu busy 22331 ms (16%) vs 33492 ms (23%, -33.3%), backboardd 17125 vs 27117 ms, SpringBoard 91 vs 137 ms, longest IB 27.8 vs 29.6 ms, wakes key->disp 90 vs 108 ms, hitch3+ 19.4% vs 19.2%, median-p50 11.2 vs 11.2 ms. What to test: mount builds/hmetal-mesa/task_GPU-15-a200f238e6/bench/HakiosMetal.bundle via pa27 overlay, check Lock Screen clock minute ticks, Home/CC/app icons, and general smoothness (toggles SpringBoard:HM_GMEM_FBREAD, HM_GMEM_R16F, HM_VS_SPEC can be flipped to 0 independently if any artifact is seen).
- 2026-12-18 12:52 GPU-15/mcp [r27-112 (CE1405F2)]: merged: task/GPU-15 (a200f238e6) into main; owner tested stack ("ok to merge it seems better"). HM_GMEM_FBREAD=1, HM_GMEM_R16F=1, HM_VS_SPEC=1 verified on r27-111 (460/18/227 a620 host tests, 0 failures; -40.5% Lock Screen clock GPU, -33.3% 5r GPU busy). [no new learnings: GPU-15 RenderBox/GMEM/VS specialization learnings already recorded (hmetal L26) prior to paused close-out; owner-tested merge only.]
