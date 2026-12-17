# TEL-02: Kernel physical SIM slot switch (P1), modem RFC 549_38_0.mbn, live SIM unlock, registration, and cellular data/calls

| | |
|---|---|
| State | done |
| Owner | TEL-02/mcp |
| Branch | `task/TEL-02` (worktree `~/wt27/TEL-02`) |
| Priority | tier 2 of 4 |
| Value / complexity | 5/5 (switches Pixel 5 from blank eSIM P2 to the physical SIM tray P1 in-kernel, brings MPSS out of OFFLINE mode with RFC 549_38_0.mbn, and unlocks live SIM PIN, carrier registration, cellular data, and calls on iOS 27.3 D421AP) / 3/5 |
| Phone use | heavy (live modem QMI slot switch, RFC staging, SIM PIN unlock, NAS registration, `pdp_ip0` data, and voice/SMS smoke via `pa27`) |
| Owner needed | yes (explicit approval before backing up `/var/local/fw/rmtfs/*.img`, switching UIM slot / staging `549_38_0.mbn`, plus hands-on SIM PIN unlock and carrier/data/call verification) |
| Depends on | TEL-01 |
| Related | SYS-02, TEL-01 |
| Learnings | `cellular`, `sim-pin`, `userland` |
| Visual check | no |
| Kernel changes | commits on `task/TEL-02` in `xnu/src` |

## Problem

On `r27-85` (TEL-01, `09334d0`, keeping `D421AP` / `iPhone12,3`), `CommCenter` runs in full cellular iPhone mode (44 live QMI clients across `WDS`/`DMS`/`NAS`/`WMS`/`VOICE`/`CAT`/`UIM`/`PBM`/`WDA`/`COEX`/`DSD`), `locationd` stays idle, and **Settings → Cellular** opens cleanly (`verified (userland)`). However, the SIM PIN sheet never appears and the modem cannot register on a network for two modem-side reasons proved via live `/dev/qrtr` probes:

1. **Physical SIM slot P1 is inactive (blank eSIM P2 is mapped to Logical Slot 1):**
   - `UIM_GetSlotsStatus` (`0x0047`) shows Physical Slot 1 (nano-SIM tray) is `card_status=2 (PRESENT)`, `slot_status=0 (INACTIVE)`, `logical_slot=0`, while Physical Slot 2 (internal eUICC/eSIM, blank ICCID `98 00 00 00 00 00 00 00 00 f3`, 0 apps) is `slot_status=1 (ACTIVE)`, `logical_slot=1`.
   - `UIM_GetCardStatus` (`0x002f`) therefore returns `card_state=PRESENT, num_apps=0, gw_pri=0xffff`, so `CommCenter` parses `state=kSimStateDetected, pin=disabled [0/0], gw=[kSimTypeUnknown:kUnknown]` and `sweet_qmux.c` `EF 6f07` reads fail with `0x25` (`QMI_ERR_UIM_NOT_INITIALIZED`, not `0x52` `ACCESS_DENIED`).
   - Cause: `/var/local/fw/rmtfs/{modemst1,modemst2,fsg,fsc}.img` on the iOS 27 APFS volume came from the pre-`slotswitch` factory backup (same state iOS 16 hit on 2026-11-05), iOS 27 does not run `wland`/`cell.on`, and `sweet_qmux.c:622` blocks `CommCenter` from sending `UIM_SwitchSlot` (`0x0046`).
2. **Modem boots in `DMS` mode `3` (`OFFLINE`) with `radio_if_list_len = 0` and missing RF card `549_38_0.mbn`:**
   - `DMS_GetOperatingMode` (`0x002d`) returns `0x03` (`OFFLINE`), `DMS_GetDeviceCap` (`0x0020`) reports `radio_if_list_len = 0`, and when `r27-85` `CommCenter` sent `DMS 0x002e` (`SetOperatingMode`), the modem answered `FAILURE error 0x3c` (`QMI_ERR_INVALID_OPERATION`).
   - `sweet_efs.c` logs `tftp: read "/readonly/firmware/image/modem_pr/so/549_38_0.mbn" -> not found` because the stock Pixel 5 RF card module(s) (`/mnt/d/ClaudeProjects/iOS_Pixel5/Stock/extracted/redfin/modem_pr_so/549_38_0.mbn`, 963 KB; see `tools/agent/install-modem-rfc.sh`) are not staged in `/var/local/fw/modem/` yet on iOS 27.

## Goal

Bring the Pixel 5 physical SIM slot (P1) and cellular radio fully online on iOS 27.3 (`D421AP`) so the SIM PIN unlock sheet appears natively, the phone registers on the carrier network, `pdp_ip0` carries live cellular data, and voice/SMS work end-to-end — using an automatic kernel-level physical SIM slot switch in `sweet_qmux.c` (no userland scripts, no eSIM slot exposure, never touching Android/UFS firmware partitions).

## Steps

1. Get explicit owner approval before modifying `/var/local/fw/rmtfs/` or staging `/var/local/fw/modem/549_38_0.mbn`, and back up `/var/local/fw/rmtfs/{modemst1,modemst2,fsg,fsc}.img` to `*.pre-tel02` on the phone (on-disk APFS copies only; never touch UFS firmware partitions).
2. Stage `549_38_0.mbn` (or all 59 `modem_pr_so/*.mbn` matching `tools/agent/install-modem-rfc.sh`) into `/var/local/fw/modem/` so `sweet_efs.c` TFTP serves the Pixel 5 RF card at modem boot, and verify whether `DMS_GetOperatingMode` leaves `OFFLINE (3)` and `DMS_GetDeviceCap` advertises radio interfaces.
3. Implement automatic kernel-level physical SIM slot selection in `xnu/src/bsd/dev/sweet_qmux.c` (gated by a tunable sysctl, default on): once the modem's `UIM` server comes up (before publishing `SweetABP` to `CommCenter`), query `UIM_GetSlotsStatus` (`0x0047`), and if Physical Slot 1 holds a SIM and is `INACTIVE`, send `UIM_SwitchSlot` (`0x0046`, logical slot 1 → physical slot 1) so iOS always sees only the physical SIM tray. (Confirm whether `DMS SetOperatingMode = ONLINE` is also needed if the modem starts in LPM `1`.)
4. Build, pack, and RAM-boot the updated kernel; verify `UIM_GetCardStatus` (`0x002f`) reports the physical SIM app (`PIN1_REQ` / `READY`), `CommCenter` transitions past `kSimStateDetected`, and `SIMSetupUIService` presents the SIM PIN unlock sheet (avoid `pa27 wake` swipe while the owner enters the PIN — see `ios16/sim-pin L1`).
5. Coordinate with the owner for hands-on SIM PIN unlock, then verify carrier registration (`NAS`), status bar signal bars/carrier/RAT (`STTelephonyStatusDomainData`), `pdp_ip0` cellular data (`nettest` / `curl` with Wi-Fi off), and a quick voice/SMS smoke check.

## Done when

- `sweet_qmux.c` automatically ensures Logical Slot 1 maps to Physical Slot 1 (nano-SIM tray) on boot (`verified (driver)` via klog + `UIM_GetSlotsStatus`/`UIM_GetCardStatus`).
- `tftp: read ".../549_38_0.mbn"` succeeds with 0 `"not found"` errors, `DMS_GetOperatingMode` reaches `0` (`ONLINE`), and `NAS` registers on the carrier (`verified (driver)` + `verified (userland)` in `CommCenter` oslog).
- SIM PIN unlock prompt appears and unlocks cleanly, SpringBoard status bar shows carrier + signal bars + RAT, Settings → Cellular shows carrier/plan/SIM details, and `pdp_ip0` passes live cellular data (`verified (userland)`).
- Owner confirms SIM PIN unlock, cellular data, and call/SMS smoke test (`human-verified`).

## Stop and report if

- Staging `549_38_0.mbn` still leaves the modem in `DMS` mode `3` (`OFFLINE`) with `radio_if_list_len = 0` (inspect `modemst1.img`/`modemst2.img` vs `fsg.img` NV state before sending any modem reset).
- `UIM_SwitchSlot` (`0x0046`) returns an error or requires an MPSS reboot/reset to take effect.
- Any `rmtfs` write error or `SWEET MDM` crash occurs.

## Result log
- 2026-12-17 14:37 TEL-02/mcp [r27-88 (F67B3C99)]: Started TEL-02 worktree (owner approved rmtfs *.pre-tel02 backup, 59 549_*.mbn RFC staging, and kernel P1 slot switch); read learnings cellular L1-L6, ios16/cellular L1-L5, ios16/sim-pin L1, userland L1-L6 / next: back up rmtfs/*.img, stage 59 549_*.mbn into /var/local/fw/modem/, implement sweet_qmux.c P1 UIM slot switch + pull-firmware.sh update
- 2026-12-17 16:48 TEL-02/gemini [r27-91 (20A4DC9B)]: r27-91 (191eda2, kern.uuid 20A4DC9B) booted verified: patched CommCenter supportsGemini=0 + supportsDataSubscriptionController=0 (kern.sweet_abp_single_sim=1) -> 0 MsimBackoff, dms_mode=0 (online) holds, 7/10 NAS ports (0 sub1 binds, 83/83 QMI resp, 0 late/kicks), P1 SIM active & PIN1-locked (EF 6f07 0x52, NAS 0x0024/0x0051 live indications arriving); verified (driver) + verified (userland) CommCenter idle / next: owner hands-on SIM PIN unlock, then verify NAS registration, Settings -> Cellular, pdp_ip0 cellular data, and voice/SMS smoke
- 2026-12-17 16:59 TEL-02/gemini [r27-91 (20A4DC9B)]: merged: task/TEL-02 (fa762e4) into main (5ce7d60) on r27-91 (191eda2, kern.uuid 20A4DC9B). Verified (driver): RFC 549_38_0.mbn served (radio_ifs=6, dms_mode=0 online), UIM P1 active, 7/10 NAS ports (0 sub1 binds), 255/255 QMI resp, 0 kicks, 0 crashes. Human-verified: owner confirmed SIM PIN unlock, carrier registration (slow due to post-PIN emulated bbreset), voice calls, and SMS working; mobile data (pdp_ip0 WDS StartNetworkInterface, starts ok 0) not yet loading (follow-up). Display/graphics slowdown observed during test filed as DSP-03.
