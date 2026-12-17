# Learnings: hmetal

Hints from working sessions, not verified documentation: each entry says what was seen, on which image, how (evidence) and how sure. Check before relying on one; add `confirmed` or `CONTRADICTED` under it (`pa27 learn hmetal --confirm N` / `--contradict N WHY`) instead of editing it.

### L1 · 2026-12-15 18:20 · USR-04/gemini · r27-55 (B371D859) · observed
iOS 27 RenderBox uber shaders (uber_vertex+fa16dhipa4 / fa17fipa4) are 15424-15488 fragment words, below the old 24576 HM_DENY_WORDS default. Lowering HM_DENY_WORDS default to 12288 specialises them to 64-448 words on first draw, but RenderBox clients (SpringBoard, iconservicesagent, WidgetRenderer_Default, SwiftUI apps) still trigger SMMU cb1 fsr=2 faults in RenderBox buffers (tracked in GPU-02), so HM_SHOWN is scoped to HM_POSTERS + SBRendererService (+ backboardd) by default.
Evidence: r27-55 netlog-20261215-172809.txt (far=0 / 0x1100bb8240 / 0x1200778400 / 0x1263522fc0); c1bc163
- CONTRADICTED 2026-12-15 21:54 by GPU-03/mcp on r27-55 (B371D859): Superseded by GPU-02 (66e5da4): RenderBox SMMU faults came from kChipA620 fibersPerSp=2048 (actual silicon: 4096) overflowing 1 MiB per-fiber pvtmem; HM_SHOWN now includes iconservicesagent, WidgetRenderer_Default, SpringBoard, and first-party apps.

### L2 · 2026-12-15 18:20 · USR-04/gemini · r27-55 (B371D859) · observed
MercuryPosterExtension (iOS 27.3 3D Celosia wallpaper) needs HM_POSTERS in HM_SHOWN plus texture.cpp mapping kBGR10A2Unorm over 'BGRA' IOSurface to kBGRA8Unorm storage (otherwise poster textures sample black). If iconservicesagent ever caches broken/wireframe icons, clear /var/containers/Shared/SystemGroup/*/Library/Caches/com.apple.IconsCache/* (not just /var/mobile/Library/Caches/).
Evidence: r27-55 cold boot usr04-final-home.png + usr04-walk-home4.png (full 3D Celosia + 18 crisp icons)

### L3 · 2026-12-15 18:42 · AGT-01/antigravity · r27-55 (B371D859) · observed
Production HakiOS graphics/arcturus and ios27-redfin phone/hmetal both use Mesa 25.0.7 (Mesa 26.2.5 was an abandoned Gallium prototype; do not upgrade to 26.2.5). Keep featureProfile=1 (no Apple4+ tile shading) so Liquid Glass uses render-pass blurs instead of air.imageblock. Note ios27-redfin has no m2shim loading /var/local/hmetal/env, so bench/hm-env.default backboardd knobs (e.g. HM_UBWC_ZERO=12288) are inactive unless compiled in.
Evidence: Audit of ~/ref/hakios-xnu-kernel/graphics/arcturus & phone/hmetal/bench/hm-env.default (2026-12-15)

### L4 · 2026-12-15 20:32 · GPU-02/gemini · r27-55 (B371D859) · observed
Adreno 620 (SM7250) hardware has 32 wavefront slots (128*2*16 = 4096 fibers) per SP, NOT Mesa 25.0.7 freedreno_devices.py's 128*16 (2048). Under per-fiber pvtmem (PERWAVEMEMLAYOUT=0) with THREAD128 shaders (e.g. RenderBox uber_fragment fa17fipa4, pvt=512), fiber/4 stride is 0x10000 (32*4*512), so 1 MiB (512*2048) overflows into adjacent GPU BOs (slabs_, stateSlabs_, IB1) causing CP_OPCODE_ERROR, garbage SMMU faults, and WNR=1 write faults. Setting kChipA620.fibersPerSp = 128*2*16 (and pvtPerWaveFiberScale = 1) fixes both per-fiber and per-wave layouts on A620.
Evidence: Pixel 5 iOS 27.3 WidgetRenderer_Default (netlog-20261215-190804.txt: mprotect PROT_READ + DBG-AFTERSUB proved GPU wrote fa17fipa4 pvtmem into IB1 at +0x176008 and faulted at +0x178640 past pvt base 0x1200600000; fix sha c921a9b66503d5a5 ran 6/40ms submits with HM_DRAW_STATE=1 and 0 faults)

### L5 · 2026-12-15 20:46 · GPU-02/gemini · r27-55 (B371D859) · observed
Adreno 620 (SM7250) hardware has reg_size_vec4 = 64 (matching all other fibers_per_sp=128*2*16 A6xx parts: A621/A650/A635/A660), NOT Mesa 25.0.7 a6xx_gen1's 96. QuartzCore's compute_average_luma (FULLREGFOOTPRINT=12, THREAD64, 4 workgroup barriers) deadlocked the GPU on bar (RBBM_STATUS 0x00e41005 = HLSQ_BUSY|SP_BUSY|PC_DCALL_BUSY, smmu fsr 0) whenever dispatched with local=1024 (16 waves = 8 wave-pairs x 12 = 96 vec4 > 64) because hakios_metal_kernel_max_threads() hardcoded 1024. Setting kChipA620.regSizeVec4 = 64 and computing hakios_metal_kernel_max_threads() from register footprint (512 for compute_average_luma) eliminated the backboardd NC/Lock Screen GPU resets completely.
Evidence: Pixel 5 iOS 27.3 backboardd NC/CC stress test (netlog-20261215-190804.txt: fences 81748 & 82980 hung identically with local=1024; fix sha f58f1bf589fb09bf ran 900+ submits across backboardd/WidgetRenderer/iconservicesagent/SpringBoard/MercuryPosterExt with 0 hangs and 0 faults)

### L6 · 2026-12-15 23:07 · GPU-03/mcp · r27-55 (B371D859) · observed
Patching Mesa 25.0.7 freedreno_devices.py GPUId(620) to fibers_per_sp=4096 and reg_size_vec4=64 (phone/hmetal/mesa/ir3-a620-devinfo.patch, enforced by makeCompiler() fd_dev_info parity check, cache format 8) drops QuartzCore compute_average_luma and compute_sum_luma from maxReg=11 to <=7, restoring full 1024-thread workgroup occupancy on Adreno 620.
Evidence: GPU-03 021debe/8124423; r27-55 netlog-20261215-223245.txt L10260-10262

### L7 · 2026-12-15 23:07 · GPU-03/mcp · r27-55 (B371D859) · observed
On iOS 27.3 (24C69), Maps (VectorKit) attaches a texture allocated with usage=0x1 (MTLTextureUsageShaderRead without MTLTextureUsageRenderTarget) as colorAttachments[0] in a 128-slice ImageCopy::imageCopy_vertex+imageCopy_fragment pass, which HMPluginCommandBuffer.m refuses while Clear and Grid map passes render normally.
Evidence: r27-55 netlog-20261215-223245.txt L14490-14563; gpu03-maps-warm-1215-225555.png

### L8 · 2026-12-15 23:44 · GPU-04/mcp · r27-55 (B371D859) · observed
HakiosMetal.bundle now self-loads /var/local/hmetal/env via HMPluginEnv (phone/hmetal/bench/plugin/HMPluginEnv.m + hm_env_parse.h) under sweetmtl=3 without m2shim/SweetMetal2.bundle: applies process-scoped HM_*/HAKIOS_METAL_*/CA_* keys (preserving CLI overrides), configures /var/local/hmetal/cache (01777 APFS) + per-user seed fallback, persists CAEnableDeepFramebuffer=false for backboardd, and activates HM_UBWC_DISPLAY=1 + HM_SPEC_ASYNC=1 + HM_RT_CACHE + HM_DEFER=1.
Evidence: GPU-04 320d79f; r27-55 netlog-20261215-223245.txt L21518, L21859-22075, L32584 (211 disk cache hits in 164 ms, 0 sync stalls, 0 MDP UBWC errors)

### L9 · 2026-12-15 23:49 · DOC/mcp · r27-55 (B371D859) · observed
/var/local/hmetal is 0755 root:wheel while backboardd runs as mobile (uid 501), so mkdir("/var/local/hmetal/cache", 01777) from backboardd fails with EACCES unless /var/local/hmetal/cache is pre-created 01777 (tools/mkios27root-wsl.sh:515 only created /var/db/hakios-metal-cache), forcing fallback to volatile /var/tmp/hakios-metal-cache. Also on iOS 27.3 (24C69), Photos runs as progname "Photos" (not iOS 16's "MobileSlideShow"), requiring Photos,MobileSlideShow: selectors in /var/local/hmetal/env.
Evidence: GPU-04 r27-55 ls -la /var/local/hmetal & netlog-20261215-223245.txt L24712 (Photos[4677]: 7 applied)

### L10 · 2026-12-16 00:57 · GPU-08/antigravity · r27-56 (7D94AF52) · observed
Host hm-seed is built without -DHAKIOS_METAL_NATIVE_ADRENO so scratchFoldOn() defaults to false (codegenFlags()=0 vs phone's 1); mkseed.sh compile must pass HM_SCRATCH_FOLD=1, and harvest/compile must copy mask/*.mask into SEED/mask/ so knownReadMaskCached() hits the read-only seed too (Note: KnownBuffer manifests with non-empty fold still require phone harvest until stageManifestSave persists known->fold).
Evidence: GPU-08 684d257; r27-56 empty-cache restart: backboardd 138 stages from a seed (172 ms) + 67 read-masks, SpringBoard 39 from a seed (18 ms), 0 compiled

### L11 · 2026-12-16 17:15 · GPU-09/claude · r27-76 (87A389DA) · observed
tools/agent/prof/ir3sweep.sh compiles a .metallib through HakiosMetal's own AIR->NIR->ir3 path on the host. It must be built against the iOS 27 Mesa tree (~/redfin27-build/work/hmesa/mesa; the iOS 16 ~/redfin-build tree lacks num_linked/argbuf_whole/air_module_reflection) and must link c_api_resources.cpp, which defines the thread_local hakios::metal::capi::lastError (otherwise: undefined reference ... TLS init function for lastError). On QuartzCore 24C69 default.metallib, 201/249 functions compile. 46 failures are tile shaders with imageblock inputs that CoreAnimation only uses behind -[MTLDevice supportsTileShaders] (Apple4), which this port does not claim, so they are never requested on the phone; fixed_frag_lph_cp[hf] fail on render-target reads. Register spills: path_stroke_curve_vert_* 70, fixed_vert_* 33-36, compute_apl_fast 22. The heaviest fragment shaders are glass_background_sdf_* (Liquid Glass) at 2.3-2.8k ir3 instructions and 2-8 waves, the first suspects for GPU cost per Liquid Glass pass.
Evidence: ir3sweep.sh --tsv on mnt-sys QuartzCore.framework/default.metallib, task/GPU-09 5d3887d

### L12 · 2026-12-16 22:49 · GPU-09/claude · rtr-0002 (AE258D37) · observed
HakiosMetal's per-draw trace (HM_TRACE=2, HM_TRACE_DRAW_TS=1; bench/plugin/HMPluginTelemetry.m) writes its ring dumps to HM_TRACE_DIR (default /var/local/hmetal/trace) when the mtime of HM_TRACE_TRIGGER (default /var/local/hmetal/ca/trace-go) changes, checked every 250 ms. On iOS 27.3 neither default works: /var/local/hmetal/ca does not exist (so 'touch' fails) and backboardd runs as mobile, which cannot mkdir in the root-owned 755 /var/local/hmetal, so it falls back to its DARWIN_USER_TEMP_DIR. Set both to /var/tmp (temp overrides in /var/local/hmetal/env, then 'sweetctl render'); dumps land as /var/tmp/backboardd-PID-N.hmt (4.4 MB for an 8 MB ring after 6 Home page swipes) and tools/agent/prof/drawcost.py reads them. tools/agent/prof/prof.sh does this since GPU-09 2f78209.
Evidence: rtr-0002: ls /var/local/hmetal/ca -> No such file; /var/local/hmetal drwxr-xr-x root; /var/tmp/backboardd-976-1.hmt 4437006 B; drawcost.py 310 passes

### L13 · 2026-12-17 01:08 · GPU-09/claude · r27-84 (FFA23322) · observed
In fragment shaders ir3 lays private memory (scratch, stp/ldp) out per fiber (pvtmem_per_wave is only set for compute), so every stp/ldp is one UCHE request per fiber, not one per wave: a stage that copies a record into a local array costs ~1.6 KB of write traffic per pixel. iOS 27.3 RenderBox's uber_vertex+fa16jbipa4 (Lock Screen clock, SpringBoard) copies a 164-byte record of its draw buffer into a local array (41 stp.u32 + 12 ldp.u32 in the 448-word specialisation): 37 ms per 722x276 draw on the A620 at 625 MHz, ~10 M UCHE_WR_REQ, 320 MB written, SP_ALU/SP_BUSY 2 %. The array is indexed with a configuration byte, so the front end puts it in scratch; after specialisation every offset is constant but the HM_SCRATCH_FOLD pass (forwardConstantScratch) only answers loads of constant stored VALUES, and here the values come from ldib of the draw's buffer. For 5 of the 16 affected stages the index only becomes constant inside ir3_finalize_nir, so a promotion pass must also run after ir3_nir_post_finalize. Look for it with stagedis (grep stp/ldp) and hm-passes --slow (UCHE_WR_REQ far above pixels/8).
Evidence: rtr-0007 trace logs/traces/gpu09-s4-1217-003905 (hm-passes --proc SpringBoard --slow), logs/hmt/gpu09-s4-sb.hmt (D 3 8/9 fsw=448 37.6 ms), stage 3151c297a583 disasm; host hm-seed over 810 phone manifests: 16 stages with stp/ldp -> 0 with task/GPU-09 df179f9
