# TEL-01: Live SIM/cellular data & registration (IPC Router bridge) + iPhone13,2 (D53gAP) device-ID migration with D421AP display curvature

| | |
|---|---|
| State | done |
| Owner | unassigned |
| Branch | `task/TEL-01` (worktree `~/wt27/TEL-01`) |
| Priority | tier 2 of 4 |
| Value / complexity | 5/5 (unlocks live SIM PIN/detection, carrier registration, cellular data/calls, and drops brittle dyld shared-cache baseband COW patches via native Qualcomm `Mav20` device ID while preserving Pixel 5's `39 pt` display curvature) / 4/5 |
| Phone use | heavy (live `CommCenter` IPC Router / QMI traffic, SIM registration, cellular data, and `D53gAP` visual/display checks via `pa27`) |
| Owner needed | yes (live SIM PIN unlock, carrier registration/data/call verification, and approval before any rootfs cutover if switching IPSW) |
| Depends on | SYS-02 |
| Related | SYS-01, SYS-02, SYS-04 |
| Learnings | `cellular`, `userland`, `display` |
| Visual check | yes (verify status bar cellular indicator/bars, corner curvature `39 pt`, and SpringBoard layout at `1125x2436` under `D53gAP`) |
| Kernel changes | commits on `task/TEL-01` in `xnu/src` (`sweet_qmux.c`, `SweetABP.cpp`, `sweet_abp.c`) + `tools/mkadt.py` / `tools/agent/mkimage.py` |

## Problem

After `SYS-02` (`r27-80`), MobileGestalt resolves `HasBaseband=true`, `BasebandClass=3`, `BasebandChipset=mav17`, `locationd`'s 87–99% `libARI` CPU spin is gone (`0.0%`), and `CommCenter` loads the Qualcomm QMI stack (`libBasebandManager.dylib`, `libBasebandCommandDriversQMI.dylib`, `libCommCenterMCommandDrivers.dylib`), reaches `kStarted`/`Engaged`, and opens `qmux1`, `qmux2`, and `refs` on `SweetABP` (`reads pending 8/8/1`). However, two issues remain:

1. **Zero QMI frames exchanged (`libmav_ipc_router_dynamic` protocol delta):** Unlike iOS 16's legacy `0x01`-framed QMUX (`QMI_CTL` first from host), iOS 27.3 `libBasebandManager.dylib` (`RouterIPCController::engage_sync()` -> `libmav_ipc_router_dynamic.dylib` `pci_shim`) opens `qmux1`/`qmux2`, posts 8 async `0x1800`-byte reads on each, and waits for Qualcomm IPC Router (`QRTR`) control traffic (`HELLO` / `NEW_SERVER`) from the modem before transmitting QMI requests (`CC wrote 0 fr/0 B` even as `libBasebandCommandDriversQMI.dylib` issues DMS `GetVersion` / `GetOperatingMode`).
2. **Device-ID trade-off (`iPhone12,3` `D421AP` + baseband spoofing vs `iPhone13,2` `D53gAP` + display spoofing):**
   - **Staying on `D421AP` (`iPhone12,3`) + spoofing baseband (`Mav17`):** keeps `1125x2436` and `39 pt` corner curvature natively with no rootfs rebuild, but permanently requires 4 per-build dyld shared-cache COW patches in `sweet_abp.c` (`_TelephonyRadiosGetRadio`, `_TelephonyRadiosGetRadioVendor`, `_TelephonyRadiosGetProduct`, `shouldBoot`, forcing `CS_DEBUGGED` on `CommCenter`/`locationd` and breaking on every iOS update), lacks a Qualcomm `.bbfw` (`ICE19.Release.bbfw` only), is LTE-only (`Mav17`), and exposes 3 rear cameras (phantom telephoto).
   - **Migrating to `D53gAP` (`iPhone13,2`, iPhone 12) + spoofing display curvature/canvas (`1125x2436`, `39 pt`):** gives **native** Qualcomm SDX55 (`Mav20`) baseband (`vendor=1` QMI, 5G NR UI, native `Mav20.Release.bbfw` for `SBB_REALBOOT`, zero dyld shared-cache COW patches, `CS_VALID=1 CS_DEBUGGED=0`) and **native dual rear cameras** (wide + ultrawide, matching Pixel 5). Render resolution is already decoupled in `SweetFramebuffer.cpp` (defaults to `1125x2436` unless `sweetfb_canvas=390` is set), and display corner curvature (`UIScreen._displayCornerRadius`) is a single static ADT property (`/product/display-corner-radius`, `39 pt` = `112.3 px` on Pixel 5's `1080w` panel vs `108 px` physical, compared to `D53gAP`'s `47.33 pt` = `131.1 px`), optionally paired with `artwork-device-subtype = 2436`.
   - **Recommended direction:** Spoofing 1–2 static ADT display properties on `D53gAP` is far cleaner and more maintainable than permanently COW-patching 4 dyld shared-cache functions on `D421AP` — and **both** paths share the exact same iOS 27.3 `libmav_ipc_router_dynamic` IPC Router bridge in `sweet_qmux.c`, which can be built and verified first on the existing rootfs.

## Goal

1. Implement the iOS 27.3 `libmav_ipc_router_dynamic` (Qualcomm IPC Router) bridge in `sweet_qmux.c` / `SweetABP.cpp` so `CommCenter` exchanges live QMI traffic with Pixel 5's SM7250 MPSS, reaching SIM detection/PIN unlock, carrier registration, status bar signal indicator, and working cellular data.
2. Evaluate and (if clean visually at `1125x2436` + `39 pt` corner curvature) migrate the target device ID from `iPhone12,3` (`D421AP`) to `iPhone13,2` (`D53gAP`) so baseband (`Mav20` SDX55) and dual-camera identity are native without dyld shared-cache COW patches, while preserving Pixel 5's `39 pt` display corner curvature and `1125x2436` render resolution via `tools/mkadt.py`.

## Steps

1. **Part 1 — IPC Router (`libmav_ipc_router_dynamic`) bridge on current `r27-80` rootfs (works for both `D421AP` and `D53gAP`):**
   - Disassemble `libmav_ipc_router_dynamic.dylib` (`pci_shim::handleRead`, `pci_shim::handle_transmit`, `controller_ios::init_routes`) from the iOS 27.3 DSC to confirm the exact wire header/control packets (`HELLO`, `NEW_SERVER`, `BYE`, data framing) expected on `qmux1` and `qmux2`.
   - Add an iOS 27 IPC Router framing mode in `xnu/src/bsd/dev/sweet_qmux.c` (mapping SM7250 MPSS QRTR servers/packets directly to `CommCenter`'s `qmux1`/`qmux2` IPC Router pipes).
   - Verify live on phone: `CommCenter` sends & receives DMS/NAS/UIM/WDS QMI frames, detects the SIM, prompts/accepts SIM PIN, registers on carrier, shows signal bars/RAT in SpringBoard status bar, and passes cellular data (`pdp_ip0` / `curl` over cellular).
2. **Part 2 — `iPhone13,2` (`D53gAP`) device-ID migration with `D421AP` display curvature (`39 pt`, `1125x2436`):**
   - Compare `D53gAP.adt` `/product` and `/baseband` nodes against `D421AP.adt` in `tools/mkadt.py`.
   - Prototype a `D53gAP` ADT keeping `SweetFramebuffer`'s `1125x2436` canvas (`canvas-width=1125`, `canvas-height=2436`) and overriding `/product/display-corner-radius` to `39 pt` (`<27000000 01000000>`) (and testing `artwork-device-subtype` `2436` vs `2532`) so corner curvature matches Pixel 5's physical `108 px` corners.
   - Verify whether `D53gAP` (`iPhone13,2`) runs cleanly with zero `sweet_abp.c` dyld COW patches (`CS_VALID=1`, `CS_DEBUGGED=0` on `CommCenter` and `locationd`), native `Mav20` baseband identity, and clean visual layout (`pa27 shot` with UBWC scanout off). If `D53gAP` introduces layout or IPSW regressions that outweigh the COW patch cost, document the exact blocker and keep `D421AP` + Part 1.
3. **Hands-on owner verification:** SIM PIN unlock, carrier registration, status-bar cellular bars/5G/LTE indicator, cellular data browsing, voice call/SMS smoke test, and visual check of corner curvature + SpringBoard layout.

## Done when

- **verified (userland):** `CommCenter` exchanges live QMI traffic over `SweetABP`/`sweet_qmux`, reaches SIM Ready + carrier registration, brings up `pdp_ip0` with a routable cellular IP, and SpringBoard displays cellular signal bars / carrier name.
- **verified (userland) + visual check:** Device-ID decision (`D53gAP` + `39 pt` / `1125x2436` ADT display overrides vs `D421AP` + COW patch) is settled with live evidence; if migrated to `D53gAP`, `CommCenter`/`locationd` run with zero dyld shared-cache patches and OLED screenshots confirm `39 pt` corner curvature and clean `1125x2436` layout.
- **human-verified:** Owner confirms live SIM registration, cellular data, and visual display curvature on the Pixel 5.

## Stop and report if

- `libmav_ipc_router_dynamic.dylib` requires an Apple-proprietary PCIe/MHI framing or out-of-band doorbell/MMIO path not expressible over `AppleBasebandPCIInterface` `qmux1`/`qmux2`.
- Migrating to `iPhone13,2` (`D53gAP`) requires rebuilding the live `sda20` rootfs (get explicit owner approval before modifying or replacing `sda20`).

## Result log
- 2026-12-17 00:11 TEL-01/antigravity [rtr-0007 (10A42217)]: Started TEL-01 worktree; read learnings cellular L1-L2, ios16/cellular L1-L5, userland L1-L6, display L1-L4 / next: inspect sweet_qmux.c/sweet_abp.c and disassemble libmav_ipc_router_dynamic.dylib
- 2026-12-17 01:04 TEL-01/antigravity [r27-84 (FFA23322)]: r27-84 (d9d00a7) verified (userland): patching QMuxPendingRequestLimitCount=50 on Mav17 unlocked live QMI on iOS 27.3 CommCenter (142 fr in / 147 out, 62 fwd / 62 modem resp / 5 ind, 17 router clients, 0 malformed/sendfail/bbresets, locationd 0% CPU); SIM detected and PIN-locked (UIM EF_IMSI 0x25) / next: verify status bar / SIM PIN prompt and evaluate D53gAP with 39pt display
- 2026-12-17 01:48 TEL-01/antigravity [r27-85 (BEF18867)]: r27-85 (09334d0) verified: dropped GetProduct=0x40 patch (keep native D421AP); CommCenter now runs in full cellular mode (44 QMI clients incl. VOICE) and Settings -> Cellular opens cleanly (verified userland). Diagnosed missing SIM unlock: live /dev/qrtr shows UIM Logical Slot 1 mapped to Physical Slot 2 (blank eSIM, 0 apps) with Physical Slot 1 (real SIM) INACTIVE, and DMS_GetOperatingMode=3 (OFFLINE, radio_if_list_len=0) with modem RFC 549_38_0.mbn missing. Next: owner approval to back up /var/local/fw/rmtfs, switch UIM logical 1 -> physical 1, and stage 549_38_0.mbn.
- 2026-12-17 01:59 TEL-01/antigravity [r27-85 (BEF18867)]: merged: live CommCenter QMI on qmux1/qmux2 (QMuxPendingRequestLimitCount=50, native D421AP TelephonyProduct, 44 QMI clients, Settings -> Cellular opens cleanly, verified userland on r27-85); owner confirmed keeping D421AP device ID; split kernel P1 SIM slot switch + modem RFC 549_38_0.mbn + live SIM unlock/registration into TEL-02
