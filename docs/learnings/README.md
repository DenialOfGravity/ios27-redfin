# docs/learnings

How the phone, iOS 27.3, our port and the tools behave, written down by working sessions, one file per topic.
Entries are **hints, not verified documentation**: each says what was seen, on which image, the evidence (a command,
log, commit or image) and how sure the author was (`observed`, `inferred`, `guess`). Check before relying on one; add
`confirmed` or `CONTRADICTED` under it instead of editing it.

## Read before you guess

- `pa27 learnings` (topic index, mirrored in `INDEX.md`), `pa27 learnings TOPIC`, `pa27 learnings --grep RE`.
  Query the topic you need; do not read every file.
- `ios16/` is a read-only mirror of the iOS 16.7 bring-up's learnings (`ios16/README.md`). `--grep` and `TOPIC`
  include them tagged `[iOS 16]`; `pa27 learnings TOPIC --ios16` prints a topic in full. They are leads, less certain
  here. Check one on iOS 27, then record the iOS 27 result as a new entry citing `ios16/TOPIC L<n>`.

## What a learning is

It explains **how something works**, so a later session can reason with it instead of rediscovering it:

- a launch or crash prerequisite: "daemon X waits for IOService Y / needs file Z / an entitlement, or it ...";
- an ABI, struct layout, selector or API parameters, and what changed from iOS 16;
- an address, range or zone with a rule: "must never be reclaimed", "cannot be written", "is the live scanout";
- a cause and effect: "A blocks on B, so C hangs"; what a log line really means;
- a dead end and why it fails; a tool quirk that costs time.

It is **not** state or progress: "sound works now", "haptics verified", "merged task/X", "ported Y". Those go in
`pa27 checkpoint`. `pa27 learn` refuses short status lines and entries that open with what was done.

## Writing

- `pa27 learn TOPIC "how it works" --evidence "command, log, commit or image" [--status inferred|guess]`
- `pa27 learn TOPIC --confirm N`, `pa27 learn TOPIC --contradict N "why"`. Each change is its own commit on main.
- Lead with the mechanism, name the exact binary, service, sysctl or address, and say which image you saw it on.
- When `pa27 learn` lists related entries, confirm one that says the same thing instead of keeping a duplicate.
- Close-out: a `--state done|paused|blocked` checkpoint needs a learning from the task since its last close-out,
  or `--no-new-learnings "WHY"` (AGENTS.md "Task, Learnings & Session Workflow").

Confirmed entries get folded into the real docs from time to time; contradicted ones get removed.
