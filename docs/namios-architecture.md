# NamiOS Architecture & Modularity Blueprint (`SYS-10`)

**NamiOS** (`namios`, code prefix `nami` / `Nami` / `NAMI`) is the clean, modular multi-device Darwin/iOS 27+ bring-up platform evolved from `ios27-redfin` (Pixel 5 / SM7250).

The repository reorganizes and renames `ios27-redfin` in place (preserving full commit history, `xnu-12377.121.6-base` rebaseability, and `CREDITS.md` attribution to `ios-sweet`, `ios-flame`, `ios-redfin`, `HakiOS`, `Project Relish`, and `Mesa`). `~/ios-redfin` (iOS 16.7.16) remains untouched and separate.

## 1. Canonical Identity & Naming

| Layer | Legacy (`ios-sweet` / `ios27-redfin`) | **NamiOS** |
|---|---|---|
| **Project / Repo** | `ios27-redfin` | `NamiOS` (`namios`) |
| **XNU machine config** | `MACHINE_CONFIG=SWEET`, `MASTER.arm64.sweet.MacOSX`, `ARM64_BOARD_CONFIG_SWEET` | `MACHINE_CONFIG=NAMI`, `MASTER.arm64.nami.MacOSX` + layered guards (`CONFIG_NAMI` core, `CONFIG_NAMI_QCOM` SoC, `CONFIG_BOARD_<DEV>` board) |
| **Kernel binary** | `kernel.development.sweet` | `kernel.release.nami` / `kernel.development.nami` (coordinated with `KRN-20`) |
| **XNU driver tree** | Flat `bsd/dev/sweet_*` + `flame_*` + `redwood_*` | `xnu/src/bsd/dev/nami/{core,qcom,periph,soc}/`, `osfmk/platform/nami/`, `iokit/Kernel/arm/nami/` |
| **Sysctl namespace** | 469 flat `kern.sweet_*` | Structured top-level **`nami.*`** (`nami.gpu.*`, `nami.display.*`, `nami.power.*`, `nami.sched.*`, `nami.ufs.*`, `nami.net.*`, `nami.cam.*`, `nami.audio.*`, `nami.debug.*`) |
| **IOKit classes** | `SweetFramebuffer`, `SweetAccelerator`, `RedwoodWLAN`, … | `NamiFramebuffer`, `NamiAccelerator`, `NamiWLAN`, … *(stock Apple match names such as `IOAcceleratorES`, `IOMobileFramebuffer`, `AppleM2ScalerCSCDriver` stay untouched)* |
| **Adreno Metal driver** | `phone/hmetal/{upstream,bench/plugin,redfin,mesa}` | Top-level standalone **`metal/`** (`core/`, `plugin/`, `compiler/`, `transport/`, `tests/`, `bench/`, `tools/`) → **`NamiMetal.bundle`** *(MIT-attributed to HakiOS / OOSEX GANG & Mesa/Freedreno)* |
| **Userland CLI & shims** | `sweetctl`, `sweetfpcd`, `SweetFPS.dylib`, `SweetHaptics.dylib` | `namictl`, `namifpcd`, `NamiFPS.dylib`, `NamiHaptics.dylib`, `userland/shims/` |
| **Device packs** | Hardcoded across `SWEET.h`, `soc-args.py`, `installer/catalog.py`, `state/redfin.toml` | Self-contained `devices/<codename>/` (`device.toml`, board/FDT config, firmware & ADT manifests) |
| **Boot-args** | ~42 opt-in bitmask flags | Working subsystems default ON from board/DT config; boot-args reserved for overrides & debugging |

## 2. Four-Layer Portability Architecture

To allow porting NamiOS to additional Qualcomm Snapdragon / Adreno devices (`bramble`, `barbet`, `sunfish`, `flame`, `coral`, and non-Pixel SM7xxx/SM8xxx phones):

1. **Core Darwin / iOS Compat Layer (`core/`)** — SoC- and device-agnostic: non-PAC `arm64e` (`pacstrip`, `fips26`, `sleh.c` trap emulation, Slide Info v5), XNU-to-iOS-27 ABI bridge, R/W APFS, 24 MHz timebase virtualization, AMFI/KeyStore/ACM, Apple-facing IOKit facades backed by clean internal ops tables, and iOS 27 userland shims.
2. **Qualcomm SoC Family Drivers (`qcom/`)** — parameterized by ABL's live Linux FDT / SoC descriptor (graduating `tools/soc-args.py` from offline verification to build/boot input) rather than hardcoded SM7250 physical addresses and IRQs; per-SoC clock/OPP/topology tables live in `soc/<soc>/`.
3. **Reusable Board Peripherals (`periph/`)** — independent board IC drivers (`cs35l41`, `drv2624`, `st54j`, `fpc`, `sec_ts`, `tcs3701`, `pm7250b`, OLED panels) bound declaratively by each board.
4. **Declarative Device Packs (`devices/<codename>/`)** — single source of truth for kernel board config, boot shim memory map, ADT generation, `installer/`, and device bench state.

## 3. Cutover Policy

**Coordinated cutover per phase** for the new stack (synchronized kernel, Metal driver, userland, tooling, and installer per phase), with **one deliberate safety net** across the Phase 3 transition:
- Until the owner flashes the first NamiOS boot-slot image, the phone's flashed fallback (`state/redfin.toml [flashed]`) still runs a legacy `kern.sweet_*` / `HakiosMetal` kernel.
- Therefore:
  - Phase 1 promotes the source tree (`metal/`) and strips dead legacy code while preserving the runtime `HakiosMetal.bundle` path on-device.
  - Phase 3 switches `pa27` to `nami.*` first with a tiny read-only fallback (`nami.X` → `kern.sweet_X`) so a fallback boot into an older flashed kernel stays inspectable and recoverable; that fallback is deleted in one cleanup commit once the owner flashes the first NamiOS boot image.

## 4. Phased Execution Roadmap

### Phase 1 — Dead-Code Cleanup & Standalone `metal/` Breakout *(done — `508cb480`)*
- Strip genuinely dead legacy code:
  - Remove `xnu/src/bsd/sweet_hfs/` (78 files) and `options SWEET_HFS` (iOS 27 runs natively on in-kernel R/W APFS; brings `bsd/conf/files` back under the 100-line hygiene target).
  - Remove dead `SweetMetal` (`sweetmtl=1`) / `SweetMetal2` (`sweetmtl=2`) / `m2shim` dispatcher (`m2shim.m`, `m2shim.plist`, `m2shim_test.c`), dead `build_metal2()` in `tools/agent/localbuild/build.sh`, and dead HakiOS upstream stubs (`upstream/src/iokit_transport.cpp`, `upstream/plugin/`).
  - Keep `bsd/dev/flame_wlan.c` + `bsd/dev/flame_sta.c` (confirmed **live** — driven directly by `sweet_wlan.c` for `en0`); rename cleanly in Phase 3.
- Promote `phone/hmetal/` → top-level **`metal/`** (`core/`, `include/`, `plugin/`, `transport/`, `compiler/`, `tests/`, `bench/`, `tools/`) via pure `git mv` so `git log --follow` and active `GPU-47..55` branches rebase cleanly with zero unnecessary churn.
- Update `tools/agent/` (`localbuild/build.sh`, `track.py`, `ctx.py`, `subsystems.toml`, `prof/`, `re/`), `tools/mkios27root-wsl.sh`, `CREDITS.md`, and `README.md`.
- Verify: `tools/xnu-diff-audit.py --check`, `metal/` host tests (`a620` core + transport + e2e + env), `hmetal-mesa` / `metal-mesa` cross-build, `installer/` tests, and RAM-booted kernel verification on device.

### Phase 2 — Portability Scaffolding & Device Packs *(done — `2106ad9a`)*
- Introduce `devices/redfin/device.toml` (board descriptor, memory map, ADT/firmware manifest) and decouple `installer/catalog.py` / `installer/builder.py` from hardcoded `redfin` / `d421ap` constants.
- Graduate `tools/soc-args.py` FDT discovery into structured SoC/board config so Qualcomm drivers stop hardcoding SM7250 MMIO bases and IRQs.
- Graduate working hardware subsystems to board defaults, shrinking the canonical boot cmdline from ~42 flags to ~6 override/debug flags.
- Gate bring-up debug servers (`sweet_files.c`, `sweet_poke.c`, `sweet_pmem.c`, `sweet_mem.c`) behind `CONFIG_NAMI_BRINGUP_DEBUG`.

### Phase 3 — Namespace, XNU Layout, `nami.*` Sysctls & `NamiMetal.bundle` Cutover *(done — 3A `dee6301b`, 3B `45871e9a`, 3C `497b7f51`)*
- Reorganize `xnu/src/` into `bsd/dev/nami/{core,qcom,periph,soc}/`, `osfmk/platform/nami/`, and `iokit/Kernel/arm/nami/`, preserving `xnu-12377.121.6-base` rebaseability.
- Switch to `MACHINE_CONFIG=NAMI` / `MASTER.arm64.nami.MacOSX` (coordinated with `KRN-20` `RELEASE` switch) and update `tools/xnu-diff-audit.py` guard classifiers.
- Migrate sysctls to structured top-level **`nami.*`** (`nami.gpu.*`, `nami.display.*`, `nami.power.*`, …) with brief read-only fallback in `pa27`.
- Rename IOKit classes (`Nami*`), Metal bundle (`NamiMetal.bundle`, `NamiMetalDevice`), userland daemons/tools/shims (`namictl`, `namifpcd`, `NamiFPS.dylib`, `NamiHaptics.dylib`), and installer manifests in lockstep.

### Phase 4 — Polish, Owner Boot-Slot Flash & GitHub Rename *(local polish complete; boot-slot flash & GitHub rename await explicit owner confirmation)*
- Separate bench/lab harness files cleanly, archive closed tasks under `tasks/archive/`.
- Full end-to-end verification + owner flashes first NamiOS boot-slot image; drop transitional `pa27` fallback.
- Tag `archive/ios27-redfin-pre-namios` and rename GitHub repository `DenialOfGravity/ios27-redfin` → `DenialOfGravity/NamiOS`.
