# AGT-10: Automatic flashing of validated builds

| | |
|---|---|
| State | done |
| Owner | unassigned |
| Branch | `task/AGT-10` (worktree `~/wt27/AGT-10`) |
| Priority | - |
| Value / complexity | ?/5 / ?/5 |
| Phone use | none / light / heavy |
| Owner needed | no |
| Depends on | nothing |
| Related | - |
| Learnings | - (name the topics this task touches in backticks; `pa27 learnings` lists them, `pa27 learnings --task AGT-10` shows them) |
| Visual check | no (yes: screenshots / pixel checks are needed; AGENTS.md "Visual checks": UBWC scanout off while checking) |
| Kernel changes | commits on `task/AGT-10` in `xnu/src` |

## Problem

A good build reaches the boot slot only when the owner types an approval, so the slot falls behind and new images build
on an old base (it held a kernel of 2026-12-15 until USB-02).

## Goal

`pa27 autoflash` flashes a build that proved itself, by the rules the owner agreed to on 2026-12-24, and undoes it when
the phone does not come up well. The rules are at the top of `tools/agent/autoflash.py`.

## Done when

1. Every rule and the way back pass on a fake phone: `python3 tools/agent/test_agt10.py`.
2. The timer samples the real phone and `pa27 autoflash` shows starts and running time adding up.
3. OWNER ACTION: the first flash, with the owner watching (`pa27 autoflash run --owner-watching`); it switches the mode
   from `watched` to `on`.

## Stop and report if

- A flash fails and the old image cannot be put back.

## Result log
- 2026-12-24 17:31 AGT-10/claude [r27-usb02-1 (F2870873)]: merged: task/AGT-10. pa27 autoflash + timer redfin-autoflash.timer (15 min, installed). 23 tests on a fake phone; on the real phone: sampling, image identification, known crashers and the in-use check. Not run for real yet: a flash by the tool and its way back. Mode watched: OWNER ACTION: be there for the first one (pa27 autoflash run --owner-watching), after a merged build has 3 clean starts and 1 h. Not covered: music playing with the screen off. My first test run deleted logs/journal.jsonl; about a third rebuilt. Correction to USB-02: its 'Wi-Fi HTTP 200' was taken over USB; the klog does show Wi-Fi joined at 35 s on that build. No userland or kernel changes.
