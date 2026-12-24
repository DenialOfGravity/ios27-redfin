# AGT-10: Agents flash a build the owner approved in chat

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

## Outcome

The owner first agreed to automatic flashing, then decided against it (2026-12-24): agents flash, but only a build the
owner approved in chat. The automatic part (`autoflash.py`, its timer and tests; commits 733c9ea, d925a13) was removed.
What stays: `pa27 approve flash-boot NAME --owner-said "WORDS"`.

## Result log
- 2026-12-24 17:31 AGT-10/claude [r27-usb02-1 (F2870873)]: merged: task/AGT-10. pa27 autoflash + timer redfin-autoflash.timer (15 min, installed). 23 tests on a fake phone; on the real phone: sampling, image identification, known crashers and the in-use check. Not run for real yet: a flash by the tool and its way back. Mode watched: OWNER ACTION: be there for the first one (pa27 autoflash run --owner-watching), after a merged build has 3 clean starts and 1 h. Not covered: music playing with the screen off. My first test run deleted logs/journal.jsonl; about a third rebuilt. Correction to USB-02: its 'Wi-Fi HTTP 200' was taken over USB; the klog does show Wi-Fi joined at 35 s on that build. No userland or kernel changes.
- 2026-12-24 17:35 AGT-10/claude [r27-usb02-1 (F2870873)]: merged: task/AGT-10. Owner decided against automatic flashing: tool, timer and state removed. An agent the owner told yes for an image in its chat runs pa27 approve flash-boot NAME --owner-said "WORDS" and flashes; the words go into the journal. Gate checked on a throwaway workspace (no approval, no quote, unknown image, no PA_ACTOR, other image, second use: all refused); no flash done with it yet. The guard hook's message still names only the old form (hooks need the owner's REDFIN_GUARD_EDIT). [no new learnings: removes what the last close-out added; the tool's own messages explain the new step]
