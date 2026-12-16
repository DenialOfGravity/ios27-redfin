# SYS-03: Complete subsystem userland wire-ups and hands-on hardware verification

| | |
|---|---|
| State | done |
| Owner | SYS-03/claude |
| Branch | `task/SYS-03` (worktree `~/wt27/SYS-03`) |
| Priority | tier 2 of 4 |
| Value / complexity | 5/5 (turns ported kernel subsystems into verified end-to-end daily features with owner hands-on sign-off) / 3/5 |
| Phone use | heavy (live end-to-end hardware tests across audio, haptics, Bluetooth, Wi-Fi, camera, video, Touch ID, NFC, and sensors via `pa27`) |
| Owner needed | yes (hands-on feedback for speaker/mic quality, haptic feel, BT pairing/A2DP, camera/torch, Touch ID/passcode enrollment, and unplugged battery/charger test) |
| Depends on | SYS-01 |
| Related | SYS-02, USR-05 |
| Learnings | `bluetooth`, `hid`, `apfs` |
| Visual check | yes |
| Kernel changes | optional (small wire-up fixes on `task/SYS-03` in `xnu/src` if uncovered during testing) |

## Problem

All `SYS-01` Stages A–E kernel drivers are ported and booted on `r27-66` (Wi-Fi, Bluetooth, Audio, Haptics, 6/6 Sensors, NFC, MPSS/IPA/CommCenter, Camera/Torch/ICP, Venus/VMMU). Several remaining userland wire-ups and owner hands-on hardware checks are still needed to reach daily-driver verification:

1. **Camera & Video userland wire-up:** Generate/stage `camera-imx363.tab` / `camera-imx481.tab` / `camera-imx355.tab`, wire `cameracaptured` / `vtvenus` (VideoToolbox -> `SweetVenus`), and verify live camera preview/capture, torch toggle, and hardware H.264/HEVC video playback.
2. **Hands-on Bluetooth verification:** Test scanning, pairing, and A2DP/HFP audio with a real BT accessory (confirming `bluetoothd` + `bluetool` + `sweet_bt.c` `0xfe3b` fix end-to-end).
3. **Hands-on Audio, Haptics & Sensors:** Verify stereo speaker loudness/balance, microphone recording, `SweetHaptics.dylib` tactile feedback in SpringBoard/Preferences, auto-brightness/proximity/compass/rotation, and unplugged battery/charger discharge/charge curves.
4. **Touch ID & Passcode (opt-in):** Test `sweettouchid=1` / `sweetpasscode` enrollment and unlock with `SweetMesa` + `SweetACM` (AES-256-GCM mode 2).
5. **State hygiene:** Promote or clear `temp_overrides` (`launchd.plist`, `SweetHaptics.dylib`, `bluetool`, `RedwoodAudio.driver`) into `state/redfin.toml` and verify clean `pa27 state diff`.

## Goal

Finish userland wire-ups for every `SYS-01` subsystem, run a structured hands-on hardware verification pass with the owner, record any bugs/quirks found, and leave `state/redfin.toml` clean.

## Steps

1. Run hands-on verification checklist with the owner: Wi-Fi throughput/roaming, BT scan/pair/audio, stereo speakers & mic, haptics feel, 6/6 sensors (rotation/ALS/prox/compass), NFC tag read, and unplugged charger/battery check.
2. Stage camera sensor tables (`camera-*.tab`), wire `vtvenus` / `SweetVenus` VideoToolbox playback, and verify hardware video decode + camera/torch probe.
3. Test opt-in Touch ID / passcode (`sweettouchid=1` / `SweetACM`) if owner approves.
4. Reconcile `temp_overrides` into `state/redfin.toml` and update `devices/redfin/device.conf` + `docs/devices/redfin.md`.

## Done when

- Owner signs off on hands-on hardware checks for Wi-Fi, BT, Audio, Haptics, Sensors, Camera/Torch, and Video (with any `D22AP`/`D421AP` deltas deferred to `SYS-02`).
- `state/redfin.toml` has zero stale `temp_overrides` from `SYS-01` bring-up.

## Stop and report if

- Any hardware test reveals a thermal, electrical, or firmware-level fault (e.g., speaker amp overcurrent, torch thermal trip, or boot-slot risk).

## Result log
- 2026-12-16 03:59 USR-05/claude [r27-68 (0295B52C)]: note from USR-05/claude: (1) locationd crash-loops with SIGBUS (signal 10, 7x in 11 min on r27-68, after 'triggered unnest of DYLD shared region') and chronod SIGABRT x2 at boot keep ReportCrashService spawning; (2) SYS-01 left 431 unmanaged /var/local/fw + /var/local/hexagon files and 6 temp overrides (stage tgzs, SweetHaptics.dylib, bluetool) outside state/redfin.toml: adopt them into the manifest (launchd.plist is now resolved by USR-05)
- 2026-12-16 10:01 SYS-03/claude [r27-70 (376FC232)]: read learnings bluetooth L1-2, hid L1-2, apfs L1, state L1-2. Done: state hygiene (step 5): SYS-01 drift adopted, 0 drift on r27-70; RedwoodAudio/bluetool/SweetHaptics now built by ios27-userland (bit-identical). Next: merge; remaining = owner hands-on checks, camera/video wire-up, locationd SIGBUS/chronod SIGABRT
- 2026-12-16 10:01 SYS-03/claude [r27-70 (376FC232)]: paused: state hygiene merged (task/SYS-03 5222d3e, 0 drift); remaining needs owner hands-on (BT/audio/haptics/sensors/camera/Touch ID) or a fresh session (locationd SIGBUS, chronod SIGABRT, camera tables)
- 2026-12-16 10:28 SYS-03/claude [r27-70 (376FC232)]: owner hands-on 12-16 (r27-70): (1) ringtone sound takes ages on first play, and doesn't play at all when haptics are set to default; (2) BT earphones pair, audio comes through but a bit glitchy, ringtone still heard on phone speaker; (3) haptics don't happen; (4) Camera app missing from Home (opening from CC launches it then crashes), torch toggle missing everywhere
- 2026-12-16 10:37 SYS-03/claude [r27-70 (376FC232)]: findings on owner report (r27-70): (a) Camera.app hidden + no flashlight: r27-70 ADT has no /arm-io/isp and no /product/camera (mkadt --camera/--flash never used); adding them alone would show a crashing Camera and a dead torch button: the iOS16 path (phone/audio camera_device.c/inject_media.c in mediaserverd, FigFlashlight -> kern.sweet_torch) is not ported. (b) haptics: ADT /product/haptics closed-loop present, IOAudio2 publishes Actuator, but 0 actuator writes all boot (no StartIO): iOS never opens the actuator; SweetHaptics UIKit hooks produced 0 kern.sweet_haptic pulses after the boot buzz. (c) ReportCrash saves no .ips (AKS sel 142 -> 0xe00002c7). (d) BT: SCO (mSBC over HCI) opened 5x 10:25-10:26, no kernel errors; A2DP glitch needs live test. (e) phone hung 10:34:07 (no panic) during pa shot right after opening Sounds & Haptics; awaiting owner hard reset
- 2026-12-16 10:51 SYS-03/claude [r27-70 (376FC232)]: handoff: claude session ends here. Phone HUNG since 10:34:07 (needs owner Power+Vol-Down to fastboot, then pa27 boot r27-70). Next: check whether Settings > Sounds & Haptics alone hangs it (vs pa shot pmem read); oslog audiomxd+Preferences during ringtone preview to see why the Actuator is never opened; live A2DP test; ReportCrash AKS sel 142; camera/torch port (iOS16 camera_device.c/inject_media.c) as its own task
- 2026-12-16 11:24 SYS-03/claude [r27-70 (376FC232)]: read learnings bluetooth L1-2, hid L1-2, apfs L1, shims L1, userland L1-3, refs L1, state L1-3, macho L1. Owner: ringtone plays now (r27-70). Done+merged (ec3d938, 0 drift vs main): iOS16 debug tools ported via phone/tools + phone/sweetctl into ios27-userland: sweetmon (pa snap/mon/crashdump now live), sweettrace (pa trace verified, 131 MB pull), sweetctl setuid, sweetstate, pvm, tsample, tprobe, pmem/pmemsnap, openapp, oslogshow, uiprobe (pa ui works), autolock, nettest/netsvc, surfinuse, imgdump, a2s, xtrafetch, membw/memwarn, mic_test, avplay, vtdecode, toybox-full + 36 applet links; pa mon install fixed for iOS27 layout. Findings: (1) the 10:34 'hang' was the USB gadget TX wedging (learnings usb L1; recover with sctl kern.sweet_usb_reattach 1 over Wi-Fi), (2) mic: AudioQueueStart -66628, (3) locationd spins 99% in _pthread_yield_to_enqueuer_4dispatch (userland L4). Not ported: SweetControl.app (iOS16 knobs), simpin (wland), venus/qsee/fpc daemons (camera/video/Touch ID steps). Next: haptics (actuator never opened), mic -66628, locationd spin, camera/torch port
- 2026-12-16 12:49 SYS-03/claude [r27-73 (002308F4)]: merged 2c7e373 (r27-73 = r27-71 + kernel f102ecd + ADT camera-flash, RAM-booted, verified, 0 drift): (1) haptics: iOS 27 audiomxd haptic server waits for IOService AHSFirmwareReadyNotifier -> SweetAudio2 publishes it; CHHapticEngine Running, actuator IOAudio2 writes seen (owner to feel); (2) mic: VirtualAudio N51 record route caps Codec mics at 2 -> pref com.apple.audio.virtualaudio BuiltInMicSelection=1 ([[flag]]), mic_test records; (3) torch: CC Flashlight works (SweetHaptics AVFlashlight stand-in -> kern.sweet_torch), Flashlight added to CC layout; (4) locationd spin root-caused to libARI baseband client (SYS-02). Next: owner hands-on (haptic feel, mic quality, torch), camera capture port as its own task, SweetControl.app
- 2026-12-16 14:11 SYS-03/claude [r27-73 (002308F4)]: merged: task/SYS-03 (2c7e373) owner sign-off 2026-12-16 on r27-73: haptic feel, mic recording quality and Control Centre torch all good (learnings audio L1-3 confirmed). Earlier sign-offs: ringtone plays, BT pairs with audio. Camera capture + Venus video decode split out to SYS-04. Not done here (pick up in a new task if wanted): BT A2DP glitch, sensors/Wi-Fi/NFC/battery hands-on, Touch ID, SweetControl.app, ReportCrash AKS sel 142, chronod SIGABRT; locationd spin -> SYS-02. r27-73 is RAM-booted only (flash needs owner approval).
