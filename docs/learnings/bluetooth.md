# Learnings: bluetooth

Hints from working sessions, not verified documentation: each entry says what was seen, on which image, how (evidence) and how sure. Check before relying on one; add `confirmed` or `CONTRADICTED` under it (`pa27 learn bluetooth --confirm N` / `--contradict N WHY`) instead of editing it.

### L1 · 2026-12-16 02:28 · SYS-01/antigravity · r27-63 (44329373) · observed
iOS 27.3 bluetoothd (MobileBluetooth-2702.6) connects over BTBR to WCN3998, completes HCI init, and reaches PoweredOn, then aborts with SIGABRT at bcm_vsc.c:1019 (ByteStream_NumReadBytesAvail(*pBs) >= 4) when starting passive LE scan via Broadcom VSCs 0xfe37/0xfe29/0xfe3b (both with bt_vsc_mode=1 and bt_vsc_mode=2/compat=1).
Evidence: r27-63 oslog + sweet_bt_trace=1 netlog-20261216-021957.txt

### L2 · 2026-12-16 02:45 · SYS-01/antigravity · r27-65 (B55E85FC) · observed
FIX for iOS 27.3 bluetoothd (MobileBluetooth-2702.6) bcm_vsc.c:1019 crash: 0xfe3b/0xfe47 is Broadcom EnhancedProfilingStats VSC and shares the LE scan start callback. Answering 0x01 fails LE scan start (reason 701 -> exit 1); answering 0x00 with <0xd4 bytes hits bcm_vsc.c:1019. Returning EV_CMD_COMPLETE status=0x00 with 0xd4 (212) zero bytes in sweet_bt.c keeps bluetoothd up cleanly with 0 crashes/restarts.
Evidence: r27-65 (d093e62): bluetoothd[91] stayed up 70+ s, 373 HCI packets exchanged, fake 1, 0 errors

### L3 · 2026-12-26 12:26 · SYS-07/antigravity · r27-staged-1 (F6541C6D) · observed
sweet_geniuart.c gu_tx()/gu_drain_tx() previously dropped gu_lock() before sleeping on gu.tx_chan, causing lost-wakeup 1-2 ms UART TX stalls; arming assert_wait_deadline() before gu_lock() with hardware recheck, M_TX_WM_IRQ re-arm, and wall-clock ms CTS timeout closes the race.
Evidence: xnu/src/bsd/dev/sweet_geniuart.c + r27-staged-1 (1d91c32): kern.sweet_bt_ready=1, junk=0, jam=0
