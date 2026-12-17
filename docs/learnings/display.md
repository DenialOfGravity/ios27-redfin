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
