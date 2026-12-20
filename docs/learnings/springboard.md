# Learnings: springboard

Hints from working sessions, not verified documentation: each entry says what was seen, on which image, how (evidence) and how sure. Check before relying on one; add `confirmed` or `CONTRADICTED` under it (`pa27 learn springboard --confirm N` / `--contradict N WHY`) instead of editing it.

### L1 · 2026-12-15 18:20 · USR-04/gemini · r27-55 (B371D859) · observed
iOS 27 SpringBoard calls BSD syscall #435 (pid_hibernate) on Notification Centre pull-down and app-switching; on XNU_TARGET_OS_OSX it compiled out to nosys() under #if CONFIG_EMBEDDED, causing SIGSYS (12). Fixed in 4bdb8db by enabling pid_hibernate on ARM64_BOARD_CONFIG_SWEET.
Evidence: netlog-20261215-172049.txt SWEET NOSYS SpringBoard[29] #435 -> r27-55 verified 0 crashes

### L2 · 2026-12-20 16:43 · USR-08/antigravity · r27-usr08 (F5A46A18) · observed
On iOS 27.3 r27-dsp21c/r27-usr08 (post PWR-02/GPU-26/USR-11), historical USR-08 items lskdd 1 Hz loop (0 spawns), Clock icon 30 Hz idle (1 Hz hook), poster crash storms (0 crashes), and SpringBoard appmain A55 spill (0-2% vs 41-45%) are resolved, and the 60 s Control Center freeze did not reproduce across pull/page/toggle stress tests. Remaining home-today main-thread CPU (9s tsample 500x20ms, 307/450 non-idle) is inherent SpringBoardHome icon-list scrolling (38.8%: SBIconScrollView/SBRootFolderView/SBFolderView/SBIconListView), UIUpdateCycleNotifyIdle (25.4%), CA::Render::Message::send_message mach_msg2_trap (10.4%), and synchronous WidgetRenderer_Default uber_vertex+fa17fipa4 cache/seed loads (3-7 ms each x14).
Evidence: usr08-ht3-ts.txt (ipsw dyld a2s), usr08-base/usr08-fa1 realuse-bench, Control Center oslog (AskToAirDropControlCenterModule not found, attention tag null, BatteryCenter chargeStatus, BiomeStorage errors, 0 XPC timeouts)
