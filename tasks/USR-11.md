# USR-11: Pull and analyze `WeatherPoster` / `KaleidoscopePoster` / `WeatherFace` crash loops

| | |
|---|---|
| State | todo |
| Owner | unassigned |
| Branch | `task/USR-11` (worktree `~/wt27/USR-11`) |
| Priority | tier 2 of 4 |
| Value / complexity | 4/5 (eliminates post-restart crash storms of 100–546 exits that spawn `ReportCrashService` bursts and push SoC to thermal level 2 / 81 °C, hurting every UI benchmark and battery life) / 2/5 |
| Phone use | medium (read-only pull of `.appex` binaries via `pa27`, deploy/verify `HakiosMetal.bundle` fix or launchd suppression, check crash counts) |
| Owner needed | no (unless visual verification of Weather/Kaleidoscope wallpapers is desired) |
| Depends on | nothing (coordinate with `GPU-26` before editing `phone/hmetal/`) |
| Related | USR-05, GPU-22, GPU-26 |
| Learnings | `stability` (L4), `userland`, `hmetal` |
| Visual check | yes (UBWC-off `pa27 shot` if wallpaper rendering is enabled/fixed) |
| Kernel changes | none expected (userland / `HakiosMetal` / container diagnosis) |

## Problem

`stability L4` documents three background poster extensions crash-looping periodically and in a ~30 s burst after every `backboardd` restart (`sweetctl render`):
- `WeatherPoster`: hits `HakiosMetal` refusal `-[MTLArgumentEncoder constantDataAtIndex:0]` (`NULL` deref SIGSEGV) — ~134–214 crashes per boot log.
- `KaleidoscopePoster`: not shown the Metal device (SIGSEGV) — ~362–546 crashes per boot log.
- `WeatherFace`: SIGSEGVs at `0x0` — ~116–133 crashes per boot log.

These bursts saturate CPU0–5 with `ReportCrashService`, heat the SoC to thermal level 2 (81 °C, capping gold/prime at 1,800 MHz), and severely degrade UI latency benchmarks.
`WeatherPoster.appex` and `KaleidoscopePoster.appex` are only placeholders in `mnt-sys/root/System/Library/AppPlaceholders/` (the downloadable binaries are not on the system DMG), so they could not be decompiled in the host-only sweep.

## Goal

Pull the live `WeatherPoster`, `KaleidoscopePoster`, and `WeatherFace` binaries from the phone (into `~/redfin27-work/`, outside git), sweep them with `zword` into `~/redfin27-work/re/`, identify the exact missing `HakiosMetal` selectors / device-visibility checks / NULL derefs, and either fix them cleanly or document/suppress them safely.

## Steps

1. Locate and pull the installed `WeatherPoster.appex`, `KaleidoscopePoster.appex`, and `WeatherFace` binaries from the phone's `/private/var/containers/Bundle/` (read-only) into `~/redfin27-work/poster-bins/` (never commit to git).
2. Run `zword sweep-export` + `~/redfin27-work/re/unpack-sweep.py` into `~/redfin27-work/re/{weatherposter,kaleidoscopeposter,weatherface}/` and write `ANALYSIS.md` noting exact Metal API expectations around `constantDataAtIndex:0`, device lookup, and the `0x0` crash.
3. Implement the minimal safe fix (e.g. `-[MTLArgumentEncoder constantDataAtIndex:]` in `HakiosMetal`, or fixing why `KaleidoscopePoster` isn't shown the Metal device, or clean disabling if unsupported) and verify crash counts drop to ~0 after `sweetctl render`.
4. Confirm thermal stays at level 0 after render restart (no `ReportCrashService` storm), UBWC-off `pa27 shot` if wallpaper rendering changes, and record learnings via `pa27 learn`.

## Done when

- **verified (userland):** All three poster binaries are analyzed under `~/redfin27-work/re/`, and post-restart crash bursts (`KaleidoscopePoster`/`WeatherPoster`/`WeatherFace` + `ReportCrashService` thermal-level-2 spike) are eliminated (verified over a `sweetctl render` restart + 5-min uptime watch).

## Stop and report if

- Fixing `WeatherPoster`/`KaleidoscopePoster` requires touching `GPU-26`'s active `HakiosMetal` files in a way that conflicts — coordinate first.

## Result log
