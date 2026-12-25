# GPU-53: iPhone Metal capability parity, BC1-BC7/texture formats, and MSAA/PrimID fragment shader wiring (G1.8, G2.1, G3.1, G3.2, G3.6)

| | |
|---|---|
| State | todo |
| Owner | unassigned |
| Branch | `task/GPU-53` (worktree `~/wt27/GPU-53`) |
| Priority | tier 2 of 4 |
| Value / complexity | 4/5 (unlocks faster MPS/CoreImage/WebGPU/libANGLE/CoreRE codepaths via accurate device caps & alignment getters, adds HW-native BC1–BC7 + missing texture formats, and wires already-lowered MSAA/PrimID fragment shader features in `render_encode.cpp`) / 3/5 |
| Phone use | medium (host tests + `ir3sweep` + `hm3dtest` new cases + `HakiosMetal.bundle` deploy + UI/Maps/Safari/Vision regression check + UBWC-off `pa27 shot`) |
| Owner needed | no |
| Depends on | `GPU-50` (shader/compiler stability; cache-seed rebuild if shader lowering changes) |
| Related | `docs/gpu-driver-audit-2026-12.md`, `GPU-44`, `GPU-50`, `GPU-52`, `GPU-55` |
| Learnings | `hmetal`, `perf` |
| Visual check | yes (UBWC-off `pa27 shot --panel` of UI, Maps, and Safari WebGL/WebGPU demos + `hm3dtest` MSAA/BC cases; restore UBWC afterward) |
| Kernel changes | none |

## Problem

Comparing `HakiosMetal` against iOS 27.3 (`24C69`) Apple A13 `AGXMetalA13` and consumer frameworks (`MPSCore`, `CoreImage`, `WebGPU`, `libANGLE`, `CoreRE`, `VFX`, `QuartzCore`) in `docs/gpu-driver-audit-2026-12.md` surfaced three high-ROI, hardware-native Adreno 620 parity gaps:

1. **Conservative device capability profile & missing alignment/MPS getters (`G2.1`, `G1.8`, `G5.3`):**
   - `phone/hmetal/bench/plugin/HMPluginDevice.m:751` returns `featureProfile == 1` (Apple2/Common1 vs A13's `7` Apple6/Common3), and `:1007-1035` omits overrides for `gpuCoreCount`, `supportsSIMDReduction`, `supportsSIMDShufflesAndBroadcast`, `supportsSIMDShuffleAndFill`, `supportsQuadShufflesAndBroadcast`, `supportsWritableArrayOfTextures`, `supportsArrayOfTextures`, `supports32BitFloatFiltering`, `supportsReadWriteTextureArgumentsTier2`, `readWriteTextureSupport`, `maxComputeTextures`, `maxFragmentTextures`, `supportsMemorylessRenderTargets`, `supportsBufferWithIOSurface` / `newBufferWithIOSurface:`, and `supportsProgrammableBlending` / `maxFramebufferStorageBits` (`G5.3`). This pushes `MPSCore`/`Vision`/`CoreImage`/`WebGPU`/`libANGLE`/`CoreRE`/`MetalFX` onto conservative fallback paths.
   - `HMPluginDevice.m:2898-2928` also leaves `deviceLinearReadOnlyTextureAlignmentBytes` and `iosurfaceTextureAlignmentBytes` unoverridden (A620 requires 64B pitch/offset alignment), causing unaligned surfaces to fall into CPU shadow-copy + diff write-back at `HMPluginResources.m:978-1002, 1353-1415`.
2. **Missing HW-native BC1–BC7 & texture formats/types (`G3.1`, `G3.6`):**
   - `phone/hmetal/upstream/src/texture.cpp:146-310` (`kFormats`) and `texture.hpp:78-170` contain ASTC/ETC2/EAC/PVRTC but **zero BC1–BC7 formats** (`MTLPixelFormatBC1_RGBA`..`BC7_RGBAUnorm_sRGB`, 130–143) despite native Adreno 620 TP support (`FMT6_DXT1/3/5`, `FMT6_RGTC1/2`, `FMT6_BPTC_*` in Mesa `fd6_format_table.c`), and `supportsBCTextureCompression` returns base `NO` (24 call sites in `libANGLE`/`WebGPU`).
   - Also missing: `RGB9E5Float` (`FMT6_9_9_9_E5_FLOAT`), `RGB10A2Uint` (`FMT6_10_10_10_2_UINT`), `R8Unorm_sRGB`/`RG8Unorm_sRGB`, `ABGR4Unorm`/`A1BGR5Unorm`, `MTLTextureType2DMultisampleArray` (`HMPluginDevice.m:2185-2189` refuses `type > 3D`; 17 queries in `CoreRE`), and `MTLTextureTypeTextureBuffer` (`air_intrinsics.c:2389`, `A6XX_TEX_BUFFER`).
3. **MSAA & Primitive-ID fragment shader features already lowered in AIR but refused in backend (`G3.2`):**
   - `air_to_nir.c` already lowers `sample_id`, `sample_mask_in`, `sample_mask`, `centroid`, and `patch_id`, yet `phone/hmetal/upstream/src/render_encode.cpp:1877-1896` (and `compiler.cpp:1137-1152, 2733-2752`) refuses stencil-ref output, sample-mask out, sample-id/sample-mask in, centroid/per-sample barycentrics, per-sample shading, and `readsPrimid`; `air_intrinsics.c:1680` refuses `get_sample_position` (`get_num_samples` also missing). All are HW-native on Adreno 620.

## Goal

Expose accurate Adreno 620 Metal capability and alignment getters, add HW-native BC1–BC7 and missing texture formats/types, and wire MSAA/Primitive-ID/stencil-ref fragment shader features through `render_encode.cpp` with full test coverage.

## Steps

1. **Accurate capability & alignment overrides (`G2.1`, `G1.8`):**
   - Override `deviceLinearReadOnlyTextureAlignmentBytes` and `iosurfaceTextureAlignmentBytes` (64B) in `HMPluginDevice.m:2898-2928` and verify reduced shadow-copy hits on QuartzCore/CoreImage surfaces.
   - Override A620-supported getters in `HMPluginDevice.m:1007-1035`: `gpuCoreCount` (verify A620 SP count vs MPS expectations), `supports32BitFloatFiltering`, `supportsSIMDReduction`, `supportsSIMDShufflesAndBroadcast`, `supportsSIMDShuffleAndFill`, `supportsQuadShufflesAndBroadcast`, `supportsWritableArrayOfTextures`, `supportsArrayOfTextures`, `readWriteTextureSupport`, `maxComputeTextures`/`maxFragmentTextures`, `supportsMemorylessRenderTargets`, and implement `supportsBufferWithIOSurface` / `newBufferWithIOSurface:` (via `BoImport`).
   - Audit bumping `featureProfile` (`HMPluginDevice.m:751`) behind an A/B env knob (e.g., `HM_FEATURE_PROFILE`), verifying no framework assumes unsupported tile shaders (`G5.2`), mesh shaders (`G5.4`), or fixed wave32 (`G2.2`). Only expose `supportsProgrammableBlending` (`G5.3`) once 4x MSAA GMEM `fbRead` (`GPU-52`) is verified or gated cleanly.
2. **BC1–BC7 & missing texture formats/types (`G3.1`, `G3.6`):**
   - Add BC1–BC7 formats to `texture.cpp` `kFormats` / `texture.hpp`, clean up the dead range check at `HMPluginEncoders.m:426`, and return `YES` for `supportsBCTextureCompression`.
   - Add `RGB9E5Float`, `RGB10A2Uint`, `R8Unorm_sRGB`/`RG8Unorm_sRGB`, `ABGR4Unorm`/`A1BGR5Unorm`, `MTLTextureType2DMultisampleArray` (`HMPluginDevice.m:2185-2189` + `texture.cpp` slice/array layout), and `MTLTextureTypeTextureBuffer` (`A6XX_TEX_BUFFER` + `air_intrinsics.c:2389`).
3. **Wire MSAA / Primitive-ID / stencil-ref fragment shader features (`G3.2`):**
   - Wire `render_encode.cpp:1877-1896` and `compiler.cpp:1137-1152, 2733-2752` for `sample_id`, `sample_mask` in/out, centroid & per-sample barycentrics (`RB_INTERP_CNTL` / `GRAS_CL_INTERP_CNTL` / `SP_PS_IN_REG` per Turnip), per-sample shading, `stencil_ref` export, and `readsPrimid` (`PC_PRIMITIVE_CNTL_0` / `VPC_CNTL_0`).
   - Implement `get_sample_position` (`air_intrinsics.c:1680`) and `get_num_samples` for A620's fixed MSAA sample patterns.
4. **Test, sweep, and verify on device:**
   - Add host unit tests (`texture` BC1–BC7 & new formats, `render_encode` MSAA/PrimID/stencil-ref, `caps` getters) and new `hm3dtest` cases (BC1–BC7 sampling, `sample_id`/`sample_mask`/centroid/per-sample shading, `primitive_id`, `stencil_ref`, `RGB9E5`/`RGB10A2Uint`, `TextureBuffer`, `2DMultisampleArray`).
   - Run `ir3sweep`, rebuild `HakiosMetal.bundle` (and cache seed if AIR/NIR codegen changed), deploy via `pa27`, run `hm3dtest`, `visiontest`, Safari WebGL/WebGPU checks, and UI/Maps UBWC-off `pa27 shot --panel`.

## Done when

- **host tests:** Upstream, `transport_test`, and `e2e` host suites pass with new tests for BC1–BC7, new formats/types, MSAA/PrimID/stencil-ref, and capability/alignment getters; `ir3sweep` passes with 0 unexpected regressions.
- **verified (driver):** `hm3dtest` passes all new BC1–BC7, MSAA/PrimID/stencil-ref, `TextureBuffer`, `2DMultisampleArray`, and capability tests on Adreno 620 hardware.
- **verified (userland):** Home, Control Center, Maps, `visiontest` (equal or faster, bit-identical), and Safari WebGL/WebGPU pages render cleanly with 0 new Metal refusals; UBWC-off `pa27 shot --panel` is clean (UBWC restored afterward); >=5 min uptime with 0 panics or new CRASHes.

## Stop and report if

- Raising `featureProfile` causes any Apple framework (`QuartzCore`, `CoreImage`, `MPSCore`, `VFX`, `CoreRE`, `libANGLE`) to select a wave32-hardcoded shader or unsupported tile/imageblock path (keep `featureProfile` conservative and rely on individual capability overrides).
- Any BC format swizzle or sRGB decoding differs on Adreno 620 silicon from Mesa's `fd6_format_table.c` (verify against `hm3dtest` known-color block fixtures).

## Result log

- 2026-12-25 (audit): Created from `docs/gpu-driver-audit-2026-12.md` (Gaps `G1.8`, `G2.1` [line `HMPluginDevice.m:751` per `#20`], `G3.1`, `G3.2`, `G3.6`, `G5.3`).
