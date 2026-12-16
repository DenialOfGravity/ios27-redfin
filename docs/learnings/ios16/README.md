# docs/learnings/ios16: iOS 16.7 learnings (read-only mirror)

A snapshot of `ios-redfin`'s `docs/learnings/` (the iOS 16.7 Pixel 5 bring-up) at `0b53e640b8` (2026-12-14), 29 topics,
184 entries. Much of the hardware, our kernel drivers and the iOS service graph carried over to iOS 27.3, so these
entries are often the fastest lead. They are **less certain** here than the iOS 27 entries one folder up:

- iOS 27.3 changed ABIs and struct layouts (IOHIDEvent, IOMobileFramebuffer SwapEnd, IOAudio2, ...), daemon
  prerequisites and launch order, sandbox/AMFI behaviour, and the shared cache.
- Addresses, sysctls and file paths belong to the iOS 16 kernel and rootfs; ours may have moved or been renamed.

How to use them:

- `pa27 learnings --grep RE` and `pa27 learnings TOPIC` show matching iOS 16 entries tagged `[iOS 16]`;
  `pa27 learnings TOPIC --ios16` prints a topic's iOS 16 entries in full.
- Check before relying on one. Then write the iOS 27 result as a new entry in `docs/learnings/TOPIC.md`
  (`pa27 learn`), citing `ios16/TOPIC L<n>`, whether it still holds or not: both are worth knowing.
- Never edit files here; `tools/agent/mirror-ios16-learnings.py` regenerates them.
