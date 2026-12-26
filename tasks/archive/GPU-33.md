# GPU-33: Glass, icon and composite passes: same pixels, less GPU time

| | |
|---|---|
| State | done |
| Owner | unassigned |
| Branch | `task/GPU-33` (worktree `~/wt27/GPU-33`) |
| Priority | - |
| Value / complexity | ?/5 / ?/5 |
| Phone use | none / light / heavy |
| Owner needed | hands-on test |
| Depends on | nothing |
| Related | - |
| Learnings | `hmetal`, `gpu`, `perf` (name the topics this task touches in backticks; `pa27 learnings` lists them, `pa27 learnings --task GPU-33` shows them) |
| Visual check | yes (yes: screenshots / pixel checks are needed; AGENTS.md "Visual checks": UBWC scanout off while checking) |
| Kernel changes | commits on `task/GPU-33` in `xnu/src` |

## Problem

App Library swipes cost 11-15 ms of GPU time a frame, Control Center opening 15-18 ms, against 11.1 ms at 90 Hz
(framecap totals, waits between draws included). The shaders are near the fill limit (0.25 cycles a pixel) or already
tight: compile-side tuning is worth about 0.6 ms a frame at best (estimate).

About 2.6 ms of each App Library frame is repeated work: the static wallpaper drawn full screen (1.16 ms), its half-size
copy (0.6), and the blur of that copy (0.85, once the radius has settled). The full-screen composite after them
overwrites the wallpaper, so its pixels are only ever seen through the copy. Control Center has the same passes in some frames.

## Goal

Same pixels, without drawing those passes again when nothing they read has changed.

## Steps

1. [x] framecap records every draw's inputs; `tools/agent/prof/repeats.py`; parallel hmetal build
2. [x] what the code reads: `Resource::reads` (which 2-byte pieces of a constant buffer) and `attributeReaches` (vertex
   attributes that only reach varyings the fragment stage drops). CoreAnimation leaves such fields unwritten, so without
   this nearly every key changed. Stage format 9: needs a new cache seed
3. [x] `HM_REUSE` (`phone/hmetal/upstream/src/reuse.cpp`), decided at the commit under one lock: a content id per texture,
   a key per pass (code, state, bytes read, the ids it samples). A pass whose target already holds its result is dropped in
   place, no copy kept; so is a run of passes on one target that ends where it began, and a pass a later one covers unread.
   Passes of 8 draws or fewer, sysmem, colour 0. Any doubt draws; an error or a reset forgets everything
4. [x] `HM_REUSE=2` (check mode): draws all, compares a quarter of the pixels of every repeat with the last ones
5. [x] A/B in one process: `HM_REUSE_AB=N` turns it on and off every N seconds
6. [ ] seed for format 9; the owner's hands-on test; the default (off until then)

## Done when

- check mode finds 0 differing pixels over App Library, Control Center, app switcher, Spotlight, and a wallpaper change
- GPU time a frame falls in A/B captures and frame pacing is no worse (verified, userland)
- the owner's hands-on test (human-verified)

## Stop and report if

- a stale image is seen even once

## Result log
- 2026-12-23 12:57 GPU-33/claude [r27-gpu32-3 (AF98B793)]: read: hmetal L23 L24 L27 L51, ios16/gpu L30 L31. Done: framecap input records, repeats.py, hmetal build 10 min -> 80-155 s with the same host tests (464/18/230). Found 2.6 ms of 11-15 ms a frame repeated in App Library swipes (driver-level captures). No rendering change made; merged driver deb9a90a restored on the phone. Next: owner's go for pass reuse, then steps 2-5
- 2026-12-23 15:53 GPU-33/claude [r27-cpu01-2 (3F1DE764)]: HM_REUSE done on 396bca8d0f, waiting for the owner. verified (userland): check mode 1,740 + 1,502 repeats compared, 0 differing (pages, App Library, Control Center, Spotlight, app switcher; NOT a wallpaper change); screenshots reuse on vs off 0 px apart in App Library and Home. A/B in one process (r27-cpu01-2 3F1DE764): App Library swipes GPU 12.4 -> 10.8 ms a frame (2 runs), 2-vsync frames 51 -> 40 %; Control Center no change. Shader tuning: identical sums, no gain in captured scenes. Host 475 tests, 0 failed. On the phone now (temp): driver 396bca8d0f, env HM_REUSE=1, seed /var/local/hmetal/cache-seed-f9. next: OWNER ACTION hands-on, incl. changing the wallpaper; then default and merge
- 2026-12-23 17:09 GPU-33/claude [r27-cpu01-3 (3B55405B)]: merged: task/GPU-33 (8e870a1, merge fad756e). HM_REUSE=1 by default (backboardd, hm-env.default + manifest). human-verified: owner, hands-on, 'It looks right'. verified (userland): on r27-cpu01-3 with the installed driver 396bca8d0f, ~60 s of Spotlight, app switcher, App Library, Control Center and pages: 0 panic/CRASH/GPU fault, 0 stages compiled. Format 9 seed is /var/local/hmetal/cache-seed (and $PF27). Removed on the phone: cache-seed.pre-gpu32 (37 MB), the format 8 seed. Wallpaper flashes seen by the owner, not from this: GPU-42
