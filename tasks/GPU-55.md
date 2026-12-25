# GPU-55: Advanced 3D and Metal 3/4 parity roadmap (VFTs, nested argbufs, BinaryArchive, ResidencySet, ICBs, Metal 4)

| | |
|---|---|
| State | todo |
| Owner | unassigned |
| Branch | `task/GPU-55` (worktree `~/wt27/GPU-55`) |
| Priority | tier 3 of 4 |
| Value / complexity | 4/5 (closes remaining CoreImage 90-fn uber shader, MetalFX, CoreRE GPU-driven mesh, VFX, WebGPU, and Metal 4 API gaps feasible on Adreno 620) / 5/5 |
| Phone use | medium (host tests + `ir3sweep` coverage gates first, then staged `hm3dtest` + framework/app verification on device) |
| Owner needed | no (staged sub-milestones; ask for hands-on check only when unlocking major visual features) |
| Depends on | `GPU-50` (AIR->NIR compiler fixes), `GPU-53` (capability/format/MSAA baseline) |
| Related | `docs/gpu-driver-audit-2026-12.md`, `GPU-44`, `GPU-46`, `GPU-50`, `GPU-53` |
| Learnings | `hmetal`, `perf` |
| Visual check | yes (UBWC-off `pa27 shot --panel` for CoreImage uber shader, CoreRE/VFX/SceneKit 3D rendering, and `hm3dtest`; restore UBWC afterward) |
| Kernel changes | none for Stages 1–2 and 4; optional multi-CB batching in `SweetGPUABI.h` / `SweetAccelerator.cpp` (`G4.6`) |

## Problem

After `GPU-44`/`GPU-46` and the Tier 2 parity tasks (`GPU-50`–`GPU-53`), a well-defined set of feasible Metal 2/3/4 and 3D engine features remains unimplemented on `main` (`docs/gpu-driver-audit-2026-12.md`), blocking specific Apple framework fast paths:

- **Stage 1 — High-impact shader blockers (`G1.2`, `G3.3`, `G3.9`):**
  - `G1.2`: Visible function tables (`newVisibleFunctionTableWithDescriptor:`, `set*VisibleFunctionTable:atBufferIndex:`, `functionHandleWithFunction:`, `air.visible` at `HMPluginDevice.m:1633-1635, 1711-1740`, `HMPluginEncoders.m:975, 1152`, `air_to_nir.c:3099, 5740, 8556`, `compiler.cpp:4030`) — blocks CoreImage's 90-function uber shader (90/90 refused) and VFX dynamic lighting.
  - `G3.3`: Nested argument buffers & nested struct/array descriptors (`air_to_nir.c:2309-2348, 2394-2400, 2456-2465`, `HMPluginResources.m:535-540`) + hazard tracking for writes through argbuf pointers — blocks CoreRE's GPU-driven mesh path (12 shaders) and MetalFX `imgIn.pix` (27 shaders).
  - `G3.9`: Multi-block callees taking pointer-containing structs (`air_to_nir.c:6150-6240`, currently silently drops callee writes) and dynamic `air.render_target` without static target index (`air_to_nir.c:3400-3490`, 37 sweep refusals).
- **Stage 2 — Metal 3 API, compute & memory parity (`G1.6`, `G1.9`, `G2.2`–`G2.6`):**
  - `G1.6`: `MTLBinaryArchive` & `MTLDynamicLibrary` (`HMPluginDevice.m:1636-1646`).
  - `G1.9`: `MTLResidencySet` / `addResidencySet:` / `useResidencySet:` (`HMPluginDevice.m:3126-3131`).
  - `G2.2`–`G2.6`: SW `simd_shuffle_rotate` & modulo lane window (`air_intrinsics.c:1151-1565`); integer image atomics (`compiler.cpp:345`, 2 MetalFX shaders), acquire/release barriers, and CAS-loop FP32 atomics (`air_intrinsics.c:978-1056`, following `GPU-50` `B40c`); dynamic threadgroup memory `index > 0` (`HMPluginEncoders.m:776-787`, `air_to_nir.c:3181`); placement heaps & buffer/RT aliasing (`HMPluginResources.m:659-799, 940-949`); simultaneous sample+store on same texture slot, bindless/runtime-indexed texture arrays, and 3D mipmaps (`compiler.cpp:310-361`, `air_intrinsics.c:2279, 2440`, `texture.cpp:454-460`).
- **Stage 3 — Advanced 3D & streaming (`G3.4`, `G3.5`, `G3.7`, `G3.8`, `G3.10`, `G3.11`, `G4.6`):**
  - `G3.4`: Indirect Command Buffers (`HMPluginDevice.m:1640-1643`, `HMPluginEncoders.m:2338-2353`, `HMPluginResources.m:2350`) — CPU-encoded secondary IB replay first, then GPU-encoded.
  - `G3.5`: `MTLCounterSampleBuffer` & GPU timestamp queries via A620 `CP_REG_TO_MEM` on `ALWAYS_ON` (`HMPluginCommandBuffer.m:769-773`).
  - `G3.8`: Dynamic vertex attribute strides (`setVertexBuffer:offset:attributeStride:atIndex:`) & SSBO vertex-pulling for stride `> 4095` (`render_encode.cpp:524-525`).
  - `G3.10` / `G3.11` feasible subset: `gather_compare` (`air_intrinsics.c:2399`), `MTLBlitOptionDepthFromDepthStencil`/`StencilFromDepthStencil`, GPU block-format array uploads (`HMPluginEncoders.m:355-363, 403-432`), multiview vertex amplification (`>1`), `setPointSize:`, shared texture handles (`HMPluginResources.m:1726-1730`), pull-model interpolation, and FS barycentrics.
  - `G3.7`: Hardware tessellation (HS/DS/TFB, `HMPluginEncoders.m:2270-2316`) — high complexity, last in Stage 3.
  - `G4.6`: `MTLIOCommandQueue` (`dispatch_io` + `BoImport`/DMA thread pool) and optional multi-CB submit batching.
- **Stage 4 — Metal 4 API surface (`G5.1`):**
  - `MTL4CommandQueue`, `MTL4CommandAllocator`, `MTL4CommandBuffer`, `MTL4ArgumentTable`, `MTLTensor` wrapper over `hakios-metal`'s C++ core (used by iOS 27 `MetalFX` and `MTL3On4`).

*(Explicitly out of scope — hardware-limited on Adreno 620: `G5.2` tile shaders/imageblocks, `G5.4` mesh/object shaders, `G5.5` HW ray tracing, `G5.6` lossy compression, VRS/rasterization rate maps, Raster Order Groups, programmable sample positions, wave32 hardware execution, and native Apple XR10 `(c-384)/510` HW texture format.)*

## Goal

Execute the remaining feasible 3D and Metal 3/4 parity features in incremental, independently testable stages (each stage mergeable on its own once verified, or spun into focused sub-tasks if large).

## Steps

1. **Stage 1 (`G1.2`, `G3.3`, `G3.9`):**
   - Implement `MTLVisibleFunctionTable` API + switch/jump-table or specialized-inline lowering for `air.visible` in `air_to_nir.c` / `compiler.cpp`. Target: CoreImage's 90 uber-shader functions compile in `ir3sweep`.
   - Implement recursive flattening / bindless descriptor tables for nested argument buffers and nested struct/array descriptors (`air_to_nir.c:2309-2465`, `newArgumentEncoderForBufferAtIndex:`), plus hazard tracking for writes through argbuf pointers. Target: CoreRE 12 nested-argbuf shaders and MetalFX 27 struct-in-argbuf shaders compile in `ir3sweep`.
   - Implement CFG-capable inlining for multi-block callees taking pointer-containing structs (`G3.9`) and dynamic `air.render_target` lowering.
2. **Stage 2 (`G1.6`, `G1.9`, `G2.2`–`G2.6`):**
   - Wrap `compiler_cache.cpp` behind `MTLBinaryArchive` and add `MTLDynamicLibrary` AIR-link support (`G1.6`).
   - Add lightweight `MTLResidencySet` BO-hold wrapper (`G1.9`).
   - Add SW `simd_shuffle_rotate`/modulo window (`G2.2`), integer image atomics + acquire/release barriers + CAS FP32 atomics (`G2.3`), compute dynamic threadgroup memory `index > 0` (`G2.4`), placement heap & buffer/RT aliasing (`G2.5`), and dual TEX+IBO / bindless texture arrays / 3D mipmaps (`G2.6`).
3. **Stage 3 (`G3.4`, `G3.5`, `G3.7`, `G3.8`, `G3.10`, `G3.11`, `G4.6`):**
   - Implement `MTLCounterSampleBuffer` (`G3.5`), dynamic vertex strides & `>4095` vertex pulling (`G3.8`), feasible `G3.10`/`G3.11` items (`gather_compare`, depth/stencil buffer blits, GPU block array uploads, `setPointSize:`, shared texture handles, barycentrics), CPU-then-GPU ICBs (`G3.4`), `MTLIOCommandQueue` (`G4.6`), and lastly hardware tessellation (`G3.7`).
4. **Stage 4 (`G5.1`):**
   - Implement the `MTL4*` ObjC wrapper classes (`MTL4CommandQueue`, `MTL4CommandAllocator`, `MTL4CommandBuffer`, `MTL4ArgumentTable`, `MTLTensor`) over `hakios-metal`'s C++ core and verify `MetalFX` / `MTL3On4` paths.
5. **Per-stage verification:**
   - After each stage, add host unit tests, run `ir3sweep` across the 20 Apple libraries, rebuild `HakiosMetal.bundle` + cache seed if codegen changed, run new `hm3dtest` cases on device, and verify UI/Maps/3D apps.

## Done when

- **host tests:** Upstream, `transport_test`, and `e2e` host suites pass with unit tests for each completed stage; `ir3sweep` shows measurable reduction in refused Apple shaders (Stage 1: CoreImage 90 VFT + CoreRE 12 + MetalFX 27 + RenderBox 37 unblocked).
- **verified (driver):** `hm3dtest` passes new hardware cases for each landed stage (VFTs, nested argbufs, `MTLBinaryArchive`, `MTLResidencySet`, image/float atomics, `TG > 0`, counters, ICBs, dynamic stride, `MTL4*`).
- **verified (userland):** CoreImage, SceneKit/CoreRE/VFX, Maps, and stock UI render cleanly with zero regressions on UBWC-off `pa27 shot --panel` (UBWC restored afterward); >=5 min uptime with 0 panics or new CRASHes.

## Stop and report if

- A stage grows large enough to deserve its own `GPU-NN` task branch/merge (split it cleanly via `pa27 newtask` so completed stages land early instead of sitting on a giant branch).
- Any stage introduces unacceptable compile-time or memory regressions in `backboardd`/`SpringBoard`/tight-jetsam daemons.

## Result log

- 2026-12-25 (audit): Created from `docs/gpu-driver-audit-2026-12.md` (Gaps `G1.2`, `G1.6`, `G1.9`, `G2.2`–`G2.6`, `G3.3`–`G3.5`, `G3.7`–`G3.11`, `G4.6`, `G5.1`; HW-limited `G5.2`/`G5.4`/`G5.5`/`G5.6` explicitly excluded).
