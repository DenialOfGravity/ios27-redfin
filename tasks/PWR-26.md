# PWR-26: Bring up USB-PD fast charging (PM7250B PDPHY 9V/18W) and Qi wireless charging (IDT P9382 / PM7250B DCIN)

| | |
|---|---|
| State | paused |
| Owner | unassigned |
| Branch | `task/PWR-26` (worktree `~/wt27/PWR-26`) |
| Priority | tier 3 of 4 |
| Value / complexity | 3/5 (upgrades charging from 5V/10W Type-C Rp3.0 to 9V/18W USB-PD and enables 5W/12W Qi wireless charging + `IsWireless` UI reporting) / 4/5 |
| Phone use | heavy (iterative RAM boots with real USB-PD charger and Qi charging pad, SPMI/I2C register probes, thermal/current/voltage monitoring) |
| Owner needed | yes (physically plugging a 9V/18W USB-PD charger and placing the Pixel 5 on a Qi wireless charging pad while watching thermals) |
| Depends on | nothing (`KRN-18` touches `bsd/dev/sweet_charger.c` BCL locking and `bsd/dev/sweet_spmi.c` init lock — coordinate before merging if `KRN-18` is active) |
| Related | KRN-18, PWR-01, PWR-25 |
| Learnings | `power`, `ios16/power` |
| Visual check | no |
| Kernel changes | commits on `task/PWR-26` in `xnu/src` (`bsd/dev/sweet_spmi.c`, `bsd/dev/sweet_charger.c`, `iokit/Kernel/arm/SweetBattery.cpp`, and new GENI SE9 I2C / PDPHY code) |

## Problem

On `main` (`9a0dd5a`), Pixel 5 charging (`xnu/src/bsd/dev/sweet_charger.c`) is limited to 5V USB charging (up to `2000 mA` ICL/FCC via Type-C Rp 3.0 A / DCP / CDP) and detects only `USBIN` (`0x1310` bit 4). Two Pixel 5 hardware charging capabilities are not yet brought up:

1. **PM7250B USB-PD PHY (`SID 2 0x1700`) 9V/18W fast charging:**
   - **Concrete read-only bug on `main` (`9a0dd5a`):** `xnu/src/bsd/dev/sweet_charger.c:1055-1056` (`sysctl_sweet_chg_state`) already tries to read PDPHY `PERPH_TYPE` (`0x1704`) and `PERPH_SUBTYPE` (`0x1705`) for `pdphy=%02x:%02x`, **but `xnu/src/bsd/dev/sweet_spmi.c:340-346` omits `peripheral == 0x17` from `sweet_spmi_read()`'s SID-2 allowlist**, so both reads silently fail (`-1`) and `kern.sweet_chg_state` always reports `pdphy=00:00`!
   - No USB-PD PHY IRQ, TX/RX message engine (`0x1740..0x17ff`), USB-PD 2.0/3.0 sink state machine (Source_Capabilities -> Request 9V/2A PDO -> PS_RDY), or PM7250B high-voltage `USBIN_ADAPTER_ALLOW_CFG` (`0x1360`) switching is implemented yet.

2. **Qi wireless charging (IDT/Renesas `P9382` — Pixel `p9221` driver family — feeding PM7250B `DCIN` `SID 2 0x1400`):**
   - Per `docs/learnings/ios16/power.md` L1 (verified from AOSP `lito-redfin-wcharger.dtsi` + `lito-redfin-usb.dtsi`), Pixel 5 uses an **IDT/Renesas `P9382`** (in the `p9221`/`p9382`/`p9412` register family) on **`qupv3_se9_i2c` address `0x3b`**, with TLMM `gpio99` (`QI_EN_L`, active-low), `gpio98` (`1V8_PG`), and `gpio100` (`INT`), feeding PM7250B **`DCIN` (`SID 2 0x1400`)** (and optional reverse wireless TX via PM8150 `gpio8` `ext_boost` + TLMM `gpio90` `7V rtx_extsw_en`).
   - `sweet_spmi.c:345` already allows reading PM7250B `DCIN` (`peripheral == 0x14`), **but**:
     - `sweet_charger.c:1197` (`sweet_power_external_refresh()`) only checks `USBIN_INT_RT_STS` (`0x1310` bit 4) and never checks `DCIN_INT_RT_STS` (`0x1410` bit 4 `DCIN_PLUGIN`).
     - `SweetBattery.cpp:255` hardcodes `AdapterDetails.IsWireless = kOSBooleanFalse`.
     - No `qupv3_se9_i2c` driver exists yet for `P9382` telemetry or EPP (9V/12W) negotiation.

> **Hardware safety rule:** Charger/PD/Qi writes control battery voltage/current and VBUS up to 9V–12V. Every write register must remain strictly allow-listed in `sweet_spmi.c:sp_write_ok[]`, gated behind conservative thermal/JEITA/die-temp derating, and verified read-only first before enabling writes.

## Goal

Bring up wireless charging and USB-PD fast charging in safe, independently testable stages:
- **Stage 0 (read-only telemetry fix):** Expose PM7250B PDPHY (`0x17`) and `DCIN` (`0x14`) status in `kern.sweet_chg_state`.
- **Stage 1 (5W Qi RX detection & reporting):** Detect autonomous 5W Qi wireless charging via `DCIN` (`0x1410`), report `ExternalConnected=true` + `AdapterDetails.IsWireless=true` to iOS, and keep `sweet_charger.c` JEITA/FV/thermal protection active.
- **Stage 2 (P9382 I2C EPP 12W Qi RX):** Bring up `qupv3_se9_i2c` (`0x3b`) for `P9382` chip ID, VRECT/VOUT/IOUT telemetry, and safe EPP negotiation.
- **Stage 3 (PM7250B USB-PD 9V/18W Sink):** Implement SPMI PDPHY (`0x1700`) RX/TX + USB-PD sink state machine (5V fallback + 9V/2A PDO) with strict thermal/BCL/JEITA derating.

## Steps

1. **Stage 0 — Offline read-only telemetry patch (`xnu/src/bsd/dev/sweet_spmi.c`, `sweet_charger.c`):**
   - Add `peripheral == 0x17` (PM7250B PDPHY, read-only) to `sweet_spmi_read()` (`sweet_spmi.c:340-346`) so `kern.sweet_chg_state` reports real `pdphy=%02x:%02x` instead of `00:00`.
   - Also read `DCIN_INT_RT_STS` (`0x1410`) and `DCIN_CURRENT_LIMIT_CFG` (`0x1470`) in `sysctl_sweet_chg_state` (`sweet_charger.c:1055-1090`) and append `dcin=%d` to the status line.
2. **Stage 1 — Autonomous 5W Qi RX detection (`sweet_charger.c`, `SweetBattery.cpp`):**
   - Check on device (owner places Pixel 5 on a Qi pad with USB unplugged, read via Wi-Fi SSH) whether ABL leaves TLMM `gpio99` (`QI_EN_L`) low so `0x1410` bit 4 (`DCIN_PLUGIN`) asserts and QG current (`0x48c2`) turns positive (charging).
   - Update `sweet_power_external_refresh()` (`sweet_charger.c:1197`) to report external power present on `(usbin & 0x10) || (dcin & 0x10)`, distinguish `USB` vs `Qi` in `sweet_charger_get_adapter()`, and set `AdapterDetails.IsWireless = kOSBooleanTrue` (`SweetBattery.cpp:255`) when powered via `DCIN` (without `USBIN`).
   - Verify iOS Lock Screen / Status Bar charging bolt + `SweetBattery` SOC/current/temperature tracking on a Qi pad without USB connected.
3. **Stage 2 — `P9382` I2C (`qupv3_se9_i2c`, `0x3b`) telemetry & EPP (optional 12W Qi):**
   - Reuse the GENI QUPv3 I2C pattern from `sweet_mic.c` (SE7) for `qupv3_se9_i2c` (checking GCC/TLMM clocks/pins from AOSP `lito-redfin-wcharger.dtsi`), read `P9382` chip ID + VRECT/VOUT/IOUT/die-temp, and gate any EPP power-profile / `DCIN` ICL (`0x1470`) increases behind thermal/JEITA limits and an opt-in sysctl (default off until soak-tested).
4. **Stage 3 — PM7250B USB-PD PHY (`SID 2 0x1700`) 9V/18W fast charging:**
   - Study Linux `drivers/usb/pd/qpnp-pdphy.c` + `drivers/usb/pd/policy_engine.c` + `smb5-lib.c` (PM7250B `0x1700` RX/TX registers, CC polarity `0x150b`, SPMI arbiter/PDC INTID 513 IRQ routing from `docs/learnings/power.md` L14).
   - Gate PD negotiation behind a tunable sysctl (`kern.sweet_usbpd`, default `0` during bring-up -> `1` only after soak verification), cap requested voltage at `9000 mV` / `2000 mA` (18 W max, matching Pixel 5 spec), respect `sweet_charger.c` JEITA / SMB die-temp / battery-temp / `thermalmonitord` `AppleChargeRateLimitIndex` limits, and verify clean hard-reset / 5V fallback on unplug or USB data enumeration (`ue0`).

## Done when

- **Stage 0–1 (minimum milestone):**
  - **verified (driver):** `kern.sweet_chg_state` reports real PM7250B `pdphy=` ID (not `00:00`) and live `dcin=` state; `python3 tools/xnu-diff-audit.py --check` passes.
  - **verified (userland) + human-verified:** Placing Pixel 5 on a Qi pad (USB unplugged) shows charging in iOS (`IsWireless=true`, positive QG charge current, battery percentage rises, temperatures normal).
- **Stage 2–3 (fast charging milestone):**
  - **verified (driver) + human-verified:** Plugging a USB-PD charger negotiates 9V PDO (`USB_IN` ADC ~9000 mV, ~15–18 W input, FCC ~2000–3000 mA within Pixel 5 JEITA/thermal bounds) and cleanly falls back to 5V on SDP/PC cable without disrupting `ue0` USB Ethernet.

## Stop and report if

- Battery temperature exceeds 42 °C, SMB5 die temperature triggers alert (`0x1607`/`0x1606`), or `VBAT` exceeds `4450 mV` (`FV_CFG 0x1070`) at any point during Qi or USB-PD testing — immediately drop back to 5V/500 mA and stop.
- Enabling PDPHY RX/TX interferes with USB-C `ue0` gadget role detection or `pa27` host connectivity.

## Result log
- 2026-12-26 12:27 PWR-26/antigravity [r27-staged-1 (F6541C6D)]: landed Stage 0 read-only PM7250B PDPHY (0x17) SPMI allowlist + DCIN 0x1410/0x1470 telemetry on main (1d91c32). verified (driver) on r27-staged-1: kern.sweet_chg_state reports real pdphy=02:68 dcin=0(0mA). Remaining: Stage 1-3 Qi wireless & USB-PD 9V/18W bring-up.
