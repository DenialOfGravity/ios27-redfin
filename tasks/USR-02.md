# USR-02: Cherry-pick HakiOS & sunfish-27 Darwin 27 userland, daemon, and Metal/Arcturus fixes

| | |
|---|---|
| State | todo |
| Owner | unassigned |
| Branch | `task/USR-02` (worktree `~/wt27/USR-02`) |
| Priority | tier 2 of 4 |
| Value / complexity | 4/5 (reuses proven Pixel 4a / HakiOS iOS 27 solutions instead of rediscovering quirks) / 3/5 |
| Phone use | light (targeted userland/daemon/Metal verification once `USR-01`/`DSP-01` reach SSH/SpringBoard) |
| Owner needed | no |
| Depends on | USR-01 |
| Related | PAC-01, DSP-01, GPU-01, SYS-01 |
| Learnings | `userland`, `launchd`, `gpu`, `hmetal`, `daemons` |
| Visual check | no (handoff GPU visual checks to `GPU-01`) |
| Kernel changes | minimal or none (targeted IOKit/daemon compatibility fixes only if needed) |

## Problem

`~/ref/hakios-xnu-kernel` (`common`) and `~/ref/hakios_device_google_sunfish` (`sunfish-27`, Pixel 4a SM7150 — our closest Qualcomm sibling with WCN3990, CS35L41 amps, IMX363/IMX355 cameras, and Adreno 618) are actively solving Darwin 27.2/27.3 userland, daemon, IOKit, and Liquid Glass / Metal SPI bugs. Staying on our own `xnu-12377` + `shim/` + `Sweet*` kernel stack does not mean we should ignore those upstream fixes — without a structured audit and cherry-pick pipeline, we risk spending weeks re-debugging solved iOS 27 quirks.

## Goal

Audit `~/ref/hakios-xnu-kernel` and `~/ref/hakios_device_google_sunfish` for high-ROI Darwin 27 userland, daemon, IOKit, and Metal/Liquid Glass fixes, document what applies to Pixel 5 (`24C69` / `D421AP`), and integrate the vetted cherry-picks cleanly (with `CREDITS.md` attribution) without adopting HakiOS's UEFI/loader stack.

## Steps

1. **Userland & daemon audit (`darwin/userland/`, `darwin/tools/`, `sunfish-27/ios27/`):**
   - Inspect HakiOS's Darwin 27 userland helpers (`inj26.sh`, `inject_setup.c`, `inject_bluetool.c`, `mkvarskel.py`, `pacstrip`/`fips26` updates, `install-ipa.sh`, `hakios-lsapps`, `hactivation` / `STOREFRONT=1`, `rc.jobs.*`) and compare against `USR-01`'s `24C69` rootfs.
   - Identify every `24C69` daemon crash/stall (`keybagd`, `launchd`, `installd`, `backboardd`, `SpringBoard`, `bluetoothd`, `audiomxd`, `cameracaptured`) that HakiOS/`sunfish-27` already solved.
2. **IOKit & subsystem quirk audit (`sunfish-27` + `drivers/iokit/`):**
   - Compare `sunfish-27`'s Darwin 27 fixes (e.g., publishing Bluetooth service early before modem boot, `MiniIOMobileFramebuffer` / `MiniIOSurface` iOS 27 property/selector deltas, `WakeLogger` / idle IRQ gating, `installd` ad-hoc IPA container registration) against `DSP-01` and `SYS-01` requirements.
3. **Metal / Liquid Glass delta audit (`graphics/arcturus/` + `sunfish-27` vs `ios-redfin` `HakiosMetal`):**
   - Compare HakiOS's Mesa 26.2.5 / AIR 2.9 / FAT `QuartzCore/default.metallib` / Liquid Glass work (and `graphics/arcturus/` runtime/compiler changes) against our mature Adreno 620 `HakiosMetal` stack in `~/ios-redfin`.
   - Produce a concise pick-list feeding directly into `GPU-01` (what to backport into our A620 `HakiosMetal` vs any `arcturus` components worth adopting).
4. **Integrate & attribute vetted cherry-picks:**
   - Port selected userland tools/tweaks/fixes into `ios27-redfin` on `task/USR-02` with clear attribution in `CREDITS.md`.
   - Verify on live `24C69` boot via `pa27` once `USR-01` reaches SSH.

## Done when

- Written cherry-pick audit table in the result log covering (a) userland/daemons, (b) IOKit/subsystems, and (c) Metal/Liquid Glass (`GPU-01` handoff).
- High-value userland/daemon cherry-picks integrated on `task/USR-02`, attributed in `CREDITS.md`, and verified on Pixel 5 (or explicitly scoped into `DSP-01`/`GPU-01`/`SYS-01`).

## Stop and report if

- A useful upstream change depends on `hakios-xnu-kernel`'s UEFI `loader.efi` conventions or breaks our `pa27` / `shim/` / `D421AP` setup.
- Any upstream file's license or provenance is unclear (never commit Apple/vendor blobs or unattributed `~/ref/` code).

## Result log

