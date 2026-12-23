# PWR-20: Sleep/wake: power key wakes instantly, no AP system sleep on external power

| | |
|---|---|
| State | todo |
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

