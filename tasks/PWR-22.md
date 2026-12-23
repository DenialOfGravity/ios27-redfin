# PWR-22: Unplugged sleep: stop the modem ending AP sleep every 1-15 s, and the Wi-Fi scan stall after wake

| | |
|---|---|
| State | todo |
| Owner | unassigned |
| Branch | `task/PWR-22` (worktree `~/wt27/PWR-22`) |
| Priority | - |
| Value / complexity | ?/5 / ?/5 |
| Phone use | none / light / heavy |
| Owner needed | no |
| Depends on | nothing |
| Related | - |
| Learnings | - (name the topics this task touches in backticks; `pa27 learnings` lists them, `pa27 learnings --task PWR-22` shows them) |
| Visual check | no (yes: screenshots / pixel checks are needed; AGENTS.md "Visual checks": UBWC scanout off while checking) |
| Kernel changes | commits on `task/PWR-22` in `xnu/src` |

## Problem

On a phone not on external power AP sleep is cut short: on r27-pwr20-1a 92 of 98 sleeps ended by the modem's doorbell
(IPCC, INTID 261), about every 0.9 s at first, then every 2-15 s. Second, a Wi-Fi scan in flight when sleep begins
leaves the driver waiting for its end event until the 20 s watchdog ("scan stalled", r27-pwr20-3b).

Known so far:
- The modem sends about 70 QMI indications a minute to CommCenter's clients with nothing asked (router stats).
- iOS has a mechanism for this: before system sleep CommCenter (libATCommandStudio, QMux::State::enterPowerMode_sync)
  collects each client's list of indications that may wake it, sends them per service with QMI CTL
  ConfigPowerSaveMode (0x0029), then SetPowerSaveMode (0x002a). On an iPhone the baseband then holds the others back,
  and the clients ask for the current state again at the wake. Our router (sweet_qmux.c) answers both with success
  and does nothing.

## Goal

1. AP sleep is ended by the modem only for what CommCenter's own lists allow (calls, SMS, data push ...).
2. No scan stall after a wake.

## Steps

1. Name the messages: `kern.sweet_modem_wakes`, `kern.sweet_modem_msgs`, the CTL lines in the klog.
2. Honour CommCenter's power save lists in the router, preferably at the source (indication registration).
3. Scan: stop it before the sleep, restart a lost one after the wake (`kern.sweet_wlan_scan_sleep`, 0 = old).
4. Measure before and after over the same window: sleeps, mean and longest sleep, wakes per hour by cause.

## Done when

- Modem wakes fall to what the lists allow, same window before and after (driver).
- CommCenter's registration and SIM state correct after the wakes (userland); an incoming call and an SMS wake the
  phone (OWNER ACTION: no agent places calls).
- Scan in flight at sleep: scanning works right after the wake (driver).

## Stop and report if

- The fix needs iOS userland or modem firmware changes.

## Result log

