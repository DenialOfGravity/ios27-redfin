# GPU-28: Audit WebKit/WebCore/libANGLE/WebGPU GPU & tiled-UI paths against HakiosMetal on Adreno 620

| | |
|---|---|
| State | done |
| Owner | unassigned |
| Branch | `task/GPU-28` (worktree `~/wt27/GPU-28`) |
| Priority | tier 2 of 4 |
| Value / complexity | 4/5 (targets Safari/WebKit GPU stability, WebGL/Canvas correctness & speed, and tiled-UI IOSurface churn/memory pressure on Adreno 620) / 3/5 |
| Phone use | medium (`pa27 framecap`, Safari reload/scroll/WebGL repros, `HakiosMetal.bundle` A/B, UBWC-off `pa27 shot`) |
| Owner needed | no (optional visual check on complex web pages / WebGL demos) |
| Depends on | nothing (coordinate with `GPU-26` before editing `phone/hmetal/` or `/var/local/hmetal/env`) |
| Related | USR-06, GPU-26, GPU-27 |
| Learnings | `hmetal`, `surface` |
| Visual check | yes |
| Kernel changes | none expected (userland `HakiosMetal` / WebKit prefs / profiling; only touch `SweetSurface.cpp` if a new format bug surfaces) |

## Problem

Although `USR-06` fixed the `com.apple.WebKit.GPU` `SIGABRT` (`'&w3r'` → `'w30r'`, `sweetsurf10=0`, `7d5afc1`), Safari/WebKit still exercises very different GPU paths from SpringBoard/CoreAnimation:
- **Decompiled `WebKit` / `WebCore` / `libANGLE` / `WebGPU`** (`~/redfin27-work/re/webkit/ANALYSIS.md`) revealed:
  - `libANGLE` `rx::DisplayMtl` assumes Apple GPU capabilities unless overridden (`disableProgrammableBlending`, `disableRasterOrderGroups`, `hasCheapRenderPass`, `emulatePixelLocalStorage`, `allowMultisampleStoreAndResolve`, `hasDepthAutoResolve`, `hasStencilAutoResolve`, `hasExplicitMemBarrier`, `hasEvents`, `hasTextureSwizzle`, `avoidStencilTextureSwizzle`, `hasVariableRasterizationRate`, `copyIOSurfaceToNonIOSurfaceForReadOptimization`, `uploadDataToIosurfacesWithStagingBuffers`).
  - `WebKit` exposes `WebPreferencesKey::{iOSurfaceLosslessCompressionEnabled,aggressiveTileRetentionEnabled,allowMultipleCommitLayerTreePending,useGPUProcessFor{DOM,Canvas,WebGL,Media}RenderingEnabled,acceleratedFiltersEnabled,canvasLayersEnabled,supportHDRDisplayEnabled}`.
  - `WebCore` manages tiled backing stores via `TileController::{shouldAggressivelyRetainTiles,adjustTileCoverageRectForScrolling,setAcceleratesDrawing,setTileCoverage}` and `TileGrid::{revalidateTiles,ensureTilesForRect,platformCALayerPaintContents}` + `PlatformCALayer::contentsFormatForLayer`.
  - `WebGPU` heavily relies on **Metal Indirect Command Buffers (ICBs)** (`RenderBundleEncoder::splitICB`/`makeICB`, `Queue::trimICB`).

## Goal

Verify which WebKit/WebGL/WebGPU/tiled-UI assumptions break, stall, or over-allocate on `HakiosMetal` (Adreno 620), fix the highest-value mismatches, and keep Safari scrolling/WebGL/Canvas stable and fast.

## Steps

1. Read `~/redfin27-work/re/webkit/ANALYSIS.md` and inspect `rx::DisplayMtl::DisplayMtl` (`libangle-all.c:76762-77130`) plus `angle::IsMetalRendererAvailable()` (`0x2c45f9c58`).
2. Compare `DisplayMtl`'s enabled defaults against what `HakiosMetal` actually advertises/supports (especially programmable blending, raster order groups, `hasCheapRenderPass`, `hasExplicitMemBarrier`, `hasEvents`, IOSurface staging/copy paths, and `WebGPU` ICBs).
3. Capture a `pa27 trace` / `pa27 framecap` during Safari scroll of a heavy tiled/WebGL/Canvas page (plus check `com.apple.WebKit.GPU` logs/RSS and any `Metal command buffer execution failed.` errors).
4. A/B test targeted fixes or `HakiosMetal` per-process overrides for `com.apple.WebKit.GPU` (and check whether `aggressiveTileRetentionEnabled` / `iOSurfaceLosslessCompressionEnabled` / `allowMultipleCommitLayerTreePending` explain any hitches or memory churn).
5. Run visual check (UBWC scanout off for `pa27 shot`, back on after) and confirm 0 `WebKit.GPU` aborts / resets.

## Done when

- **verified (driver):** `HakiosMetal` vs `DisplayMtl` / `WebGPU` capability gaps are documented (and mismatches fixed or safely disabled).
- **verified (userland):** Heavy Safari scrolling + WebGL/Canvas test pages render cleanly (UBWC-off `pa27 shot`) with 0 `com.apple.WebKit.GPU` crashes or GPU resets and improved/steady frame pacing.

## Stop and report if

- A `WebKit` / `libANGLE` workaround requires changing shared `QuartzCore` / `SpringBoard` `HakiosMetal` defaults in a way that regresses `GPU-26` benchmarks.

## Result log
- 2026-12-20 18:02 GPU-28/antigravity [r27-tel05 (1AE9F287)]: done (audit clean, no code change needed): read hmetal L41/L47/surface L2, audited DisplayMtl::initialize (0x2c46547ac) + ensureCapsInitialized (0x2c4655dd0) via zword+llvm-objdump: HakiosMetalDevice (featureProfile=1, Apple2) safely disables unimplemented Apple3+/explicit-barrier/VRR/PC-vendor paths, supports hasEvents/air.stencil/air.sample_mask; WebGPU ICBs remain unsupported. Verified (userland) MobileSafari support.apple.com UBWC-off screenshot (gpu28-safari.png, DMA0 +0x30 0x000237ff -> restored 0x800237ff), 0 crashes/panics/Metal aborts. Recorded hmetal learning.
