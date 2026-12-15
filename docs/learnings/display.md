# Learnings: display

Hints from working sessions, not verified documentation: each entry says what was seen, on which image, how (evidence) and how sure. Check before relying on one; add `confirmed` or `CONTRADICTED` under it (`pa learn display --confirm N` / `--contradict N WHY`) instead of editing it.

### L1 · 2026-12-15 18:20 · USR-04/gemini · r27-55 (B371D859) · observed
On ios27-redfin, pa27 shot/wake fail because /var/local/bin/pmem is absent (only /var/local/bin/pmem-dump exists) and 1-layer Source Split scans out on MDP DMA0 (0x0ae25000), not VIG0 (0x0ae05000); pa27 klog fails due to missing flame-files.py. Dump DMA0 via pmem-dump + tools/agent/fb-shot.py with kern.sweet_ubwc_disp=0 (restore to 1 after), and read live klog from /mnt/d/ClaudeProjects/iOS_Pixel5/logs/netlog-*.txt.
Evidence: USR-04 screenshot captures on r27-55; tracked in AGT-01
