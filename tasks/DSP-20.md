# DSP-20: Enable and tune `CoreBrightness` True Tone (Harmony), Night Shift, and ALS curves on Pixel 5

| | |
|---|---|
| State | done |
| Owner | unassigned |
| Branch | `task/DSP-20` (worktree `~/wt27/DSP-20`) |
| Priority | tier 3 of 4 |
| Value / complexity | 3/5 (adds True Tone / ambient white-point adaptation and verifies Night Shift on top of `DSP-19`'s working brightness slider & TCS3701 Auto-Brightness) / 2/5 |
| Phone use | light (`pa27 cycle` opt-in `FORCE_HARMONY_SUPPORT`, `oslog`, UBWC-off `pa27 shot` / visual check) |
| Owner needed | yes (hands-on visual check of Night Shift warmth and True Tone color shift under warm/cool light) |
| Depends on | DSP-19 (done) |
| Related | DSP-19, SYS-01 |
| Learnings | `display` (L17 and `CoreBrightness` `FORCE_HARMONY_SUPPORT` entry), `hid` |
| Visual check | yes (UBWC scanout off for color/Night Shift screenshots; human eyes for warmth/color comfort) |
| Kernel changes | optional (only if color-ALS / `ColorMatrix` / ADT properties need exposing from `SweetFramebuffer` or TCS3701) |

## Problem

`DSP-19` fixed `AppleARMBacklight`'s 16.16 fixed-point `user-accessible-max-nits` / `digital-dimming-min-nits` properties so manual brightness slider and Auto-Brightness work cleanly (`human-verified` on `r27-149`). Night Shift, True Tone (`Harmony`), and ambient color adaptation have not been verified or enabled end-to-end on iOS 27.3.

Full decompilation of iOS 27.3 `CoreBrightness` (`~/redfin27-work/re/corebrightness/ANALYSIS.md`, 9,374 functions) showed:
- `_CBU_IsHarmonySupported` (`0x230e8eaf0`) reads `kern.bootargs` and returns `1` immediately if substring **`FORCE_HARMONY_SUPPORT`** is present.
- `_CBU_PlatformNativelySupportsColorALS` (`0x230e8ec04`) gates color-ALS input for Harmony (`_DisplaySetHarmonyEnabled` `0x230eb45c0`, `seededHarmonyMatrix`, `[Harmony thresholds]` 1D/1.5D `deltauv`/`Lux` ramps).
- Night Shift routes through `_CBU_IsNightShiftSupported` (`0x230e002b4`), `_CFXEnableBlueLightReduction` (`0x230e0db00`), and `_NightModeControl_setNightShiftFactorDictionary`.

## Goal

Verify Night Shift warmth adjustment and Auto-Brightness curve accuracy on Pixel 5, determine whether TCS3701 RGB/clear readings can feed `CoreBrightness` Harmony (`FORCE_HARMONY_SUPPORT` + `ColorALS`), and land any safe ADT/driver color-matrix plumbing behind a toggle.

## Steps

1. Test Night Shift in Settings / Control Center on current `main` (verify `_CBU_IsNightShiftSupported` and whether color matrix reaches `SweetFramebuffer`).
2. Inspect `_CBU_PlatformNativelySupportsColorALS` (`0x230e8ec3c`) and `_DisplaySetHarmonyEnabled` (`0x230eb45c0`) in `~/redfin27-work/re/corebrightness/corebrightness-all.c` to list exact ADT/IORegistry prerequisites for True Tone.
3. RAM-boot with `FORCE_HARMONY_SUPPORT` (opt-in boot-arg) and check `backboardd` `CoreBrightness` `oslog` for Harmony enablement, color-matrix outputs, and ALS Lux/CCT behavior.
4. Confirm with owner hands-on (`OWNER ACTION`) for Night Shift / True Tone color quality and record learnings via `pa27 learn display`.

## Done when

- **verified (userland):** Night Shift toggle & warmth slider apply visibly on scanout, and `FORCE_HARMONY_SUPPORT` / `ColorALS` requirements are documented and tested.
- **human-verified:** Owner confirms natural Night Shift warmth and (if enabled) True Tone adaptation.

## Stop and report if

- `FORCE_HARMONY_SUPPORT` causes display color corruption, washed-out tones, or `backboardd` crashes.

## Result log
- 2026-12-26 12:27 DSP-20/antigravity [r27-staged-1 (F6541C6D)]: merged: task/DSP-20 (b2ded34) as 1d91c32 (r27-staged-1 verified 18.6 min, panic 0, CRASH 0): Placement=1 Front + ColorSupport=true on SweetHIDALS, blr-cct-warning=2700 + crgb=1 on AppleARMBacklight (sweet_bl_fix & 32), opt-in AAB curves (bit 64). human-verified: owner confirmed True Tone and Night Shift working; UBWC-off panel shot (logs/shots/r27-staged-1-panel-1226-122428.png) clean. Left r27-staged-1 running (RAM-only).
