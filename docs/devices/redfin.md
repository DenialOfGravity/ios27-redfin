# Google Pixel 5 (iOS 27.3) (redfin): status

Made by `tools/docs-gen.py redfin` from [devices/redfin/device.conf](../../devices/redfin/device.conf); edit that file, not this page.

| | |
|---|---|
| title | Google Pixel 5 (iOS 27.3) |
| vendor | Google |
| soc | sm7250 (lito, Snapdragon 765G, Adreno 620) |
| ios | iOS 27.3 (24C69, iPhone 11 Pro iPhone12,3 / D421AP userland) |
| kernel | xnu-12377.121.6 (APSL-2.0, tagged xnu-12377.121.6-base) |
| boot | RAM-only fastboot boot (shim + XNU payload) |
| firmware | devices/redfin/pull-firmware.sh (output fw-redfin/, git-ignored) |
| soc-args | devices/redfin/pull-soc.sh + tools/soc-args.py --check |
| work | tasks/INDEX.md |

## Subsystems

0 works, 0 partial, 13 missing (of 13).

| Subsystem | State | Notes |
|---|---|---|
| pacstrip | missing | offline arm64e->arm64 rewriter + fips26 HMAC update for 24C69 (Phase 0) |
| boot | missing | xnu-12377.121.6 cross-build + SM7250 early boot + shim handoff (Phase 1) |
| storage | missing | UFS + HFS+/APFS rootfs (~28-30 GiB) + 8 GiB shared region / Slide Info v5 (Phase 1-2) |
| userland | missing | PID 1 launchd + SSH + persona.kb + activation (Phase 2) |
| display | missing | SweetFramebuffer (SwapEnd 0x6e0) + SweetSurface (v403) + touch (Phase 3) |
| gpu | missing | HakiosMetal Mesa 26.2.5 / FAT default.metallib / AIR 2.9 / Liquid Glass on Adreno 620 (Phase 3) |
| audio | missing | 24 MHz timebase (tb24) + ADSP/CS35L41 + post-mediaserverd audiomxd (Phase 4) |
| wifi | missing | SweetWLAN / apple80211 27.x structs (5528 B scan / 656 B assoc / 540 B event) (Phase 4) |
| bluetooth | missing | WCN3990 btbridge + BlueTool 27.x profile (Phase 4) |
| camera | missing | SweetCam / Titan 175 ICP + cameracaptured/applecamerad (Phase 4) |
| video | missing | SweetVenus H.264/HEVC10 + VideoToolbox (Phase 4) |
| cellular | missing | SweetABP / QMI modem bridge (Phase 4) |
| touchid | missing | SweetMesa / QSEECOM / passcode ACM GCM unwrap (Phase 4) |
