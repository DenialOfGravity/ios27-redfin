# SYS-05: Audit Touch ID / FPC / QSEE / Keymaster 4 against Pixel 5 vendor HAL decomps and test enrollment

| | |
|---|---|
| State | doing |
| Owner | SYS-05/claude |
| Branch | `task/SYS-05` (worktree `~/wt27/SYS-05`) |
| Priority | tier 3 of 4 |
| Value / complexity | 4/5 (closes `touchid = partial` in `devices/redfin/device.conf` by validating Pixel 5's exact FPC/QSEE/Gatekeeper/Keymaster 4 contracts before/during live enrollment) / 3/5 |
| Phone use | medium (`pa27 cycle` opt-in `sweettouchid`/`sweetpasscode`, `klog`, Settings Touch ID & Passcode test) |
| Owner needed | yes (hands-on finger enrollment & unlock test on the rear FPC sensor) |
| Depends on | nothing |
| Related | SYS-01, SYS-03, KRN-11 |
| Learnings | `userland`, `stability`, `tooling` |
| Visual check | no |
| Kernel changes | possible small fixes in `sweet_fpc` / `sweet_qsee` / `sweet_passcode` on `task/SYS-05` if ABI mismatches are found |

## Problem

`devices/redfin/device.conf` marks `touchid = partial` (`sweet_fpc + sweet_fpcd + sweet_qsee + sweet_passcode + SweetACM + SweetMesa` ported, opt-in via `sweettouchid`/`sweetpasscode`, awaiting owner enrollment test).
We now have full `zword` decompilations of **all 8** extracted Pixel 5 (`UP1A.231105.001.B2`) ARM64 vendor security/biometric binaries under `~/redfin27-work/re/`:
- `vendor-fpc-hal/` (`android.hardware.biometrics.fingerprint@2.2-service.fpc`, 310 fns)
- `vendor-fpctzapp/` (`fpctzappfingerprint.mbn` sectionless AArch64 TZ TA, 1,150 fns)
- `vendor-qseecomapi/` (`libQSEEComAPI.so`, 122 fns)
- `vendor-fpc-ext/`, `vendor-qteeconnector/`, `vendor-gpqteec/`, `vendor-gatekeeper/`, `vendor-keymaster4/`

## Goal

Cross-check our `sweet_fpc` / `sweet_fpcd` / `sweet_qsee` / `sweet_passcode` implementation against the decompiled Pixel 5 FPC HAL, `fpctzappfingerprint.mbn` TA, `libQSEEComAPI.so`, Gatekeeper, and Keymaster 4 — fix any command-struct, auth-token key, template wrap/unwrap, or error-code mismatch — then verify end-to-end Touch ID enrollment and unlock on device with the owner.

## Steps

1. Compare `fpc_tac_transfer_platform` (`vendor-fpc-hal-all.c:4852`), `qsee_km_get_encapsulated_key` (`KEYMASTER_GET_AUTH_TOKEN_KEY`, line 4942), and `fpc_algo_*` / `fpc_wrap_crypto` / `fpc_unwrap_crypto` (`vendor-fpctzapp/`) against our `phone/fpc/` and `xnu/src` `sweet_fpc`/`sweet_qsee` code (note: use `llvm-nm -D --defined-only` for stripped Android `.so` exports).
2. Check `vendor-gatekeeper/` and `vendor-keymaster4/` command/token layouts against `sweet_passcode` / `SweetACM`.
3. Boot with opt-in `sweettouchid`/`sweetpasscode` (do not alter existing fallback boot slot), test sensor probe / template DB / Keymaster auth-token handshake via `klog`, and fix any mismatches found.
4. Ask the owner for a hands-on Touch ID enrollment + unlock test (`OWNER ACTION`), record learnings (`pa27 learn`), and update `devices/redfin/device.conf` if `human-verified`.

## Done when

- **verified (driver):** `sweet_fpc` / `sweet_qsee` / `sweet_fpcd` command structs, `KEYMASTER_GET_AUTH_TOKEN_KEY`, and template persistence match the Pixel 5 vendor HAL/TA and succeed without QSEE errors.
- **human-verified:** Owner confirms enrolling a fingerprint and unlocking/authenticating with the rear FPC sensor (quote owner confirmation).

## Stop and report if

- Testing requires clearing/overwriting existing passcode/keybag/owner data in `/private/var`: ask the owner explicitly first.

## Result log
- 2026-12-20 13:35 SYS-05/antigravity [r27-169 (E8A82F18)]: Read userland L20/L22/L23, stability, tooling; audited Pixel 5 vendor-fpc-hal, vendor-gatekeeper, vendor-keymaster4 against sweet_qsee.c/sweet_qsee.h. All KM (0x205/2), FPC (3/5, 3/3, 3/1, 3/2, 3/4, 11/7..10), and GK (0x1002 sb 0xa000) contracts match byte-for-byte. Committed 00ea3c7 documenting FPC_ERROR_RESET_HARDWARE (-12). Next: once GPU-26 releases phone lease, boot opt-in sweettouchid/sweetpasscode and verify sensor probe + owner enrollment test.
- 2026-12-20 13:38 SYS-05/antigravity [r27-169 (E8A82F18)]: Built clean (12 s, ISA ok, 6a068da2) -> builds/xnu/task_SYS-05-00ea3c7c92/kernel.development.sweet.gz and queued in pa27 train (--allow-coexist). Waiting for GPU-26 perf lease release to boot/test.
- 2026-12-20 14:05 SYS-05/antigravity [rtr-0013 (8E173DD2)]: Rebased onto b373a19 (GPU-26 779ebd3) as d1dacf7, built clean (9 s, ISA ok, c076f378), booted in train rtr-0013 (8E173DD2, panic 0, CRASH 0). Read-only check: kern.sweet_qsee_kernel=1, sweet_fpc/sweet_mesa/sweet_passcode=0, biometrickitd running, /var/local/fpc/ and /var/local/tz/gk/ absent on phone. Next: provision FPC TA + GK state and run opt-in enrollment test with owner.
- 2026-12-20 14:14 SYS-05/antigravity [rtr-0014 (FE81868B)]: Ported missing tools/adt-mesa.py from ios-redfin (8e334d8), booted in rtr-0014. Audited ios-redfin Touch ID stack: kernel stack (sweet_fpc/qsee/fpcd/passcode/SweetACM/SweetMesa/sweettouchid=1) already ported & Pixel 5 fpctzappfingerprint.{mdt,b00..b07} exists locally, but iOS 27.3 D421AP has only libBKDM2.dylib (Face ID), no libBKDM1.dylib. Next: source/de-cache iOS 27.3 libBKDM1.dylib (Touch ID device IPSW) + owner approval before provisioning /var/local/fpc/ta & GK files.
- 2026-12-20 14:23 SYS-05/antigravity [rtr-0015 (02CCE120)]: merged: task/SYS-05 (8e334d8) into main (2273f6b); vendor-fpc-hal/GK/KM4 audit clean, tools/adt-mesa.py ported. Paused awaiting iOS 27.3 Touch ID libBKDM1.dylib (D421AP ships Face ID libBKDM2.dylib only) + owner approval before provisioning /var/local/fpc/ta & GK files.
- 2026-12-23 03:13 SYS-05/claude [r27-sys05-6 (9130F4A9)]: r27-sys05-6 (side-by-side iPhone14,6 DSC via boot-arg sweetdsc=3, stock cache untouched) is RAM-booted: HasMesa true, one biometrickitd (mesa job), initSensor handshake clean, Settings opens Touch ID & Passcode with Add a Fingerprint (verified userland via pa27 ui); SWEET FPC finger irqs arrive (driver). NOT verified: enrollment, unlock, camera/cellular service/audio on the SE cache. Seen: CommCenter[94] abort (signal 6) once at 103.8 s, respawned and stayed up, cause unknown; chronod and IOMFB_bics_daemon crash on the stock cache too; USB-Ethernet wedge (usb L1-L3) after log pulls, recovered. Deviations: raw ssh was used for read-only diagnosis while pa27 hung, and also to WRITE debug.noidle=1 on the last two boots, outside pa27 (runtime only, resets at reboot). Phone changes: /var/local/dsc-alt added (~5.9 GB, 1.7 GB free left), MobileGestalt cache moved aside to .pre-sys05. next: owner enrolls a finger and tries unlock
- 2026-12-23 03:30 SYS-05/claude [r27-sys05-8 (D207E61B)]: enrollment had failed at authorize_enrol: no gk-test.pw and no GK handle. Added kern.sweet_gk_provision (b27e82c, c5e9042; owner approved the RPMB write in chat 2026-12-23): on r27-sys05-8 (D207E61B) GK ENROLL uid 0x7e000001 status 0, 58-byte handle, one RPMB write (addr 1644, 2 frames), VERIFY status 0 with a 69-byte token (driver-verified; FPC authorize_enrol not yet exercised). Passcode store used the same /var path whose rename returns ELOOP; now /private/var, untested. Then the phone went silent at kern 101.0 s during pa27 wake/openapp: no USB (host rx_errors 1), no Wi-Fi, no log, watchdog raised to 15 s at runtime did not reattach; hang vs link wedge not settled. next: owner looks at the screen, recover, retry enrollment
- 2026-12-23 03:38 SYS-05/claude [r27-sys05-9 (41BD6D56)]: r27-sys05-8: rear-sensor enrollment ran to 100% (8 samples) and saved a 94588-byte catacomb, fids=1 (driver-verified; owner: 'enrolment was going well'); then a passcode bug (change-secret stored the ACM handle) locked the owner out and made iOS remove the finger. Fixed in c8bb08315f. With the owner's OK (asked in chat) kern.sweet_passcode_reset=1 erased the broken passcode, and r27-sys05-9 (41BD6D56) is RAM-booted: no passcode, unlocked, GK credential kept. next: owner sets passcode + finger again, then unlock test
- 2026-12-23 03:56 SYS-05/claude [r27-sys05-10 (E1593236)]: r27-sys05-10 (E1593236, 9c8b99c07d) RAM-booted: cmd 47 sets + stores the Touch ID switches (seen working with iOS at boot), withheld matches no longer end the match op, allow-match created on the phone at the owner's request to get finger unlock working (match=2: matches are not HAT-verified). Owner confirmed enrollment + passcode unlock on r27-sys05-9. next: owner enrolls again, finger unlock, switch off/on, passcode off
- 2026-12-23 04:21 SYS-05/claude [r27-sys05-11 (0E0A2748)]: r27-sys05-11 (0E0A2748, 1221715068) RAM-booted: rest-to-open replay (kern.sweet_mesa_rest_ms 350), display0 + top-edge side-button-location, /chosen sweet-mg-epoch (cache rebuilt by iOS, driver-verified). Owner (04:05): registration and wrong-finger lockout work. Owner rule: kernel only, no userland changes; SBRequireFreshTouch was set briefly via prefs and deleted again. Next: owner tests rest to open and the text position
- 2026-12-23 04:32 SYS-05/claude [r27-sys05-11 (0E0A2748)]: human-verified on r27-sys05-11 (0E0A2748): owner says 'touch id unlock works great'; owner accepts the stock SE cache under the kernel-only rule. Open: owner-reported slowdown during wrong-finger tries. klog (logs/sys05/klog-r27-sys05-11-slowdown.txt): 40-70% on all cores at 451-456 s, ~95% on all 8 cores 491-496 s right after the unlock, Health (503) and WidgetRenderer_Default (482) killed 0x8badf00d; audiomxd (552, started 449 s) used ~60 s CPU by ~600 s; no panic/CRASH line. Cause not established. Then the phone stopped answering on USB and Wi-Fi at ~04:30; host rx_errors 1 (usb wedge signature), pa27 attach did not recover it. Next: owner checks the screen; crashdump before any forced reboot
- 2026-12-23 04:42 SYS-05/claude [r27-sys05-11 (0E0A2748)]: Owner: 'other than that touchid is good'; close out once passcode removal works. Turn Passcode Off is greyed out by stock iOS while any finger is enrolled (switches do not count); a finger removal on an earlier image went through in the driver (cmd 13 0x0, TA db 94117 -> 188 bytes). No kernel change made. Next: owner deletes the finger, then turns the passcode off (unverified on r27-sys05-11); USB link is dead and needs a replug; then merge-check, merge, close. Kernel-only rule added to AGENTS.md (965d12d)
- 2026-12-23 04:55 SYS-05/claude [r27-sys05-11 (0E0A2748)]: Owner: no finger is listed, yet Settings still says Touch ID is set up and the passcode cannot be turned off. Found: finger removal was never saved (dirty set 5 ms after biometrickitd read the state); fixed in 21f402f, image r27-sys05-12 made, NOT booted. Whether this explains the Settings text is not proven: the row uses biometrickitd's identities count, which should be 0. Next: owner's exact text on a freshly opened page, oslog Preferences while it opens, then boot -12
- 2026-12-23 05:23 SYS-05/claude [r27-sys05-13 (7B239F18)]: done: SweetACM answered every policy with a passcode requirement, so LocalAuthentication never reported 'no finger enrolled'; *WithBiometrics policies now get a biometric requirement (266dd2a), and a removed finger is now saved as removed (21f402f). Image r27-sys05-13 booted verified, no panic/CRASH; driver-verified only, iOS side unchecked. One raw ssh/klog-only read session earlier. next: OWNER ACTION: delete the finger again if it came back, then turn the passcode off; then merge
- 2026-12-23 05:27 SYS-05/claude [r27-sys05-13 (7B239F18)]: merged: task/SYS-05 (efb9cb3) into main (937a3fa), local only. human-verified: enrollment, unlock, wrong-finger lockout (r27-sys05-11), passcode removal (r27-sys05-13, owner: 'yes it was removed as far as I can tell'; klog 'passcode removed'). r27-sys05-13: 355 s, no panic/CRASH. Not checked: Touch ID unlock again on -13 (no finger enrolled now), Touch ID prompts inside apps, joining a Wi-Fi network (scans work, none joined, same on -11). Open, not this task: all-core CPU load ~450-500 s after boot, battery gauge frozen at 97%.
- 2026-12-23 22:21 SYS-05/claude [r27-pwr22-3 (436E1607)]: task/SYS-05 (e41b2b6, 1689810), builds clean, not booted: (1) AppleKeyStore selector 31 answers a passcode generation so iOS can pick the 6-digit keypad; (2) selector 35 reports state 7 after a Touch ID match and selector 9 without a passcode confirms it, so a match on the passcode pad opens the phone. Learnings read: userland L35, L36, L40, L43-L46. Next: put it in the image after PWR-22's run, then owner sets a new 6-digit passcode and tries Touch ID on the pad.
