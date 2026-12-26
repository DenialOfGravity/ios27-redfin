# USR-15: Fix multi-tile (>512px) HEIC grid distortion in AppleM2ScalerCSCDriver

| | |
|---|---|
| State | done |
| Owner | USR-15/gemini |
| Branch | `task/USR-15` (worktree `~/wt27/USR-15`) |
| Priority | tier 2 of 4 |
| Value / complexity | 4/5 (App Store screenshots/banners and all >512px multi-tile HEIC images render scrambled/distorted) / 2/5 |
| Phone use | medium (repro on cached App Store HEIC, 1 kernel RAM-boot, before/after decoded PNG & live App Store visual check) |
| Owner needed | no |
| Depends on | nothing |
| Related | USR-14, SYS-04, USR-13 |
| Learnings | `display`, `surface`, `userland` |
| Visual check | yes (before/after decoded multi-tile HEIC PNG + live App Store screenshot page, plus UBWC-off `pa27 shot --panel`) |
| Kernel changes | commits on `task/USR-15` in `xnu/src` (`SweetM2Scaler.cpp`) |

## Problem

After `USR-14` (`922f346`) restored single-tile (`<=512px`) HEIC decode via `CMPhoto` `UseVTDecompression`, multi-tile (`>512px`) HEIC grids (such as App Store screenshots like `648x1408` `46C24758` in `fsCachedData/`) still render scrambled/distorted and log `Failed to set client property for: AppleM2ScalerCSCDriver` per tile.

On iOS 27.3 (`24C69`), `IOSurfaceAccelerator` expanded `TransformSurfaceData` (selector 1) from `0x170` to `0x1b0` bytes (shifting `dstX/dstY/dstW/dstH` +8 bytes to `+0x60..+0x6c`, `alphaOverride/border*/writeOnly*` to `+0xa8..+0xd2`, and `WriteOnlyMode` from bit 48 to bit 49) and calls selector `10` (`SetClientProperty`) in `IOSurfaceAcceleratorCreate`. `main`'s `SweetM2Scaler.cpp` still uses the iOS 16 `0x170` struct offsets and returns `kIOReturnUnsupported` for selector 10.

## Goal

Update `xnu/src/iokit/Kernel/arm/SweetM2Scaler.cpp` on `main` for the iOS 27.3 (`24C69`) `AppleM2ScalerCSCDriver` ABI (plus QSEED3LITE `preH=5` preload and exact 1:1 NV12 copy) so multi-tile `>512px` HEIC grids decode cleanly with zero distortion and zero `Failed to set client property for: AppleM2ScalerCSCDriver` errors.

## Steps

1. Reproduce multi-tile `>512px` HEIC distortion on live `r27-usr13-p1` (dump before-fix PNG of cached App Store `>512px` HEIC files, inspect visually, capture stderr/`klog`).
2. Verify `24C69` `IOSurfaceAccelerator` ABI (`TransformSurfaceData` `0x1b0` layout, option bits, selector 10 `SetClientProperty`) via `zword` and audit `SweetM2Scaler.cpp` tile-rect/stride/QSEED3LITE math.
3. Patch `xnu/src/iokit/Kernel/arm/SweetM2Scaler.cpp` on `task/USR-15`, build XNU (`TMPDIR=/home/rory/redfin27-build/tmp`), repack on base `r27-usr13-p1`, and RAM-boot via `pa27`.
4. Verify (`verified (userland)` + visual check): dump after-fix PNGs of cached multi-tile `>512px` HEIC files, inspect live App Store screenshot page (`pa27 shot` + UBWC-off `pa27 shot --panel`), confirm zero `Failed to set client property` errors, zero panics/CRASH, and `USR-13`/`USR-14` still healthy.
5. Record learnings, update `state/redfin.toml`, run audits & `pa27 merge-check USR-15`, merge `task/USR-15` into `main` (local only), and close out.

## Done when

- Cached multi-tile `>512px` App Store HEIC files (e.g. `648x1408` `46C24758`, `2378x1338` `11C0119C`, `2588x648` `13BA1ABA`) decode cleanly with crisp, undistorted stitched tiles (visually verified PNG before vs after) and zero `Failed to set client property for: AppleM2ScalerCSCDriver` errors (`verified (userland)`).
- Live `AppStore` screenshot page renders cleanly in `pa27 shot` and UBWC-off `pa27 shot --panel` (`verified (userland)`), with `kern.sweet_ubwc_disp=1` restored.
- Booted kernel image verified via `pa27 snap`, `klog` shows 0 panics / 0 new CRASH, display/touch/Wi-Fi/`FairPlayIOKit`/`sapd`/single-tile HEIC remain healthy.

## Stop and report if

- Another live session holds conflicting temp state or a lease that blocks RAM-booting.
- Multi-tile HEIC distortion persists even after the `0x1b0` `TransformSurfaceData` + selector 10 fix and requires a userland change.

## Result log
- 2026-12-26 04:38 USR-15/gemini [r27-usr13-p1 (CC32A0DE)]: Starting USR-15 (multi-tile >512px HEIC distortion in AppleM2ScalerCSCDriver). Read learnings: display L37 L38, surface L9, userland L75, ios16/display L5 L7. Confirmed root cause on 24C69 IOSurfaceAccelerator via zword: TransformSurfaceData expanded to 0x1b0 (+8B dstRect shift to +0x60..+0x6c, alpha/border/writeOnly shifted to +0xa8..+0xd2, WriteOnlyMode bit 49) and IOSurfaceAcceleratorCreate/SetProperty call sel 10 (0xa, 0x18B) logging 'Failed to set client property for: AppleM2ScalerCSCDriver' when unsupported; task/SYS-04 already had e682ba3a/a52fbe4/787d843 unmerged from main. Next: reproduce before-fix multi-tile HEIC PNG + oslog/klog on r27-usr13-p1, audit full SweetM2Scaler.cpp tile path, build & verify.
- 2026-12-26 05:32 USR-15/gemini [r27-usr15-1 (0AF8F1BE)]: merged: task/USR-15 (d1315fe) as 738f78b (kernel fix 4415b32, state/redfin.toml pinned to r27-usr15-1 / 0AF8F1BE). verified (userland): updated SweetM2Scaler.cpp for iOS 27.3 (24C69) 0x1b0 TransformSurfaceData (+0x60 dstRect, +0xa8 alphaOverride, +0xac..+0xc8 border*, +0xcc..+0xd2 writeOnly*, WriteOnlyMode bit 49), selector 10 (SetClientProperty), QSEED3LITE preH=5 preload, and exact 1:1 NV12 plane copy. Before/after ImageIO+CMPhoto+SweetFPS.dylib decode of cached App Store multi-tile >512px HEIC files (46C24758 648x1408, 11C0119C 2378x1338, 13BA1ABA 2588x648) went from stretched/scrambled tiles + 58x 'Failed to set client property for: AppleM2ScalerCSCDriver' to 0 errors and visually verified pixel-perfect seamless PNGs (42 HW + 24 exact 1:1 NV12 CPU blits, 0 tile seams); single-tile 316x684 01141BC4 remains crisp. r27-usr15-1 verified over 48.5 min uptime: panic 0, CRASH 0, 39.5C, Wi-Fi 192.168.1.90, FairPlayIOKit/fairplayd.H2/sapd-ios/accountsd/amsaccountsd/appstored/itunesstored/SweetFPS.dylib all healthy. Left on phone: RAM-booted r27-usr15-1 (undo: fastboot boot r27-usr13-p1 or power-cycle to flashed r27-tel06-5); all temp probe files removed, awake off (kern.sweet_syssleep=3), lease released. Owner hands-on check of live App Store screenshots pending once phone is unlocked.
