# PWR-25: Battery page: health without battery authentication (Pixel 5 has none), and PerfPowerServices for the usage graph

| | |
|---|---|
| State | todo |
| Owner | unassigned |
| Branch | `task/PWR-25` (worktree `~/wt27/PWR-25`) |
| Priority | - |
| Value / complexity | ?/5 / ?/5 |
| Phone use | none / light / heavy |
| Owner needed | no |
| Depends on | nothing |
| Related | - |
| Learnings | - (name the topics this task touches in backticks; `pa27 learnings` lists them, `pa27 learnings --task PWR-25` shows them) |
| Visual check | no (yes: screenshots / pixel checks are needed; AGENTS.md "Visual checks": UBWC scanout off while checking) |
| Kernel changes | commits on `task/PWR-25` in `xnu/src` |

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
- 2026-12-24 02:21 PWR-25/claude [r27-pwr25-6 (C5BC58B6)]: verified (userland): Battery Health shows Maximum Capacity 100 % and 'unable to determine battery health' on r27-pwr25-6 (screenshot). PerfPowerServices taken out again: its modem trace request hangs CommCenter and with it Touch ID & Passcode. Next: five repeat boots, because 2 of the first 3 boots with the switch on died before 80 s.
