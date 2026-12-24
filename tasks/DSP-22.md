# DSP-22: Panel brightness jumps when bright apps open; Auto-Brightness dead on iOS 27.3

| | |
|---|---|
| State | done |
| Owner | DSP-22/claude |
| Branch | `task/DSP-22` (worktree `~/wt27/DSP-22`) |
| Priority | - |
| Value / complexity | ?/5 / ?/5 |
| Phone use | light |
| Owner needed | yes: hands-on look at brightness before the merge |
| Depends on | nothing |
| Related | - |
| Learnings | `display`, `hid` |
| Visual check | no (yes: screenshots / pixel checks are needed; AGENTS.md "Visual checks": UBWC scanout off while checking) |
| Kernel changes | commits on `task/DSP-22` in `xnu/src` |

## Problem

Opening an app with a white screen (Settings, Messages) can push the panel brighter, and Auto-Brightness seems not to
work. The TCS3701 light sensor sits under the OLED and measured the panel's own light: at level 300 in one room it read
58 lux with a dark screen and 81 with a white one, against 29 and 31 with the fix.

## Goal

The light sensor reads the room, whatever is on the screen and however bright it is.

## Steps

1. Tell the ADSP's ALS driver the panel's state, level and refresh rate (message 999), as Android's sensors.ssc.so does.
2. Program the panel's TE2 pulse as Google's S6E3HC2 driver does.
3. Average the per-frame samples.

## Done when

- verified (driver): lux at a fixed level is about the same for a dark and a white screen (`kern.sweet_als_sync` 3 against 2).
- verified (userland): CoreBrightness ramps up in a bright room and back down in a dim one with a white app open.
- human-verified: the owner no longer sees the jump, and Auto-Brightness follows the room.

## Stop and report if

- the light sensor stops reporting after sleep/wake.

## Result log
- 2026-12-24 13:32 DSP-22/claude [r27-dsp22-2 (127BB96C)]: OWNER ACTION: hands-on check on r27-dsp22-2 (task/DSP-22 baa7963, RAM-booted, left running): open Settings/Messages, and move between a bright and a dim place. Read learnings display L17/L26, hid. Cause: the ADSP light-sensor driver was never told the panel's state/level/Hz, so the under-display sensor read the panel's own light. Verified (driver), level 300, averaged build: Settings 78 lux with the switch off, 36 on. Verified (userland): CoreBrightness ramped to ~315 nits on a fake 6000 lux and back to 39 nits (switch off: 47) in a dim room with Settings open. The owner's visible flicker itself was not reproduced. panic 0, CRASH 0, Wi-Fi ok, sleep/wake ok. Undo: kern.sweet_als_sync=2, or boot r27-gpu42-3. Next: owner check, then merge
- 2026-12-24 14:24 DSP-22/claude [r27-dsp22-3 (E15C548E)]: merged: task/DSP-22 (d1e8b44). Light sensor under the OLED is told panel state/level/Hz (message 999) and gets its TE2 window; auto-brightness verified (userland). human-verified: owner 2026-12-24 on r27-dsp22-2 'definitely keep it since it feels like it works'. White flash at app start: no display fault, it is the app's white launch placeholder on cold starts (learnings display); human-verified: owner does not see it when Messages is already loaded, and finds Settings noticeable because it loads long. Possible follow-up: Settings cold start time. Phone runs r27-dsp22-3 from RAM (boot slot untouched), smoke: >20 min uptime, 0 panic/CRASH, display/touch/Wi-Fi ok; test settings restored. Open: the first RAM boot of r27-dsp22-3 reset into fastboot without a log, the second booted; same symptom as r27-gpu42-2, cause unknown. Undo: kern.sweet_als_sync 0 or boot r27-gpu42-3
