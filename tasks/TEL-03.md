# TEL-03: Enable live cellular mobile data (pdp_ip0 WDS StartNetworkInterface) and fix slow post-PIN registration

| | |
|---|---|
| State | done |
| Owner | unassigned |
| Branch | `task/TEL-03` (worktree `~/wt27/TEL-03`) |
| Priority | tier 2 of 4 |
| Value / complexity | 5/5 (completes live iOS 27.3 cellular bring-up by enabling `pdp_ip0` mobile data with Wi-Fi off and eliminating the ~15 s post-PIN emulated `bbreset` registration delay) / 3/5 |
| Phone use | heavy (live `CommCenter` oslog, `WDS`/`DSD`/`WDA` QMI traces, `pdp_ip0` `nettest` with Wi-Fi off, and `sweet_qmux.c` / `sweet_pdp` testing via `pa27`) |
| Owner needed | yes (hands-on SIM PIN unlock and confirmation of mobile data loading with Wi-Fi off + faster registration) |
| Depends on | TEL-02 |
| Related | TEL-01, TEL-02 |
| Learnings | `cellular`, `sim-pin`, `userland` |
| Visual check | no |
| Kernel changes | commits on `task/TEL-03` in `xnu/src` |

## Problem

On `r27-91` (`TEL-02`, `5ce7d60`, `kern.uuid 20A4DC9B-E5F8-394D-91A3-F4790EBD6A8A`), physical SIM P1 PIN unlock, carrier registration, voice calls, and SMS are `human-verified` working, but two cellular gaps remain:

1. **Mobile data does not load (`WDS StartNetworkInterface` never called):**
   - `kern.sweet_data_stats` on `r27-91` after SIM unlock and registration shows `data ON (sweetbb 0x1f rules 1 fwd 1 opts 4)`, `router WDA format set (tries 1, result 0/0x0)`, `WDS BindMuxDataPort` (`bind 6`, `ok 0x0`), and `DSD` forwarded (`8`), yet **`starts ok 0 err 0`** and `gw cc 0 own 0`.
   - `CommCenter` never issues `WDS StartNetworkInterface` (`0x0020`) to bring up `pdp_ip0` (possibly due to APN/carrier-bundle config, `ApplePDPHelper` / `ACDP-Helper` interface setup, `DSD` data system status, or `CommCenter` data-capable gate `sweet_cc_datacap` / `vf438` — check `ios16/cellular L1` and `CommCenter` oslog).
2. **Slow post-PIN carrier registration (~15 s extra delay):**
   - After `UIM_VerifyPIN` (`0x0026`) succeeded at `t=484.759` and MPSS reached `modem srv full` in `1.26 s` (`t=486.770`), `CommCenter` pushed `BSP 0xa000` / `PDC 0x0027` and sent `DMS SetOperatingMode(4=reset)` at `t=487.503`, triggering `sweet_qmux.c` emulated `bbreset #1` (`qmux1/2` did not re-open until `t=502.926`, withholding PLMN until `t=506.133`, ~21 s after PIN unlock).

## Goal

Bring live cellular mobile data (`pdp_ip0`) online end-to-end on iOS 27.3 (`D421AP`) so Safari and `nettest` load pages over cellular with Wi-Fi off, and make post-PIN carrier registration fast (avoiding unnecessary post-PIN `bbreset` / PLMN hold delays).

## Steps

1. After SIM PIN unlock on `r27-91`, capture `CommCenter` oslog (`--debug`) and `klog` focusing on `DataServiceController`, `QMIDataContextIP`, `ApplePDPHelper`, `DSD`, `WDS`, APN/carrier bundle loading, and `sweet_cc_datacap` to see why `CommCenter` does not send `WDS StartNetworkInterface` (`0x0020`).
2. Fix the cellular data blocker (in `sweet_qmux.c` / `sweet_pdp` / `sweet_abp.c` or carrier/APN config as indicated by oslog), then verify `WDS StartNetworkInterface` succeeds (`starts ok >= 1`), `pdp_ip0` gets an IP/gateway, and `/var/local/bin/nettest` succeeds with Wi-Fi off (`verified (userland)`).
3. Inspect why `CommCenter` sends `DMS SetOperatingMode(4=reset)` right after SIM unlock (`t=487.503`) and whether `BSP 0xa000`/`PDC` or `republish` deferral can be tuned so registration completes in a few seconds instead of >20 s.
4. Coordinate with the owner for hands-on confirmation of mobile data loading (Wi-Fi off) and faster registration (`human-verified`).

## Done when

- `kern.sweet_data_stats` shows `WDS StartNetworkInterface` (`starts ok >= 1`), `pdp_ip0` carries live IPv4/IPv6 traffic, and `/var/local/bin/nettest` passes with Wi-Fi off (`verified (driver)` + `verified (userland)`).
- Post-PIN carrier registration completes promptly without unnecessary `bbreset` stalls (`verified (driver)` + `verified (userland)`).
- Owner confirms mobile data loads cleanly in apps/Safari with Wi-Fi off and registration speed is acceptable (`human-verified`).

## Stop and report if

- `CommCenter` requires a new iOS 27.3 `ApplePDPHelper` / `ACDP-Helper` kernel or userland interface beyond `sweet_pdp` + `AppleIPAppender` that needs a larger design change.
- Any `WDS` profile write risks modifying modem NV profiles (keep `sweet_qmux` profile backup/protection intact).

### Audit findings to fold in (from Pass 2A/2B, `~/redfin27-scratch/gpu-audit-report.md`)

- **Minor (`phone/tools/pdptest.c:95-112, 177-178` — not built on iOS 27 per `phone/tools/build.sh:28`):** check `socket()` return, close `s` on `SIOCAIFADDR` error, and require `hl >= 20` on ICMP replies.
- **Cross-ref:** `sweet_efs.c` (**M38**), `sweet_abp.c` (**M43**), and `sweet_pdp.c` minors are tracked in `KRN-11`; coordinate if `TEL-03` edits `sweet_pdp.c` or `sweet_abp.c`.

## Result log
- 2026-12-19 01:59 TEL-03/gemini [r27-146 (276152D0)]: Read learnings cellular L1-L8, ios16/cellular L1-L5, ios16/sim-pin L1, userland L15-L17. Phone on r27-146 (276152D0) with P1 SIM active and PIN1-locked (state=2, pin1=1). Checking CommCenter oslog/prefs and requesting owner SIM PIN unlock to capture live DataServiceController/WDS/DSD/bbreset trace.
- 2026-12-19 03:03 TEL-03/gemini [r27-148 (5B97438C)]: merged: task/TEL-03 (e304620, merge 1284cfd) on r27-148 (5B97438C, 1209 s uptime, 0 panics, 0 CRASH, 0 bbresets): defaulted kern.sweet_qmi_republish=5 and fixed repub_poll vs split_poll ordering in sweet_qmux.c (635a328, 0d56bd1); added kPostponementTicket={} in /var/wireless/Library/Preferences/com.apple.commcenter.device_specific_nobackup.plist clearing DataConnection id=-2 ('context is not assigned'); applied pdptest.c socket/ICMP audit fixes and marked cellular works in devices/redfin/device.conf. Verified (driver+userland): WDS 0x0020 starts ok 1, pdp_ip0 inet + default route, IPA dp stage 2 (rx 452 / tx 483, err 0), nettest HTTP 200 (247 ms) with Wi-Fi off. Human-verified: owner confirmed Safari loads cleanly over cellular data with Wi-Fi off and registration speed is good.
