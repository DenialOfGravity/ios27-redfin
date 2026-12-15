# GPU-05: Fix iOS 27.3 Maps VectorKit usage=0x1 texture render-target refusal in ImageCopy passes

| | |
|---|---|
| State | done |
| Owner | GPU-05/antigravity |
| Branch | `task/GPU-05` (worktree `~/wt27/GPU-05`) |
| Priority | tier 2 of 4 |
| Value / complexity | 4/5 (unblocks VectorKit 128-slice `ImageCopy` atlas/tile passes in iOS 27.3 Apple Maps without failing command buffers) / 2/5 |
| Phone use | medium (deploy `HakiosMetal.bundle`, launch `Maps`, verify 0 render-pass refusals and inspect rendered map tiles/overlays via `pa27 shot`) |
| Owner needed | no (userland `HakiosMetal.bundle` update via `pa27`) |
| Depends on | GPU-04 |
| Related | GPU-03, GPU-04 |
| Learnings | `hmetal`, `display`, `macho` |
| Visual check | yes (verify Apple Maps tiles/labels/overlays with `kern.sweet_ubwc_disp=0` during `pa27 shot`, then restore `kern.sweet_ubwc_disp=1`) |
| Kernel changes | none (all edits in `phone/hmetal/` and `state/redfin.toml`) |

## Problem

During `GPU-03`'s first-party app Metal audit on `r27-55` (`pf:logs/netlog-20261215-223245.txt` L14490-14563), launching iOS 27.3 `Maps` (`VectorKit`) triggered **256 render-pass refusals**:

- `HakiosMetal[Maps 1920]: refused: a render pass: the texture of colour attachment 0 was made with usage 0x1, without MTLTextureUsageRenderTarget (4); a draw into it is refused; the command buffer is failed and no encoder is returned`
- Immediately afterward, `Maps` linked `ImageCopy::imageCopy_vertex+ImageCopy::imageCopy_fragment` (`pixel format 81`, `MTLPixelFormatBGRA8Unorm_sRGB`) and logged `trace: buffer left 128 things out (#2, frame 0)`.
- On Apple AGX Metal drivers without API validation enabled, rendering into a linear/uncompressed texture allocated with `MTLTextureUsageShaderRead` (`0x1`) succeeds, and on Adreno 620 in `HakiosMetal` (`HMPluginDevice.m:2223`, `texture.cpp`), uncompressed non-depth 2D / 2D-array textures share the same linear layout across `ShaderRead` and `RenderTarget` (provided UBWC is not enabled on `ShaderRead`-only textures). Currently both `HMPluginCommandBuffer.m:780,810` and `render_encode.cpp` reject colour attachments whose `usage()` lacks `kTextureUsageRenderTarget (4)`.

## Goal

Allow `ImageCopy` / render-pass draws into layout-compatible uncompressed textures allocated without `MTLTextureUsageRenderTarget` (or promote eligible uncompressed non-UBWC textures / relax the render-target check safely without breaking UBWC or compressed/depth format invariants), verify with host regression tests, and confirm 0 `Maps` refusals on `r27-55`.

## Steps

1. Inspect `Maps` (`VectorKit`) texture creation and render-pass parameters around `ImageCopy::imageCopy_vertex+ImageCopy::imageCopy_fragment` (pixel format, `MTLTextureType` 2D vs `2DArray` 128 slices, storage mode, UBWC eligibility) and check `HMPluginDevice.m`, `HMPluginCommandBuffer.m`, `texture.cpp`, and `render_encode.cpp` (+ existing `render_test.cpp` / `c_api_test.cpp` expectations).
2. Implement the minimal, safe fix (for example, scoped promotion or linear-layout render-target acceptance for uncompressed colour formats while keeping UBWC, compressed block formats, multisample, and depth textures strictly gated) and update/add A620 `MESA=1` host unit tests.
3. Build `hmetal-mesa` via `pa27 build hmetal-mesa`, deploy to `r27-55`, launch `Maps`, and verify in `netlog` that all 128 `ImageCopy` slices execute with `0` `refused:` lines, `0` SMMU faults, and `0` GPU hangs.
4. Capture linear screenshots (`kern.sweet_ubwc_disp=0` -> `pa27 shot` -> restore `kern.sweet_ubwc_disp=1`), update `state/redfin.toml` to zero drift, and merge into `main`.

## Done when

- `Maps` launches and pans/zooms on `r27-55` with `0` `without MTLTextureUsageRenderTarget` refusals and `0` GPU faults/hangs.
- All A620 `MESA=1` host tests (`upstream`, `transport`, `e2e`, `hm_env_test`, `m2shim_test`) pass.
- `pa27 state diff` reports zero drift and `kern.sweet_ubwc_disp=1` is restored.

## Stop and report if

- VectorKit's `usage=0x1` attachment turns out to be a block-compressed (ASTC/BC) or read-only IOSurface format that hardware MRT cannot write directly without a compute/blit fallback.

## Result log
- 2026-12-15 23:58 GPU-05/antigravity [r27-55 (B371D859)]: starting: read learnings hmetal L7-L9, display L2-L3, macho L1; inspecting VectorKit usage=0x1 render-target refusal path
- 2026-12-16 00:27 GPU-05/antigravity [r27-55 (B371D859)]: merged: task/GPU-05 (54edd7a): Texture::allowRenderTarget() + hakios_metal_texture_allow_render_target() + HMPluginCommandBuffer promotion for linear uncompressed colour attachments without MTLTextureUsageRenderTarget (rejects UBWC, block-compressed, depth, XR, 1D, MSAA, invalid pitch); all A620 MESA=1 host tests pass (upstream 446/446, transport 18/18, e2e 223/223, hm_env_test, m2shim_test); verified live on r27-55: Maps promotes 900x900 format 81 usage 0x1 attachment with 0 refusals, 0 GPU faults/hangs, linear screenshots verified, kern.sweet_ubwc_disp=1 restored, state diff zero drift
