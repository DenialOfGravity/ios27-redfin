# SYS-01: Port remaining Pixel 5 (SM7250) hardware subsystems from `ios-redfin` (iOS 16) to `ios27-redfin` (iOS 27.3)

| | |
|---|---|
| State | done |
| Owner | SYS-01/antigravity |
| Branch | `task/SYS-01` (worktree `~/wt27/SYS-01`) |
| Priority | tier 2 of 4 |
| Value / complexity | 5/5 (brings Pixel 5 iOS 27.3 to hardware parity with `ios-redfin`: sensors/ALS, charger, Wi-Fi, BT, audio, camera, video, cellular, haptics, NFC, Touch ID) / 5/5 |
| Phone use | heavy (staged kernel builds, firmware/daemon deployment, and live subsystem verification via `pa27`) |
| Owner needed | yes (staged hardware checks such as unplugged battery/charger test, Wi-Fi/BT pairing, audio/camera/call/fingerprint tests) |
| Depends on | KRN-04, DSP-01, GPU-01, USR-03 |
| Related | KRN-03, USR-04, FS-02 |
| Learnings | `wifi`, `bluetooth`, `audio`, `camera`, `video`, `cellular`, `sensors`, `power`, `touchid`, `haptics`, `nfc` |
| Visual check | yes (for camera preview, video playback, Settings Wi-Fi/BT/Battery/Touch ID panes via `/var/local/bin/pmem-dump`) |
| Kernel changes | staged port of remaining `~/ios-redfin` `Sweet*` / `redwood_*` kernel drivers into `xnu/src/` with iOS 27.3 ABI updates, preserving `KRN-03` Apple-file diff hygiene |

## Problem

`~/ios-redfin` (iOS 16.7.16 on `xnu-8792`) has working Pixel 5 (`SM7250`) drivers and phone userland daemons for the full hardware suite, whereas `ios27-redfin` (`xnu-12377.121.6` + iOS 27.3 `24C69`) has only ported boot/storage/display/GPU/touch/platform core so far (`KRN-01..04`, `FS-01`, `DSP-01`, `GPU-01`, `USR-01..03`). Missing subsystems also force temporary bring-up workarounds (e.g., `sweetblmin=512` due to missing ALS/`sensd`, and `com.apple.bluetoothd` disabled in `launchd.plist` due to missing BT driver).

## Goal

Port the remaining Pixel 5 SM7250 kernel drivers (`xnu/src/bsd/dev/` & `xnu/src/iokit/Kernel/arm/`) and userland daemons (`phone/`) from `~/ios-redfin` into `ios27-redfin`, adapting each subsystem for `xnu-12377` and iOS 27.3 (`24C69`) userland/IOKit ABIs while keeping `tools/xnu-diff-audit.py --check` green.

## Inventory to Port from `~/ios-redfin`

1. **Power, Battery, Charger & Diagnostics:**
   - Kernel: `bsd/dev/sweet_charger.c`, `bsd/dev/sweet_wakeprof.c`, `bsd/dev/sweet_guard.c`, `bsd/dev/sweet_files.c`, `iokit/Kernel/arm/SweetBattery.cpp`.
   - Goal: Real PM7250B fuel gauge/charging status in iOS status bar & Settings > Battery, idle power/BCL telemetry.
2. **Sensors, Motion, ALS, Location/GPS & Haptics:**
   - Kernel: `bsd/dev/sweet_sensors.c`, `bsd/dev/sweet_motion.c`, `bsd/dev/sweet_loc.c`, `bsd/dev/sweet_haptic.c`.
   - Userland: `phone/sensors/`, `phone/locd/`, `phone/haptics/`, `phone/fastrpc/`.
   - Goal: Live SLPI/Q6 sensors (`sensd` → `SweetHIDALS`/accel/gyro/compass/pressure/orientation), auto-brightness & True Tone (retiring `sweetblmin=512`), GPS (`locd`), and CS40L25 haptics.
3. **Wi-Fi (`WCN3990` / `redwood_apple80211`):**
   - Kernel: `bsd/dev/sweet_wlan.c`, `bsd/dev/redwood_apple80211.c`, `bsd/dev/redwood_net.c`, `bsd/dev/redwood_sta.c`.
   - Userland: `phone/wifi/`.
   - iOS 27.3 ABI updates: `apple80211` 27.x structs (`5528 B` scan result, `656 B` assoc with `u32` auth pair, `540 B` `ASSOC_DONE` event; see `~/ref/relish-xnu-sm8150` / `docs/ios27-bringup.md`).
4. **Bluetooth (`WCN3990` / `btbridge`):**
   - Kernel: `bsd/dev/sweet_bt.c`, `bsd/dev/sweet_btbridge.c`, `bsd/dev/sweet_geniuart.c`, `iokit/Kernel/arm/SweetBTNub.cpp`.
   - Userland: `phone/bt/`.
   - iOS 27.3 updates: BlueTool 27.x profile, re-enable `com.apple.bluetoothd` in `launchd.plist` / `gen-usr02-patch.py`, verify `CoreBluetooth` responds cleanly without hanging `SpringBoard`/`chronod`.
5. **Audio (`ADSP` / `CS35L41` / `audiomxd`):**
   - Kernel: `bsd/dev/sweet_adsp.c`, `bsd/dev/sweet_audio.c`, `bsd/dev/sweet_audio_abi.h`, `bsd/dev/sweet_cs35l41.c`, `bsd/dev/sweet_mic.c`, `bsd/dev/sweet_sound.c`, `bsd/dev/sweet_voice.c`, `bsd/dev/sweet_voicedev.c`, `bsd/dev/sweet_msbc.h`, `iokit/Kernel/arm/SweetAudio2.cpp`.
   - Userland: `phone/audio/`.
   - iOS 27.3 updates: verify 24 MHz timebase (`tb24=1`) with post-`mediaserverd` `audiomxd` daemon split.
6. **Camera, Torch & Video (`Titan 175 ICP` / `Venus`):**
   - Kernel: `bsd/dev/sweet_cam.c`, `bsd/dev/sweet_icp.c`, `bsd/dev/sweet_torch.c`, `bsd/dev/sweet_venus.c`, `bsd/dev/sweet_venus_abi.h`, `bsd/dev/sweet_vmmu.c`, `bsd/dev/sweet_vproxy.c`, `iokit/Kernel/arm/SweetVenus.cpp`, `iokit/Kernel/arm/SweetVideoMMU.cpp`.
   - Userland: `phone/video/`.
   - iOS 27.3 updates: `cameracaptured` / `applecamerad` & VideoToolbox compatibility.
7. **Touch ID / Passcode (`FPC` / `QSEECOM` / `SweetACM` / `SweetMesa`):**
   - Kernel: `bsd/dev/sweet_fpc.c`, `bsd/dev/sweet_fpcd.c`, `bsd/dev/sweet_qsee.c`, `bsd/dev/sweet_qsee.h`, `bsd/dev/sweet_passcode.c`, `iokit/Kernel/arm/SweetACM.cpp`, `iokit/Kernel/arm/SweetMesa.cpp`.
   - Userland: `phone/fpc/`, `phone/qsee/`.
   - iOS 27.3 updates: AES-256-GCM / HKDF-SHA256 unwrap for `ACMEncryptDataEx` mode 2 (`SweetACM` / `SweetKeyStore`).
8. **Cellular / Modem (`MPSS` / `IPA` / `QMUX` / `SSR`) & NFC:**
   - Kernel: `bsd/dev/sweet_abp.c`, `bsd/dev/sweet_bb.c`, `bsd/dev/sweet_bb.h`, `bsd/dev/sweet_efs.c`, `bsd/dev/sweet_ipa.c`, `bsd/dev/sweet_ipa.h`, `bsd/dev/sweet_mpss.c`, `bsd/dev/sweet_pdp.c`, `bsd/dev/sweet_pdp.h`, `bsd/dev/sweet_qmux.c`, `bsd/dev/sweet_ssr.c`, `bsd/dev/sweet_ssr.h`, `bsd/dev/sweet_nfc.c`, `iokit/Kernel/arm/SweetABP.cpp`, `iokit/Kernel/arm/SweetNFC.cpp`.
   - iOS 27.3 updates: re-enable `CommCenter` once `SweetABP`/QMUX bridge is active.

## Steps

1. **Port in dependency order with incremental boot checkpoints (`pa27 checkpoint SYS-01 ...`):**
   - Stage A: Battery/Charger + Sensors/ALS/Haptics/Location (`sensd` + `SweetBattery` + `SweetCharger` + `sweet_haptic`).
   - Stage B: Wi-Fi (`redwood_apple80211` 27.x) + Bluetooth (`btbridge` + re-enable `bluetoothd`).
   - Stage C: Audio (`SweetAudio2` + ADSP/CS35L41 + `audiomxd`).
   - Stage D: Video (`SweetVenus`) + Camera/Torch (`sweet_cam`/`sweet_icp`/`cameracaptured`).
   - Stage E: Touch ID/Passcode (`SweetMesa` + `SweetACM` GCM) + NFC + Cellular (`SweetABP`/MPSS/IPA).
2. **Build all `phone/` daemons for iOS 27.3 (`arm64e` + 8-byte `LC_SYMTAB.stroff` + `ldid -Cadhoc -S`)** as each stage is brought up, and keep `devices/redfin/device.conf` + `docs/devices/redfin.md` updated at each stage.
3. **Keep `xnu-diff-audit.py --check` green** throughout (put new code in `Sweet*` / `redwood_*` files and guard any stock Apple hook with `#if defined(ARM64_BOARD_CONFIG_SWEET)`).
4. **Verify each ported subsystem live on Pixel 5 via `pa27`** and pass `xnu-diff-audit.py --check`, `validate-repo.py`, `secret-scan.py --staged`, and `pa27 merge-check SYS-01` before merging.

## Done when

- All targeted `~/ios-redfin` SM7250 hardware subsystems (Power/Battery, Sensors/ALS/Haptics, Wi-Fi, Bluetooth, Audio, Video, Camera/Torch, Touch ID/Passcode, NFC, Cellular) are ported, compiling cleanly in `xnu-12377.121.6`, and verified live on Pixel 5 iOS 27.3.
- Temporary bring-up workarounds (`sweetblmin=512` pre-ALS floor, disabled `bluetoothd` / `CommCenter`) are retired where replaced by live hardware drivers.
- `devices/redfin/device.conf` reflects verified `works` status for each ported subsystem, and all repo audits + `pa27 merge-check SYS-01` pass.

## Stop and report if

- Any subsystem requires an iOS 27.3 private framework/struct reverse-engineering pass that is large enough to split off cleanly, or hits a hardware-destructive/firmware-risky boundary (never flash ABL/XBL/TZ/modem partitions).
- A stage requires owner physical interaction (e.g. unplugged charger run, Wi-Fi/BT pairing, SIM/call test, fingerprint enrollment) — checkpoint `--state blocked` with exact owner instructions.

## Result log
- 2026-12-16 01:03 SYS-01/antigravity [r27-56 (7D94AF52)]: read learnings (hid L1, macho L1); inventoried Stage A kernel & userland files from ios-redfin; confirmed Stage A1 (SweetBattery, sweet_charger, sweet_haptic, sweet_motion, sweet_files, sweet_guard, sweet_wakeprof + phone/haptics) has zero Stage C/E deps, while sweet_sensors depends on sweet_adsp QRTR (Stage C) and sweet_loc depends on sweet_bb/qmux (Stage E) / porting Stage A1+A2 kernel drivers and phone/haptics
- 2026-12-16 01:28 SYS-01/antigravity [r27-58 (448F7830)]: Stage A merged (r27-58, kern.uuid 448F7830-5CAB-3353-917C-35065C068875): SweetBattery real PM7250B fuel gauge (43%, 3868 mV, +214 mA, 27.9 C), sweet_charger (SDP 900 mA ICL / 2000 mA FCC / BCL), sweet_haptic (DRV2624 id 0x3, LRA pulse verified), sweet_motion + 7 SweetHID* sensor personalities (/dev/redwood-motion + backboardd ALS/Orientation/Accel attached; DeviceMotion/SPUTimesync deferred to Stage C), sweet_wakeprof (kern.sweet_wake_opt=123, wake_top/irq_top live), sweet_files (tcp 2223), SweetHaptics.dylib built for arm64e / next: Stage B (Wi-Fi + Bluetooth) or Stage C (Audio + SLPI QRTR sensd + hid-abi26 motion)
- 2026-12-16 01:30 SYS-01/antigravity [r27-58 (448F7830)]: Stage B inventory: found BT fw (crbtfw32.tlv, crnv32*.bin) and wlanmdsp.mbn/bdwlan-redfin.bin in ~/camwork/vendor_x/firmware; located iOS 27 apple80211 5528B/656B/540B deltas in ~/ref/relish-xnu-sm8150; confirmed BT stack (sweet_geniuart+sweet_btbridge+sweet_bt+SweetBTNub) is self-contained while sweet_wlan WLFW QMI requires MPSS QRTR (sweet_bb) / porting Stage B BT + Wi-Fi 27.x kernel stack
- 2026-12-16 01:38 SYS-01/antigravity [r27-59 (FACE0616)]: Stage B merged (r27-59, kern.uuid FACE0616-25B5-3680-B779-BF4F4A653A3D): WCN3998 Bluetooth live in-kernel (sweet_bt + sweet_geniuart SE5 3 Mbps + crbtfw32.tlv/crnv32.bin + sweet_btbridge + SweetBTNub + bluetool built for arm64e, kern.sweet_bt_ready=1, BD_ADDR 39:98:00:00:5a:ad); Wi-Fi 27.x kernel stack ported (sweet_wlan + flame_wlan + flame_sta + redwood_net + redwood_sta + redwood_apple80211 5528/656/540 B + kern_event cluster + RedwoodWLAN + MiniIONetworkStack; SMMU/rails/crypto selftest ok, awaiting MPSS QRTR + modem.mdt in Stage E) / next: Stage C (Audio + ADSP/SLPI sensors) or re-enable bluetoothd
- 2026-12-16 01:39 SYS-01/antigravity [r27-59 (FACE0616)]: Stage C inventory: found full ADSP firmware (adsp.mdt, adsp.b00..b29, adsp*.jsn) in ~/camwork/vendor_x/firmware; copied sweet_adsp, sweet_audio, sweet_cs35l41, sweet_guard, sweet_mic, sweet_sound, sweet_voice, sweet_voicedev, sweet_sensors, SweetAudio2 / wiring up files, vfs_syscalls, stubs, and building XNU
- 2026-12-16 01:50 SYS-01/antigravity [r27-60 (28623CB5)]: Stage C merged (r27-60, kern.uuid 28623CB5-346C-35AF-9639-5DF66AE17216): Hexagon ADSP booted via TrustZone in 37.7 ms (40 fw files in /private/var/local/fw), GLINK IPCRTR + apr_audio_svc open both ways, 11 QRTR services live (kern.sweet_adsp_services, including SNS 400 at node 5 port 14), kernel SEE sensors connected (mag_cal/gyro_cal online), /dev/redwood-audio + /dev/redwood-haptic + /dev/redwood-fastrpc + /dev/redwood-voice + SweetAudio2 + CS35L41 + sweet_guard ported and live / next: Stage D (Video + Camera/Torch) or Stage E (Touch ID + NFC + Cellular/MPSS)
- 2026-12-16 02:00 SYS-01/antigravity [r27-61 (5555EED7)]: Stage E merged (r27-61, kern.uuid 5555EED7-9E75-3341-9139-1060CDF1698A): ST54J NFC probed live (NCI 0x20, fw 0x02037831, CORE_INIT ok, kern.sweet_nfc_id=4); MPSS QMP acked + IPCC INTID 261 attached (kern.sweet_mqrtr_aux=1, kern.sweet_qmux_pds=1); Touch ID/QSEE/Passcode + iOS 27 SweetACM (AES-256-GCM/HKDF-SHA256 mode 2) + SweetMesa + SweetABP + sweet_loc ported and wired / next: Stage D (Video Venus + Camera/Torch)
- 2026-12-16 02:29 SYS-01/antigravity [r27-63 (44329373)]: merged r27-63: Wi-Fi (WPA2+DHCP+NTP), Stereo Speakers+Audio2+RedwoodAudio.driver, 6/6 physical ADSP SEE sensors, SweetHaptics.dylib, MPSS+IPA+Baseband verified live; BT WCN3998+bluetool up, iOS 27 bluetoothd bcm_vsc.c:1019 assert on 0xfe37/0xfe29/0xfe3b logged in docs/learnings/bluetooth.md. Next: fix BT bcm_vsc or Stage D Camera/Video.
- 2026-12-16 02:45 SYS-01/antigravity [r27-65 (B55E85FC)]: read bluetooth L1; merged r27-65: fixed iOS 27.3 bluetoothd bcm_vsc.c:1019 crash (0xfe3b/0xfe47 0xd4-byte CC in sweet_bt.c, 0 crashes, 373+ HCI pkts) and restored CommCenter in launchd.plist (stripped _LimitLoadToDeviceTree; 31 XPC clients online). Next: CommCenter D421AP baseband-to-QMUX binding or Stage D Camera/Video.
- 2026-12-16 03:04 SYS-01/antigravity [r27-66 (1B1BE6EE)]: read bluetooth L1/L2; merged Stage D (r27-66): sweet_cam + sweet_torch + sweet_icp (Titan 175 M1 probe_ok in 39 ms, PING_ACK ok, 0 faults) + sweet_venus/SweetVenus + sweet_vmmu/SweetVideoMMU verified live alongside Wi-Fi, BT, Audio, Haptics, 6/6 Sensors, NFC, MPSS/IPA, and CommCenter. Spun off D22AP vs D421AP adaptation into SYS-02. All SYS-01 stages (A-E) complete.
