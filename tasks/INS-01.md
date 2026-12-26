# INS-01: End-user ios27-redfin installer (Web UI + CLI) for TWRP flashable builds and direct flashing

| | |
|---|---|
| State | done |
| Owner | INS-01/antigravity |
| Branch | `task/INS-01` (worktree `~/wt27/INS-01`) |
| Priority | tier 2 of 4 |
| Value / complexity | 5/5 (lets end users assemble a complete flashable iOS 27.3 Pixel 5 build from their own proprietary files with zero proprietary code shipped in the repo) / 3/5 |
| Phone use | none (host-only tooling; device pull & flash paths tested with mocks/dry-run) |
| Owner needed | no |
| Depends on | nothing |
| Related | FS-02, FS-07, KRN-16, TEL-06 |
| Learnings | `apfs`, `build`, `cellular`, `macho`, `state`, `tooling`, `userland` |
| Visual check | no |
| Kernel changes | none (host-only `installer/` package + docs + `.gitignore`) |

## Problem

Assembling a bootable iOS 27.3 (`24C69`) Pixel 5 (`redfin`) system currently requires running many developer scripts by hand (`mkios27root-wsl.sh`, `pacstrip`, `gen-launchd-plist.py`, `dsc-relink.py`, `mkapfs.py`, `mkadt.py`, `mkpayload.py`, `mkbootimg`, `avbtool`, `pull-firmware.sh`, TWRP pulls) and manually placing hundreds of proprietary Apple/Google/Qualcomm files. There is no end-user installer that guides users on which proprietary files they must supply, validates dropped files/folders, builds a complete TWRP-flashable ZIP + `boot.img`, and optionally flashes the phone directly while keeping 100% of proprietary files out of git and release packages.

## Goal

Create `installer/`: a clean, zero-proprietary-code `ios27-redfin` installer with both a user-friendly local Web UI (auto-opening drag-and-drop browser interface) and a full CLI sharing the same Python engine. Supports prebuilt open-source release bundles (`pack-oss`) and local repo checkouts, extracts all required proprietary inputs from the user's own iOS 27.3 IPSW(s) and Pixel 5 factory image or live ADB/TWRP pull, builds a verified APFS rootfs + AVB-signed v3 `boot.img` + TWRP-flashable ZIP, and supports optional direct PC flashing (with safe RAM-boot test and `userdata` / `ios27` partition choice).

## Steps

1. Build input catalog, smart file/folder classifier, and rootless extractors (IPSW/AEA/IM4P->ADT, Touch ID `libBKDM1`/`mesa`, Pixel 5 factory ZIP FBPK radio + ext4 `vendor.img` via `debugfs` + FAT `mcopy`, Android sparse `simg` codec).
2. Build open-source artifact resolver & `pack-oss` packager (strictly excluding all proprietary files).
3. Build rootless end-to-end build pipeline (rootfs staging, `pacstrip`, `launchd` patching, `mkapfs.py`, `mkadt.py`, `mkpayload.py`, `mkbootimg` + `avbtool`, TWRP flashable `.zip` with `update-binary`).
4. Build ADB/TWRP read-only device firmware/calibration puller, direct PC flasher (TWRP stream + `fastboot`), and full CLI (`ios27-installer`).
5. Build local HTTP/SSE Web UI with drag-and-drop, checklist, device status, live build logs, and guided flash flow.
6. Write automated test suite, docs, and `.gitignore` protections; pass `pytest`, `validate-repo.py`, and `secret-scan.py --staged`.

## Done when

- `installer/` provides both Web UI (`ios27-installer ui`) and CLI (`guide`, `check`, `scan`, `pull-device`, `build`, `flash`, `pack-oss`) with zero proprietary code in git.
- Unit & integration tests pass cleanly (including synthetic end-to-end TWRP ZIP + `boot.img` generation, sparse image codec, FBPK/IPSW classification, Web UI HTTP/SSE API, and mocked device pull/flash).
- `tools/validate-repo.py` and `tools/agent/secret-scan.py --staged` pass with 0 findings.

## Stop and report if

- Any step would touch or flash the live development Pixel 5 (keep all phone tests strictly mocked/dry-run).
- Any proprietary file or device identifier would be staged into git.

## Result log
- 2026-12-25 02:09 INS-01/antigravity [r27-sys04-2 (269C6FC5)]: starting: worktree ~/wt27/INS-01 created. Learnings read: cellular L1/L6/L20/L23, macho L2/L3, state L3/L7, tooling L15/L54/L57, userland L31/L41/L54/L55. Building host-only installer/ (Web UI + CLI) for TWRP flashable ZIP and direct PC flashing with zero proprietary files.
- 2026-12-25 02:21 INS-01/antigravity [r27-sys04-2 (269C6FC5)]: merged: task/INS-01 (81d66be, merge 9c4fee3) — host-only ios27-redfin end-user installer (Web UI + CLI) under installer/. Verified (host): 11/11 pytest tests pass (sparse/FBPK codecs, IPSW/factory/OSS/device scanner, proprietary denylist, real mkadt+mkpayload+mkbootimg+avbtool 96 MiB AVB boot.img, TWRP ZIP + sh -n update-binary, device safety guards + mocked TWRP/fastboot, localhost Web UI CSRF + streaming upload), real-file read-only check on 24C69 IPSWs + Pixel 5 factory zip + pack-oss (9 MiB clean OSS tarball), validate-repo.py PASS, secret-scan.py --range origin/main..main clean (0 findings). Phone untouched; commits kept local.
