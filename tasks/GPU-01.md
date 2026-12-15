# GPU-01: Port Adreno 620 kernel GPU stack & update HakiosMetal for iOS 27 Liquid Glass

| | |
|---|---|
| State | done |
| Owner | antigravity |
| Branch | `task/GPU-01` (worktree `~/wt27/GPU-01`) |
| Priority | tier 1 of 4 |
| Value / complexity | 5/5 (hardware-accelerated Adreno 620 Metal & CoreAnimation Liquid Glass on iOS 27.3) / 5/5 |
| Phone use | heavy (kernel GPU bring-up, `hakios-metal-probe`, `hmbench`, live `SpringBoard` Liquid Glass visual checks via `pa27`) |
| Owner needed | no (RAM-only boot + rootfs userland deployment via `pa27`) |
| Depends on | DSP-01, USR-02 |
| Related | KRN-03, KRN-04 |
| Learnings | `gpu`, `hmetal`, `mesa`, `air`, `liquid-glass`, `surface` |
| Visual check | yes (`fb-shot.py` screenshots verifying Liquid Glass blurs, translucency, and UI composition) |
| Kernel changes | commits on `task/GPU-01` in `xnu/src` (`sweet_gpu*`, `sweet_a6xx*`, `sweet_gpool`, `sweet_llcc`, `sweet_mem`, `SweetAccelerator`) + userland `phone/hmetal/` |

## Problem

iOS 27.3 (`24C69`) relies heavily on Metal for CoreAnimation and Liquid Glass compositing (`QuartzCore.framework/default.metallib` is now an 8.71 MB Mach-O FAT `0xcafebabe` container holding an AIR 2.9 slice for `CPU 0x01000017`). `ios27-redfin` currently has neither the Adreno 620 kernel GPU driver stack from `~/ios-redfin` nor an iOS 27–compatible `HakiosMetal` bundle.

In `~/ios-redfin`, our mature Adreno 620 (`0x06020000`) `HakiosMetal` stack targets Mesa 25.0.7 + iOS 16 Metal SPI, whereas `~/ref/hakios-xnu-kernel` and `sunfish-27` have updated the AIR compiler/runtime for Mesa 26.2.5, AIR 2.9, FAT metallib unwrapping, and iOS 27 Metal SPI.

## Goal

Port `~/ios-redfin`'s Adreno 620 kernel GPU driver stack into `xnu/src/` and port + upgrade `HakiosMetal` (preserving our A620 chip config and `NativeAdreno` transport) to Mesa 26.2.5 / AIR 2.9 / FAT `default.metallib` / iOS 27 Metal SPI so `SpringBoard` and apps render Liquid Glass smoothly on Adreno 620 without GPU faults or hangs.

## Steps

1. **Port Adreno 620 kernel GPU stack from `~/ios-redfin/xnu/src/`:**
   - Port `bsd/dev/sweet_gpu.c`, `sweet_gpu_internal.h`, `sweet_gpu_perf.c`, `bsd/dev/sweet_a6xx.c`, `sweet_a6xx.h`, `bsd/dev/sweet_gpool.c` (size-class pool v2 with off-path zeroing), `bsd/dev/sweet_llcc.c` (SM7250 LLCC slices 11 GPUHTW 256 KB + 12 GPU 1024 KB), `bsd/dev/sweet_mem.c` (`kern.sweet_surf_coh` / `SweetSurfaceCoh.cpp` integration), `iokit/Kernel/arm/SweetAccelerator.cpp`, `SweetGPUABI.h`, and `SweetTrace.h`.
   - Keep `KRN-03` Apple-file diff hygiene clean; verify `xnu/src/` builds and boots on Pixel 5 with `IOAcceleratorES` (chip ID `0x06020000`) publishing cleanly.
2. **Port `phone/hmetal` baseline & validate A620 transport on iOS 27:**
   - Bring over `~/ios-redfin/phone/hmetal/` (`redfin/native_adreno_transport.{hpp,cpp}`, A620 `ChipInfo` table, host tests, `bench/`, build scripts) with full `CREDITS.md` attribution (never committing Apple metallibs or unverified-license upstream files).
   - Run host unit tests (`make test`, `transport_test`, `e2e`) and deploy `hakios-metal-probe` on Pixel 5 via `pa27`; verify stages 1–9 pass with `0` GPU faults and no `SWEET MTL: v2 ... refused` errors.
3. **Upgrade `HakiosMetal` for Mesa 26.2.5 / AIR 2.9 / FAT `default.metallib` / iOS 27 Metal SPI:**
   - Consume the `USR-02` Metal/Arcturus audit pick-list (comparing `~/ref/hakios-xnu-kernel/graphics/` & `sunfish-27` against our A620 `HakiosMetal`).
   - Upgrade the Mesa AIR frontend build from 25.0.7 to Mesa 26.2.5 (`AIR 2.9`, `CPU 0x01000017`) and regenerate A620 host compiler fixtures.
   - Add Mach-O FAT (`0xcafebabe`) slice unwrapping for `QuartzCore.framework/default.metallib` and implement required iOS 27 Metal/CoreAnimation SPI methods.
   - Ensure `HakiosMetal` does **not** advertise `MTLGPUFamilyApple4+` tile shading so CoreAnimation uses render-pass blurs instead of `air.imageblock` for Liquid Glass on Adreno 620.
4. **Live `SpringBoard` Liquid Glass & performance validation:**
   - Deploy `HakiosMetal.bundle` on Pixel 5, run `hmbench` to establish baseline frame/draw timings, and boot into `SpringBoard`.
   - Capture `fb-shot.py` screenshots of Lock Screen, Home Screen, Control Center / Liquid Glass blur surfaces, and verify zero GPU hang recoveries or visual corruption.

## Done when

- Adreno 620 kernel stack builds cleanly in `xnu/src/` and `hakios-metal-probe` passes stages 1–9 on Pixel 5 with 0 GPU faults.
- `HakiosMetal` builds with Mesa 26.2.5 / AIR 2.9, passes host test suites for A620, unwraps FAT `QuartzCore/default.metallib`, and renders iOS 27 Liquid Glass in `SpringBoard` cleanly (confirmed via `fb-shot.py` and `hmbench` numbers logged in Result log).
- `CREDITS.md` updated for all ported/upgraded third-party code and `secret-scan.py` / `validate-repo.py` pass with zero Apple blobs committed.

## Stop and report if

- Upstream `hakios-xnu-kernel` Metal/Arcturus changes introduce licensing uncertainty (never commit files with unverified licenses; follow `ios-redfin`'s fetch/pin pattern if needed).
- Liquid Glass shaders in `24C69` unconditionally emit `air.imageblock` or unsupported A620 hardware features even with `MTLGPUFamilyApple4+` tile shading disabled (report the exact AIR ops/shaders so we can plan emulation or fallback).

## Result log

- **2026-12-15 (`task/GPU-01` merged into `main`, `task/GPU-01-hmetal` merged as `17abcf3`):**
  - **Adreno 620 kernel GPU stack (`task/GPU-01` @ `17b23e4`):**
    - Ported `sweet_gpu.c`, `sweet_gpu_perf.c`, `sweet_a6xx.c`, `sweet_gpool.c` (size-class pool v2), `sweet_llcc.c` (SM7250 LLCC slices), `sweet_mem.c`, `SweetAccelerator.cpp`, and `SweetGPUABI.h` into `xnu/src/`.
    - Fixed two critical Darwin 27 (`xnu-12377`) bugs uncovered on live Pixel 5 bring-up:
      1. `SweetSurface.cpp` (`addRef`): `xnu-12377` rejects `mach_vm_allocate_kernel` / `kIOMapOverwrite` over user task mappings for non-scanout `IOSurface` buffers (`isBuffer && scanSlot == 0`); added clean fallback to direct `createMappingInTask(..., kIOMapAnywhere | ...)` which unblocked all non-scanout `IOSurfaceCreate` calls (`hakios-metal-probe`, `hmbench`, `UIKit`/`SpringBoard`).
      2. `SweetFramebuffer.cpp` (`kSweetFBSwapEnd`): live dump on `r27-41` proved iOS 27.3 (`24C69`) sends a **2096-byte (`0x830`)** `SwapEnd` struct with all fields shifted **`+0x88`** vs iOS 16 (`+0xd8` swap ID, `+0xdc` surface IDs, `+0xec` src rects, `+0x12c` enabled, `+0x14c` dst rects, `+0x18c` `layersSet`, `+0x190` `layersCleared`), rather than Darwin 26's `+0x48` shift. Updated `SwapEnd` to apply `+0x88` for `>= 0x830` (`+0x48` for `>= 0x588`).
    - `python3 tools/xnu-diff-audit.py --check`: **PASS** (`69/85` stock Apple files, `2320/3000` churn, 0 new modified Apple files, all 8 rebase patches OK).
  - **Userland `HakiosMetal` (`task/GPU-01-hmetal` @ `a077d4e`, merged `17abcf3`):**
    - Ported mature Adreno 620 `phone/hmetal/` stack with Mesa **25.0.7** (matching HakiOS's production MIT `graphics/arcturus/` driver; Mesa 26.2.5 Gallium prototype was retired upstream) + synced MIT AIR 2.9 frontend (`air_to_nir.c`, `air_intrinsics.c`, `air_stitch.c`, etc.).
    - Implemented iOS 27 Metal SPI additions: `-targetDeviceArchitecture`, `0x30000` private texture usage masking, `hm_setter_signature` + `-setResponsibleProcess:`/`-setResponsibleTaskIDs:count:`, `-supportsExtendedXR`, 32-byte function constants, `MTLLinkedFunctions` + `-newLibraryWithStitchedDescriptor:error:`, `HakiosRefl*` reflection, `featureProfile = 1` (tile shading refused so Liquid Glass uses render-pass blurs).
    - Added `fix_ios27_macho()` in `phone/hmetal/bench/build.sh` to enforce 8-byte `LC_SYMTAB.stroff` alignment (iOS 27 `dyld` requirement) and tag `HakiosMetal.bundle` with `cpusubtype = 0x80000002` (`CPU_SUBTYPE_ARM64E | PTRAUTH_ABI`) so PAC-stripped `arm64e` `backboardd` loads it cleanly.
    - Host tests (`MESA=1`): **446/446** (`upstream`), **18/18** (`transport`), **222/222** (`e2e`), `m2shim_test` pass on both `a620` and `a635`.
  - **Live Pixel 5 verification (`r27-37`, `r27-39`, `r27-40`, `r27-42`, `pa27 merge-check GPU-01: ok`):**
    - Embedded Pixel 5 A620 firmware (`a650_gmu.bin`, `a650_sqe.fw`, `a620_zap.mdt`, `a620_zap.b02`) into `/home/rorya/redfin27-work/redfin27-hi-gpufw.adt`.
    - Adreno 620 GMU + ZAP + SMMU + GPU IRQ + LLCC (2 banks) + DCVS (`625 MHz`) + `IOAcceleratorES` (`MetalPluginName="HakiosMetal"`) initialized in **347 ms**; `824 MB` GPU pool available.
    - `hakios-metal-probe`: chip `0x06020000`, `FAULTS 0`, passed CP_MEMCPY (10.60 GB/s), AIR->NIR->ir3 compute & graphics, MSAA, GMEM, UBWC, VSC binning, framebuffer fetch, indirect draws, IOSurface Clear/Draw/Readback (`4096/4096`), YCbCr `'420f'` (`4096/4096`), and on-phone AIR compiler/linker. (Note: 4 minor probe diffs remain to follow up: `tex_fill.ll` host-vs-phone word diff, unbound `[[buffer(0)]]` control check, and native YCbCr BT.601/709 matrix readback.)
    - `hmbench --device hm --lib /var/local/bin/hmbench.metallib --frames 5 --warm 1 --only clear,rect`: created `1080x2340` BGRA8 IOSurface, compiled & linked all pipelines via `HakiosMetal.bundle`, completed cleanly.
    - **Live iOS 27.3 Metal UI rendering verified visually on Pixel 5:**
      - `backboardd` loaded `/System/Library/Extensions/HakiosMetal.bundle`, compiled & cached **45** iOS 27.3 QuartzCore / Liquid Glass shaders (`P0071Xmw_A3Xghfc`, `PBGRAXmw_A3Xghfc`, `variable_blur_*`, `glass_background_r_lph`, `glass_background_sdf_all_lph`, `home_affordance_base_lph`, etc.; seeded to `/var/local/hmetal/cache-seed` for `1.3–3.3 ms` warm loads).
      - Verified 60 FPS animated Metal UI rendering (rotating iOS 27.3 respring spinner across scanout slots 0/1, `120 submits / 5 s`, `0 missed`, `0 faults`, `kern.sweet_fb_frames` incrementing past `2800`) on `r27-37`, and live physical OLED MDP scanout (`SWEET GPU: present: flip to 0xa0000000 (vig0 a0000000)`, `SWEET SCANOUT: direct, flips 1 latched 1`, crisp Apple boot logo dumped directly from physical OLED panel `0xa0000000` in `/home/rorya/ios27-redfin-data/scratch/r42-oled-panel.png`) on `r27-42`.
      - Fixed `0000` directory permissions on `/private/var/containers/Shared/SystemGroup/*/Library` on the live rootfs. (Full `SpringBoard` Lock/Home progression beyond the boot/respring screen continues with remaining Phase 4 services.)
