# Learnings: perf

Hints from working sessions, not verified documentation: each entry says what was seen, on which image, how (evidence) and how sure. Check before relying on one; add `confirmed` or `CONTRADICTED` under it (`pa learn perf --confirm N` / `--contradict N WHY`) instead of editing it.

### L1 · 2026-12-15 23:49 · DOC/mcp · r27-55 (B371D859) · observed
On r27-55, kern.sweet_ui_bigcore, sweet_ui_rebal, sweet_ui_pbind, and sweet_defer_pbind all default to 0, leaving backboardd (display*, render-server*, hakios.metal.defer*), SpringBoard, and foreground main threads unpinned on 1.8 GHz A55 cores (hid->submit p95 82-195 ms, 10x-100x wall-vs-CPU pipeline/specialisation inflation). Meanwhile kern.sweet_bl_trace=3, 32 MB GPU pool boundary prints (577 lines/90 s), and unconditional hm_print() /dev/console writes serialize on console/netlog mid-gesture.
Evidence: r27-55 sctl dump & netlog-20261215-223245.txt L5469, L8875, L17929-19000 (SWEET HID: real & SWEET TOUCH)

### L2 · 2026-12-15 23:49 · DOC/mcp · r27-55 (B371D859) · observed
During Lock/Home/NC swipes on r27-55, MercuryPosterExtension (3D Celosia wallpaper) submits up to 71 IBs / 5 s (1204 ms GPU time, ~17 ms/IB) on the single non-preemptible Adreno 620 ring alongside backboardd (97 IBs / 2518 ms), pushing 5 s GPU busy to 75.9% (75.5 ms max IB) and synchronous SpringBoard 1125x2436 IOSurfaceLock waits up to 27.0 ms (21 waits / 217.3 ms in kern.sweet_surf_coh_stats). Also kern.sweet_gpu_slumber=1 costs 282-286 ms per GMU wake (36 wakes) on first touch after idle.
Evidence: r27-55 netlog-20261215-223245.txt L18972, kern.sweet_surf_coh_stats, kern.sweet_gpu_slumber_stats
