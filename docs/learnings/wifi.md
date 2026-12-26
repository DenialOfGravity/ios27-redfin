# Learnings: wifi

Hints from working sessions, not verified documentation: each entry says what was seen, on which image, how (evidence) and how sure. Check before relying on one; add `confirmed` or `CONTRADICTED` under it (`pa27 learn wifi --confirm N` / `--contradict N WHY`) instead of editing it.

### L1 · 2026-12-16 17:54 · NET-01/antigravity · r27-77 (6BBA828E) · observed
iOS 27.3 IO80211.framework (__addScanResultToList) expects struct apple80211_scan_result (ioctl 11 SCAN_RESULT and 103 CURRENT_NETWORK) to be 2280 bytes (0x8e8, up from 1164 on iOS 16.5): elements[2048] at +0x8c..+0x88b and uint64_t timestamp at +0x8d0 (read as kCFNumberSInt64Type into dict key TIMESTAMP). CoreWiFi -[CWFScanResult age] computes (clock_gettime_nsec_np(CLOCK_MONOTONIC_RAW) - timestamp) / 1_000_000 in ms; if +0x8d0 is left 0, every scan result reports age == uptime and CWFFilteredScanResults (maxCacheAge=10000ms) drops 100% of scan results, preventing Unified Auto-Join even when the network is saved in /var/preferences/SystemConfiguration/com.apple.wifi.plist (List of known networks). Populating +0x8d0 from absolutetime_to_nanoseconds(mach_continuous_time()) - age_ms*NSEC_PER_MSEC restores cold-boot auto-join.
Evidence: IO80211 __addScanResultToList +0x8d0 disass, CoreWiFi -[CWFScanResult age] (0x24ba3e4dc) disass, wifid oslog CWFFilteredScanResults, commit 6e20cb2, r27-77 cold boots

### L2 · 2026-12-16 17:54 · NET-01/antigravity · r27-77 (6BBA828E) · observed
iOS 27.3 CoreWiFi expects APPLE80211_M_RSSI_CHANGED (event 39) payload length 592 bytes (up from 180 / 0xb4 bytes on iOS 16.5); CWFXPCRequestProxy.m:3662 logs 'Unexpected event payload length for APPLE80211_M_RSSI_CHANGED (expected=592, actual=180)' and drops the event when redwood_apple80211.c sends the 180-byte struct.
Evidence: wifid oslog on r27-77 after auto-join (CWFXPCRequestProxy.m:3662)
- CONTRADICTED 2026-12-26 12:26 by KRN-18/antigravity on r27-staged-1 (F6541C6D): redwood_apple80211.c:207-212 already defines struct apple80211_rssi_changed as 0x250 (592 B) with _Static_assert; only the stale comment at :331 remained (fixed in KRN-18 1d91c32).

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

### L7 · 2026-12-23 23:29 · PWR-22/claude · r27-next-2 (CF2AAEA1) · inferred
WCN3990 on SM7250: WMI event 0x7001 is WMI_MGMT_RX_EVENTID, a received management frame, delivered on CE2 (INTID 447); HTT message type 7 is TX_COMPL_IND, the completion of a frame we sent, on CE1 (INTID 113). With only WMI_HW_DATA_FILTER_CMDID set for sleep, a data wake is mostly followed by a second wake 27-41 ms into the next sleep with a management frame, probably our access point's beacon caught while the radio is still awake. Android installs a beacon filter at every connect (WMI_ADD_BCN_FILTER_CMDID 0x12001, TLV 0x75 {vdev} plus a 256-bit element map; remove 0x12002, TLV 0x76; service bit 11), so the firmware passes a beacon only when a listed element changes. Deauth and disassoc are separate frames and still arrive; lost beacons are reported by the roam event.
Evidence: r27-next-2 logs/pwr22-wlan-filter syssleep_log: next sleep after a 113 wake ended by 447 in 8 of 10 cases with the filter on, 0 of 19 with it off (window 4 and r27-pwr22-3), traffic not matched; qcacld wlan_hdd_assoc.c beacon_filter_table, wma_features.c wma_add_beacon_filter; fix 8b208b4 not booted

### L8 · 2026-12-24 17:31 · AGT-10/claude · r27-usb02-1 (F2870873) · observed
With the USB cable in, nettest's 'HTTP 200' says nothing about Wi-Fi: it also succeeds while en0 is 'status: inactive', so the request goes out over USB. Proof of a join is the driver's klog line 'net: the link (wcn3990) is up' (about 20 s after the kernel starts) or 'ifconfig en0' with status active and an inet address. Turning on Personal Hotspot makes wifid leave the network ('wifid sets 22 (DISASSOCIATE)', then ap1 active): that is not a fault.
Evidence: r27-usb02-1 2026-12-24: en0 inactive after 1327.462 s, nettest HTTP 200 at 17:30; link up at 35.256 s; 'SWEET WLAN: ap: STA leave' at 1351 s

### L9 · 2026-12-26 12:26 · PWR-03/antigravity · r27-staged-1 (F6541C6D) · observed
WCN3990 WMI_HW_DATA_FILTER_CMDID (0x3b001) explicitly exempts ARP and ICMPv6 ND packets in firmware; offloading them requires WMI_SET_ARP_NS_OFFLOAD_CMDID (0x17001, 232 B: TLV 0x7b + 2x 0x7d NS + 2x 0x7c ARP, gated on wmi_svc(36)), enabled via opt-in kern.sweet_wlan_sleep_filter bit 8.
Evidence: Pixel 5 wlan.ko disassembly (~/redfin27-work/re/wlan-ko/ANALYSIS.md) + live toggle 7->15->7 on r27-staged-1 (1d91c32)

### L10 · 2026-12-26 16:47 · SYS-10/antigravity · r27-sys10-1 (5BE4EE67) · observed
xnu/src/bsd/dev/flame_wlan.c and flame_sta.c are live on iOS 27.3 despite their legacy ios-flame filenames: in-kernel sweet_wlan.c calls flame_wlan_kern_{hello,bss_begin,bss,scan_done,join_done,left,link,rssi,rx} directly to feed en0 and redwood_apple80211.c, so they must be renamed rather than deleted during namespace cleanups.
Evidence: xnu/src/bsd/dev/sweet_wlan.c:57-66,5309-5342; verified en0 active (192.168.1.90) on r27-sys10-1
