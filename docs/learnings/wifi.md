# Learnings: wifi

Hints from working sessions, not verified documentation: each entry says what was seen, on which image, how (evidence) and how sure. Check before relying on one; add `confirmed` or `CONTRADICTED` under it (`pa27 learn wifi --confirm N` / `--contradict N WHY`) instead of editing it.

### L1 · 2026-12-16 17:54 · NET-01/antigravity · r27-77 (6BBA828E) · observed
iOS 27.3 IO80211.framework (__addScanResultToList) expects struct apple80211_scan_result (ioctl 11 SCAN_RESULT and 103 CURRENT_NETWORK) to be 2280 bytes (0x8e8, up from 1164 on iOS 16.5): elements[2048] at +0x8c..+0x88b and uint64_t timestamp at +0x8d0 (read as kCFNumberSInt64Type into dict key TIMESTAMP). CoreWiFi -[CWFScanResult age] computes (clock_gettime_nsec_np(CLOCK_MONOTONIC_RAW) - timestamp) / 1_000_000 in ms; if +0x8d0 is left 0, every scan result reports age == uptime and CWFFilteredScanResults (maxCacheAge=10000ms) drops 100% of scan results, preventing Unified Auto-Join even when the network is saved in /var/preferences/SystemConfiguration/com.apple.wifi.plist (List of known networks). Populating +0x8d0 from absolutetime_to_nanoseconds(mach_continuous_time()) - age_ms*NSEC_PER_MSEC restores cold-boot auto-join.
Evidence: IO80211 __addScanResultToList +0x8d0 disass, CoreWiFi -[CWFScanResult age] (0x24ba3e4dc) disass, wifid oslog CWFFilteredScanResults, commit 6e20cb2, r27-77 cold boots

### L2 · 2026-12-16 17:54 · NET-01/antigravity · r27-77 (6BBA828E) · observed
iOS 27.3 CoreWiFi expects APPLE80211_M_RSSI_CHANGED (event 39) payload length 592 bytes (up from 180 / 0xb4 bytes on iOS 16.5); CWFXPCRequestProxy.m:3662 logs 'Unexpected event payload length for APPLE80211_M_RSSI_CHANGED (expected=592, actual=180)' and drops the event when redwood_apple80211.c sends the 180-byte struct.
Evidence: wifid oslog on r27-77 after auto-join (CWFXPCRequestProxy.m:3662)

### L3 · 2026-12-16 18:21 · NET-02/antigravity · r27-78 (439466E9) · observed
On iOS 27.3, wifid's WiFiDevice attach calls _Apple80211FilterMonitoringEvent -> SIOCSA80211 set 564 (33-byte event-filter mask) immediately before SCDynamicStoreCreate (0x100082340). If the kernel refuses set 564 with EOPNOTSUPP, WiFiDevice bails out before SCDynamicStoreCreate, leaving device->dynamicStoreRef NULL (logged as 'WiFiDeviceRequestAssociatedSleep: dynamicStoreRef is NULL') and device->ipv4_addr (+0xe00) stuck at 0. Consequently, 60 s after every join __WiFiDevicePrimaryTimerCallback fires, hasRoutableIPv4 returns 0, and wifid calls DISASSOCIATE with 'reason=Not Primary Interface(1005)' in an endless 60 s disconnect / 15 s rejoin loop. Accepting set 564 (return 0) in redwood_apple80211.c lets SCDynamicStoreCreate run and eliminates the loop.
Evidence: wifid disass 0x1000822d0/0x100082340/0x10007e794/0x1000d1030, IO80211 _Apple80211FilterMonitoringEvent (set 564, 33B), commit e60d4b1, r27-78 klog (>136s associated, 0 DISASSOCIATE)

### L4 · 2026-12-20 04:10 · RE/antigravity · r27-165 (8990739E) · observed
On iOS 27.3 (24C69), wifid WiFiManagerSetWoWState (0x10002bba4) tracks WoW (+0x498) vs LPAS (+0x4a8, APPLE80211_M_LPAS_STATE) and calls updateWowState:lpasState:lowPowerState:batterySaverState:. Host power-save entry is governed by WiFiDeviceAllowPowerSaveMode, WiFiDeviceManagerAllowPowerSaveMode, and __WiFiDeviceManagerPowerSaveDeferralTimerCallback; wifid also checks kern.wakereason and exposes internal test selectors __WiFiManagerSetWoWTestParams and __WiFiManagerSetStandAloneLPASTestMode.
Evidence: ~/redfin27-work/re/wifid/ANALYSIS.md (zword v0.2.3 full sweep: 0x10002bba4, wifid-all.c lines 1045, 30677, 96136, 101376, 168874, 172462)

### L5 · 2026-12-23 18:58 · PWR-20/claude · r27-pwr20-3b (7FB713C7) · inferred
A Wi-Fi scan in flight when the AP goes into system sleep (WLAN not in the wake mask) can lose its completion: after the wake sweet_wlan.c still has scanning=1 and only its 20 s watchdog (counted in awake time, mach time stops in sleep) ends it with 'watchdog: scan stalled >20 s'. Two in a row would start a full WLAN recover (scan-stall).
Evidence: r27-pwr20-3b klog 592.6 and 622.3, each about 20 s awake time after display off and a system sleep; scans completed again afterwards; Wi-Fi not associated on that boot

### L6 · 2026-12-23 23:11 · PWR-22/claude · r27-next-1 (99FD252F) · inferred
On the Pixel 5's WCN3990 the interrupt that ends a system sleep tells which ring had data: INTID 113 is copy engine 1, HTT target-to-host (received frames and HTT messages); INTID 447 is copy engine 2, WMI events (scan, roam, beacon). With only STA power save set, the firmware passes every broadcast and multicast frame up at the DTIM and each one ends the sleep; Android also filters them before suspend. WMI_HW_DATA_FILTER_CMDID (0x3b001, TLV tag 0x26c: vdev, enable, bitmap; bit 0 drops broadcast but ARP, bit 1 multicast but ICMPv6) does that in the firmware, needs service bit 119 and works only in DTIM power save. WoW wake-reason events exist only when WoW is enabled, which our driver never does.
Evidence: All 92 logged Wi-Fi wakes on r27-pwr22-3 (436E1607) are INTID 113, sleep lengths cluster at 600-619 ms; ce_intid[] in xnu/src/bsd/dev/sweet_wlan.c; Qualcomm wmi_unified.h, ath11k_wmi.h, wlan_pmo_hw_filter.c; filter sent by 1bdf5e4, not run yet
- CONTRADICTED 2026-12-23 23:29 by PWR-22/claude on r27-next-2 (CF2AAEA1): Two parts are wrong: Wi-Fi wakes are not only received data (management frames, WMI 0x7001 on INTID 447, end sleeps too), and dropping broadcast/multicast with WMI_HW_DATA_FILTER_CMDID is not enough. See the next entry
