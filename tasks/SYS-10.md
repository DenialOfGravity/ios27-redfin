# SYS-10: Clean break and decoupling from `ios-sweet` (identity, board config, namespaces, and architecture)

| | |
|---|---|
| State | todo |
| Owner | unassigned |
| Branch | `task/SYS-10` (worktree `~/wt27/SYS-10`) |
| Priority | tier 3 of 4 |
| Value / complexity | 3/5 (gives `ios27-redfin` a clean, self-contained identity and architecture decoupled from legacy `ios-sweet` / `SWEET` naming and assumptions after far outgrowing the original baseline across XNU 12377, AMP/CLPC, Adreno 620 Metal, cellular, Touch ID, audio/haptics, and iOS 27.3 userland) / 4/5 |
| Phone use | medium (staged verification boots after kernel/driver/userland identifier transitions to ensure zero ABI, plist, sysctl, or installer regressions) |
| Owner needed | yes (sign-off on target naming scheme — e.g. `redfin` / `sm7250` vs. a new codename — and on which stable ABIs/sysctls to migrate vs. alias) |
| Depends on | nothing (coordinate with `KRN-20` if changing `kernel.<cfg>.<machine>` filename and `tools/agent/localbuild/xnu.sh`) |
| Related | `KRN-20`, `AGT-09`, `INS-01` |
| Learnings | `build`, `tooling`, `userland` |
| Visual check | no |
| Kernel changes | commits on `task/SYS-10` in `xnu/src` (staged; keep `python3 tools/xnu-diff-audit.py --check` green at every step) |

## Problem

`ios27-redfin` originally grew out of `ios-redfin` (iOS 16.7) which in turn inherited its XNU machine config, driver naming, sysctl prefixes, and daemon names from `ios-sweet` (`SWEET` / `Sweet*` / `sweet_*`). Since then, this repository has diverged massively and progressed far beyond `ios-sweet`:
- Native `xnu-12377.121.6` (iOS 27.3 / `24C69`) port with R/W APFS, SM7250 AMP/CLPC scheduling, AOSS system sleep, full telephony/VoLTE/SMS/MMS, Touch ID, hardware GNSS, stereo ADSP audio/haptics, 90 Hz UBWC OLED scanout, Adreno 620 `HakiosMetal` (Liquid Glass, 3D wallpapers, packed shader archive), and App Store app decryption/execution.
- Yet `sweet` / `Sweet` / `SWEET` remains wired through the entire stack as if this were still an `ios-sweet` fork:
  - **335 tracked files** contain `sweet` in their path (`302` in `xnu/src`, `12` in `tools/agent`, `8` in `phone/sweetctl`, `4` in `phone/store`, `4` in `phone/ios27-shims`, `3` in `phone/tools`, `1` in `phone/haptics`, `1` in `phone/fps`).
  - **397 files** reference `ARM64_BOARD_CONFIG_SWEET` or `kern.sweet_*` (**469 distinct `kern.sweet_*` sysctls**).
  - **26 `Sweet*` IOKit classes** (`OSDefineMetaClassAndStructors(Sweet...)`), XNU machine config `MACHINE_CONFIG=SWEET` (`xnu/src/config/MASTER.arm64.sweet.MacOSX`, `kernel.development.sweet`), on-device binaries/daemons (`sweetctl`, `sweetlocd`, `sweetfpcd`, `SweetHaptics.dylib`, `SweetFPS.dylib`, `sweet_*_shim.dylib`), and log prefixes (`SWEET ...`, `SWEETLOG`).
  - `tools/xnu-diff-audit.py` and `xnu/README.md` encode `ARM64_BOARD_CONFIG_SWEET` / `Sweet*` / `sweet_*` as the hygiene/guard classification rules.

Carrying legacy `sweet` naming everywhere confuses contributors/users about what originates from `ios-sweet` vs. what is original `ios27-redfin` work, couples board-config/tooling assumptions to an obsolete upstream lineage, and makes multi-device or standalone SM7250/Pixel 5 architecture harder to reason about. At the same time, a naive global find-and-replace would cause huge unnecessary churn, break `pa27` tooling, break on-device launchd plists/binaries (`installer/`, `state/redfin.toml`), break `xnu-diff-audit.py` rebaseability, or erase proper upstream attribution.

## Goal

1. Define and execute a **clean, phased decoupling from `ios-sweet`** with owner sign-off on the new canonical identity/namespace, while **preserving full, accurate upstream attribution in `CREDITS.md` and `LICENSE`** for every component genuinely derived from `ios-sweet`, `ios-flame`, `ios-redfin`, `HakiOS`, `Project Relish`, and `Mesa`.
2. Separate **what should be cleanly migrated/re-architected** (board/machine config, new branding/namespaces, standalone docs, installer/packaging artifacts, dead `ios-sweet` compatibility shims/legacy code) from **what needs a deliberate transition/alias plan** (on-device binaries, `launchd` plists, `kern.*` sysctls used by `pa27` / `ctx27` / userland daemons, IOKit class names matched by userland drivers).
3. Keep `xnu/src/` cleanly rebaseable against `xnu-12377.121.6-base` (`python3 tools/xnu-diff-audit.py --check` passing at every phase) and leave the phone 100% bootable and working throughout.

## Steps

1. **Owner design decision (before touching code):**
   - Propose and confirm with the owner:
     - **Target canonical identifier(s):** e.g., machine/board config (`REDFIN` / `SM7250` or a dedicated project codename), sysctl prefix, kernel filename (`kernel.<cfg>.<name>`), IOKit driver prefix, and on-device tool/daemon naming.
     - **Scope boundary:** decide which layers to migrate now vs. phase over time (Phase 1: dead `ios-sweet` legacy cleanup + docs/branding + machine config; Phase 2: host tooling, installer, and userland daemons/shims; Phase 3: kernel sysctls / IOKit classes / `xnu/src/` file prefixes).
     - **Compatibility policy:** whether `pa27`/userland/installer support a short transition window (e.g. dual sysctl/filename lookup) or a clean flag-day cutover with a synchronized kernel + userland + installer release.
2. **Audit & strip genuine `ios-sweet` legacy dead code:**
   - Identify code, comments, config options, and build paths that exist only for historical `ios-sweet` hardware (e.g., non-SM7250 SoC stubs, unused `sweet_hfs` remnants if superseded by APFS, obsolete `ios-flame`/`ios-sweet` workarounds no longer needed on Pixel 5 iOS 27.3).
   - Remove dead legacy code first in small, boot-verified commits so we don't rename dead weight.
3. **Migrate XNU board/machine config & `xnu-diff-audit.py` hygiene rules:**
   - Replace `MACHINE_CONFIG=SWEET` / `MASTER.arm64.sweet.MacOSX` / `ARM64_BOARD_CONFIG_SWEET` with the chosen canonical config/macro (coordinated with `KRN-20` if switching to `RELEASE` at the same time).
   - Update `tools/xnu-diff-audit.py` guard classifier and `xnu/README.md` rules; verify `python3 tools/xnu-diff-audit.py --check` passes with 0 `other` files and clean `git apply --check` against `xnu-12377.121.6-base`.
4. **Migrate userland tools, shims, `pa27` tooling, and `installer/`:**
   - Update `phone/` daemons/tools/shims, `tools/ios27root/` plists, `tools/agent/` (`pa27`, `ctx27`, `mkimage.py`, `localbuild/`, `state.py`), `state/redfin.toml`, and `installer/` (`oss_pack.py`, `builder.py`, tests) to the new naming/ABI.
   - Verify all host test suites pass (`installer/tests/`, `tools/agent/test_*.py`, `phone/*/test*`).
5. **Migrate remaining kernel filenames, `Sweet*` IOKit classes, and `kern.sweet_*` sysctls (per approved scope):**
   - Execute cleanly in logically grouped commits (keeping stock Apple file diffs minimal and verifying every phase compiles and boots cleanly via `pa27 cycle`).
   - Update `README.md`, `AGENTS.md`, `docs/`, and `CREDITS.md` (keeping clear, honest historical credit to `ios-sweet` in `CREDITS.md` while documenting the standalone architecture).

## Done when

- **Owner sign-off:** Target naming/codename and phase scope explicitly approved by the owner.
- **verified (driver):**
  - Clean full build (`xnu`, `shim`, `userland`, `hmetal`, `installer`) passes with 0 legacy `sweet` build/config breakage; `python3 tools/xnu-diff-audit.py --check` and all host unit tests pass.
  - RAM-booted image reaches `verified` state with >=10 min clean uptime (`panic 0`, `CRASH 0`), working `pa27` / `ctx27` / `sctl` / `netlog`.
- **verified (userland):**
  - All working subsystems (display/touch, Metal/Liquid Glass, Wi-Fi, cellular, Touch ID, audio/haptics, sensors, GPS, App Store, iOS 27 shims) verified functional post-cutover, and `CREDITS.md` retains accurate upstream licensing/attribution.

## Stop and report if

- Any owner decision on naming/codename or ABI cutover strategy is missing — ask before renaming public/internal namespaces so we never rename twice.
- Renaming an IOKit class or sysctl breaks an unmodified Apple binary or private framework expectation (check `~/redfin27-work/dsc27/` strings before renaming any IOKit service name that Apple userland matches directly).
- `tools/xnu-diff-audit.py --check` shows broken patch application against `xnu-12377.121.6-base` or excessive stock-file churn.

## Result log

- 2026-12-26: Created to plan and execute the clean break/decoupling from legacy `ios-sweet` (`SWEET` / `Sweet*` / `sweet_*` — currently 335 files, 469 `kern.sweet_*` sysctls, 26 `Sweet*` IOKit classes, and `MASTER.arm64.sweet.MacOSX`) while preserving accurate attribution in `CREDITS.md`.
- 2026-12-26 16:32 SYS-10/antigravity [r27-sys09-2 (A052FEF6)]: NamiOS blueprint locked in docs/namios-architecture.md & tasks/SYS-10.md; read build L1-L4, hmetal L1-L26/L89-L95, state L1/L6, tooling L40/L45/L47/L63 / next: Phase 1 dead code removal (SWEET_HFS, SweetMetal2/m2shim, dead HakiOS stubs) and promote phone/hmetal -> metal/
