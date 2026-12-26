# PWR-03: Deeper Wi-Fi sleep: eliminate WCN3990 CE RX wake storms during AOSS system sleep

| | |
|---|---|
| State | paused |
| Owner | unassigned |
| Branch | `task/PWR-03` (worktree `~/wt27/PWR-03`) |
| Priority | tier 2 of 4 |
| Value / complexity | 4/5 (cuts unplugged sleep wakeups from ~1.5/s WCN3990 CE RX bursts to multi-minute uninterrupted AOSS sleep, substantially improving unplugged standby battery life) / 3/5 |
| Phone use | medium (unplugged AOSS sleep soak tests, WCN3990 WMI/WoWLAN/PS mode experiments, `kern.sweet_syssleep_stats` + `SWEET BATTERY` drain A/B via `pa27`) |
| Owner needed | optional (hands-on unplugged overnight/multi-hour standby soak to confirm real-world battery drain and push/network recovery on wake) |
| Depends on | PWR-01 |
| Related | NET-01, NET-02, PWR-02 |
| Learnings | `power`, `wifi`, `stability` |
| Visual check | no |
| Kernel changes | commits on `task/PWR-03` in `xnu/src` (`bsd/dev/sweet_wlan.c`, `bsd/dev/redwood_apple80211.c`, `osfmk/arm64/sweet_power.c`, `pexpert/arm/sweet_gic_sleep.c`) |

## Problem

During the `PWR-01` unplugged AOSS soak on `r27-159` (`3A74D2B3`, `kern.sweet_syssleep=3`, `kern.sweet_syssleep_wake=0x1f`), `kern.sweet_syssleep_stats` recorded **116 sleeps totaling 75.1 s asleep**, of which **114 wakes were `wlan`** (WCN3990 CE RX interrupts waking the AP roughly every ~0.6–0.7 s, vs `pwr=1`, `alm=1`, `ipcc=0`, `usb=0`).

In addition, `klog` shows `apple80211: in this run: get 5 (POWERSAVE) ... REFUSED (102 not built)` and `sweet_wlan` does not currently configure WCN3990 WoWLAN / packet filtering / DTIM / WMI suspend (`WMI_WOW_ENABLE_CMDID`, ARP/NS offload, multicast/broadcast drop, or beacon listen interval) on AP sleep entry. As a result, routine LAN broadcast/multicast traffic or firmware RX/HTT events on WCN3990 CE rings wake CPU0 out of AOSS sleep continuously instead of letting the AP stay in deep AOSS sleep for minutes at a time.

## Goal

Enable real WCN3990 deep Wi-Fi sleep / WoWLAN filtering (or safe sleep-time CE RX quiescing/suspend with clean wake recovery) on SM7250 so the AP stays in uninterrupted AOSS system sleep while unplugged on Wi-Fi, while keeping Wi-Fi association intact (zero disassociate/rejoin stalls on wake) and preserving clean wake on targeted unicast traffic or user wake.

## Steps

1. Profile the WCN3990 CE RX wake source during `kern.sweet_syssleep=3`: log which CE ring / HTT / WMI / 802.11 frame type (broadcast, mDNS/SSDP multicast, ARP, beacon/firmware event) is firing the `114` `wlan` wakes in `sweet_wlan` / `sweet_power.c`.
2. Check WCN3990 WMI power-save and WoWLAN capabilities in `sweet_wlan.c` (and `ath10k` / `qcacld-3.0` references):
   - Verify 802.11 STA power-save (`WMI_STA_POWERSAVE_MODE_CMDID` / DTIM listen interval) and `APPLE80211_IOC_POWERSAVE` wiring in `redwood_apple80211.c`.
   - Implement WMI WoWLAN suspend/resume hooks (`WMI_WOW_ENABLE_CMDID` / `WMI_WOW_HOSTWAKEUP_FROM_SLEEP_CMDID`, multicast/broadcast filter, or clean CE RX pause/resume) wired into `IOCPUSleepKernel` / `IOPMrootDomain` sleep/wake callbacks.
   - Evaluate whether `kern.sweet_syssleep_wake` should keep WLAN wake enabled (with WoWLAN filtering) or mask non-WoW WLAN CE IRQs during sleep.
3. Verify on RAM-booted iOS 27.3 that:
   - Unplugged AOSS sleeps last tens of seconds to minutes instead of <1 s (`wlan` wakes cut by >95%).
   - Waking from sleep keeps `en0` associated with zero `wifid` disassociate/rejoin loops (`NET-02`) and immediate network reachability.
   - Unplugged `SWEET BATTERY` idle drain and thermals improve measurably.
4. Record iOS 27 `power` / `wifi` learnings via `pa27 learn`.

## Done when

- Root cause of WCN3990 CE RX sleep wakes is identified and documented via `pa27 learn` (`verified (driver)`).
- Unplugged AOSS sleep soak shows >95% reduction in spurious `wlan` wakes with multi-minute uninterrupted AOSS sleeps, 0 PSCI/WLAN errors, and instant Wi-Fi connectivity on wake (`verified (userland)`).
- Optional owner unplugged standby soak confirms improved battery life and normal Wi-Fi wake behavior (`human-verified`).

## Stop and report if

- WCN3990 firmware rejects `WMI_WOW_ENABLE_CMDID` or crashes/hangs on `WMI_WOW_HOSTWAKEUP_FROM_SLEEP_CMDID` resume (requiring a full WCN3990 restart on every wake).
- Filtering/masking WLAN CE interrupts during AOSS sleep causes WCN3990 RX ring overflow or drops the Wi-Fi association on wake.

## Result log
- 2026-12-20 04:10 RE/antigravity [r27-165 (8990739E)]: decomps ready for PWR-03: ~/redfin27-work/re/{wifid,corewifi}/ANALYSIS.md (wifid 12,647 fns with WiFiManagerSetWoWState/LPAS/power-save deferral timer, CoreWiFi 9,560 fns; 0 failed)
- 2026-12-20 04:41 RE/antigravity [r27-167 (E8A82F18)]: cellular DSC sweep (~/redfin27-work/re/libbasebandqmi/ANALYSIS.md) surfaced modem standby levers beyond Wi-Fi: WDA DataPowerSaveConfigMask (setDataPowerSaveConfig), WdsFastDormancyBackoffTimerInd, QMI_WDS_GO_DORMANT, and dual-stack AttachParamsIPv6* TLVs 0x15-0x17
- 2026-12-26 12:27 PWR-03/antigravity [r27-staged-1 (F6541C6D)]: landed sleep-filter lifecycle/drain fix, opt-in bit 8 FLT_ARPNS (WMI 0x17001), and APPLE80211_IOC_POWERSAVE on main (1d91c32) + Pixel 5 wlan.ko RE (~/redfin27-work/re/wlan-ko/ANALYSIS.md). verified (driver) on r27-staged-1: kern.sweet_wlan_sleep_filter 7->15->7 clean, en0 up. Remaining: unplugged AOSS sleep soak A/B (=15 vs =7).
