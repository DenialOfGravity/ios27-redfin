# TEL-04: Hardware GNSS/GPS in locationd via QMI_LOC (sweet_loc.c) and CLGnssQmiDevice

| | |
|---|---|
| State | done |
| Owner | unassigned |
| Branch | `task/TEL-04` (worktree `~/wt27/TEL-04`) |
| Priority | tier 3 of 4 |
| Value / complexity | 4/5 (upgrades location services from Wi-Fi-only positioning to real SM7250 hardware GPS/GNSS fixes) / 4/5 |
| Phone use | medium (`pa27 cycle`, outdoor/window GNSS sky view check, `klog` QMI_LOC + Maps/CoreLocation fix verification) |
| Owner needed | optional (outdoor sky-view check if indoor signal is too weak) |
| Depends on | USR-07 |
| Related | USR-07, TEL-01, TEL-02 |
| Learnings | `userland`, `cellular` |
| Visual check | no |
| Kernel changes | commits on `task/TEL-04` in `xnu/src` (`bsd/dev/sweet_loc.c`, `bsd/dev/sweet_abp.c`, `iokit/KernelConfigTables.cpp`) |

## Problem

After `USR-07`, `locationd` survives cold boot cleanly without `SIGBUS` or `libARI` 99% CPU spins because `sweet_abp.c` patches `isIceModem` (`sub_1001882e8`) -> `0`, routing `locationd`'s GNSS factory (`sub_1017b2808`, `userland L11`/`L12`) away from `CLGnssAriDevice` to `CLGnssUnknownDevice`. That gives working Wi-Fi-based location (time zone, Weather/Maps coarse fix), but hardware GPS/GNSS via SM7250 MPSS `QMI_LOC` (`svc 0x10`) is unused because `locationd` on D421AP only instantiates `CLGnssQmiDevice` when its Baseband/GNSS device-type check selects the Qualcomm QMI path and the matching IOKit/devfs QMI location transport (`sweet_loc.c` from iOS 16 redfin) is exposed.

## Goal

Port/enable the SM7250 `QMI_LOC` kernel bridge (`sweet_loc.c`) on iOS 27.3 and wire `locationd`'s GNSS factory (`0x1017b2808`) to `CLGnssQmiDevice` so CoreLocation receives live satellite fixes without disturbing `CommCenter` cellular service.

## Steps

1. Reverse `CLGnssQmiDevice` initialization and `sub_1017b2808` in iOS 27.3 `/usr/libexec/locationd` (`userland L11`) to identify the exact IOKit service / `/dev` node / XPC or QMI client transport it opens on iOS 27.3 and compare against iOS 16 `sweet_loc.c` (`ios16/cellular`).
2. Bring up `sweet_loc.c` (QRTR `QMI_LOC` service `0x10`) and any `sweet_abp.c` selector patch needed for `locationd` to choose `CLGnssQmiDevice` cleanly (gated by a sysctl/boot-arg so fallback to `CLGnssUnknownDevice` stays trivial).
3. Boot via `pa27 cycle` and verify `QMI_LOC` session start, NMEA/PVT position reports, `locationd` idle CPU (<5%), and untouched `CommCenter` cellular registration/data.

## Done when

- **verified (driver):** `QMI_LOC` (`0x10`) client registers cleanly and streams GNSS position/SV indications without QRTR port leaks.
- **verified (userland):** `locationd` instantiates `CLGnssQmiDevice`, stays <5% CPU at idle, answers CoreLocation/Maps with satellite fixes when sky view is available, and cellular + Wi-Fi remain healthy.

## Stop and report if

- Enabling `CLGnssQmiDevice` requires `CommCenter` radio-selection changes that risk breaking cellular (`cellular L4`/`L5`/`L8`).

## Result log
- 2026-12-20 04:05 RE/antigravity [r27-165 (8990739E)]: decomps ready for TEL-04: ~/redfin27-work/re/{locationd,libari}/ANALYSIS.md (zword v0.2.3 full sweeps: locationd 124,422 fns with CLGnss* log anchors + ice::Client::create/start, libARI 17,212 fns with AriCmd 0x1010 handshake; 0 failed)
- 2026-12-20 04:38 RE/antigravity [r27-166 (800BD665)]: extracted & swept Pixel 5 factory-zip GNSS/QMI_LOC vendor stack (0 failed): libloc_api_v02.so (551 fns, unstripped LocApiV02 + locClient*), libloc_core.so (755), libgnss.so (822), gnss-impl-qti.so (649), liblocation_api.so (232), libizat_core.so (641); see ~/redfin27-work/re/vendor-loc-api-v02/ANALYSIS.md
- 2026-12-20 04:41 RE/antigravity [r27-167 (E8A82F18)]: mined libloc_api_v02.so: LocApiV02::open() calls locClientOpen(0,...) -> msg support check -> QMI_LOC_GET_SUPPORTED_FEATURE_REQ_V02; locClientRegisterEventMask ORs 0x80 (isMaster sync flag) and falls back from DELETE_GNSS_SERVICE_DATA to DELETE_ASSIST_DATA
- 2026-12-25 10:45 TEL-04/antigravity [rtr-0003 (4C7FCC71)]: Read: userland L11-L12, cellular, ios16/cellular L3. Host RE proved locationd CLEurekaController (isQmiModem 0x10023d910, all 10 callers safe) talks QMI_PDS (0x06) over CommCenter com.apple.commcenter.atcs.xpc -> qmux1 -> sweet_loc.c with byte-identical 105 B wire ABI. Committed 6a4ba10 (opt-in kern.sweet_locd_qmi=0 + sweet_f32_to_milli prototype fix). Verified (userland) on rtr-0003 (4C7FCC71): toggling kern.sweet_locd_qmi=1 + restart transitioned locationd PDS into RunningState (@ClxGps, state, 1, Eureka, 17 PDS reqs, 12 inds, GPS_SERVICE_STATE_IND svc=1 trk=2, 0 resets/crashes, CommCenter untouched); temporary loc.on (pds=1 unlock=mi time=1) unlocked SM7250 engine lock 0x3->0x2 and restored cleanly on removal; reverted kern.sweet_locd_qmi=0. Next: outdoor/window Maps GNSS fix test with loc.on, then flip default and merge.
- 2026-12-26 05:07 TEL-04/antigravity [r27-usr15-1 (0AF8F1BE)]: merged: task/TEL-04 (96192b2). verified (userland) on rtr-0003 (4C7FCC71): kern.sweet_locd_qmi=1 + loc.on (pds=1 unlock=mi time=1) + xtrafetch XTRA3 achieved full 3D GNSS fix (24 SVs: GPS 8, Galileo 7, GLONASS 4, BeiDou 5; 5 m H/V accuracy; 1.0 s TTFF; 29 PDS fixes to locationd; 0 errors/crashes; CommCenter untouched). Follow-up default-on + owner outdoor Maps verification split to TEL-08.
