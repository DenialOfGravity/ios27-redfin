# USR-14: Fix HEIC image decoding on iOS 27.3 via CMPhoto UseVTDecompression

| | |
|---|---|
| State | done |
| Owner | USR-14/gemini |
| Branch | `task/USR-14` (worktree `~/wt27/USR-14`) |
| Priority | tier 2 of 4 |
| Value / complexity | 4/5 (App Store artwork, Photos/UI HEIC thumbnails and images currently render blank) / 1/5 |
| Phone use | light (deploy rebuilt `SweetFPS.dylib`, programmatic HEIC decode probe, App Store screenshot; no reboot) |
| Owner needed | no |
| Depends on | nothing |
| Related | USR-13, DSP-02, SYS-04 |
| Learnings | `shims`, `macho`, `userland` |
| Visual check | yes (App Store artwork screenshot before/after) |
| Kernel changes | none (userspace `SweetFPS.dylib` already injected into `@ui` by `kern.sweet_exec_inject`) |

## Problem

HEIC (`ftypheic`) images fail to decode through `ImageIO` -> `CMPhoto` on iOS 27.3 (`24C69`) because there is no `AppleAVD` hardware HEVC decoder service; `CMPhoto` selects VideoToolbox's tile decompression session, which fails with `-12902` (`kVTParameterErr`), leaving App Store artwork (overwhelmingly `ftypheic` in `fsCachedData/`) and other HEIC images blank/broken while PNG/JPEG and plain `VTDecompressionSession` video work.

## Goal

Restore HEIC image decoding across `@ui` apps (`AppStore`, `SpringBoard`, `Photos`, `Safari`, etc.) by linking a `CMPhoto` `__DATA,__interpose` shim (adapted from HakiOS `darwin/userland/heic_vt.c`, credited in `CREDITS.md`) into `/var/local/lib/SweetFPS.dylib` that adds `kCMPhotoDecompressionOption_UseVTDecompression = true` (`"UseVTDecompression"`) when not explicitly specified.

## Steps

1. Verify `CMPhoto` exported symbols and `ImageIO` call stubs in `24C69`, and reproduce the `-12902` / blank decode vs `UseVTDecompression = true` fix on a live cached App Store `ftypheic` file.
2. Add `phone/fps/heic_vt.c` (adapted from HakiOS `heic_vt.c` with attribution in `CREDITS.md`) and link it into `SweetFPS.dylib` via `phone/fps/build.sh` with weak `CMPhoto` linkage; verify clean `dyld` loading on iOS 27.3 `arm64e`.
3. Build `ios27-userland`, deploy `/var/local/lib/SweetFPS.dylib` via `pa27` without rebooting or disturbing `USR-13`'s live state (`kern.sweet_exec_inject`, `sapd`, `accountsd`, `appstored`, `itunesstored`, `amsaccountsd`).
4. Verify programmatically (real non-zero pixels from cached `ftypheic`) and in userland (`AppStore` relaunch, zero crash reports, `pa27 shot` showing rendered artwork, `SpringBoard` healthy, `klog` clean).
5. Record learnings, update `state/redfin.toml`, commit on `task/USR-14`, merge into `main` (local only).

## Done when

- Programmatic `ImageIO` / `CMPhoto` decode probe on a cached App Store `ftypheic` file fails/blank without `UseVTDecompression` and produces real non-zero pixels with `SweetFPS.dylib` interposition (`verified (userland)`).
- Relaunched `AppStore` loads `SweetFPS.dylib` cleanly with zero crashes and renders HEIC artwork in a `pa27 shot` (`verified (userland)`).
- `SpringBoard` and `klog` show zero regressions/crashes; `USR-13`'s live state is untouched.

## Stop and report if

- `CMPhoto` symbol names, option keys, or argument positions changed in `24C69` so interposing requires a different signature.
- Weak-linking `CMPhoto` in `SweetFPS.dylib` breaks `dyld` loading in any `@ui` app.

## Result log
- 2026-12-26 04:01 USR-14/gemini [rtr-0011 (44B61280)]: Starting USR-14 (HEIC decode via CMPhoto UseVTDecompression in SweetFPS.dylib). Read: shims L1, macho L1-L3, userland L63 L66 L70, tooling L45. Live phone reachable over Wi-Fi (192.168.1.90, rtr-0011); USR-13 live state confirmed intact. Next: verify 24C69 CMPhoto/ImageIO symbols and reproduce HEIC decode failure/fix on cached App Store ftypheic.
- 2026-12-26 04:22 USR-14/gemini [rtr-0011 (44B61280)]: merged: task/USR-14 (c4724d2) as 922f346; verified (userland): rebuilt /var/local/lib/SweetFPS.dylib (sha a8b29c86f5c2df2f, builds/ios27-userland/task_USR-14-1eb743bfde) with CMPhoto __DATA,__interpose adding UseVTDecompression=true (arg 3 for image entry points, arg 4 after thumb/aux index for thumbnail/auxiliary entry points, weak-linked via CMPhoto.tbd, HakiOS credited in CREDITS.md). Programmatic ImageIO/CMPhoto probe across 15 App Store fsCachedData ftypheic files went from 7/15 blank (-12902 kVTParameterErr) to 15/15 full RGB+alpha (incl. pixel-perfect 316x684 T3 Code screenshot and 186x186 Gossip Harbor rounded-corner alpha icon); relaunched AppStore (PID 4752) loaded SweetFPS.dylib cleanly with 0 crash reports, 0 klog crashes/panics, and rendered HEIC icons/artwork on screen; SpringBoard healthy; USR-13 live state (kern.sweet_exec_inject, sapd, accountsd, appstored, itunesstored, amsaccountsd) untouched, no reboot. Left on phone: /var/local/lib/SweetFPS.dylib (pinned in state/redfin.toml, zero SweetFPS drift; undo: install prior GPU-22 SweetFPS.dylib). Open note: multi-tile >512px HEIC grids (e.g. 648x1408) show pre-existing AppleM2ScalerCSCDriver tile-blit distortion both before and after (separate scaler bug).
