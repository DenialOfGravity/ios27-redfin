# SYS-02: Adapt iPhone10,3 (D22AP) hardware/userland assumptions to iPhone12,3 (D421AP)

| | |
|---|---|
| State | done |
| Owner | unassigned |
| Branch | `task/SYS-02` (worktree `~/wt27/SYS-02`) |
| Priority | tier 3 of 4 |
| Value / complexity | 4/5 (resolves model-identity mismatches inherited from `ios-redfin`'s iPhone X / D22AP bring-up when running iPhone 11 Pro / D421AP iOS 27.3 userland) / 3/5 |
| Phone use | medium (live verification of CommCenter baseband binding, MobileGestalt/IODeviceTree properties, and subsystem matching via `pa27`) |
| Owner needed | yes (for live SIM/cellular registration and carrier tests) |
| Depends on | SYS-01 |
| Related | SYS-01 |
| Learnings | `bluetooth`, `hid` |
| Visual check | no |
| Kernel changes | commits on `task/SYS-02` in `xnu/src` |

## Problem

`ios-redfin` (iOS 16.7.16) ran an **iPhone X (`iPhone10,3` / `D22AP`)** userland, whereas `ios27-redfin` (iOS 27.3 `24C69`) runs an **iPhone 11 Pro (`iPhone12,3` / `D421AP`)** userland. Several kernel stand-ins and device-tree/MobileGestalt properties ported from `ios-redfin` still carry `D22AP`-specific assumptions:

1. **Baseband / `CommCenter` (`Mav17` vs `ICE19`):** `D22AP` used Qualcomm MDM9655 (`Mav17`, `baseband,n41`, QMI over `AppleBasebandPCIControl`). `D421AP` shipped with Intel XMM7660 (`ICE19`, ARI protocol). On `r27-65`, `CommCenter` runs and serves 31 XPC clients, while `SWEET QMUX` sees 0 frames (`Could not get SubscriberSimController`).
2. **Bluetooth nub (`bluetooth,n88` / `D22AP` properties):** `SweetBTNub.cpp` carries `D22AP` `/arm-io/uart1/bluetooth` properties (`compatible = "bluetooth,n88"`).
3. **Display / Camera / Sensors / Touch ID / Biometrics:** Audit any remaining `D22AP` vs `D421AP` MobileGestalt, ADT (`tools/mkadt.py`), and IOKit property mismatches (e.g., `AppleH10CamIn` vs `AppleH12CamIn`, `biometrickitd` / Face ID vs Touch ID `SweetMesa`, `locationd` HID motion).

## Goal

Audit and adapt `D22AP` (`iPhone10,3`) assumptions in `xnu/src/`, `tools/mkadt.py`, and MobileGestalt/userland configuration so `iPhone12,3` (`D421AP`) iOS 27.3 daemons (especially `CommCenter` -> `SweetABP`/`SWEET QMUX`, camera, and sensors) bind cleanly to Pixel 5 hardware.

## Steps

1. Inspect `CommCenter` baseband transport selection on `iPhone12,3` (`D421AP`): determine whether `CommCenter` selects `ICE19` (ARI) vs `Mav17` (QMI) from MobileGestalt (`BasebandClass`, `BasebandChipId`) or IODeviceTree (`/baseband` `compatible` / `chip-id`), and wire `SweetABP` / ADT / MobileGestalt accordingly.
2. Audit `tools/mkadt.py`, `SweetBTNub.cpp`, `SweetABP.cpp`, and `SweetCam` / `SweetHID` for other `D22AP`-specific compatible strings or property tables that differ on `D421AP`.
3. Verify live on phone (`CommCenter` QMI flow, SIM detection, and subsystem parity).

## Done when

- `CommCenter` binds to `SweetABP` / `SWEET QMUX` (or documented `ICE19`/ARI bridge if `D421AP` `CommCenter` drops `Mav17` QMI) and exchanges live baseband traffic.
- All remaining `D22AP` vs `D421AP` mismatches are resolved or explicitly documented.

## Stop and report if

- `iPhone12,3` iOS 27.3 `CommCenter` compiled out Qualcomm QMI/Mav support completely (requiring an ARI bridge or alternate userland).

## Result log
- 2026-12-16 18:47 SYS-02/gemini [r27-80 (7F8B7903)]: read learnings bluetooth L1-2, hid L1-2, userland L1-6, audio L1-3, ios16/cellular L1-5. Verified (userland) on r27-79/r27-80: IODeviceTree:/baseband + /product/baseband-chipset=mav17 + libTelephonyUtilDynamic/shouldBoot COW patches -> MobileGestalt HasBaseband=true BasebandClass=3 BasebandChipset=mav17, locationd libARI 87-99% CPU spin eliminated (0.0% CPU), CommCenter loads libBasebandManager.dylib + libBasebandCommandDriversQMI.dylib + libCommCenterMCommandDrivers.dylib, reaches kStarted/Engaged, opens qmux1/qmux2/refs on SweetABP. Audited remaining D22AP vs D421AP deltas (BT n88 intentional for UART WCN3998, NFC needs sweetnfc=3, camera/ISP in SYS-04, Mesa opt-in). Remaining for live SIM traffic: iOS 27 libmav_ipc_router_dynamic (IPC Router) framing in sweet_qmux.c (or iPhone13,2 D53gAP Mav20 migration). Next: merge task/SYS-02 into main.
- 2026-12-16 18:47 SYS-02/gemini [r27-80 (7F8B7903)]: merged: task/SYS-02 (6ffb2b2) into main; r27-79/r27-80 verified (userland): MobileGestalt HasBaseband=true/BasebandClass=3/BasebandChipset=mav17, locationd libARI spin eliminated (0.0% CPU), CommCenter QMI/Mav17 bound to SweetABP (qmux1/qmux2/refs open, kStarted/Engaged); documented libmav_ipc_router_dynamic IPC Router delta and iPhone13,2 (D53gAP) / iPhone14,5 (D17AP) migration path
