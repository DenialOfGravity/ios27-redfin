# SYS-06: Bring up iOS 27.3 `nfcd` and `NearField` userland tag reading on `sweet_nfc` (ST54J)

| | |
|---|---|
| State | paused |
| Owner | SYS-06/antigravity |
| Branch | `task/SYS-06` (worktree `~/wt27/SYS-06`) |
| Priority | tier 3 of 4 |
| Value / complexity | 4/5 (upgrades NFC in `devices/redfin/device.conf` from driver-only ST54J `CORE_INIT ok` to working iOS 27.3 userland NFC tag reading / CoreNFC) / 4/5 |
| Phone use | medium (`pa27 cycle`, `nfcd` `oslog` with `LogNCI`, physical NFC tag tap test) |
| Owner needed | yes (hands-on tap of a physical NFC tag against the Pixel 5 back coil) |
| Depends on | nothing (`sweet_nfc` + ST54J `CORE_INIT ok` already in `device.conf`) |
| Related | SYS-01, SYS-03 |
| Learnings | `userland` (`nfcd-372.6` prerequisites entry), `state` |
| Visual check | no |
| Kernel changes | likely (IOKit NFC user-client / NCI bridge + `has-applelpm` / PMU stubs on `task/SYS-06`) |

## Problem

`devices/redfin/device.conf` lists `nfc = works` at the **driver** level only (`sweet_nfc + SweetNFC`, ST54J probed over SE7 I2C, NCI `0x20`, fw `0x02037831`, `CORE_INIT ok`, `kern.sweet_nfc_id=4`).
There are **zero** iOS-side `nfcd` / `NearField` learnings or verified tag reads yet.

Full decompilation of iOS 27.3 `nfcd` (`nfcd-372.6`, 6,665 fns) and `NearField` (2,844 fns) under `~/redfin27-work/re/{nfcd,nearfield}/ANALYSIS.md` surfaced key prerequisites:
- `IODeviceTree:/product` property `"has-applelpm"` (`nfcd-all.c:64789`).
- Matching `"AppleDialogSPMIPMU"` (`nfcd-all.c:64717`), reading `IOPMUBootLPMFWSCC`, `IOPMUPrimary`, `IOPMUBootLPMCtrl`.
- Camera-active properties (`FrontCameraActive`, `BackCameraActive`, `BackTeleCameraActive`, `BackSuperWideCameraActive`).
- NFC controller IOServices from table `g_100278440[]` (`nfcd-all.c:61691`).
- Entitlements: `com.apple.private.stockholm.allow`, `com.apple.stockholm.kext.entitlement`, `iokit-user-client-class` (`AppleBasebandUserClient`, `ApplePPMUserClient`, `RootDomainUserClient`).
- Mach services: `com.apple.stockholm.services.{NFLocationService,NFRadioPowerSwitch,NFReportingService,NFRestoreService,NFStorageServer,NFTagProcessorService,NFUIService}`.

## Goal

Stand up the minimal IOKit/NCI contract that lets iOS 27.3 `nfcd` attach cleanly to `SweetNFC` (ST54J), stay running without crash loops, and read a physical NFC tag via CoreNFC / background tag reading.

## Steps

1. Dump `g_100278440[]` from `~/redfin27-work/mnt-sys/root/usr/libexec/nfcd` and trace the exact user-client selectors/NCI transport `nfcd` opens in `~/redfin27-work/re/nfcd/nfcd-all.c` (plus `NearField` XPC entry points in `nearfield-all.c`).
2. Check whether `nfcd` is currently running or disabled on the phone (`pa27 sh` / `launchd`), and capture its startup `oslog` with `LogNCI` enabled.
3. Implement any missing `SweetNFC` IOKit properties/user-client methods (or minimal non-SE stub so `nfcd` runs tag reading cleanly even without Apple's embedded Secure Element).
4. Verify `nfcd` reaches idle cleanly (`0` crash loops, `<1%` idle CPU) and ask the owner to tap a physical NFC tag (`OWNER ACTION`).

## Done when

- **verified (userland):** `nfcd` attaches to `SweetNFC` cleanly with NCI commands/responses flowing (`LogNCI` / `klog`), `0` crash loops, and CoreNFC / background tag reader sees a session.
- **human-verified:** Owner confirms tapping a physical NFC tag produces a readable tag detection on iOS.

## Stop and report if

- `nfcd` requires embedded Secure Element applet provisioning (do **not** attempt Apple Pay / Wallet SE emulation); scope cleanly to passive tag reading (CoreNFC / NDEF) and report SE limits honestly.

## Result log
- 2026-12-20 13:35 SYS-06/antigravity [r27-169 (E8A82F18)]: Read userland L20, state; decoded nfcd g_100278440[] (camera services, contradicted L20) and extracted/swept iOS 27.3 libNFC_HAL.dylib (186 fns, 0 failed, ~/redfin27-work/re/libnfc-hal/ANALYSIS.md). Found 4 new AppleStockholmControlUserClient selectors (9, 10, 11, 13); matching stays AppleStockholmControl + nfc,primary,gpio. Committed ddd743f handling sel 9/10 no-op, 11/12/13 unsupported. Next: once GPU-26 releases phone lease, check nfcd status/LogNCI and RAM-boot test.
- 2026-12-20 13:38 SYS-06/antigravity [r27-169 (E8A82F18)]: Built clean (10 s, ISA ok, 3c9cbcfb) -> builds/xnu/task_SYS-06-ddd743ff88/kernel.development.sweet.gz and queued in pa27 train (--allow-coexist). Waiting for GPU-26 perf lease release to boot/test.
- 2026-12-20 14:05 SYS-06/antigravity [rtr-0013 (8E173DD2)]: Rebased onto b373a19 (GPU-26 779ebd3) as 106bd5b, built clean (9 s, ISA ok, 95a3a70b), booted in train rtr-0013 (8E173DD2, panic 0, CRASH 0). Live test (kern.sweet_nfc_p1=1, fwif_fmt=0x2C5D10, reverted to 0 / 0x16C5D10): nfcd opened AppleStockholmControl + com.apple.uart.stockholm, called sel 13 PowerToggle(15000) -> kIOReturnUnsupported fallback to Power(0/1)+DeviceWake(0/1), and NFRestoreService completed HDLL GET_SESSION_STATE/GET_VERSION/CHECK_INTEGRITY before unanswered frame [00 08 a2 00 40 00 80 1f 20 00 1f 15]. Next: handle HDLL 0xa2 (or check fwif_fmt 0x16C5D10) and test passive tag read + owner tap.
- 2026-12-20 14:14 SYS-06/antigravity [rtr-0014 (FE81868B)]: Implemented HDLL 0xa2 READ in sweet_nfc.c (verified via libNFC_Comet 0x2cddaf1b4, 2023677173); verified live on rtr-0014 with default fwif_fmt=0x16C5D10 (kern.sweet_nfc_p1=1, reverted to 0): 0xa2 answered OK, NFRestoreService advanced to 0xc0 WRITE (0x00e4, 0x00e2, then 0x0226 = 550 B exceeding 516 B gw_dl_buf) and 0xa7. Next: widen gw_dl_buf to 1028 B + handle 0xa7 to complete download sequence.
- 2026-12-20 14:22 SYS-06/antigravity [rtr-0015 (02CCE120)]: Widened gw_dl_buf to 1028 B and answered HDLL 0xa7 status 00 (e2541c7); verified live on rtr-0015 (kern.sweet_nfc_p1=1, reverted to 0): NFRestoreService completed all 0x0226/0x0206 WRITE frames + CHECK_INTEGRITY + 0xa7 + final GET_VERSION/CHECK_INTEGRITY and closed com.apple.uart.stockholm cleanly (host pkts 6, sent up 92, failed 0). Next: check nfcd NCI reader-mode reopen + physical tag tap (OWNER ACTION).
- 2026-12-20 14:53 SYS-06/antigravity [rtr-0018 (C2BA1911)]: Paused after rtr-0018 (task/SYS-06@a4af24d, unmerged on main): sel 13 PowerToggle, CFG_N=32 + mirror all SET_CONFIG ids, and 0x2102 RF_GET_LISTEN_MODE_ROUTING echoing saved 0x2101 payload passed ReInit #1, _NFDriverValidateEEPROM, routing (110 B), 2f 14, and NFDriverSetExpressConfig (kern.sweet_nfc_persona reached 0f14:16 crc on). Remaining blocker: nfcd[401/427] exits signal 11 (pc 0x1a0a05000, lr 0x2e1e80914, EXC_RESOURCE 8 MB HWM) right after 2f 14. Reverted kern.sweet_nfc_p1 to 0 on phone. Next: resolve lr 0x2e1e80914 in DSC/objdump, fix crash, verify nfcd stays up and kern.sweet_nfc_rdr activates, then merge task/SYS-06 and test physical tag tap. (Read userland L27/L28/L30/L33.)
- 2026-12-25 10:45 SYS-06/antigravity [rtr-0003 (4C7FCC71)]: Read: userland L20/L27/L28/L30/L33. Host RE resolved rtr-0018 crash (slide 0x14018000): libPN548_API _NFDriverApplyRFConfig (lr 0x2cde68914) underflowed out_len-1 on generic 4F 14 01 00 -> 4 GiB calloc + __platform_memmove (pc 0x18c9ed000) -> 8 MB HWM + SIGSEGV. Committed 7cc6765 (4F 14 07 00 01 04 <4B> + 2F 2B mirror + restored lost a4af24d CFG_N=32/SET_CONFIG mirror/21 01-21 02 routing echo/sel 13 PowerToggle). Verified (userland) on rtr-0003 (4C7FCC71): with kern.sweet_nfc_p1=1, nfcd[718] completed full init past 2F 14 (0f14:1, 0f2c:1, crc on) with 0 crashes (1.06 s CPU), started _NFLPEMConfigSession, and scheduled post-startup work; reverted kern.sweet_nfc_p1=0. Next: wake screen/CoreNFC session to confirm kern.sweet_nfc_rdr=on and owner physical NFC tag tap (watching kern.sweet_nfc_reader=5 PBF if >5 B APDUs hit RF_BUSLEN).
