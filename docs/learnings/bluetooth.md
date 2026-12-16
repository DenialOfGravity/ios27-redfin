# Learnings: bluetooth

Hints from working sessions, not verified documentation: each entry says what was seen, on which image, how (evidence) and how sure. Check before relying on one; add `confirmed` or `CONTRADICTED` under it (`pa learn bluetooth --confirm N` / `--contradict N WHY`) instead of editing it.

### L1 · 2026-12-16 02:28 · SYS-01/antigravity · r27-63 (44329373) · observed
iOS 27.3 bluetoothd (MobileBluetooth-2702.6) connects over BTBR to WCN3998, completes HCI init, and reaches PoweredOn, then aborts with SIGABRT at bcm_vsc.c:1019 (ByteStream_NumReadBytesAvail(*pBs) >= 4) when starting passive LE scan via Broadcom VSCs 0xfe37/0xfe29/0xfe3b (both with bt_vsc_mode=1 and bt_vsc_mode=2/compat=1).
Evidence: r27-63 oslog + sweet_bt_trace=1 netlog-20261216-021957.txt
