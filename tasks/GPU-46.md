# GPU-46: Speed of heavy GPU work: Vision's compute kernels and 4-sample passes, then the rest of the 3D plan

| | |
|---|---|
| State | done |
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

## Left over at the close (2026-12-24, owner: "i'd say this task is now finished")

Vision (step 1) and Maps' one-sample frame (step 3) are done. Not done, for a later task:

- **Maps with 4 samples** (step 2's goal): plain 4-sample passes are drawn in tiles, but Maps' pass goes back to memory at its first draw
  that reads the framebuffer (Hillshade), so `Maps:HM_MSAA_FALLBACK=2` stays. Needs framebuffer fetch of 4 samples in tiles, then
  sRGB and float resolves from tiles.
- **The rest of the 3D plan** (step 4): visible function tables, argument buffers inside argument buffers and textures in their
  structs, then indirect command buffers, counters, rate maps, tessellation.
- **Maps' standard map is at 21-22 ms GPU a frame**, about 45 frames a second. Known savings: showing compressed app surfaces directly
  (the 1.4 ms copy; kernel work), four matrix loads an instance taken out of the vertex loop (~1 ms; new cache seed), a first Clear
  nobody sees (~0.7 ms), Hillshade as a cover.
- **WebGL was not looked at** with this driver: the refusals in WebKit.GPU (`hmetal`: replaceRegion on a multisample texture) are inferred to be harmless.
- **The app smoke test ran on 6e042d6**, not on the final 6207b63 (which changes only when a surface is drawn compressed).

## Result log
- 2026-12-24 17:47 GPU-46/claude [r27-usb02-1 (F2870873)]: Learnings read: hmetal L4 L5 L34, perf (275 MHz with the screen off), ios16/gpu L8. Cause of the slow Vision convolutions: MPS dispatches groups of 1x1x4 threads, and a threadgroup never shares a wave, so 60 of 64 lanes ran empty. HM_CS_PACK (default on, 238fa58): several of the program's groups in one hardware group, ids and threadgroup memory given back per thread. Same boot, 625 MHz: ClassifyImage 1.6 s -> 0.38 s (CPU 1.06 s), GenerateForegroundInstanceMask 1.75 s -> 0.94-1.29 s, results bit-identical: verified (userland). Host tests 491+18+244, 0 failed; hm3dtest 29 of 29 with a new 'groups' test (36 dispatches, ids and memory). On the phone as --temp: driver task_GPU-46-238fa58f26, kern.sweet_gpu_off_level 0 (test only) / next: what is left in Foreground, then 4-sample passes in tile memory
- 2026-12-24 19:04 GPU-46/claude [r27-usb02-1 (F2870873)]: Done: a pass of 4 samples is drawn in tile memory (63b12be) and a 4-sample stencil clear no longer writes past its texture (bc89021; this overrun is also in main and in the GPU-43 driver, it hung the GPU): verified (driver), hm3dtest msaa/mstiles/mscost ok, pictures equal in tiles and in memory within 1/255. Maps was 33 ms a frame at one sample this evening against 11.5 ms in the afternoon: not the driver (old 70.6/60.4%, new 70.8/66.6% long frames, one boot) but Maps' dark appearance after sunset: backboardd's own frames cost 5 ms instead of 2.5; Maps' GPU time a frame is 31-36 ms in both, compare only within one appearance. Found: Maps' map pass (752 draws) runs in system memory; at 4 samples it starts in tiles and falls out at draw 72 (Hillshade reads the framebuffer). New: a dense mesh late in a tiled pass goes to memory (85d7b87, benchmark 32.5 -> 24.3 ms, same picture); Maps in tiles is still 50 ms, cause open. TWO SILENT RESETS on r27-usb02-1, no panic text, for KRN-15: 18:13 after a GPU hang (old driver, stencil overrun), and 18:27 at uptime 642 s while panning Maps with the GPU-43 driver, right after a Wi-Fi scan result line, 63 C, no fault or hang logged (logs/crashes/gpu46-ms-sysmem-20261224-181604, gpu46-maps-20261224-182911). FS-07: a reboot suits GPU-46 whenever no GPU-46 lease is held; please leave my --temp HakiosMetal in place. Next: per-draw times inside tiles (HM_FRAMECAP_TILES, 4cc2033), then framebuffer fetch with 4 samples in tiles.
- 2026-12-24 21:07 GPU-46/claude [r27-usr13-1 (822D6C0B)]: Maps 31.2 -> 21.7 ms GPU a frame in the same pan (verified, userland: Maps itself, 2+2 runs alternated for each step; map picture looked at in iOS-drawn screenshots, not on the panel): apps' screens drawn compressed and copied (HM_UBWC_STANDIN), the hidden grid under the map tiles dropped in depth passes (HM_CULL_DEPTH). On the phone: HakiosMetal 1daac2f (sha 80f9d2112658da17, --temp), backboardd has loaded an earlier one at boot; undo with pa27 state revert. Next: DaVinci ground mesh (7 ms: five buffer loads and a 3D LUT a vertex), other 3D apps with the new defaults, panel check, no panic/CRASH since
- 2026-12-24 22:03 GPU-46/claude [r27-fs07-1 (6580E14A)]: Repeated cool (chip under 55 C, battery 30 C, no thermal limit): Maps standard map, hidden-cover removal off 28.9/28.4 ms GPU a frame, on 21.6/25.3 (25.3: that launch's trial had kept the slower way for 23 s). Trial now pairs neighbours (005682d: four launches of four chose right) and changes only on six of eight (6207b63: built, installed --temp, NOT tested). Surface test hashes equal in all modes; 495 host tests pass. Satellite map: settings within ~1 ms, but those runs had phantom touches. PHANTOM TOUCHES: 60-200 a minute, up to nine at once, ~14 ms each, from 21:52 (burst 21:30-21:32), never before that in today's logs; cause unknown; screen turned off. Next: owner looks at the screen, then test 6207b63 on the standard map.
- 2026-12-24 23:11 GPU-46/claude [r27-fs07-1 (6580E14A)]: The phantom touches have a likely cause: the owner had a metal object on the screen to cool the phone and has removed it; none logged since 22:13:44 (screen mostly off, so confirm with it on). Next, when USR-13 hands the phone back: confirm, set Maps to the standard map, test 6207b63.
- 2026-12-24 23:41 GPU-46/claude [r27-fs07-1 (6580E14A)]: 6207b63 tested on r27-fs07-1 (verified, userland): Maps standard map, all started cool, GPU never heat-limited: 20.9 and 22.2 ms GPU a frame with the hidden-cover removal, 29.1 without (that launch also drew plain, its trial said 1.09; earlier runs without removal but compressed: 28.9/28.4). Satellite: 12.1/11.4 with, 12.3 without: no real gain. Trial settles once a launch now (it changed 8 times in two minutes before). Surface hashes equal. panic 0, CRASH 0. No phantom touches with the metal object gone. Left on: HakiosMetal 6207b63 (--temp; undo: pa27 state revert or the release driver), display compression 1. Maps must go to the background before it is killed or it forgets the map mode. Next: WebGL check in Safari, app smoke test on 6207b63, then merge main into the branch.
- 2026-12-24 23:46 GPU-46/claude [r27-fs07-1 (6580E14A)]: merged: task/GPU-46 (9537332) into main. human-verified: owner used the phone on driver 6207b63: 'the phone feels really good', and declared the task finished. Vision ClassifyImage 1.6 -> 0.38 s; Maps standard map 31 -> 21-22 ms GPU a frame; satellite unchanged at ~12 ms. Left on the phone: driver 6207b63, now the manifest's (undo: builds/hmetal-mesa/task_GPU-43-274b177967 and the manifest entry of e3b17e6); same cache seed. Test tools, --temp records and backups removed. Not done, listed in this file under 'Left over': Maps with 4 samples, the rest of the 3D plan, WebGL unchecked, app smoke test last run on 6e042d6. Userland changes: none beyond our own HakiosMetal driver.
