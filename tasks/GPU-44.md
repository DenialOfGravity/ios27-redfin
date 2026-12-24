# GPU-44: Reverse-engineer Apple's GPU stack (AGX, IOGPU, Metal, CoreAnimation, 3D frameworks) and audit HakiosMetal against it

| | |
|---|---|
| State | done |
| Owner | GPU-44/claude |
| Branch | `task/GPU-44` (worktree `~/wt27/GPU-44`) |
| Priority | - |
| Value / complexity | 5/5 / 4/5 |
| Phone use | light |
| Owner needed | yes: a look at the UI and Maps before the merge |
| Depends on | nothing |
| Related | GPU-32, GPU-33, GPU-42, GPU-43 |
| Learnings | `hmetal`, `surface`, `perf` (name the topics this task touches in backticks; `pa27 learnings` lists them, `pa27 learnings --task GPU-44` shows them) |
| Visual check | no (yes: screenshots / pixel checks are needed; AGENTS.md "Visual checks": UBWC scanout off while checking) |
| Kernel changes | commits on `task/GPU-44` in `xnu/src` |

## Problem

Owner, 2026-12-24: decompile Apple's Metal driver, the GPU kernel code and whatever talks to the GPU driver from userland and the
UI; find tricks HakiosMetal still misses, wrong implementations and bugs; lay the groundwork for 3D.

## Goal

The decompilations are saved and described (`~/redfin27-work/re/README.md`), the bugs found are fixed with tests, and what 3D still
needs is listed in order.

## What was wrong (fixed on the branch)

| Bug | Effect | Test |
|---|---|---|
| A fragment stage that writes memory ran with early depth | hidden fragments' writes were lost | `hm3dtest early` |
| Buffer writes by a stage or kernel were not waited for in lazy passes; render memory barriers did nothing | the next pass could read old data | host tests, `storage` |
| Copies and resolves ignored slice, plane and 3D depth | wrong layer written in arrays, cubes, volumes, shadow cascades | `slices`, `msaa` |
| Depth resolve, fill mode, depth clamp, alpha to coverage/one, line width, LOD clamps, texture swizzle were dropped | wrong 3D pictures, no message | `zresolve`, `lines`, `clamp`, `msaa`, `lod`, `swizzle` |
| No reflection arguments | SceneKit could build no pipeline | `reflection`, `scene` |
| `[[clip_distance]]` refused | 17 Maps vertex functions (route, transit, globe, Flyover) did not compile | `clipdist` |
| rasterizationEnabled NO and vertex-only pipelines refused | no compute-by-vertex | `noraster` |
| A callee's writes to a struct holding a pointer were lost or refused | SceneKit's lights | `scene` |
| Capability getters said no to what the driver does | engines took fallback paths | `caps` (`HM_3D_CAPS=0` puts the old answers back) |
| A 4-sample pass that discards its colour, beside a depth made with one sample, was refused | some 800 lost draws on three Maps screens | `discard` |
| A queue's default priorities were 0/0, not Apple's 1/3 | RenderBox read a wrong default | reading only |

`phone/tools/hm3dtest.m` loads a driver build into its own process and draws offscreen, so nothing of the system changes.

## Shader coverage (host, `ir3sweep` over 20 Apple libraries)

SceneKit 316/337, VFX 566/601, VectorKit 322/340, CoreRE 382/450, CoreRE-mxi 34/36, 3DGS 71/80, MetalFX 69/90, Portrait 116/127,
HDRProcessing 191/192, SpriteKit 19/19, CoreImage 60/60, RenderBox 44/82 (the sweep gives no function constants).
What refuses the rest: visible function tables (91, all CoreImage's uber shader), `air.render_target` without a target (37), kernel
`stage_in` (35), function constant inputs (26), imageblock and tile (29), textures in structs of argument buffers (27), argument
buffers inside argument buffers (12).

## What 3D still needs, in order

Done on `task/GPU-43` (test tool on the phone, 28 tests): 1, 2, 5, and kernel `stage_in` of 3. Next: 6, the rest of 3, and 9.

1. Several viewports and scissors, `[[render_target_array_index]]`, `[[viewport_array_index]]`, layered passes: cube shadow maps and
   reflections in one pass (SceneKit, CoreRE, VectorKit, VFX send viewport arrays). The core's Stage already carries writesLayer and
   writesViewport; the draw refuses them.
2. A separate stencil texture (Stencil8, X32_Stencil8) and stencil resolve.
3. Kernel `stage_in` with `stageInputDescriptor`, and argument buffers inside argument buffers: CoreRE's deformers and mesh path.
4. Sample id and mask, per-sample shading, centroid, primitive id, `get_num_samples`, texture atomics.
5. A multisample Depth32Float_Stencil8 layout: Maps draws its map with one sample today (HM_MSAA_FALLBACK).
6. Visible function tables: CoreImage's uber shader, VFX lighting.
7. Indirect command buffers, counter sample buffers, rasterization rate maps.
8. Tessellation. Tile and mesh pipelines last: only offered to a device that says it has them, and ours does not.

9. Multisample passes in tile memory: `gmemPlan` takes one sample only, so 4 samples cost Maps seven times the frame time
   (`hmetal` L81). Until then `Maps:HM_MSAA_FALLBACK=2`. Any 3D app that draws with 4 samples has the same cost.

Known risks left: a callee of more than one block still gets a copy of a struct that holds a pointer, so its writes are lost without a
message; writes through pointers inside argument buffers are not in the hazard list; block-format uploads to array layers go by CPU at
encode time; a vertex stride over 4095 is refused.

## Tricks of Apple's driver not taken

- Joining back-to-back compute encoders (`tryCoalescingPreviousComputeCommandEncoderWithConfig:`). Worth measuring in RenderBox and CoreImage.
- GPU priority per queue: the kernel has two rings (backboardd on ring 0, GPU-13 and GPU-19); an app queue's priority is not passed on.
- Unwiring idle GPU memory and per-app restart counts in the kernel (IOGPUFamily).

## Done when

- The decompilations and their notes are in `~/redfin27-work/re/`.
- `hm3dtest` passes on the build to be merged (verified (driver)), and the UI, Maps and a VFX wallpaper look as before
  (verified (userland)); the owner has looked (human-verified).

## Stop and report if

- The UI or an app looks different with the new driver: try `HM_3D_CAPS=0` first and report which part.

## Result log
- 2026-12-24 12:44 GPU-44/claude [r27-gpu42-3 (03675C14)]: Learnings read: hmetal L1-L68, surface L1-L4, perf L2-L49 (GPU preemption, pacing). Done: Apple's GPU stack decompiled and noted (~/redfin27-work/re, README rows), HakiosMetal audited; fixes, coverage and the 3D plan are in the table above. Branch at cafaa4f (main merged in), build builds/hmetal-mesa/task_GPU-44-cafaa4f4a2, host 485/18/238 tests 0 failed. verified (userland), driver temp-installed on r27-gpu42-3: Maps transit lines are drawn (missing before), Maps refused draws 564-812 -> 0, a SceneKit scene renders in hm3dtest (16 of 16), Home/CC/App Library/Settings/Clock/News/Health/TV look as before, 0 panics or CRASH. transition-bench with a live wallpaper: old 8.4-8.8% hitch3+, new 7.4-8.5%: no change. Phone put back to the installed driver. Not checked: Flyover, HM_3D_CAPS on other VFX posters, GPU priority 1/3 effect. Next: OWNER ACTION a look at the UI and Maps with the new driver; then merge with the new cache-seed (scratch-gpu44/seed/hmetal-cache-seed.tgz and .key, format 9 mesa 25.0.7+fe0109fde51c; a build without it recompiles CoreAnimation's uber shaders); then 3D step 1, viewports and layered passes.
- 2026-12-24 12:47 GPU-44/claude [r27-gpu42-3 (03675C14)]: Left on the phone for the owner to try (owner, 2026-12-24: what works stays on): HakiosMetal of build task_GPU-44-cafaa4f4a2 (sha 73e5d59efe38a9ce, state put --temp) and its cache-seed. Undo: pa27 state revert file:/System/Library/Extensions/HakiosMetal.bundle/HakiosMetal; in /var/local/hmetal swap cache-seed.pre-gpu44 back to cache-seed; sweetctl render. Next: OWNER ACTION look at the UI, Maps (transit, 3D) and the wallpaper; then merge.
- 2026-12-24 12:57 GPU-44/claude [r27-gpu42-3 (03675C14)]: merged: task/GPU-44 (88cca9f). Owner, 2026-12-24, after trying the build on the phone: 'merge and push. looks good, performance could be improved but we'll get to that later' (human-verified: general use). Verified (userland): Maps transit lines, 0 refused Maps draws, SceneKit scene, hm3dtest 16/16; smoke: 8 h uptime, 0 panic/CRASH, Wi-Fi ok. Phone runs HakiosMetal cafaa4f4a2 = manifest, new cache-seed (4898 stages) and key; $PF27/hmetal-cache-seed.{tgz,key} replaced, old ones kept as hmetal-cache-seed.pre-gpu44.*. Undo: revert b2f4fc0 (build task_GPU-42-bf7cfd2bbf is still in builds/) and unpack the pre-gpu44 seed. My phone test files are gone; my put of cache-seed.key replaced a PWR-21 temp record of the same file (now the manifest value). Not checked: Flyover/3D Maps, other VFX posters, effect of queue priority 1/3. Later: performance (owner), pool reserve after a render-server restart (perf L55 and the one after), 3D plan in tasks/GPU-44.md (viewport arrays / layered passes first).
- 2026-12-24 13:46 GPU-44/claude [r27-dsp22-2 (127BB96C)]: Learnings read: hmetal L1-L68, perf L49-L56, ios16/gpu L20-L25. Done (branch, not on the phone's system driver): 3D plan steps 1 (layered passes, 16 viewports/scissors), 2 (own Stencil8, stencil resolve), 5 (multisample Depth32Float_Stencil8), 3 first half (kernel stage_in). verified (userland) with hm3dtest 26/26 on r27-dsp22-2 over a test-only bundle: SceneKit point-light shadow cube in one pass, morph deformer; host 488 tests 0 failed. iOS UI with this driver unchecked. Next: GPU-43 (its fix may touch the front end too), then one build + cache seed, UI/Maps look.
- 2026-12-24, correction (GPU-43 session): the sweep after the layered-pass change did alter compiled code. 27 shaders differ
  (23 in CoreRE-default, 4 in CoreRE-mxi), every one of them reads the layer or viewport index, which the old driver answered
  with a fixed 0. They grow by 6 to 55 instructions; one shrinks by 1. VFX and MetalFX are unchanged. The later parts of the
  3D plan (layers, viewports, separate stencil, multisample depth-stencil, kernel stage_in) are on `task/GPU-43`, not merged.
