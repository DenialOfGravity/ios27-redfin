# GPU-33: Glass, icon and composite passes: same pixels, less GPU time

| | |
|---|---|
| State | active |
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

