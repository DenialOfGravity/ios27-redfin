# ios27-redfin

Experimental bare-metal port of **iOS 27.3 (`24C69`, iPhone 11 Pro `iPhone12,3` / `D421AP` userland)** to the
**Google Pixel 5 (`redfin`, Qualcomm SM7250 / Snapdragon 765G, Adreno 620, 8 GB RAM)**, built on Apple's
open-source **XNU (`xnu-12377.121.6`)** and our `ios-redfin` SM7250 driver stack.

> **Status:** Early bring-up (fresh repository seeded on `xnu-12377.121.6`). For the mature iOS 16.7.16
> Pixel 5 port, see [`DenialOfGravity/ios-redfin`](https://github.com/DenialOfGravity/ios-redfin).

## Architecture

- **Kernel (`xnu/src/`):** Apple `xnu-12377.121.6` (macOS 26 / Darwin 25–26, APSL-2.0) tagged at
  `xnu-12377.121.6-base`, plus the iOS 27 ABI bridge (`8 GiB` shared region, non-signing Slide Info v5,
  24 MHz timebase virtualization, 256-byte `posix_spawnattr` remap, EL0 PAC/atomic trap fallback for
  JSC JIT) and SM7250 hardware drivers ported from `ios-redfin`.
- **Non-PAC `arm64e` userland (`tools/pacstrip/`):** Pixel 5's Kryo 475 (Cortex-A76/A55, ARMv8.2-A) lacks
  hardware PAC (`FEAT_PAuth`) and `FEAT_LRCPC`. Offline 1:1 instruction rewriting (`pacstrip`) strips
  trapping PAC/LRCPC instructions from the OS rootfs and 81-subcache `dyld_shared_cache_arm64e` while
  recomputing CodeDirectory page hashes, paired with `fips26.py` for `corecrypto`'s FIPS POST HMAC.
- **Boot shim (`shim/`):** RAM-only `fastboot boot` shim (same safety model as `ios-redfin`: test images
  boot from RAM; the boot slot keeps a known-good fallback).
- **Graphics (`phone/hmetal/`):** `HakiosMetal` targeting Adreno 620 with Mesa 26.2.5 AIR 2.9 → NIR → ir3
  and Mach-O FAT `QuartzCore/default.metallib` support for Liquid Glass.

## Repository Layout

- `xnu/src/` — XNU kernel (`xnu-12377.121.6-base` + port commits)
- `shim/` — Pixel 5 RAM-boot shim
- `devices/redfin/` — SM7250 device status, SoC address registry, firmware/DT pull scripts
- `phone/` — On-device Metal driver, daemons, and utilities
- `tools/` — Rootfs builder, `pacstrip`, `mkadt.py`, `mkpayload.py`, `agent/` (`pa`, `ctx`, `state`), git hooks
- `state/` — Declarative phone state manifest (`state/README.md`)
- `tasks/` — Bring-up task tracker (`tasks/INDEX.md`)
- `docs/` — Architecture and bring-up documentation

## What Is Never In Git

No Apple software (IPSWs, DMGs, shared caches, ADTs, kernelcaches, translated shaders), no Google/Qualcomm
images or firmware, and no device-specific dumps, serials, IMEIs, Wi-Fi credentials, or Apple ID data are
committed here. You supply your own `iPhone12,3,iPhone12,5_27.3_24C69_Restore.ipsw` and extract firmware
from your own Pixel 5.

## Licence

Original code and scripts are under the [MIT License](LICENSE). `xnu/src/` modifies Apple's XNU and stays
under the **Apple Public Source License 2.0 (APSL-2.0)**. Third-party components keep their original
licences; see [CREDITS.md](CREDITS.md).
