<div align="center">

<img src="docs/assets/logo.svg" alt="ios27-redfin" width="440">

<h3>iOS 27.3 running natively on the Google Pixel 5</h3>

[Status](#status) · [Architecture](#architecture) · [Task tracker](tasks/INDEX.md) · [Repository index](#repository-index)

<img src="docs/assets/hero.webp" alt="iOS 27.3 on a Pixel 5: App Library, Home Screen and Control Centre" width="900">

</div>

**ios27-redfin** is an experimental bare-metal port of iOS 27.3 (`24C69`) to the Google Pixel 5 (`redfin`). It boots
Apple's open-source XNU kernel directly on the phone's Snapdragon 765G, with drivers written for its hardware. There is
no emulator, virtual machine or Android underneath.

| | |
|---|---|
| **Device** | Google Pixel 5 (`redfin`): Snapdragon 765G (SM7250), Adreno 620, 8 GB RAM |
| **System** | iOS 27.3 (`24C69`), iPhone 11 Pro build (`iPhone12,3`) |
| **Kernel** | XNU `xnu-12377.121.6` with the SM7250 port |
| **Graphics** | HakiosMetal, a Metal driver for Adreno built on Mesa's shader compiler |

> [!WARNING]
> This is a research project, not a daily-driver release. There are no prebuilt images, and flashing a phone can
> make it unusable or erase its data.

<div align="center">
<img src="docs/assets/gallery.webp" alt="Settings, the Clock app and Touch ID settings on a Pixel 5" width="900">
<br>
<sub>Real screenshots from the phone in a drawn Pixel 5 frame. The location and Wi-Fi name were removed.</sub>
</div>

## Status

Last reviewed on 25 December 2026. The [task tracker](tasks/INDEX.md) has current work and priorities.

### ✅ Working

| Area | What works |
|---|---|
| **System** | Boot from the phone's own boot slot, all 8 CPU cores, writable APFS storage, USB networking |
| **Interface** | Lock Screen, Home Screen, Control Centre, widgets and Apple apps such as Safari, Photos, Maps and Notes |
| **Display and touch** | 90 Hz, touch, brightness control and Auto-Brightness |
| **Graphics** | GPU-accelerated Metal, Liquid Glass and the 3D wallpaper |
| **Wi-Fi** | WPA2 networks, with automatic reconnection after a restart |
| **Cellular** | SIM PIN unlock, voice calls over LTE (VoLTE) and 3G, SMS and mobile data |
| **Touch ID** | Enrolment and unlock with the rear fingerprint sensor, plus passcode |
| **Audio and haptics** | Stereo speakers, microphone and system haptics |
| **Sensors and torch** | Live data from the accelerometer, gyroscope, compass, barometer, proximity and light sensors; flashlight in Control Centre |
| **Power** | Charging, battery level and health, auto-lock and system sleep |

### 🚧 Partial

| Area | Works today | Still missing |
|---|---|---|
| **Bluetooth** | Pairing and audio playback | Audio was glitchy in the last hands-on test |
| **Camera** | Camera hardware starts; iOS detected both cameras in a test build | Usable preview and photo capture ([SYS-04](tasks/SYS-04.md)) |
| **Hardware video** | iOS decodes H.264 and HEVC on the Pixel's video hardware | Decoder source in this repository; encoder check ([SYS-04](tasks/SYS-04.md)) |
| **NFC** | The controller starts and responds | Tag reading in iOS ([SYS-06](tasks/SYS-06.md)) |
| **Location** | Wi-Fi positioning | GPS ([TEL-04](tasks/TEL-04.md)) |

### 📋 To do

- **Apple Account sign-in**, which iCloud and the App Store depend on ([USR-13](tasks/USR-13.md))
- **Wi-Fi calling** ([TEL-07](tasks/TEL-07.md))
- **Longer standby** through fewer Wi-Fi wake-ups ([PWR-03](tasks/PWR-03.md), [PWR-24](tasks/PWR-24.md))
- **True Tone and Night Shift** ([DSP-20](tasks/DSP-20.md))
- **Smoother frame pacing** using per-frame display timestamps ([DSP-18](tasks/DSP-18.md))

## Architecture

- **Boot shim:** a small loader that Android's bootloader starts in place of a Linux kernel. It prepares the hardware
  and hands over to XNU. Test builds run from RAM, so the boot slot keeps a known-good image.
- **Kernel:** Apple's XNU plus drivers for the Pixel 5 and a compatibility layer for what iOS 27 expects from an
  iPhone. The port's changes can be compared with Apple's source at the `xnu-12377.121.6-base` tag.
- **Userland conversion:** the Pixel 5's CPU lacks the pointer authentication instructions used by iOS binaries.
  `pacstrip` rewrites them ahead of time and updates the affected code hashes.
- **Metal driver:** HakiosMetal translates Apple's compiled shaders to Adreno 620 machine code through Mesa.

See the [bring-up notes](docs/ios27-bringup.md) for the technical detail.

## Repository index

| Path | Contents |
|---|---|
| [`xnu/`](xnu/README.md) | XNU kernel source and the SM7250 port |
| [`shim/`](shim) | Boot shim and boot screen |
| [`phone/`](phone) | Metal driver, audio, Bluetooth, haptics and on-device tools |
| [`devices/redfin/`](devices/redfin) | Pixel 5 hardware description and firmware extraction scripts |
| [`installer/`](installer/README.md) | End-user installer (Web UI + CLI) to build TWRP-flashable ZIPs from your own proprietary files |
| [`tools/`](tools) | System image builder, `pacstrip`, debugging and automation |
| [`state/`](state/README.md) | Expected configuration of the test phone |
| [`tasks/`](tasks/INDEX.md) | Task tracker, with one file per task |
| [`docs/`](docs/README.md) | Bring-up notes, [device status](docs/devices/redfin.md) and [technical findings](docs/learnings/INDEX.md) |

## What is not included

This repository contains no iOS files, Google or Qualcomm firmware, or personal device data. You need your own copy of
the iOS 27.3 IPSW for `iPhone12,3` and firmware extracted from your own Pixel 5.

## Credits and licence

This project builds on [ios-redfin](https://github.com/DenialOfGravity/ios-redfin), the iOS 16 port for the same phone,
and on work from HakiOS, ios-sweet, Project Relish and others. [CREDITS.md](CREDITS.md) has the full list.

Original code is under the [MIT License](LICENSE). The kernel in `xnu/src/` remains under the Apple Public Source
License 2.0, and third-party components keep their own licences.

<sub>Not affiliated with or endorsed by Apple, Google or Qualcomm. iOS, iPhone, Liquid Glass and Touch ID are trademarks
of Apple Inc. Pixel is a trademark of Google LLC.</sub>
