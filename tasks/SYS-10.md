# SYS-10: NamiOS — clean break from `ios-sweet`, modular multi-device architecture, and standalone Adreno Metal driver

| | |
|---|---|
| State | paused |
| Owner | SYS-10/antigravity |
| Branch | `task/SYS-10` (worktree `~/wt27/SYS-10`) |
| Priority | tier 3 of 4 |
| Value / complexity | 4/5 (establishes **NamiOS** as a modular, multi-device Qualcomm/Darwin OS with standalone `metal/` Adreno driver, clean `nami.*` sysctl hierarchy, and zero legacy `ios-sweet` dead weight) / 4/5 |
| Phone use | medium (staged verification boots after kernel/driver/userland transitions to ensure zero ABI, plist, sysctl, or installer regressions) |
| Owner needed | signed off (2026-12-26: **NamiOS** name, in-place repo reorganize + rename, structured top-level `nami.*` sysctls, coordinated per-phase cutover, Phase 1 approved) |
| Depends on | nothing (Phase 3 coordinates with `KRN-20` for `kernel.<cfg>.nami` and `RELEASE`) |
| Related | `KRN-20`, `GPU-47`, `GPU-48`, `GPU-49`, `GPU-50`, `GPU-51`, `AGT-09`, `INS-01` |
| Learnings | `build`, `tooling`, `userland`, `hmetal` |
| Visual check | no |
| Kernel changes | commits on `task/SYS-10` in `xnu/src` (staged; keep `python3 tools/xnu-diff-audit.py --check` green at every step) |

## Approved Design (Owner, 2026-12-26)

Full blueprint in [docs/namios-architecture.md](../docs/namios-architecture.md):
- **Brand / prefix:** **NamiOS** (`namios`, prefix `nami` / `Nami` / `NAMI`), reorganized and renamed in place from `ios27-redfin` (keeping `~/ios-redfin` untouched and preserving `CREDITS.md` attribution to `ios-sweet`, `ios-flame`, `ios-redfin`, `HakiOS`, `Project Relish`, and `Mesa`).
- **Sysctls:** Structured top-level **`nami.*`** (`nami.gpu.*`, `nami.display.*`, `nami.power.*`, `nami.sched.*`, `nami.ufs.*`, `nami.net.*`, `nami.cam.*`, `nami.audio.*`, `nami.debug.*`).
- **Cutover:** Coordinated cutover per phase, with a brief read-only `pa27` sysctl fallback during Phase 3 so the existing flashed fallback kernel stays inspectable until the owner flashes the first NamiOS boot-slot image.
- **Standalone Adreno Metal driver:** Break out `phone/hmetal/` → top-level **`metal/`** (`core/`, `include/`, `plugin/`, `transport/`, `compiler/`, `tests/`, `bench/`, `tools/`), preserving HakiOS + Mesa MIT attribution.

## Phases

1. **Phase 1 — Dead-code cleanup & standalone `metal/` breakout (this branch):**
   - Strip genuinely dead legacy code:
     - Remove `xnu/src/bsd/sweet_hfs/` (78 files) and `options SWEET_HFS` (iOS 27 runs natively on in-kernel R/W APFS; restores `bsd/conf/files` below 100-line audit target).
     - Remove dead `SweetMetal` / `SweetMetal2` (`sweetmtl=1|2`) paths in `SweetAccelerator.cpp` (defaulting native driver for any `sweetmtl != 0`), dead `m2shim` dispatcher (`m2shim.m`, `m2shim.plist`, `m2shim_test.c`), dead `build_metal2()` in `tools/agent/localbuild/build.sh`, and dead HakiOS upstream stubs (`upstream/src/iokit_transport.cpp`, `upstream/plugin/`).
     - Audit note: `bsd/dev/flame_wlan.c` + `bsd/dev/flame_sta.c` are **live** (`sweet_wlan.c` calls `flame_wlan_kern_*` directly for `en0`), so they stay intact for Phase 3 rename.
   - Promote `phone/hmetal/` → top-level `metal/` via pure `git mv` (`core/`, `include/`, `plugin/`, `transport/`, `compiler/`, `tests/`, `bench/`, `tools/`), update all repo build/agent/prof/docs/credits references, keep runtime bundle name `HakiosMetal.bundle` in Phase 1 so the flashed fallback kernel stays 100% compatible until Phase 3.
   - Verify: `tools/xnu-diff-audit.py --check`, `metal/` host tests (`a620` core + transport + e2e + env), `metal-mesa` / `hmetal-mesa` cross-build, `installer/` tests, and clean-config (`XNU_CLEAN=1`) RAM-booted kernel verification on device.
2. **Phase 2 — Portability scaffolding & device packs:** `devices/redfin/device.toml`, FDT-backed SoC address/IRQ tables (graduating `tools/soc-args.py`), board defaults shrinking the 42-flag boot cmdline, device-agnostic `installer/`, `CONFIG_NAMI_BRINGUP_DEBUG`.
3. **Phase 3 — XNU directory layout, `MASTER.arm64.nami.MacOSX`, `nami.*` sysctls & `Nami*` / `NamiMetal.bundle` cutover** (coordinated with `KRN-20`).
4. **Phase 4 — Bench/repo polish, owner boot-slot flash, drop transitional fallback, rename GitHub repo to `NamiOS`.**

## Done when (Phase 1)

- **verified (driver):**
  - `python3 tools/xnu-diff-audit.py --check` passes (`bsd/conf/files` < 100 lines, 0 `other` files, clean `git apply --check`).
  - `metal/` host test suite (`core` + `transport` + `e2e` + `hm_env_test`) and `hmetal-mesa` iOS arm64 build pass with 0 errors and unchanged `MESA_ID` stage-cache compatibility.
  - `installer/` and `tools/agent/` host tests pass.
  - Clean-config (`XNU_CLEAN=1`) kernel built from `task/SYS-10` (without `SWEET_HFS`) RAM-boots to `verified` state with clean uptime, working APFS root, Metal/Liquid Glass, Wi-Fi, display/touch.
- **verified (userland):**
  - Built `metal/` `HakiosMetal.bundle` (or unchanged ABI verification) and iOS subsystems remain healthy post-boot; `CREDITS.md` and `metal/LICENSE` / `metal/NOTICE` preserve accurate MIT attribution.

## Stop and report if

- Any live kernel or userland path depends on `SWEET_HFS` or `SweetMetal2` unexpectedly.
- `tools/xnu-diff-audit.py --check` shows broken patch application against `xnu-12377.121.6-base`.
- `MESA_ID` hash changes unexpectedly in a way that would invalidate `/var/local/hmetal/cache-seed`.

## Result log

- 2026-12-26: Created to plan and execute the clean break/decoupling from legacy `ios-sweet` (`SWEET` / `Sweet*` / `sweet_*` — currently 335 files, 469 `kern.sweet_*` sysctls, 26 `Sweet*` IOKit classes, and `MASTER.arm64.sweet.MacOSX`) while preserving accurate attribution in `CREDITS.md`.
- 2026-12-26: Owner approved **NamiOS** (`nami` / `Nami` / `NAMI`), in-place repo reorganize + rename, structured top-level `nami.*` sysctls, coordinated per-phase cutover, and Phase 1 kickoff. Blueprint written to `docs/namios-architecture.md`.
- 2026-12-26 16:32 SYS-10/antigravity [r27-sys09-2 (A052FEF6)]: NamiOS blueprint locked in docs/namios-architecture.md & tasks/SYS-10.md; read build L1-L4, hmetal L1-L26/L89-L95, state L1/L6, tooling L40/L45/L47/L63 / next: Phase 1 dead code removal (SWEET_HFS, SweetMetal2/m2shim, dead HakiOS stubs) and promote phone/hmetal -> metal/
- 2026-12-26: **Phase 1 complete & verified (driver + userland):** removed dead `xnu/src/bsd/sweet_hfs/` (78 files, `bsd/conf/files` 128 → 88 lines, `kernel.development.sweet.gz` 7.2 → 7.0 MB), retired `SweetMetal`/`SweetMetal2`/`m2shim`/`build_metal2`/dead HakiOS upstream stubs, promoted `phone/hmetal/` → standalone `metal/` (`core/`, `include/`, `plugin/`, `transport/`, `compiler/`, `tests/`, `bench/`, `tools/`). Verified `xnu-diff-audit.py --check` PASS, `metal-mesa` (`MESA=1`: 497 core + 18 transport + 249 e2e + `hm_env_test` pass, `cache-seed key ok: hm-stage-format 9 mesa 25.0.7+0e3dc9f0eacd`, `HakiosMetal` 9,836,624 B), `installer/` 15/15 + `tools/agent/test_*.py` pass, and clean-config RAM boot `r27-sys10-1` (`5BE4EE67`, `verified`, `panic 0, CRASH 0`, APFS root, 90 Hz display/Metal, Wi-Fi `en0` active). Ready for Phase 2.
- 2026-12-26 16:48 SYS-10/antigravity [r27-sys10-1 (5BE4EE67)]: Phase 1 merged into main (508cb480): locked NamiOS blueprint (docs/namios-architecture.md), removed dead SWEET_HFS (78 files, bsd/conf/files 128->88, kernel 7.2->7.0 MB) + SweetMetal2/m2shim/build_metal2/HakiOS stubs, promoted phone/hmetal -> standalone metal/. Verified (driver + userland): xnu-diff-audit PASS, metal-mesa 497+18+249+env tests + cache-seed key ok + 9836624 B bundle, installer 15/15 + agent tests pass, r27-sys10-1 (5BE4EE67) RAM-booted verified (panic 0, CRASH 0, APFS root, 90 Hz Metal/display, Wi-Fi en0 active; shorter look as Phase 2 iterates on top; left r27-sys10-1 running on phone, undo via pa27 boot r27-sys09-2) / next: Phase 2 (devices/redfin/device.toml, FDT SoC config, board defaults, device-agnostic installer)
- 2026-12-26: **Phase 2 complete & verified (driver + userland):** added declarative device pack `devices/redfin/device.toml`, `tools/gen-board.py` (`--check` + `--list`), `tools/soc-args.py --emit-toml`, generated `xnu/src/pexpert/pexpert/arm64/nami_board_gen.h`, wired `SWEET.h` + 15 Qualcomm kernel drivers to `NAMI_SOC_*` / `NAMI_*`, added `PE_parse_boot_argn` board-default boot-args fallback (`bootargs.c` + `nami_board.c`), gated `sweet_files`/`sweet_poke`/`sweet_pmem` behind `CONFIG_NAMI_BRINGUP_DEBUG` (off in `RELEASE`), and made `installer/catalog.py` device-pack driven (`DeviceProfile`, `minimal=True` cmdline, `NAMI_DEVICE`). Verified `gen-board --check`, `xnu-diff-audit --check` PASS, `installer/` 17/17 + agent tests pass, and clean-config RAM boot `r27-sys10-2` (`CBA65576`) with an **8-flag minimal cmdline** (`debug=12 serial=1 cpus=8 keepsyms=1 rd=ufsroot0 ufsroot=ios27 sweettouchid=1 sweetdsc=6`) reaching `verified` in 61 s (`panic 0, CRASH 0`, `kern.nami_board=redfin`, `kern.nami_soc=sm7250`, Metal/90 Hz display/Wi-Fi/BT/Audio/Venus/NFC/QMUX all live). Ready for Phase 3.
- 2026-12-26 17:01 SYS-10/antigravity [r27-sys10-2 (CBA65576)]: Phase 2 merged into main (2106ad9a): added declarative devices/redfin/device.toml, tools/gen-board.py (--check/--list), tools/soc-args.py --emit-toml, generated nami_board_gen.h, wired SWEET.h + 15 Qualcomm drivers to NAMI_SOC_*/NAMI_*, added PE_parse_boot_argn board-default boot-args fallback (bootargs.c + nami_board.c), gated sweet_files/sweet_poke/sweet_pmem behind CONFIG_NAMI_BRINGUP_DEBUG (off in RELEASE), and made installer/catalog.py device-pack driven. Verified (driver + userland): gen-board --check, xnu-diff-audit PASS, installer 17/17 + agent tests pass, r27-sys10-2 (CBA65576) RAM-booted verified in 61s with 8-flag minimal cmdline (panic 0, CRASH 0, kern.nami_board=redfin, Metal/90Hz/Wi-Fi/BT/Audio/Venus/NFC/QMUX all live; shorter look as Phase 3 iterates; left r27-sys10-2 running on phone, undo via pa27 boot r27-sys10-1) / next: Phase 3 (XNU nami/{core,qcom,periph,soc} layout, MASTER.arm64.nami.MacOSX, structured nami.* sysctls, Nami* IOKit + NamiMetal.bundle)
- 2026-12-26: **Phase 3A complete & verified (driver + userland):** reorganized 108 custom XNU sources into `bsd/dev/nami/{core,qcom,periph}/`, `osfmk/platform/nami/`, and `iokit/Kernel/arm/nami/` via pure `git mv`; switched XNU to `MACHINE_CONFIG=NAMI` (`MASTER.arm64.nami.MacOSX`, `pexpert/arm64/NAMI.h`, `kernel.<cfg>.nami`); updated `xnu-diff-audit.py`, `tools/agent/*`, `subsystems.toml`, and `installer/*` with `kernel.{development,release}.{nami,sweet}` discovery. Verified `gen-board --check`, `xnu-diff-audit --check` PASS, `installer/` 17/17 + agent tests pass, `kernel.development.nami.gz` (`8068af2b`, ISA check ok) RAM-booted `verified` as `r27-sys10-3` (`AE0905D9`, minimal 8-flag cmdline, `panic 0, CRASH 0`, Metal/90 Hz display/Wi-Fi/BT/Audio/Venus/NFC all live). Ready for Phase 3B (`nami.*` structured sysctls).
- 2026-12-26 17:14 SYS-10/antigravity [r27-sys10-3 (AE0905D9)]: Phase 3A merged into main (dee6301b): reorganized 108 custom XNU sources into bsd/dev/nami/{core,qcom,periph}/, osfmk/platform/nami/, iokit/Kernel/arm/nami/ via pure git mv; switched MACHINE_CONFIG=NAMI (MASTER.arm64.nami.MacOSX, NAMI.h, kernel.<cfg>.nami); updated xnu-diff-audit.py, tools/agent/*, subsystems.toml, and installer/* for kernel.{development,release}.{nami,sweet}. Verified (driver + userland): gen-board --check, xnu-diff-audit PASS, installer 17/17 + agent tests pass, kernel.development.nami.gz (8068af2b, ISA check ok) RAM-booted verified as r27-sys10-3 (AE0905D9, minimal 8-flag cmdline, panic 0, CRASH 0, Metal/90Hz/Wi-Fi/BT/Audio/Venus/NFC live; shorter look as Phase 3B iterates; left r27-sys10-3 running on phone, undo via pa27 boot r27-sys10-2) / next: Phase 3B (structured top-level nami.* sysctl hierarchy + brief read-only pa27 fallback)
- 2026-12-26: **Phase 3B complete & verified (driver + userland):** introduced top-level `SYSCTL_NODE(, OID_AUTO, nami, ...)` + 13 child subsystem nodes (`board`, `gpu`, `display`, `power`, `sched`, `ufs`, `usb`, `net`, `audio`, `cam`, `input`, `sec`, `debug`) in `bsd/dev/nami/core/nami_sysctl.{h,c}`; added `nami_sysctl_legacy_resolve()` in `bsd/kern/kern_newsysctl.c:name2oid()` (gated by `nami.debug.legacy_sysctl_alias`, default 1) so legacy `kern.sweet_*` and `kern.nami_*` lookups resolve cleanly to `nami.<subsys>.<leaf>` without duplicating OIDs in `kern.*`; migrated 544 custom sysctls across 60 kernel files plus `metal/`, `phone/`, and `tools/agent/` (`ctx.py`, `sweetstate.sh`, `pa`). Verified `gen-board --check`, `xnu-diff-audit --check` PASS, `installer/` 17/17 + agent tests + `metal/transport` `a620` 18/18 pass, and `kernel.development.nami.gz` (`ef41d595`, ISA ok) RAM-booted `verified` as `r27-sys10-4` (`B6273F90`, minimal 8-flag cmdline, `panic 0, CRASH 0`, native `nami.*` + `sctl -a nami.` tree walk + legacy `kern.sweet_*`/`kern.nami_*` alias parity + Wi-Fi/90 Hz display/Metal/Audio/Venus/NFC all live). Ready for Phase 3C (`Nami*` IOKit classes, `NamiMetal.bundle`, userland CLI/shims).
