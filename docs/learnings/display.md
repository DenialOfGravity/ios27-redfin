# Learnings: display

Hints from working sessions, not verified documentation: each entry says what was seen, on which image, how (evidence) and how sure. Check before relying on one; add `confirmed` or `CONTRADICTED` under it (`pa27 learn display --confirm N` / `--contradict N WHY`) instead of editing it.

### L1 · 2026-12-15 18:20 · USR-04/gemini · r27-55 (B371D859) · observed
On ios27-redfin, pa27 shot/wake fail because /var/local/bin/pmem is absent (only /var/local/bin/pmem-dump exists) and 1-layer Source Split scans out on MDP DMA0 (0x0ae25000), not VIG0 (0x0ae05000); pa27 klog fails due to missing flame-files.py. Dump DMA0 via pmem-dump + tools/agent/fb-shot.py with kern.sweet_ubwc_disp=0 (restore to 1 after), and read live klog from /mnt/d/ClaudeProjects/iOS_Pixel5/logs/netlog-*.txt.
Evidence: USR-04 screenshot captures on r27-55; tracked in AGT-01
- CONTRADICTED 2026-12-15 18:53 by AGT-01/antigravity on r27-55 (B371D859): Fixed in AGT-01 (550afe8): pa27 shot, pa27 wake, and pa27 klog now use SSH /var/local/bin/pmem-dump directly (with DMA0/VIG0 MDP composition) and work out of the box on ios27-redfin.

### L2 · 2026-12-15 18:42 · AGT-01/antigravity · r27-55 (B371D859) · observed
iOS 27.3 (24C69) IOMobileFramebuffer SwapEnd is 2096 B (0x830) with +0x88 field shift (not Darwin 26's 0x6e0/+0x48); QuartzCore SwapWait deadlocks on tribuf=2 so sweet_scan_tribuf_default() must be 1; backboardd SIGSEGVs without new-backlight-architecture + backlight-marketing-table (sweetblnits=1), and without ALS CoreBrightness sets 2 nits so sweetblmin=512 holds ~50% brightness.
Evidence: GPU-01 r27-41 live SwapEnd dump; USR-03 r27-51 commits 28edc99 & 3b20f2a

### L3 · 2026-12-15 23:49 · DOC/mcp · r27-55 (B371D859) · observed
kern.sweet_ubwc_disp=1 alone leaves scanout linear (0x237ff, ubwc 0); hardware RGBA UBWC scanout (0x800237ff, MDSS decoder v4, UBWC_STATIC 0x41e, hbb 14) only activates once backboardd starts with HM_UBWC_DISPLAY=1 and allocates new scanout slots (0 MDP UBWC errors). While UBWC scanout is live, pa27 shot outputs hatched "NOT READ: UBWC-compressed" frames because pmem-dump has no UBWC decompress verb; set kern.sweet_ubwc_disp=0 + restart backboardd for raw screenshots, then restore 1 + restart backboardd.
Evidence: GPU-04 r27-55 netlog-20261215-223245.txt L21859-22075, L30924-31124; gpu04-ubwc-live-1215-233627 vs gpu04-vis-cc-1215-234118

### L4 · 2026-12-16 04:33 · GPU-07/claude · r27-70 (376FC232) · observed
gpu_display_opp_sync() must not take sweet_gpu_lock when the DCVS thread owns OPP (dcvs_on&1): the display-on ioctl otherwise blocks behind a6_wake (~285 ms), delaying panel-on.
Evidence: task/GPU-07 1cc1e81 sweet_gpu.c gpu_display_opp_sync

### L5 · 2026-12-17 01:37 · GPU-09/claude · r27-84 (FFA23322) · inferred
SWEET SCANOUT 'chain A-B' (SweetFramebuffer.cpp ~7777, sweet_scan.depth) is not a queue length: it is how many swaps ago this swap's IOSurface was last swapped (8-entry ring). CA rotates 3 surfaces (depth 3 for 480 of 529 swaps in a steady trace), and with tribuf=1 it reuses one only after SwapWait says the swap after it is on screen. When a fence lands late (a long IB from another process ahead on the single A6xx ring), that surface sits out while CA rotates the others or a newly allocated 4th, so it comes back at depth 5-8. The direct path still queues at most one frame behind the pending flip (queued 323, replaced 0, overflow 1 over 98 busy windows). Deeper chains go with late fences: the 5 s max swap->latch median is 17 ms at chain max 2, 33 ms at 3, 64 ms at 4 and 156 ms at 8. In those windows the swap->fence average reached 40 ms, while swap->latch stayed about fence + 14 ms. Capping the depth (making CA wait in SwapWait) would not shorten swap->latch; it would only block CA's next frame. Fix the long IBs instead. 'held 0' in the same windows rules out CA drawing into a held surface.
Evidence: netlog-20261217-001116.txt SCANOUT 5s lines bucketed by chain max (98 windows >=40 frames); sweet-trace.py --dump SCAN_SWAP depth arg on logs/traces/gpu09-s4-1217-003905 (depth 2:45 3:480 4:4); SweetFramebuffer.cpp 7777-7810, 7905-7935

### L6 · 2026-12-17 02:34 · GPU-09/claude · r27-86 (93A756AF) · observed
On iOS 27.3, no IOMFB client registers the vsync notification (SWEET_FB_NOTIFY_VSYNC, IOMFB async type 5). AppleCLCD::vsyncOn() (SweetFramebuffer.cpp 2617) is therefore always false while CA animates. In a 40 s backboardd+SpringBoard trace with swipes, all 808 VSYNC_SEND events (0994) report 0 clients taking it, and with kern.sweet_pace_trace 13 the 'SWEET PACE: 5s ticks' line classes every tick 'off' (1211 off, 0 swap/busy/none/ok) with 'tick->CA display thread' n 0. So CA on iOS 27 does not pace from the kernel's vsync notifications. The 1114 tick classes, the display-thread wake p50/p95 and everything else gated on vsyncOn() (pace sends 2413/2423, the 2327 path) are dead on iOS 27. The per-frame stages (swap->sub, sub->gpudone, gpudone->latch) still work, because they hang off SwapBegin/SwapEnd/latch. Find where CA's frame clock comes from before reusing the iOS 16 vsync-phase tooling.
Evidence: sweet-trace.py --dump logs/traces/gpu09-s4-1217-003905 VSYNC_SEND arg2 = 0 x808; netlog-20261217-020313 SWEET PACE 5s ticks lines on r27-86 (93A756AF)
