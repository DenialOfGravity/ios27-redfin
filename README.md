<div align="center">

<img src="docs/assets/logo.svg" alt="ios27-redfin" width="440">

<h3>iOS 27.3 on the Google Pixel 5</h3>

[Status](#status) · [How it works](#how-it-works) · [Tasks](tasks/INDEX.md) · [Layout](#layout)

<img src="docs/assets/hero.webp" alt="iOS 27.3 on a Pixel 5: App Library, Home Screen and Control Centre" width="900">

</div>

Native port of iOS 27.3 (`24C69`) to the Google Pixel 5 (`redfin`), booting Apple's XNU kernel directly on the
Snapdragon 765G with custom drivers for the phone's hardware.

| | |
|---|---|
| **Device** | Google Pixel 5 (`redfin`) — Snapdragon 765G (SM7250), Adreno 620, 8 GB RAM |
| **iOS build** | iOS 27.3 (`24C69`), iPhone 11 Pro (`iPhone12,3` / `D421AP`) |
| **Kernel** | XNU `xnu-12377.121.6` + SM7250 port |
| **GPU** | HakiosMetal (Metal driver for Adreno 620 on Mesa 25.0.7) |

> [!WARNING]
> Work in progress, not a daily driver. No prebuilt images are provided; flashing the wrong partition can brick the
> phone or wipe your data.

<div align="center">
<img src="docs/assets/gallery.webp" alt="Settings, Clock and Touch ID settings on a Pixel 5" width="900">
</div>

## Status

As of 26 December 2026. Live work and priorities live in [tasks/INDEX.md](tasks/INDEX.md) and
[docs/devices/redfin.md](docs/devices/redfin.md).

### Working

| Subsystem | Details |
|---|---|
| **Boot & storage** | Boots from the Pixel's boot slot (and RAM-boot via `fastboot`), all 8 cores (AMP), R/W APFS rootfs, USB Ethernet |
| **UI & system apps** | Lock Screen, Home Screen, Control Centre, widgets, Settings, Safari, Photos, Maps, Notes, Clock, Calendar |
| **Display & touch** | 90 Hz OLED scanout, touchscreen, brightness slider, Auto-Brightness |
| **Graphics** | Hardware-accelerated Metal on Adreno 620, Liquid Glass, 3D wallpapers |
| **Wi-Fi** | WPA2 networks with automatic reconnect after reboot |
| **Cellular** | Physical SIM + PIN unlock, VoLTE and 3G voice calls, SMS, MMS, LTE mobile data |
| **Touch ID** | Rear fingerprint sensor enrollment/unlock and passcode |
| **Audio & haptics** | Stereo speakers, microphone, system haptics |
| **Sensors & flashlight** | Accelerometer, gyroscope, compass, barometer, proximity, ALS, Control Centre torch |
| **Power** | Charging, battery fuel gauge, auto-lock, CPU idle and AOSS system sleep |

### Partial

| Subsystem | Working | Missing / broken |
|---|---|---|
| **Apple Account & App Store** | Apple Account in Settings (with device list), App Store sign-in, search, and downloading/installing apps (`STDRDL` redownloads and free `STDQ` Get) via `sapd` + exec-time shim (no modified Apple binaries on disk) | iCloud sync/menus (requires FairPlay Absinthe/SEP); FairPlay decryption to launch downloaded App Store apps |
| **HEIC images** | Single-tile HEIC images (app icons, smaller artwork) decode via software VideoToolbox | Multi-tile `>512 px` HEIC grids (e.g. App Store screenshots) still distort in `AppleM2ScalerCSCDriver` ([USR-15](tasks/USR-15.md)) |
| **Bluetooth** | Pairing and A2DP audio playback | Audio was glitchy in the last hands-on test |
| **Camera** | Camera ISP/clocks/torch come up; test build detected sensors | Working preview and photo capture ([SYS-04](tasks/SYS-04.md)) |
| **Hardware video** | Venus driver up; H.264/HEVC hardware decode verified in test builds | Decoder plugin source in this repo; encoder verification ([SYS-04](tasks/SYS-04.md)) |
| **NFC** | ST54J controller probes and initializes over I2C | `nfcd` / CoreNFC tag reading in iOS ([SYS-06](tasks/SYS-06.md)) |
| **Location** | Wi-Fi positioning | Hardware GNSS/GPS via QMI_LOC ([TEL-04](tasks/TEL-04.md)) |

### Open work

- **Multi-tile HEIC decoding** for large screenshots and photos ([USR-15](tasks/USR-15.md))
- **Camera capture & Venus video decode userland** ([SYS-04](tasks/SYS-04.md))
- **Wi-Fi calling** ([TEL-07](tasks/TEL-07.md))
- **Standby battery life** — cutting Wi-Fi wakeups during AOSS sleep ([PWR-03](tasks/PWR-03.md), [PWR-24](tasks/PWR-24.md))
- **True Tone & Night Shift** ([DSP-20](tasks/DSP-20.md))
- **GPU stability, 4x MSAA, and Metal 3/4 gaps** ([GPU-47](tasks/GPU-47.md)–[GPU-55](tasks/GPU-55.md))
- **CoreAnimation frame pacing** with hardware presentation timestamps ([DSP-18](tasks/DSP-18.md))

## How it works

- **Boot shim (`shim/`):** Loaded by Android's bootloader in place of a Linux kernel; sets up clocks/DT/memory and
  jumps into XNU. Development builds boot from RAM so the flashed boot slot stays as a fallback.
- **Kernel (`xnu/src/`):** Apple's XNU with SM7250 hardware drivers and an iOS 27 compatibility layer. Diff against
  stock Apple source via `git diff xnu-12377.121.6-base -- xnu/src/`.
- **PAC stripping (`tools/`):** Snapdragon 765G (Cortex-A76/A55) has no ARMv8.3 Pointer Authentication, so `pacstrip`
  rewrites `arm64e` PAC instructions to `arm64` ahead of time and updates code signatures/HMACs.
- **Metal (`phone/hmetal/`):** HakiosMetal translates Apple AIR shaders to Adreno 620 `ir3` through Mesa 25.0.7.

More technical detail is in [docs/ios27-bringup.md](docs/ios27-bringup.md).

## Layout

| Path | Contents |
|---|---|
| [`xnu/`](xnu/README.md) | XNU kernel source and SM7250 drivers |
| [`shim/`](shim) | Boot shim and boot splash |
| [`phone/`](phone) | HakiosMetal, audio, Bluetooth, haptics, display/store shims, on-device tools |
| [`devices/redfin/`](devices/redfin) | Pixel 5 status (`device.conf`) and firmware pull scripts |
| [`installer/`](installer/README.md) | Local installer (Web UI + CLI) to package TWRP-flashable ZIPs from your own IPSW/firmware |
| [`tools/`](tools) | Rootfs builder, `pacstrip`, `pa27` phone automation, debug scripts |
| [`state/`](state/README.md) | Tracked device manifest (`redfin.toml`) |
| [`tasks/`](tasks/INDEX.md) | Active and completed task files |
| [`docs/`](docs/README.md) | Bring-up notes, [device status](docs/devices/redfin.md), [learnings](docs/learnings/INDEX.md) |

## What is not in this repo

No Apple files (IPSWs, shared caches, kernelcaches, CoreFP assets), no Google/Qualcomm firmware, and no device data.
You must supply your own iOS 27.3 `iPhone12,3` IPSW and firmware pulled from your own Pixel 5.

## Credits and licence

Built on [ios-redfin](https://github.com/DenialOfGravity/ios-redfin) (the iOS 16 Pixel 5 port), plus work from
HakiOS, ios-sweet, Project Relish and others — see [CREDITS.md](CREDITS.md).

Original code is [MIT](LICENSE). `xnu/src/` remains under APSL-2.0, and third-party components keep their own licences.

<sub>Not affiliated with Apple, Google or Qualcomm. iOS, iPhone, Liquid Glass and Touch ID are trademarks of Apple Inc.
Pixel is a trademark of Google LLC.</sub>
