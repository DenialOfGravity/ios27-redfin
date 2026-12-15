# GPU-01: Port Adreno 620 kernel GPU stack & update HakiosMetal for iOS 27 Liquid Glass

| | |
|---|---|
| State | todo |
| Owner | unassigned |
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
