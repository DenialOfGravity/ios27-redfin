# Learnings: surface

Hints from working sessions, not verified documentation: each entry says what was seen, on which image, how (evidence) and how sure. Check before relying on one; add `confirmed` or `CONTRADICTED` under it (`pa27 learn surface --confirm N` / `--contradict N WHY`) instead of editing it.

### L1 · 2026-12-15 18:42 · AGT-01/antigravity · r27-55 (B371D859) · observed
xnu-12377 rejects mach_vm_allocate_kernel/kIOMapOverwrite over user task mappings for non-scanout IOSurface buffers (isBuffer && scanSlot == 0): SweetSurface.cpp addRef must fall back to createMappingInTask(..., kIOMapAnywhere | ...). iOS 27 IOSurface v403 also requires shared-state +0x18 use-count atomics, +0x34 attachments, 12 B value header, 0xc68 create/lookup result, and '&w3r' remap.
Evidence: GPU-01 task/GPU-01 17b23e4; DSP-01 SweetSurface.cpp

### L2 · 2026-12-16 23:56 · USR-06/antigravity · rtr-0007 (10A42217) · observed
WebCore::IOSurface::createPlatformContext() passes bpc=16, bpp=64, bitmapInfo=0x1101 to CGIOSurfaceContextCreate for Format[5] ('w30r', 4 bpp) and Format[6] ('b3a8', biplanar 5 bpp), relying on QuartzCore CA::CG::IOSurfaceContext::create_delegate() calling fourcc_compressed_of_type(IOSurfaceGetPixelFormat(surf), 0, 0) == 'w30r' || 'b3a8' to override drawable->fmt from 13 (RGhA, 8 bpp) down to 33 ('w30r', 4 bpp) or 35 ('b3a8', 5 bpp). Remapping '&w3r', 'w30r', or 'b3a8' to 'BGRA' in SweetSurface.cpp (including via the legacy sweetsurf10=1 default, which matched com.apple.WebKit.GPU because proc_selfname() reads 32-byte p->p_name) prevents that override, leaving drawable->fmt=13 (8 bpp) on a 4-bpp surface and aborting com.apple.WebKit.GPU in CA::CG::IOSurfaceDrawable::copy_cgimage() at cg-iosurface-drawable.cpp:180 (assert IOSurfaceGetAllocSize(_surface) >= data_size). Strip lossless '&w3r' (0x26773372) to uncompressed 'w30r' (0x77333072) and keep sweetsurf10=0 by default since HakiosMetal, SweetFramebuffer, and SweetM2Scaler natively support 'w30r'/'b3a8'.
Evidence: disassembly of iOS 27.3 QuartzCore CA::CG::IOSurfaceContext::create_delegate (0x18450cd7c) and copy_cgimage (0x1846c4208), WebCore::IOSurface::createPlatformContext (0x1a0708370), Mach exception capture of com.apple.WebKit.GPU (alloc=6979584 < data_size=6984040 on 1125x1536 bpr=4544 fmt=13), and live userland verification on rtr-0007 (task/USR-06@6979988)

### L3 · 2026-12-24 03:41 · USR-12/claude · r27-usr12-1 (95D1EDF7) · observed
IOSurface selector 10 with an empty key means all plain values, and the reply must unserialise to a dictionary even when there are none. IOSurfaceClientUpdateNonBulkValueCache does CFDictionaryGetValue(reply, CreationProperties) without a NULL check, so a 12-byte reply (header alone, after every value was removed) is a SIGSEGV in the client: mediaanalysisd's exits. An absent key inside the dictionary is fine.
Evidence: ~/redfin27-work/dsc27-se/IOSurface; r27-usr12-1: 0 signal 11 exits in 18 min, 7 of mediaanalysisd in 13 min before (netlog-20261224-025010)

### L4 · 2026-12-24 04:22 · GPU-42/claude · r27-gpu42-1 (693077A8) · inferred
GPU fences carry their ring in bit 31, and numbers of two rings do not compare: SweetSurface's gpuFence/gpuWriteFence (kern.sweet_surf_inuse holds) compared them as one signed number, so a ring 0 job never replaced an older ring 1 fence and IOSurfaceIsInUse could go false while backboardd still read the surface. Keep one newest fence per ring and compare with (int32_t)((a - b) << 1), as cohWriteFence does
Evidence: code reading, task/GPU-42 0eefe3df23 SweetSurface.cpp sweet_inuse_note_fence; not caught happening on its own
- confirmed 2026-12-25 11:13 by GPU-47/antigravity on rtr-0003 (4C7FCC71)

### L5 · 2026-12-24 15:47 · GPU-43/claude · r27-gpu43-1 (224A751F) · observed
Core Image (CISurfaceCache) empties its scratch IOSurface after a render (IOSurfaceSetPurgeable state 2) and makes it non-volatile (0) before the next, keeping the MTLTexture and its GPU import open across both. So a kernel that unmaps an emptied surface from the GPU must map the refill's new pages at the same GPU address again; otherwise the second Core Image render in a process (seen as every second Vision request) faults the GPU at the surface's first bytes: smmu fsr 2, far <window>+0x200000.., Espresso error -1. kern.sweet_surf_stats: gpu_evicted without a matching gpu_remapped is that hole.
Evidence: HM_BO_TRACE=1 visiontest 2 on r27-krn15-2: far 1500200000 = open import '0x1500200000 0x280000 surface', purged_kb=5120 rebacked=1 gpu_evicted=1; r27-gpu43-1 (a8ac355a45): 20 mixed requests, 0 faults, gpu_remapped=3

### L6 · 2026-12-25 02:08 · SYS-04/claude · r27-sys04-1 (9689A817) · observed
An IOSurface mach port (selector 35, IOSurfaceCreateMachPort / XPC) must hold one use count (category 0, state page +0x18) from its creation until its last send right goes: Apple's kext puts an IOSurfaceSendRight object in the port, not the surface. A CVPixelBuffer sent between processes has no other count while in transit (the sender has released it, the receiver has not looked it up), so without it IOSurfaceIsInUse says no and a CVPixelBufferPool hands the buffer to its next writer: video decoded in videocodecd showed 3 to 9 of 180 pictures replaced by one 1 to 7 later in mediaplaybackd. Same-process tests never show it.
Evidence: 24C69 IOSurface kext 0xfffffff009c4972c (init) / 0xfffffff009c49814 (free) in ~/redfin27-work/re/kext-iosurface; vtdecode --crc h8/h10.mp4: 180/180 in 6 runs on r27-sys04-1, 177 and 174 of 180 in the same boot with kern.sweet_surf_inuse=17 (+16: ports hold no count)
