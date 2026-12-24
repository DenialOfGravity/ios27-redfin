# GPU-43: Apple's image-recognition networks (Vision/Espresso) give wrong results on the GPU, and a second request faults it

| | |
|---|---|
| State | doing |
| Owner | GPU-43/claude |
| Branch | `task/GPU-43` (worktree `~/wt27/GPU-43`) |
| Priority | tier 3 of 4 |
| Value / complexity | 3/5 (photo search, subject lift and other on-device image recognition give right answers on the GPU; no GPU reset from a second request) / 4/5 |
| Phone use | light: a test tool and a temporary driver, no reboot expected |
| Owner needed | no |
| Depends on | nothing |
| Related | USR-12 (found it, part E); iOS 16 GPU-24 (same symptom, fixed there) |
| Learnings | `hmetal` L66 L67, `ios16/gpu` L22 L23 L25 |
| Visual check | yes, only the final look check |
| Kernel changes | none expected: HakiosMetal (`phone/hmetal`) |

## Problem

Apple's Vision requests run their networks (Espresso, MPS compute kernels) through our Metal driver. On r27-usr12-1 with
driver `task_USR-12-aa697df0a4` two things are wrong. Both were seen with the test tool only, not yet in an iOS app.

1. **Wrong results.** Same drawn picture, same request, GPU against Apple's own CPU path:

   | Request | GPU | CPU |
   |---|---|---|
   | `VNClassifyImageRequest` | recreation 0.0680, sport 0.0680, billiards 0.0667 (`63e124ad31912f1a`) | outdoor 0.4886, night_sky 0.4866, sky 0.4866 (`806484a2bcc10bde`) |
   | feature print, first values | 0.0035 -0.0053 -0.0351 (`586eb474e73047a0`) | 0.0178 0.0233 -0.0720 (`461e40434731fa3d`) |

   The GPU answer is the same on every run, so it is a wrong computation, not a race.
2. **GPU fault on the second request in one process.** One request alone finishes. The next one page-faults on ring 1:
   `v2 fence wait: GPU hang or fault ... smmu fsr 2 far 1600200200 fsynr0 10012` (also `far 1500200000 fsynr0 10002`),
   then the GPU is reset and Espresso returns error -1. A reset hits every process that is drawing.

Already ruled out, same result with each: `HM_HEAP_ALIAS=0`, `HM_NOCOPY_MAP=0`, `HM_CS_BATCH=0`, `HM_HEAP=0`.

A process gets the GPU only if its name is in `HM_SHOWN` (`HMPluginDevice.m`); any other name silently runs on the CPU.

## Goal

Vision networks give the CPU's answer on the GPU, and any number of requests in one process run without a GPU fault.

## Steps

1. Reproduce with `phone/tools/visiontest.m` (`visiontest [ROUNDS] [IMAGE]`; build with `phone/tools/build.sh`, install
   with `pa27 state put --temp`). `VISIONTEST_ONLY=Classify|FeaturePrint|Image|Foreground` picks one request. The default
   process name gets the GPU; `VISIONTEST_NAME=x` gives the CPU reference. `HM_HEAP_ALIAS=0` needs
   `kern.sweet_gpu_cap_mb` 600. Check in the klog that a "GPU" run really opened the GPU.
2. Wrong results: test single MPS kernels against a CPU computation before looking at whole networks
   (`MPSCNNConvolution` 1x1, 3x3, depthwise; elementwise add; pooling; resampling). Kernels seen in these networks:
   `cnnConvArray_*`, `TARR_elementwise_add_f16_pack4`, `read_tex2darray_4h_unpacked`, on RGBA16Float 2D arrays.
   First suspect: `resolve_pointer_phi` in `phone/hmetal/mesa/air/air_to_nir.c`. On iOS 16 it froze loop-carried pointers
   and gave the same kind of wrong answer (ios16/gpu L22). That fix is here too (the `is_backedge` check), so look
   for what 27.3's shaders do differently.
3. The fault: find which allocation the faulting address belongs to or last belonged to. `...200000` / `...200200` look
   like the start of a buffer, so suspect one freed or unmapped after the first request while a cached object still
   points at it. A guess, not checked.
4. If 1 is right only after 2, re-check the CPU/GPU sync of no-copy buffers (ios16/gpu L23).

## Done when

- `visiontest` matches the CPU to about 3 decimals for Classify, FeaturePrint and the saliency image: verified (userland).
- 20 requests in one process, mixed kinds, with no fence-wait fault or GPU reset in the klog: verified (userland).
- Host tests pass, and a kernel test for each fixed MPS shape is added to them where the host can run it.
- Icons, wallpaper and Photos look the same as before (screenshots, `icostress` no worse than 5-8 of 204).

## Stop and report if

- The only way to right results is to keep Vision off the GPU: that is a choice for the owner (slower, more CPU).
- A fix would need a change to iOS files, preferences or caches on the phone.

## Result log
- 2026-12-24 14:06 GPU-43/claude [r27-dsp22-3 (E15C548E)]: Learnings read: hmetal L58 L66 L67, ios16/gpu L22 L23 L25. Reproduced: visiontest Classify gives recreation 0.0680 on the GPU against outdoor 0.4886 on the CPU. New tools: phone/tools/mpstest.m (single MPS kernels against CPU arithmetic: 32 float32/float16 convolutions, 8 with 8-bit weights by range and by lookup table, max pooling, mean, softmax, 7 neurons all right: verified (driver)) and esptest.m (a whole Espresso network, CPU engine against GPU engine, layer by layer). So plain convolution, weight width and MPS's 8-bit weights are not the cause. Classify's network is VisionCore sn3_4heads_combined_299 (table-quantised Inception). All 185 Espresso kernels tried compile. Defect found and fixed on the branch, unchecked on the phone: compute kernels naming textures past index 15 (MPSCNNMath_Arithmetic, 20) were refused and MPS aborts; host tests 490 of 490. Branch is stacked on task/GPU-44. / next: esptest on sn3 when DSP-22 releases the phone, then the wrong kernel, then the second-request fault
- 2026-12-24 14:55 GPU-43/claude [r27-krn15-2 (502B0704)]: Learnings read: hmetal L57 L66 L67, userland L49, perf L55 L56, ios16/gpu L22-L25. Done: 'wrong results' explained (no Core Image context without Metal: black input; GPU right, test tool on the phone); cache seed now makes control masks under its own key, 13 installed on the phone in cache-seed/mask (undo: delete the 13 newest there) against iconservicesagent's idle-limit kills, effect unchecked until the next boots' logs. On the phone, test-only: /var/local/bin/{hm3dtest,visiontest,mpstest,esptest,scaletest}, /var/local/gpu44. Next: second-request fault with HM_BO_TRACE=1 once KRN-15's boots are over, then HM_SHOWN
- 2026-12-24 16:01 GPU-43/claude [r27-gpu43-1 (224A751F)]: Done: release driver task_GPU-43-274b177967 with its cache-seed and key installed on r27-gpu43-1 (put --temp; sweetctl render, no cold boot yet). verified (userland): home, Control Centre, App Library, Settings, Clock, Photos, News look right (scap); mediaanalysisd and News open the Metal device; no panic or CRASH. Second-request fault fixed in the kernel (20 mixed requests, 0 faults, test tool). Regression found and avoided: Maps 11.4 -> 77.9 ms a frame at 4 samples, 11.4 again with Maps:HM_MSAA_FALLBACK=2 in /var/local/hmetal/env (one boot, 24 s of panning each). Stays on the phone: driver, seed, key, env line. Undo: pa27 state revert of the three files and swap cache-seed.pre-gpu43 back. Phone handed to KRN-16 at 15:59. Next: after KRN-16: cold boot of r27-gpu43 kernel with this driver, hm3dtest 28 on the installed driver, 3D wallpaper look, jetsam check of the photo services, merge-check, merge; then multisample passes in tile memory and Vision's slow kernels.
