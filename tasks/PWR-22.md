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
| Learnings | `power`, `cellular`, `wifi` |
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
- 2026-12-23 20:24 PWR-22/claude [r27-pwr21-5 (3CB13076)]: start: read power L3 L5 L7 L11-L18, cellular L7 L10, wifi L5, ios16/power L5 L11. Cause found by reading: CommCenter's QMI power save lists (CTL 0x0029/0x002a) are answered and ignored by our router. Image: psave in the router, Wi-Fi scan stop at sleep, cellular data wake (GSI), message counters. next: boot, before/after on one image
- 2026-12-23 20:35 PWR-22/claude [r27-pwr2021-1 (9F3B189A)]: done: cause found on r27-pwr22-1 (uuid 5ACEBDB9): 170 of 178 modem wakes are NAS SigInfo 0x0051, which CommCenter's QMI power save list excludes; router now obeys the lists (u16 fix f413b76, built, not booted). Wi-Fi scan is stopped before sleep (2 scans, no stall seen; old stall not reproduced deliberately). No before/after number yet; NAS switch-off untested. Mistake: my 'state revert all' rolled back GPU-33's installed HakiosMetal and env on the phone, main told, not repaired. next: wait for main's go, merge main, boot, measure psave 0 vs 1
- 2026-12-23 20:36 PWR-22/claude [r27-pwr2021-1 (9F3B189A)]: correction to the previous checkpoint: my 'pa27 state revert all' (20:33) acted on all 27 temp entries of every session, not two. I had cut its output with tail -2 and reported only what I saw. Per the coordinator it also reverted /var/local/hmetal/cache-seed.key and moved aside (*.st-reverted) the nine /var/local/fpc/ta/fpctzappfingerprint.* files, /var/local/dsc-alt/launchd.plist and GPU-32/GPU-33/CPU-01 scratch files. All needed files are recoverable; the coordinator is repairing them in its slot, PWR-22 does not touch them. next: code only until the coordinator says the phone is free
- 2026-12-23 20:43 PWR-22/claude [r27-pwr2021-1b (9F3B189A)]: done: merged task/PWR-20 (8df9da9, holds PWR-21) into task/PWR-22 = 64c4d04, builds, not booted; also not booted: u16 list fix f413b76, no keep-alive after a sleep a89969c (kern.sweet_pdp_keep_sleep). A/B runner written and tested against a stand-in for pa27, not on the phone. next: phone is reserved for the owner's PWR-20/21 test; when the coordinator hands it over: boot 64c4d04, run the A/B windows (psave, keep-alive), check registration after wakes, reproduce the scan stall
