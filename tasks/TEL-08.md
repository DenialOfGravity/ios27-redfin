# TEL-08: Enable hardware GNSS/GPS by default and verify live Maps fix

| | |
|---|---|
| State | todo |
| Owner | unassigned |
| Branch | `task/TEL-08` (worktree `~/wt27/TEL-08`) |
| Priority | tier 3 of 4 |
| Value / complexity | 4/5 (makes TEL-04's verified 4-constellation GNSS/GPS active out of the box without manual opt-in) / 1/5 |
| Phone use | light (one RAM boot + Maps GNSS fix verification + idle CPU/cellular check) |
| Owner needed | optional (outdoor/window Maps accuracy check) |
| Depends on | TEL-04 (merged) |
| Related | TEL-04, USR-07 |
| Learnings | `cellular`, `userland` |
| Visual check | no |
| Kernel changes | flip `sweet_locd_qmi` default from 0 to 1 in `xnu/src/bsd/dev/sweet_abp.c` |

## Problem

`TEL-04` merged the `sweet_abp.c` `isQmiModem=1` patch (`kern.sweet_locd_qmi`) and `sweet_loc.c` prototype fix after verifying a full indoor 3D GNSS fix across GPS, Galileo, GLONASS, and BeiDou (24 tracked SVs, 5 m accuracy, 1.0 s TTFF, 29 live PDS fixes to `locationd`, 0 errors on `rtr-0003`), but left `kern.sweet_locd_qmi = 0` (opt-in) and did not persist `/private/var/local/loc.on` (`pds=1 unlock=mi time=1`) in `state/redfin.toml`.

## Goal

Enable `kern.sweet_locd_qmi = 1` by default, persist `/private/var/local/loc.on` (and optional `xtrafetch` XTRA3 refresh) cleanly in `state/redfin.toml`, and confirm live cold-boot Maps/CoreLocation GNSS fixes with `<5%` idle `locationd` CPU and untouched cellular/VoLTE.

## Steps

1. Flip `sweet_locd_qmi` default to `1` in `xnu/src/bsd/dev/sweet_abp.c` (keeping `sweetlocdqmi=0` as an escape hatch) and stage `/private/var/local/loc.on` (`pds=1 unlock=mi time=1`) in `state/redfin.toml`.
2. Build and RAM-boot via `pa27`, confirm `locationd` instantiates `CLEurekaController`, `kern.sweet_loc_stats` reports tracked satellites and live PDS fixes in Maps, `locationd` stays `<5%` CPU at idle, and `CommCenter` cellular/VoLTE remains healthy.
3. Optional owner check in Maps outdoors or by a window; run `pa27 merge-check TEL-08` and merge into `main`.

## Done when

- **verified (userland):** cold boot with default `kern.sweet_locd_qmi=1` + `/private/var/local/loc.on` delivers live GNSS fixes into `locationd`/Maps with `<5%` idle CPU and zero cellular/VoLTE regression.
- **human-verified (optional):** owner confirms live GPS position in Maps.

## Stop and report if

- Default-on `kern.sweet_locd_qmi=1` introduces `locationd` boot crashes/CPU spins or interferes with `CommCenter` cellular registration/VoLTE.

## Result log
