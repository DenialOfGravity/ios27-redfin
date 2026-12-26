<div align="center">

<img src="docs/assets/logo.svg" alt="NamiOS" width="440">

<h3>NamiOS — Native iOS 27.3 on Qualcomm Snapdragon (Pixel 5 reference device)</h3>

[Status](#status) · [How it works](#how-it-works) · [Architecture](docs/namios-architecture.md) · [Tasks](tasks/INDEX.md) · [Layout](#layout)

<img src="docs/assets/hero.webp" alt="NamiOS (iOS 27.3) on a Pixel 5: App Library, Home Screen and Control Centre" width="900">

</div>

**NamiOS** is a modular, multi-device native port of iOS 27.3 (`24C69`) to Qualcomm Snapdragon hardware, using the
Google Pixel 5 (`redfin`) as its primary reference device. It boots Apple's XNU kernel (`MACHINE_CONFIG=NAMI`) directly
on the Snapdragon 765G with layered Qualcomm/peripheral drivers, a standalone Adreno Metal driver (`NamiMetal.bundle`),
and declarative per-device packs (`devices/<codename>/device.toml`).

| | |
|---|---|
| **Reference device** | Google Pixel 5 (`redfin`) — Snapdragon 765G (SM7250), Adreno 620, 8 GB RAM |
| **iOS build** | iOS 27.3 (`24C69`), iPhone 11 Pro (`iPhone12,3` / `D421AP`) |
| **Kernel** | XNU `xnu-12377.121.6` + NamiOS (`MACHINE_CONFIG=NAMI`, `nami.*` sysctls, `Nami*` IOKit) |
| **GPU** | **NamiMetal** (`metal/` → `NamiMetal.bundle`, standalone Adreno Metal driver on Mesa 25.0.7) |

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
| **Location** | Hardware GNSS/GPS (GPS, Galileo, GLONASS, BeiDou) and Wi-Fi positioning |
| **Power** | Charging, battery fuel gauge, auto-lock, CPU idle and AOSS system sleep |
| **HEIC images** | Single-tile and multi-tile (`>512 px`) HEIC decoding via software VideoToolbox and `AppleM2ScalerCSCDriver` |

### Partial

| Subsystem | Working | Missing / broken |
|---|---|---|
| **Apple Account & App Store** | Apple Account in Settings (with device list), App Store sign-in, search, downloading/installing apps (`STDRDL` redownloads and free `STDQ` Get), and running downloaded App Store apps (auto-decrypted and CodeDirectory re-hashed on-device) via `sapd` + exec-time shim (no modified Apple binaries on disk) | iCloud sync/menus (requires FairPlay Absinthe/SEP) |
| **Bluetooth** | Pairing and A2DP audio playback | Audio was glitchy in the last hands-on test |
| **Camera** | Camera ISP/clocks/torch come up; test build detected sensors | Working preview and photo capture ([SYS-04](tasks/SYS-04.md)) |
| **Hardware video** | Venus driver up; H.264/HEVC hardware decode verified in test builds | Decoder plugin source in this repo; encoder verification ([SYS-04](tasks/SYS-04.md)) |
| **NFC** | ST54J controller probes and initializes over I2C | `nfcd` / CoreNFC tag reading in iOS ([SYS-06](tasks/SYS-06.md)) |

### Open work

- **Camera capture & Venus video decode userland** ([SYS-04](tasks/SYS-04.md))
- **Wi-Fi calling** ([TEL-07](tasks/TEL-07.md))
- **Standby battery life** — cutting Wi-Fi wakeups during AOSS sleep ([PWR-03](tasks/PWR-03.md), [PWR-24](tasks/PWR-24.md))
- **True Tone & Night Shift** ([DSP-20](tasks/DSP-20.md))
- **GPU stability, 4x MSAA, and Metal 3/4 gaps** ([GPU-47](tasks/GPU-47.md)–[GPU-55](tasks/GPU-55.md))
- **CoreAnimation frame pacing** with hardware presentation timestamps ([DSP-18](tasks/DSP-18.md))

## How it works

- **Boot shim (`shim/`):** Loaded by Android's bootloader in place of a Linux kernel; sets up clocks/DT/memory and
  jumps into XNU. Development builds boot from RAM so the flashed boot slot stays as a fallback.
- **Kernel (`xnu/src/`):** Apple's XNU (`MACHINE_CONFIG=NAMI`) organized into `bsd/dev/nami/{core,qcom,periph}/`,
  `osfmk/platform/nami/`, and `iokit/Kernel/arm/nami/`, with board defaults generated from `devices/<dev>/device.toml`
  and a structured top-level `nami.*` sysctl tree. Diff against stock Apple source via
  `git diff xnu-12377.121.6-base -- xnu/src/`.
- **PAC stripping (`tools/`):** Snapdragon 765G (Cortex-A76/A55) has no ARMv8.3 Pointer Authentication, so `pacstrip`
  rewrites `arm64e` PAC instructions to `arm64` ahead of time and updates code signatures/HMACs.
- **Metal (`metal/`):** Standalone Adreno Metal driver (`NamiMetal.bundle`, forked from HakiOS, MIT) translating Apple
  AIR shaders to Adreno 620 `ir3` through Mesa 25.0.7.

More technical detail is in [docs/namios-architecture.md](docs/namios-architecture.md) and
[docs/ios27-bringup.md](docs/ios27-bringup.md).

## Layout

| Path | Contents |
|---|---|
| [`xnu/`](xnu/README.md) | XNU kernel source (`MACHINE_CONFIG=NAMI`) and layered `nami/{core,qcom,periph}` drivers |
| [`shim/`](shim) | Boot shim and boot splash |
| [`metal/`](metal/README.md) | Standalone Adreno Metal driver (`NamiMetal.bundle`: `core/`, `plugin/`, `compiler/`, `transport/`, `tests/`, `bench/`) |
| [`phone/`](phone) | Audio HAL, Bluetooth, `NamiHaptics.dylib`, `NamiFPS.dylib`, `namictl`, `namifpcd`, iOS 27 shims, on-device tools |
| [`devices/redfin/`](devices/redfin) | Declarative Pixel 5 device pack (`device.toml`, `device.conf`, firmware pull scripts) |
| [`installer/`](installer/README.md) | Device-pack-driven local installer (Web UI + CLI) to package TWRP-flashable ZIPs from your own IPSW/firmware |
| [`tools/`](tools) | Board header generator (`gen-board.py`), rootfs builder, `pacstrip`, `pa27` phone automation, debug scripts |
| [`state/`](state/README.md) | Tracked device manifest (`redfin.toml`) |
| [`tasks/`](tasks/INDEX.md) | Active tasks (`tasks/`) and archived completed tasks (`tasks/archive/`) |
| [`docs/`](docs/README.md) | [NamiOS architecture](docs/namios-architecture.md), bring-up notes, [device status](docs/devices/redfin.md), [learnings](docs/learnings/INDEX.md) |

## What is not in this repo

No Apple files (IPSWs, shared caches, kernelcaches, CoreFP assets), no Google/Qualcomm firmware, and no device data.
You must supply your own iOS 27.3 `iPhone12,3` IPSW and firmware pulled from your own Pixel 5.

## Credits and licence

Built on [ios-redfin](https://github.com/DenialOfGravity/ios-redfin) (the iOS 16 Pixel 5 port), plus work from
HakiOS, ios-sweet, Project Relish and others — see [CREDITS.md](CREDITS.md).

Original code is [MIT](LICENSE). `xnu/src/` remains under APSL-2.0, and third-party components keep their own licences.

<sub>Not affiliated with Apple, Google or Qualcomm. iOS, iPhone, Liquid Glass and Touch ID are trademarks of Apple Inc.
Pixel is a trademark of Google LLC.</sub>
