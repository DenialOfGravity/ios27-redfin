# NET-01: Wi-Fi auto-join on iOS 27.3: rejoin the saved network after boot without the owner tapping it in Settings

| | |
|---|---|
| State | done |
| Owner | unassigned |
| Branch | `task/NET-01` (worktree `~/wt27/NET-01`) |
| Priority | tier 2 of 4 |
| Value / complexity | 4/5 (Wi-Fi up on every boot gives a second link: `pa27` falls back to it and usb L1's `kern.sweet_usb_reattach` recovery needs it; profiling sessions stop dying with the USB gadget) / 2/5 |
| Phone use | light (a few boots, wifid logs, `sysctl kern.sweet_wifi_*`) |
| Owner needed | no (the network is already saved: the owner joined it by hand on r27-76, 2026-12-16) |
| Depends on | nothing |
| Related | SYS-01, SYS-03, GPU-09 (link wedges) |
| Learnings | `usb`, `userland`; iOS 16 leads in `ios16/` NOTES 1143 / 1051 |
| Visual check | no |
| Kernel changes | maybe `bsd/dev/redwood_apple80211.c` (commits on `task/NET-01` in `xnu/src`) |

## Problem

On iOS 27.3 the phone does not rejoin the saved Wi-Fi network after boot. The owner has to join it in Settings each
time. Joining by hand works (WPA2 + DHCP + NTP verified live from Settings on r27-63, `devices/redfin/device.conf`).

The iOS 16 fix is already in the iOS 27 kernel and is on by default: `kern.sweet_wifi_sig` defaults to 35 (0x23),
whose bit 0x20 (redfin 1143) answers the RSSI_BOUNDS ioctl (106) that wifid makes once per en0 attach. On iOS 16,
without that answer wifid refused known networks with "Below minimum RSSI threshold". So on iOS 27 the cause is
something else, or the 106 layout changed. Not yet looked at on the phone.

Candidates, in order of cost:

1. The saved network is not kept across boots: the known-networks store (wifid's plist / keychain item under `/var`)
   is lost or unreadable on a RAM boot, or keychain access for the password fails before first unlock.
2. wifid never auto-joins: it decides the network is below threshold or not "auto-join enabled" (iOS 27 changed the
   RSSI_BOUNDS answer or added new ioctls it now needs, refused as EOPNOTSUPP in klog `SWEET WIFI`).
3. Auto-join runs before en0 is attached / the first scan finishes, and never retries.

## Goal

After a cold `pa27 boot`, the phone is on the saved network with no owner action, within ~60 s of SpringBoard.

## Steps

1. After a boot with the network saved: `sysctl kern.sweet_wifi_sig`, klog `SWEET WIFI 1143` line present?, refused
   ioctl numbers in klog, wifid `oslog` around auto-join (`autojoin`, `Below minimum`, `known network`, `ATJ`).
2. Check the saved network survives a reboot (Settings shows it as known; wifid's known-network store under
   `/var/preferences/com.apple.wifi.known-networks.plist` or its iOS 27 equivalent; keychain item).
3. Fix the cause found (kernel ioctl answer, state file, or a userland prerequisite) and record a learning.
4. Three cold boots in a row join on their own.

## Done when

- verified (userland): three cold boots in a row show Wi-Fi associated (`pa27 sh` over `PA_LINK=wifi`, Settings or
  status-bar Wi-Fi glyph in a screenshot) with no owner action.

## Stop and report if

- the password is not kept across boots for a reason that needs keychain/SEP work: report it, do not work around it by
  storing the password in a file.

## Result log
- 2026-12-16 (GPU-09/claude, r27-76): the owner joined the network by hand on the previous boot; after a fastboot
  reset + `pa27 boot r27-76`, en0 is `status: inactive` 2+ min after USB came up (`kern.sweet_wifi_sig` 35). There is
  **no `/var/preferences/com.apple.wifi.known-networks.plist`** and no file matching `*known*network*` under
  `/var/preferences`, `/var/mobile/Library/Preferences` or `/var/db`; only `SystemConfiguration/com.apple.wifi.plist`
  (4801 bytes, mtime 1970). The phone clock is at 1970 (no NTP without Wi-Fi). So candidate 1 is the lead: the join is
  not saved at all (wifid cannot write its known-networks store, or writes it somewhere a RAM boot resets). Next: wifid
  oslog during a manual join (write errors / sandbox denials), and where iOS 27.3 wifid keeps known networks.
- 2026-12-16 17:40 NET-01/antigravity [r27-76 (87A389DA)]: read learnings (usb L1, userland L1, ios16/wifi L1-L3); found root cause: iOS 27.3 IO80211 apple80211_scan_result is 2280B with uint64_t timestamp (CLOCK_MONOTONIC_RAW ns) at +0x8d0, left 0 by 1164B struct so CoreWiFi CWFFilteredScanResults drops 100% of scans as stale; patched redwood_apple80211.c in ~/wt27/NET-01; next: build kernel and test cold-boot auto-join
- 2026-12-16 17:59 NET-01/antigravity [r27-77 (6BBA828E)]: merged task/NET-01 (6e20cb2): expanded apple80211_scan_result to iOS 27 2280B layout and populated +0x8d0 CLOCK_MONOTONIC_RAW ns timestamp. Verified (userland): 3/3 consecutive cold RAM boots of r27-77 auto-joined the saved Wi-Fi network with zero owner action (PA_LINK=wifi SSH over 192.168.0.238, en0 status: active, live RSSI -38/-38/-39 dBm, NTP synced).
