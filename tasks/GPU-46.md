# GPU-46: Speed of heavy GPU work: Vision's compute kernels and 4-sample passes, then the rest of the 3D plan

| | |
|---|---|
| State | todo |
| Owner | unassigned |
| Branch | `task/GPU-46` (worktree `~/wt27/GPU-46`) |
| Priority | tier 3 of 4 |
| Value / complexity | 4/5 (image recognition faster than on the CPU; smooth edges in Maps and 3D apps at today's speed; games and 3D apps draw fully) / 5/5 |
| Phone use | light: test tools and a temporary driver; short exclusive leases for measuring |
| Owner needed | a look at Maps when it draws with 4 samples |
| Depends on | nothing |
| Related | GPU-44 (the 3D plan, "What 3D still needs"), GPU-43 (where both speed problems were found), GPU-45 (pool reserve) |
| Learnings | `hmetal`, `perf` |
| Visual check | yes: Maps and `hm3dtest` for multisample passes |
| Kernel changes | none expected |

## Problem

1. **Vision is slower on our GPU than on the CPU.** One image-recognition request takes about 1.5 s on the GPU against
   1.06 s on the CPU (screen on, GPU at 625 MHz); its longest job runs 1.09 s and scales with the clock, so the shader
   itself is slow. Since GPU-43 the photo services use the GPU for it. Not known yet: whether the compiled code, the
   workgroup shape, or the wait after every dispatch costs the time.
2. **Passes with 4 samples always go to system memory.** `gmemPlan` (`render_encode.cpp`) takes attachments of one sample
   only. Panning Maps with 4 samples took 77.9 ms a frame against 11.4 ms with one (one boot), so Maps is held at one sample by
   `Maps:HM_MSAA_FALLBACK=2` in `/var/local/hmetal/env`. Any 3D app that draws with 4 samples pays the same.
3. **Maps is at the GPU's limit even with one sample:** panning keeps the GPU 92-97% busy, a quarter of the frames are late.
4. **The rest of the 3D plan** (GPU-44): visible function tables, argument buffers inside argument buffers and textures in
   their structs, then indirect command buffers, counters, rate maps, tessellation.

## Goal

A Vision request on the GPU is faster than on the CPU, and Maps draws with 4 samples at the speed it has now with one.

## Steps

1. Find the slow Vision kernels: `HM_*` listing or framecap on `visiontest`, then compile their AIR on the PC (`ir3sweep`; the phone's
   cache of 24 December is in `$PF27/scratch-gpu46/src.tar`, Apple code: keep out of git). Look at half registers, wave size, texture
   against buffer reads, and the idle wait after each dispatch.
2. Tile memory for 4 samples: sizes and bins by samples, the sample count in the tile setup, resolve on the way out,
   memoryless attachments never stored. Host tests with the fake GPU first, then `hm3dtest`, then Maps without the env line.
3. Where Maps' one-sample frame goes (framecap, `drawcost.py`).
4. The 3D plan in the order above.

## Done when

- `visiontest` Classify and Foreground take less time on the GPU than the CPU's 1.06 s: verified (userland).
- Maps panning with 4 samples is within the spread of one sample, measured on one boot: verified (userland).
- `hm3dtest` passes with new cases for each part, host tests pass, UI and wallpaper look as before.

## Stop and report if

- Vision can only be fast enough on the CPU: whether to keep the photo services off the GPU for it is the owner's choice
  (they still need the device for Core Image, `hmetal` L80).

## Result log
- 2026-12-24 17:47 GPU-46/claude [r27-usb02-1 (F2870873)]: Learnings read: hmetal L4 L5 L34, perf (275 MHz with the screen off), ios16/gpu L8. Cause of the slow Vision convolutions: MPS dispatches groups of 1x1x4 threads, and a threadgroup never shares a wave, so 60 of 64 lanes ran empty. HM_CS_PACK (default on, 238fa58): several of the program's groups in one hardware group, ids and threadgroup memory given back per thread. Same boot, 625 MHz: ClassifyImage 1.6 s -> 0.38 s (CPU 1.06 s), GenerateForegroundInstanceMask 1.75 s -> 0.94-1.29 s, results bit-identical: verified (userland). Host tests 491+18+244, 0 failed; hm3dtest 29 of 29 with a new 'groups' test (36 dispatches, ids and memory). On the phone as --temp: driver task_GPU-46-238fa58f26, kern.sweet_gpu_off_level 0 (test only) / next: what is left in Foreground, then 4-sample passes in tile memory
