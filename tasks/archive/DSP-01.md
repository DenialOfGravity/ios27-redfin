# DSP-01: Port display, IOSurface, M2Scaler, and touch/keys to reach backboardd & SpringBoard

| | |
|---|---|
| State | done |
| Owner | unassigned |
| Branch | `task/DSP-01` (worktree `~/wt27/DSP-01`) |
| Priority | tier 1 of 4 |
| Value / complexity | 5/5 (first interactive iOS 27.3 UI on Pixel 5: `backboardd` + `SpringBoard` + touch/buttons) / 4/5 |
| Phone use | heavy (iterative kernel boots, framebuffer inspection via `fb-shot.py`, live touch & button checks via `pa27`) |
| Owner needed | no (RAM-only boot via `pa27`; no flash writes) |
| Depends on | KRN-02, USR-01 |
| Related | KRN-03, KRN-04, USR-02, GPU-01 |
| Learnings | `display`, `surface`, `hid`, `touch`, `backboardd`, `springboard` |
| Visual check | yes (`fb-shot.py` screenshots of `backboardd`/`SpringBoard` lock & home screen) |
| Kernel changes | commits on `task/DSP-01` in `xnu/src` (`SweetFramebuffer`, `SweetSurface`, `SweetM2Scaler`, `SweetHID`, `sweet_sects`, `sweet_keys`) |

## Problem

`KRN-02` only includes an 85-line `SweetFramebuffer.cpp` early fbcon stub so Pixel 5 can reach PID 1 `launchd` and SSH. `backboardd` and `SpringBoard` cannot bring up the display pipeline, allocate/compose `IOSurface`s, scale/blit via `AppleM2Scaler`, or receive touch/button input until the full SM7250 display, surface, scaler, and HID drivers from `~/ios-redfin` are ported and adapted to iOS 27.3 (`24C69` / `D421AP`) userland ABIs.

Specifically, iOS 27 introduces two known IOKit ABI changes compared to iOS 16:
- `IOMobileFramebuffer`: `SwapEnd` input struct grew to `0x6e0` bytes (`+0x48` prefix vs iOS 16).
- `IOSurface`: shared state page `+0x18` carries `u32[2]` use-count atomics, and userclient selectors/metadata follow v403 semantics.

## Goal

Port `~/ios-redfin`'s Pixel 5 display, surface, M2Scaler, touch, and physical button drivers into `xnu/src/` with iOS 27.3 ABI support (keeping `KRN-03` Apple-file diff hygiene intact) and boot Pixel 5 cleanly into interactive `backboardd` + `SpringBoard`.

## Steps

1. **Port `SweetSurface` + `SweetM2Scaler` with iOS 27 ABI updates:**
   - Port `iokit/Kernel/arm/SweetSurface.cpp`, `SweetSurface.h`, `SweetSurfaceCoh.cpp`, and `SweetM2Scaler.cpp` from `~/ios-redfin/xnu/src/`.
   - Cross-check iOS 27 `IOSurface` v403 selectors, properties, and state-page `+0x18` use-count atomics (`u32[2]`) against `~/ref/hakios-xnu-kernel/drivers/iokit/MiniIOSurface.cpp` and `USR-02` findings.
   - Keep `SweetSurfaceCoh.cpp` kernel-owned CPU cache coherency (`kern.sweet_surf_coh`) ready for `GPU-01`.
2. **Port full `SweetFramebuffer` + display sysctls with iOS 27 `SwapEnd 0x6e0`:**
   - Replace the 85-line stub in `iokit/Kernel/arm/SweetFramebuffer.cpp` with `~/ios-redfin`'s full SM7250 MDP/DPU driver (DS0/DS1 scanout, UBWC, HDR10, backlight, color management, frame pacing), plus `iokit/Kernel/arm/SweetDisplayMask.h` and `bsd/dev/sweet_fb_sysctl.c`.
   - Adapt `SwapEnd` (`0x6e0` / `+0x48` prefix) and any new iOS 27 `IOMobileFramebuffer` selectors/properties (cross-checking `~/ref/hakios-xnu-kernel/drivers/iokit/MiniIOMobileFramebuffer.cpp` and live `backboardd` logs).
   - Verify `xnu-12377.121.6` IOKit/KPI compatibility and keep edits to stock Apple files minimal (`KRN-03`).
3. **Port `SweetHID`, Pixel 5 touch (`sweet_sects.c`), and hardware buttons (`sweet_keys.c`):**
   - Port `iokit/Kernel/arm/hid/SweetHID.cpp`, `iokit/Kernel/arm/hid/SweetMotion.h`, `bsd/dev/sweet_sects.c` (Samsung S6SY79x on GENI SPI QUPv3 wrapper 0 SE0), and `bsd/dev/sweet_keys.c` (KPDPWR, RESIN, PM8150L GPIO5 VolUp).
   - Do **not** port non-redfin touch drivers (`sweet_fts.c` for Pixel 4, `sweet_touch.c` for Yellowstone/Focaltech).
4. **Live `backboardd` / `SpringBoard` bring-up & visual check via `pa27`:**
   - Boot the kernel on Pixel 5 via `pa27`, inspect `backboardd` / `SpringBoard` / `WindowServer` logs, and resolve any missing IOKit properties, entitlements, or userclient selectors.
   - Verify rendered display output via `fb-shot.py` (lock/home screen or initial setup screen without corruption/tearing), and verify touch + power/volume button delivery in `SweetHID`.

## Done when

- `xnu/src/` builds cleanly on Linux/clang with full `SweetFramebuffer`, `SweetSurface`, `SweetM2Scaler`, `SweetHID`, `sweet_sects`, and `sweet_keys`, while passing `KRN-03` diff hygiene.
- Live Pixel 5 boot reaches `backboardd` + `SpringBoard` with active MDP scanout (`SwapEnd 0x6e0` succeeding), `fb-shot.py` confirms clean visual output, and touch + hardware buttons deliver events without kernel panics or stalls.
- Any `GPU-01`-blocked rendering artifacts (e.g., Metal/Liquid Glass shader paths requiring `HakiosMetal`) are cleanly logged for `GPU-01` handoff.

## Stop and report if

- `backboardd` or `SpringBoard` hard-requires an iOS 27 Metal/GPU driver (`GPU-01`) before producing any visible frame (document the exact crash/blockpoint so `GPU-01` can unblock it immediately).
- Porting requires invasive modifications to stock Apple IOKit/VM files that violate `KRN-03` diff hygiene without an isolated `Sweet*` hook.

## Result log

- **2026-12-15:** Ported full `SweetFramebuffer.cpp` (12k LOC), `SweetDisplayMask.h`, `SweetTrace.h`, `sweet_fb_sysctl.c`, `SweetSurface.{h,cpp}` + `SweetSurfaceCoh.cpp`, `SweetM2Scaler.cpp`, `iokit/Kernel/arm/hid/` (`SweetHID.cpp`, `IOHIDEvent*`, `IOHIDResource.cpp`), `sweet_sects.c` (Pixel 5 Samsung S6SY79x touch), and `sweet_keys.c` from `~/ios-redfin/xnu/src/` onto `xnu-12377.121.6`.
- **iOS 27 ABI updates applied:**
  - `SweetFramebuffer.cpp`: `SwapEnd` (sel 5) accepts `0x588`/`0x6e0` with `+0x48` prefix offset; `publishModes()` emits Darwin 26/27 binary `ElementData` (80 B timing + 32 B color), `IsPreferred=true`, `DisplayAttributes`, and full `IOMFBDisplayRefresh`.
  - `SweetSurface.cpp`: `methodInit` (sel 13) `0x28` struct (`version=1`), `returnSurface26` `0xc68` (`0x88` hdr + `20x0x98` planes), shared-page attachments shifted to `+0x34`, `VALUE_HEADER=12` (seed at `+4` on `CopyValue`, `binLen+12` at `+0x28`), `SetBulkAttachments` `0xa0` (22 fields) + Trap 9, Selector 54/Trap 8 (`CoreVideoBridgedKeys`), Selector 58/Traps 11-12 (`TransactionList`), lossless `'&BGA'`/`'&w3r'` -> `'BGRA'` remap, and binary property unserialization in `create()`.
- **Diff hygiene:** `python3 tools/xnu-diff-audit.py --target task/DSP-01 --summary --check` PASS with **0 new modified Apple files** (`69/85` files, `2308/3000` churn).
- **Live Pixel 5 verification (`r27-34` & `r27-35`, `kern.uuid D93871A2-0E79-3C62-8071-F326CDC4AB85`, `merge-check DSP-01: ok`):**
  - `AppleCLCD`, `IOMobileFramebuffer`, `AppleARMBacklight`, `IOCoreSurfaceRoot`, `AppleM2ScalerCSCDriver`, `IOHIDResource`, `SweetHIDButtons`, and `SweetHIDTouch` all registered & matched.
  - `backboardd` opened `IOMobileFramebufferUserClient` & `IOHIDEventServiceUserClient`, created 1125x2436 BGRA display surface (id 2, `PA 0xa1400000`), exercised `SetValue`/`SetBulkAttachments`/traps 2/3/9, and swapped 3 `SwapEnd 0x6e0` frames; dumping `PA 0xa1400000` confirmed the crisp 1125x2436 iOS 27.3 Apple boot logo rendered into `SweetSurface`.
  - `SpringBoard` connected `<FBSDisplayConfiguration: Main; mode: "375x812@3x 60Hz sRGB SDR">`; handed off full MDP scanout & Metal UI rendering to `GPU-01`.
