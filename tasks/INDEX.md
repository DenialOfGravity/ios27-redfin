# ios27-redfin Bring-Up Roadmap

Target: **iOS 27.3 (`24C69`, `iPhone12,3` / `D421AP`)** on **Google Pixel 5 (`redfin`, SM7250 / Adreno 620)**
using **`xnu-12377.121.6`**.

| Phase | ID | Goal | Status |
| --- | --- | --- | --- |
| 0 | `PAC-01` | Build & verify `tools/pacstrip` (including Cortex-A76 `LDAPUR`/`LDAPR`→`LDAR`) + `fips26.py` against `24C69` OS rootfs and 81-subcache DSC | done |
| 1 | `KRN-01` | Linux/clang build of `xnu-12377.121.6` + iOS 27 ABI bridge (`8 GiB` shared region, non-signing Slide Info v5, `arm64e` exec, `pac-emul`/atomic emul in `sleh.c`, `spawnattr27`, `tb24`, syscalls, `ATTR_CMN_FULLPATH`) | done |
| 1 | `KRN-02` | Port Pixel 5 SM7250 core boot drivers (`sweet_early`, `SweetPlatformExpert`, `SweetCPU`, `sweet_ufs`, `sweet_hfs`, `sweet_usb`, `SweetAMFI`, `SweetKeyStore`, `SweetFramebuffer` fbcon) & boot 8-core SMP to PID 1 `launchd` + USB Ethernet + SSH | done |
| 1 | [`KRN-03`](KRN-03.md) | Enforce minimal Apple-file XNU diff hygiene and automated rebase audit against `xnu-12377.121.6-base` (`tools/xnu-diff-audit.py`) | done |
| 2 | `USR-01` | Build ~30 GiB `24C69` rootfs (`mkios27root-wsl.sh`, `d421ap` ADT with `exclaves-enabled=0`, `persona.kb`, `staged_system_apps` → `/Applications`), reach PID 1 `launchd` + SSH | done |
| 2 | [`FS-01`](FS-01.md) | Port HakiOS in-kernel R/W APFS VFS module (`fs/apfs/`) into `xnu/src/` for native Darwin 27 `/private/var` & rootfs semantics (keeping HFS+ fallback) | todo |
| 3 | [`USR-02`](USR-02.md) | Cherry-pick HakiOS & `sunfish-27` Darwin 27 userland, daemon, IOKit, and Metal/Arcturus Liquid Glass fixes | todo |
| 3 | [`KRN-04`](KRN-04.md) | Port remaining `ios-redfin` core platform, watchdog (`SweetWatchdog`), cpufreq/thermal, stall detector, and diagnostic/profiling kernel modules | todo |
| 3 | [`DSP-01`](DSP-01.md) | Port full `SweetFramebuffer` (`SwapEnd 0x6e0`, DS0/DS1, UBWC, HDR10), `SweetSurface` (usecount `+0x18`, v403), `SweetM2Scaler`, and `SweetHID` touch/buttons to reach `backboardd`/`SpringBoard` | todo |
| 3 | [`GPU-01`](GPU-01.md) | Port Adreno 620 kernel GPU stack (`SweetAccelerator`/`sweet_a6xx`/`gpool`/`llcc`) & update `HakiosMetal` to Mesa 26.2.5 / FAT `QuartzCore/default.metallib` / AIR 2.9 / iOS 27 Metal SPI for Liquid Glass | todo |
| 4 | `SYS-01` | Port remaining SM7250 hardware subsystems: Wi-Fi (`apple80211` 27.x), Audio (`tb24` + `audiomxd`), BT, Camera/Torch (`cameracaptured`), Venus, Passcode (`SweetACM` GCM), Touch ID (`SweetMesa` + `QSEECOM`), Cellular/SSR (`SweetABP`), Power/Charger/BCL, Haptics, Sensors/Motion, Location/GPS, NFC | todo |
