# Learnings: perf

Hints from working sessions, not verified documentation: each entry says what was seen, on which image, how (evidence) and how sure. Check before relying on one; add `confirmed` or `CONTRADICTED` under it (`pa learn perf --confirm N` / `--contradict N WHY`) instead of editing it.

### L1 · 2026-12-15 23:49 · DOC/mcp · r27-55 (B371D859) · observed
On r27-55, kern.sweet_ui_bigcore, sweet_ui_rebal, sweet_ui_pbind, and sweet_defer_pbind all default to 0, leaving backboardd (display*, render-server*, hakios.metal.defer*), SpringBoard, and foreground main threads unpinned on 1.8 GHz A55 cores (hid->submit p95 82-195 ms, 10x-100x wall-vs-CPU pipeline/specialisation inflation). Meanwhile kern.sweet_bl_trace=3, 32 MB GPU pool boundary prints (577 lines/90 s), and unconditional hm_print() /dev/console writes serialize on console/netlog mid-gesture.
Evidence: r27-55 sctl dump & netlog-20261215-223245.txt L5469, L8875, L17929-19000 (SWEET HID: real & SWEET TOUCH)
