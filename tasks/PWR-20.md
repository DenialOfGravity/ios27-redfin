# PWR-20: Sleep/wake: power key wakes instantly, no AP system sleep on external power

| | |
|---|---|
| State | done |
| Owner | unassigned |
| Branch | `task/PWR-20` (worktree `~/wt27/PWR-20`) |
| Priority | - |
| Value / complexity | ?/5 / ?/5 |
| Phone use | heavy |
| Owner needed | yes: quick taps and plugging in, unplugged |
| Depends on | nothing |
| Related | PWR-21 (external power signal), PWR-03 |
| Learnings | `power`, `hid` (name the topics this task touches in backticks; `pa27 learnings` lists them, `pa27 learnings --task PWR-20` shows them) |
| Visual check | no (yes: screenshots / pixel checks are needed; AGENTS.md "Visual checks": UBWC scanout off while checking) |
| Kernel changes | commits on `task/PWR-20` in `xnu/src` |

## Problem

- Waking from AP system sleep needs a long power press. In AOSS sleep the key was only polled: every 200 ms by intent,
  every 250 ms in fact (24 MHz ticks written to a 19.2 MHz timer, `tb24=1`). A tap that fell between polls was lost.
- A cabled phone with its display off went into system sleep and USB woke it every few seconds (power L7).

## Goal

1. One quick tap = one wake, display on as fast as when the AP is awake.
2. No AP system sleep while a cable supplies power; display off, auto-lock and CPU idle as before. Unplugging allows
   sleep, plugging in wakes.
3. `kern.sweet_sleep_on_ac` lets agents test sleep on the cable.

## Design

- `sweet_keys.c`: KPDPWR (PM8150) and USBIN_PLUGIN (PM7250B) rising edges, latched in the PMIC and the SPMI arbiter,
  through PDC pin 1 to GIC INTID 513. `keys_thread` turns a latched press the polls missed into one tap.
- `sweet_power.c`: INTID 513 ends the sleep; the key poll is gone while the interrupt is live (200 ms without it).
  Broadcast and virtual timer deadlines in the timers' own 19.2 MHz.
- `IOPMrootDomain.cpp`: a kernel driver assertion (CPU + PreventSystemIdleSleep) while `sweet_power_external()` is not 0.

## Testing sleep on the cable

```
sctl kern.sweet_syssleep_wake 7        # no USB / Wi-Fi wakes (3: no modem either); USB is silent while asleep
sctl kern.sweet_keys_test 40           # a power tap by the PMIC RTC alarm in 40 s, over the key's own interrupt path
sctl kern.sweet_sleep_on_ac 90         # allow sleep for 90 s; the phone wakes itself at the end
pa27 sleep                             # display off; sleep follows once iOS is idle
sctl kern.sweet_syssleep_log           # afterwards: length, wake reason, time to each stage until the panel is lit
```

Prefer a time to `1` (until reset): asleep without USB as a wake source the phone cannot be reached from the PC.
`kern.sweet_keys_test -1` fires KPDPWR's own interrupt at once (awake only).

## Done when

- [ ] simulated tap wakes from AOSS and lights the panel, one toggle (userland)
- [ ] cabled and display off for minutes: no sleeps; override: sleeps again (userland)
- [ ] OWNER: quick taps wake it unplugged; plugging in while asleep wakes it

## Stop and report if

A boot fails to arm the interrupt (`kern.sweet_keys_stats` irq=off) or shows `foreign` or `write_err` above 0.

## Result log
- 2026-12-23 17:55 PWR-20/claude [r27-pwr20-1a (F3F93BAC)]: Read power L2-L7, ios16/power L3-L8 L11, perf L47. Cause: key polled every 250 ms in AOSS sleep (200 ms in 24 MHz ticks on a 19.2 MHz timer). PMIC interrupt (KPDPWR, USBIN) via SPMI arbiter, PDC pin 1, INTID 513 works: verified (userland) on r27-pwr20-1a (F3F93BAC), KPDPWR's own latch fired awake and an RTC-alarm tap woke the sleeping phone (WFI, AOSS unproven) and lit the display in 306 ms. Next: r27-pwr20-3 after PWR-21's lease: AOSS wake, AC hold, override
- 2026-12-23 18:35 PWR-20/claude [r27-pwr21-4 (12810544)]: human-verified for ONE tap on r27-pwr20-1a (F3F93BAC), owner: 'it works good'. Matches the log: asleep 1681 s, ended by INTID 513 (pwrkey, KPDPWR latch, no test alarm armed) with 2.77 s left on the 4 s loop timer, key held 166 ms, key event 2.4 ms and panel lit 299 ms after the wake, one toggle; three more presses followed, awake, each one toggle. That sleep was in WFI (USB pending), not AOSS. Repeated taps on the final image are still to check. Next: r27-pwr20-3, all sleep tests with the timed override
- 2026-12-23 18:58 PWR-20/claude [r27-pwr20-3b (7FB713C7)]: done: power key wakes AP sleep by PMIC interrupt (INTID 513), no system sleep on external power, sleep timers in the right clock, kern.sweet_sleep_on_ac override. r27-pwr20-3b (7FB713C7): 5/5 simulated taps (RTC alarm, not the key's own source) ended AOSS sleep within ~1 ms, one toggle each; panel lit 331-347 ms after wake in 4, 534 ms in 1. Cable, display off 4 min: 0 sleeps, CPU idle kept working. Human-verified: ONE physical tap on r27-pwr20-1a in WFI sleep (owner: 'it works good'). NOT verified: repeated physical taps, physical tap out of AOSS, unplug->sleep, plug-in wake, touch after wake, associated Wi-Fi after wake (no network joined today). Seen, not fixed: modem INTID 261 ends sleep every 1-15 s; a Wi-Fi scan in flight at sleep entry stalls 20 s (inferred); an already past alarm gives one 0 ms sleep. No userland changes. 5bf1037 is comment only and is not in a booted image. next: coordinator merges with PWR-21 and boots one image; then OWNER ACTION unplugged: 5-10 quick taps after a few minutes asleep, plug in while asleep, unplug with display off.
- 2026-12-23 21:02 PWR-20/claude [r27-pwr2021-1b (9F3B189A)]: merged: task/PWR-20 (8df9da9) with task/PWR-21, merge 6a2a022. human-verified on r27-pwr2021-1b (9F3B189A), owner: 'unplug works as expected. quick tap to wake works good after 3-4 mins. touch and touchid worked ... plug in during sleep worked. these can all merge'. Default kern.sweet_sleep_on_ac=0, kern.sweet_syssleep_poll_ms=0. Hold-to-open report: not a kernel regression, iOS switch AXRestingHomeButtonUnlock is off
- 2026-12-23 22:15 PWR-22/claude [r27-pwr22-2 (F9E0DADB)]: correction (from PWR-22): the owner's tap on r27-pwr2021-1b after 3-4 min with the display off did NOT test waking from system sleep. klog: display off 628.0, on 928.5, no iopmrd sleep event between (system sleep allowed since 582.3). The kernel was still in dark wake (0x9) since 216.0 and the display had been lit at 540.9 without a full wake, so nothing re-evaluated sleep. Same fault 1860.6-4928.7: 51 min awake unplugged. Not new in PWR-20: netlogs of 2026-12-23 01:54, 05:21, 07:46, 13:10, 14:55 and 17:23 stop sleeping after the same event. Fix on task/PWR-22, not tested yet
