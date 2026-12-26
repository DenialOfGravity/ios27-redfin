# Credits and licences

This repository's original code and scripts are under the [MIT License](LICENSE). `xnu/src/` modifies
Apple's XNU and remains under the **Apple Public Source License 2.0 (APSL-2.0)**. Components derived from
other projects keep their own licences as listed below.

Nothing from Apple's iOS, Google's images, or Qualcomm's firmware is included in this repository.

## Upstream & Reference Projects

- **Apple XNU** (Apple Inc., APSL-2.0): `xnu-12377.121.6` from
  <https://github.com/apple-oss-distributions/xnu>.
- **ios-redfin** (DenialOfGravity, <https://github.com/DenialOfGravity/ios-redfin>, MIT / APSL-2.0):
  Pixel 5 SM7250 hardware drivers, shim, tooling, `pa`/`ctx`/`state` agent workflow, `phone/fps/SweetFPS.m`, and the Adreno 620
  `phone/hmetal/` port (`NativeAdreno` `0x4147` transport, `phone/hmetal/redfin/NativeAdrenoABI.h`,
  modular `phone/hmetal/bench/plugin/` bundle, A620 `ChipInfo`/fixtures, and stage cache/YCbCr/rotation work).
- **ios-sweet** (dipa-studio, <https://github.com/dipa-studio/ios-sweet>, MIT) and **ios-flame**
  (NWylynko / Yofuness, <https://github.com/NWylynko/ios-flame>, MIT): foundational XNU-on-Qualcomm port,
  shim, `Sweet*` IOKit drivers, and Venus video stack.
- **HakiOS** (OOSEX GANG, <https://github.com/oosexgang/hakios-xnu-kernel>, MIT / APSL-2.0) and
  **Pixel 4a `sunfish-27`** (lopro104, <https://github.com/lopro104/hakios_kernel_google_sunfish> &
  <https://github.com/lopro104/hakios_device_google_sunfish>, MIT / APSL-2.0): `pacstrip.c`, `fips26.py`,
  in-kernel R/W APFS VFS module (`xnu/src/bsd/miscfs/apfs/`), `xnu/src/bsd/dev/sweet_exec_inject.c`
  (adapted from `kern.exec_inject` in `hakios-xnu-kernel`, APSL-2.0), `tools/mkapfs.py` (adapted from
  `tools/apfs/mkapfs.py`, MIT), `HakiosMetal` / `graphics/arcturus` (MIT)
  core (`phone/hmetal/upstream/`), AIR-to-NIR frontend (`phone/hmetal/mesa/air/`), Mesa ir3/Darwin patches
  (`phone/hmetal/mesa/*.patch`), iOS 27 Liquid Glass Metal SPI & reflection support
  (`phone/hmetal/bench/plugin/HMPlugin*.m`, adapted from `graphics/arcturus/runtime/ArcturusEngineCA.m`, MIT),
  Darwin 26/27 bring-up techniques (`root26-darwin.sh` launchd/plist/`/private/var` skeleton patterns),
  and the APSL-2.0 ObjC runtime shims in `phone/ios27-shims/`:
  - `phone/ios27-shims/sweet_backlight_shim.c` (adapted from `components/brightness/inject_backlight.c`, APSL-2.0)
  - `phone/ios27-shims/sweet_poster_shim.c` (adapted from `components/wallpaper/inject_poster.c`, APSL-2.0)
  - `phone/ios27-shims/sweet_cb_barrier.c` (adapted from `darwin/userland/cb_barrier.c`, APSL-2.0)
  - `phone/ios27-shims/sweet_mad_shim.c` (adapted from `components/apple-id/src/inject_mad.c`, APSL-2.0)
  - `phone/fps/heic_vt.c` (adapted from `darwin/userland/heic_vt.c`, CMPhoto `UseVTDecompression` interposer)
  (Note: no files are copied from `hakios_device_google_sunfish`, which has no root `LICENSE` file.)
- **libdeflate** (Eric Biggers & Google LLC, MIT) and **libzbitmap** (Corellium LLC / Ernesto A. Fernández,
  MIT): decompression libraries bundled inside `xnu/src/bsd/miscfs/apfs/`.
- **Project Relish / ios-guacamole** (coreycusick, <https://github.com/project-relish/ProjectRelish> &
  <https://github.com/coreycusick/ios-guacamole>, MIT / APSL-2.0): SM8150 `xnu-12377` + `Sweet*` iOS 27
  bridge design (`tb24`, `spawnattr27`, `pac-emul`, `swap27`, `hid-abi26`, `rename-swap-purgeable`, `cpemul-vfs`,
  `apple80211-scan27`, `passcode`, `cell1`), `tools/launchd-fips-noverify.py`, and `tools/ios27root/` plists.
- **Mesa / Freedreno / Turnip** (MIT): Mesa 25.0.7 NIR / ir3 shader compiler backend and Freedreno layout/ISA
  libraries used by `phone/hmetal/` for Adreno 620.
