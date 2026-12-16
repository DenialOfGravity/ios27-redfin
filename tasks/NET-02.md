# NET-02: Fix 60s wifid Not Primary Interface (1005) disassociate loop and iOS 27.3 Apple80211 event layouts

| | |
|---|---|
| State | done |
| Owner | NET-02/antigravity |
| Branch | `task/NET-02` (worktree `~/wt27/NET-02`) |
| Priority | - |
| Value / complexity | ?/5 / ?/5 |
| Phone use | none / light / heavy |
| Owner needed | no |
| Depends on | nothing |
| Related | - |
| Learnings | - (name the topics this task touches in backticks; `pa learnings` lists them, `pa learnings --task NET-02` shows them) |
| Visual check | no (yes: screenshots / pixel checks are needed; AGENTS.md "Visual checks": UBWC scanout off while checking) |
| Kernel changes | commits on `task/NET-02` in `xnu/src` |

## Problem

(what is wrong or missing, with the evidence)

## Goal

## Steps

1. 

## Done when

(say how each item is checked: human-verified = the owner confirmed it; verified (userland) = seen working from iOS;
verified (driver) = probe/sysctl/klog only. AGENTS.md "Verification levels")

## Stop and report if

## Result log
- 2026-12-16 18:13 NET-02/antigravity [r27-77 (6BBA828E)]: read learnings (wifi L1-L2, ios16/wifi L1-L3); root cause of 60s wifid Not Primary Interface(1005) disassociate loop: refusing set 564 (_Apple80211FilterMonitoringEvent) caused WiFiDevice init to bail out before SCDynamicStoreCreate, leaving dynamicStoreRef=NULL and ipv4_addr=0; patched redwood_apple80211.c (accept set 564, expand RSSI_CHANGED to 592B, answer get 14 PHY_MODE); next: build kernel and verify sustained Wi-Fi
- 2026-12-16 18:21 NET-02/antigravity [r27-78 (439466E9)]: merged task/NET-02 (e60d4b1): accepted set 564 (_Apple80211FilterMonitoringEvent) so wifid completes SCDynamicStoreCreate, expanded APPLE80211_M_RSSI_CHANGED to 592B (0x250), and answered get 14 (PHY_MODE). Verified (userland) on r27-78: auto-joined at t=379.9s and stayed continuously associated >136s (0 DISASSOCIATEs, 0 link lost, 0 RSSI_CHANGED payload errors in wifid oslog, PA_LINK=wifi over 192.168.0.238, live RSSI -38 dBm, NTP synced).
