# GPU-52: 4x MSAA GMEM fbRead, direct UBWC on app IOSurfaces, and Maps/UI GPU headroom (G1.1, G1.7, Perf #3-#4, #6, #12, hmetal L91)

| | |
|---|---|
| State | todo |
| Owner | unassigned |
| Branch | `task/GPU-52` (worktree `~/wt27/GPU-52`) |
| Priority | tier 2 of 4 |
| Value / complexity | 4/5 (unlocks full-speed 4x MSAA in Maps to drop `Maps:HM_MSAA_FALLBACK=2`, saves ~1.4 ms/fr on app drawables via native UBWC, cuts Maps/App Library GPU time, and verifies Safari WebGL AA) / 4/5 |
| Phone use | heavy (RAM-boot kernel for app-surface UBWC, `HakiosMetal.bundle` deploy, Maps/AppLib/CC/Safari benchmarks, UBWC-off `pa27 shot --panel`) |
| Owner needed | yes (hands-on visual look at 4x MSAA Maps and general UI feel before dropping `Maps:HM_MSAA_FALLBACK=2`) |
| Depends on | `GPU-47` (clean env baseline), `GPU-50` (LRZ & cull fixes affect Maps/GMEM passes) |
| Related | `docs/gpu-driver-audit-2026-12.md`, `GPU-46`, `GPU-33`, `GPU-47`, `GPU-50`, `GPU-53` |
| Learnings | `hmetal`, `surface`, `display`, `perf` |
| Visual check | yes (UBWC-off `pa27 shot --panel` of Maps 4x MSAA standard/satellite, App Library, Control Center, and Safari WebGL AA canvas; restore UBWC afterward) |
| Kernel changes | commits on `task/GPU-52` in `xnu/src` (`iokit/Kernel/arm/SweetSurface.cpp`, `SweetFramebuffer.cpp` for eligible app IOSurface UBWC allocation/scanout) plus `phone/hmetal/` |

## Problem

Even after `GPU-46` brought Maps standard-mode GPU time down from ~31 ms to ~21–22 ms/fr and enabled plain 4x MSAA GMEM, four major GPU-bound bottlenecks and one unverified WebGL risk remain:

1. **4x MSAA + `fbRead` forces GMEM fallback to sysmem (`G1.1` / `Perf #4`):**
   - `phone/hmetal/upstream/src/render_encode.cpp:3690-3693` (`gmemDrawOk`) rejects `program.fs.fbRead != 0 && samples != 1`, kicking Maps' 4x map pass out of GMEM at draw 72 (Hillshade) to sysmem (~78–82 ms/fr vs ~11–22 ms/fr), forcing `Maps:HM_MSAA_FALLBACK=2` (`state/redfin.toml:698`). `render_encode.cpp:3343-3347` (`tileResolves`) also rejects `srgb` and `RGBA16Float` MSAA resolves.
2. **App `CAMetalLayer` drawables restricted to linear IOSurfaces -> ~1.4 ms/fr copy (`G1.7` / `Perf #3`):**
   - `xnu/src/iokit/Kernel/arm/SweetSurface.cpp:439-449` (`sweet_scan_claim`) restricts `sweet_ubwc_ready` strictly to `backboardd`. Every app drawable stays linear, forcing `HM_UBWC_STANDIN` (`HMPluginCommandBuffer.m:44-215, 1338-1342`) to allocate a private UBWC standin texture, run 32-pass warmup + 16-pass A/B trials, and pay a ~1.4 ms/fr 2D UBWC->linear blit copy (`tasks/GPU-46.md`, `hmetal` L85).
   - *(Clarified in audit `#20`: `sweetsurf10` already defaults to `0`, so the kernel does NOT remap `'w30r'`/`'b3a8'`/`'l10r'` to BGRA8 by default; Apple lossless `'&BGA'`/`'&w3r'` is stripped to uncompressed, and Apple XR10 `(c-384)/510` remains HW-absent on A620 and continues using `texture_codecs.cpp` RGBA16F companion decode/encode.)*
3. **GMEM per-tile fetch barrier & Maps DaVinci vertex overhead (`Perf #6`):**
   - `render_encode.cpp:3856-3860` emits `waitForIdle` + `CACHE_FLUSH_TS` + DRAM `waitForWord` + `waitForMe` on every binned pass, and `:3975-3978` emits `waitForIdle` + `CACHE_INVALIDATE` on *every* tile whenever any draw in the pass uses `fetch`.
   - `tasks/GPU-46.md` also left Maps' DaVinci ground-mesh vertex shader (~7 ms: repeated matrix/UBO loads in vertex loop, ~1 ms recoverable) and an invisible initial Clear (~0.7 ms) as open savings.
4. **Narrow `HM_REUSE` caps & global lock (`Perf #12`):**
   - `phone/hmetal/upstream/src/reuse.cpp:187-234` restricts pass reuse to single-sample sysmem color0-only passes with `<= 8` draws, `<= 96` verts, `<= 8` instances, no depth/stencil, and `cbReadEnd <= 4096`, under a single global `reuseLock()` (`command.cpp:1506`). App Library swipes still sit at 10.8–15.1 ms GPU/fr (~40% 2v).
5. **Unverified Safari WebGL AA visual impact (`hmetal` L91):**
   - `hmetal` L91 (`inferred`) dismissed ~150x/fr `com.apple.WebKit.GPU` multisample `replaceRegion` refusals on WebGL AA canvases without visually comparing a rendered page.

## Goal

Run 4x MSAA + `fbRead` (Maps) in GMEM fast enough to retire `Maps:HM_MSAA_FALLBACK=2`, serve eligible app drawables as native UBWC IOSurfaces without the 1.4 ms standin copy, reclaim remaining Maps/App Library GPU headroom, and visually verify Safari WebGL AA.

## Steps

1. **4x MSAA GMEM `fbRead` + sRGB/float tile resolves (`G1.1` / `Perf #4`):**
   - Implement per-sample GMEM framebuffer fetch in `render_encode.cpp:3690-3693` (configuring `SP_PS_MRT_CNTL` / `TPL1_PS_SWIZZLE_CNTL` and sample-indexed GMEM reads per Turnip `tu_pipeline.cc`).
   - Add sRGB and `RGBA16Float` MSAA tile resolve blits in `render_encode.cpp:3343-3347`.
   - Add host fake-GPU tests and `hm3dtest` cases comparing GMEM vs sysmem 4x MSAA + `fbRead` + sRGB/float resolve pixel-for-pixel.
   - Benchmark Maps standard + satellite panning cool (chip `< 55 C`, same appearance, same boot) with `HM_MSAA_FALLBACK=0` vs `2`.
2. **Direct UBWC on eligible app IOSurfaces (`G1.7` / `Perf #3`):**
   - In `SweetSurface.cpp:439-449`, allow eligible app `CAMetalLayer` drawables (BGRA8/RGBA8, `>= 500x500`, non-CPU-mapped, behind a `kern.sweet_*` sysctl for A/B) to allocate native UBWC metadata so `backboardd` samples them directly compressed and `HM_UBWC_STANDIN` skips the ~1.4 ms copy and standin VRAM.
   - Verify CPU-lock fallback / `SweetSurfaceCoh` / `SweetFramebuffer` direct-scanout safety when an app locks a UBWC surface on CPU (decompress or keep CPU-lockable surfaces linear).
3. **Per-tile fetch `CACHE_INVALIDATE`, DaVinci VS, and `HM_REUSE` (`Perf #6`, `Perf #12`):**
   - Scope `render_encode.cpp:3975-3978` per-tile `CACHE_INVALIDATE` to tiles that actually contain a fetch draw (via visibility/draw tracking).
   - Inspect Maps' DaVinci ground-mesh vertex shader (`ir3` preamble/UBO hoisting for per-instance matrix loads; rebuild cache seed if codegen changes) and check the invisible initial Clear.
   - Relax `reuse.cpp:187-234` draw/`cbReadEnd` caps (e.g., 16 draws for App Library folders/widgets) where hashing stays cheap, and narrow `reuseLock()` (`command.cpp:1506`), A/B testing App Library swipes.
4. **Verify Safari WebGL AA (`hmetal` L91):**
   - Open a WebGL AA canvas demo in Safari, inspect via `pa27 shot` (and UBWC-off `pa27 shot --panel`), check `oslog`/refusal counters, and record the observed result via `pa27 learn hmetal --confirm 91` or `--contradict 91` (fixing if visually broken).

## Done when

- **host tests:** Upstream, `transport_test`, and `e2e` host suites pass with new 4x MSAA GMEM `fbRead` and sRGB/float resolve tests; `python3 tools/xnu-diff-audit.py --check` passes.
- **verified (driver):** `hm3dtest` passes new 4x MSAA `fbRead` and sRGB/float resolve cases within `1/255` of sysmem; native app-surface UBWC shows 0 SMMU faults and 0 `HM_UBWC_STANDIN` copy overhead on Maps drawables.
- **verified (userland):** Cool, same-boot, same-appearance Maps panning at 4x MSAA (without `Maps:HM_MSAA_FALLBACK=2`) is within the target budget of 1x MSAA (~20–22 ms/fr or better with direct UBWC); App Library & Control Center pacing is equal or improved; UBWC-off `pa27 shot --panel` of Maps, App Library, Control Center, and Safari WebGL AA is clean (UBWC restored afterward); `hmetal` L91 confirmed or contradicted with evidence.
- **human-verified:** Owner confirms 4x MSAA Maps looks sharp and smooth before removing `Maps:HM_MSAA_FALLBACK=2` from `state/redfin.toml` and `hm-env.default`.

## Stop and report if

- 4x MSAA GMEM `fbRead` on Maps exceeds 512 KiB GMEM bin efficiency (e.g., excessive tile count regresses frame time >20% vs 1x MSAA) — report measured numbers before deciding whether to drop `Maps:HM_MSAA_FALLBACK=2`.
- Native UBWC on app IOSurfaces triggers CPU-readback corruption in screenshot/snapshot or `M2Scaler` paths — keep gated until every consumer handles UBWC cleanly.

## Result log

- 2026-12-25 (audit): Created from `docs/gpu-driver-audit-2026-12.md` (Gaps `G1.1`, `G1.7` [corrected per `#20`]; Perf #3–#4, #6, #12; Learnings `hmetal` L91).
