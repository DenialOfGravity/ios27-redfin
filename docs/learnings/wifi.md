# Learnings: wifi

Hints from working sessions, not verified documentation: each entry says what was seen, on which image, how (evidence) and how sure. Check before relying on one; add `confirmed` or `CONTRADICTED` under it (`pa learn wifi --confirm N` / `--contradict N WHY`) instead of editing it.

### L1 · 2026-12-16 17:54 · NET-01/antigravity · r27-77 (6BBA828E) · observed
iOS 27.3 IO80211.framework (__addScanResultToList) expects struct apple80211_scan_result (ioctl 11 SCAN_RESULT and 103 CURRENT_NETWORK) to be 2280 bytes (0x8e8, up from 1164 on iOS 16.5): elements[2048] at +0x8c..+0x88b and uint64_t timestamp at +0x8d0 (read as kCFNumberSInt64Type into dict key TIMESTAMP). CoreWiFi -[CWFScanResult age] computes (clock_gettime_nsec_np(CLOCK_MONOTONIC_RAW) - timestamp) / 1_000_000 in ms; if +0x8d0 is left 0, every scan result reports age == uptime and CWFFilteredScanResults (maxCacheAge=10000ms) drops 100% of scan results, preventing Unified Auto-Join even when the network is saved in /var/preferences/SystemConfiguration/com.apple.wifi.plist (List of known networks). Populating +0x8d0 from absolutetime_to_nanoseconds(mach_continuous_time()) - age_ms*NSEC_PER_MSEC restores cold-boot auto-join.
Evidence: IO80211 __addScanResultToList +0x8d0 disass, CoreWiFi -[CWFScanResult age] (0x24ba3e4dc) disass, wifid oslog CWFFilteredScanResults, commit 6e20cb2, r27-77 cold boots

### L2 · 2026-12-16 17:54 · NET-01/antigravity · r27-77 (6BBA828E) · observed
iOS 27.3 CoreWiFi expects APPLE80211_M_RSSI_CHANGED (event 39) payload length 592 bytes (up from 180 / 0xb4 bytes on iOS 16.5); CWFXPCRequestProxy.m:3662 logs 'Unexpected event payload length for APPLE80211_M_RSSI_CHANGED (expected=592, actual=180)' and drops the event when redwood_apple80211.c sends the 180-byte struct.
Evidence: wifid oslog on r27-77 after auto-join (CWFXPCRequestProxy.m:3662)
