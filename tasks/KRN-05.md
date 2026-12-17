# KRN-05: Retire sweet_krn04_stubs.c weak no-ops, restore IOSurface ledger/voice-proxy/sampler hooks, and trim XNU diff headroom

| | |
|---|---|
| State | done |
| Owner | KRN-05/gemini |
| Branch | `task/KRN-05` (worktree `~/wt27/KRN-05`) |
| Priority | tier 2 of 4 |
| Value / complexity | 4/5 (eliminates silent weak-stub traps like GPU-09's `pace_trace` panic, restores IOSurface jetsam accounting and cellular voice-proxy/sampler hooks, and recovers XNU rebase headroom) / 3/5 |
| Phone use | light (RAM-boot smoke test of IOSurface footprint, `sweet_sample`, stall SPI routing, AKS sel 142, and voice call path via `pa27`) |
| Owner needed | no (unless verifying voice call audio/DTMF hands-on after `sweet_vproxy.c` port) |
| Depends on | KRN-03, KRN-04, FS-02 |
| Related | PWR-01, TEL-03, SYS-03 |
| Learnings | `build`, `surface`, `cellular`, `apfs` |
| Visual check | no |
| Kernel changes | commits on `task/KRN-05` in `xnu/src` |

## Problem

`xnu/src/bsd/dev/sweet_krn04_stubs.c` still holds 127 weak stubs from early bring-up: 101 are dead weight (already overridden by strong definitions) and 26 still silently resolve live kernel references to no-ops. Outside the 13 power/sleep stubs tracked in `PWR-01`, 13 active weak stubs silently disable:

- **IOSurface jetsam/footprint accounting:** `sweet_surf_ledger_adjust`, `sweet_surf_resolve_owner`, `sweet_surf_task_alive` (14 refs in `SweetSurface.cpp`; ownership resolution always returns `KERN_FAILURE`).
- **Cellular voice proxy:** `sweet_vproxy_prepare`, `sweet_vproxy_stop`, `sweet_vproxy_dtmf`, `sweet_vproxy_rate`, `sweet_vproxy_muted`, `sweet_vproxy_ul_dtmf` (24 refs across `sweet_voice.c` and `sweet_qmux.c`; `bsd/dev/sweet_vproxy.c` was never ported from `~/ios-redfin`).
- **Kernel diagnostics & helpers:** `sweet_sample_task` (`sweet_sample.c`), `sweet_spi_route_any` (`sweet_stall.c`), `sweet_current_task_main_macho` (`sweet_abp.c`, where `CC_DATACAP_OFF` is also an uncalled iOS 16 offset `0x3cb48c`), and `thread_bind_cluster_type` (`sweet_gpool.c`).

Meanwhile `python3 tools/xnu-diff-audit.py --check` is at `83/85` modified stock Apple files and `2787/3000` churn lines (`osfmk/arm64/sleh.c` at `+391/-1` above its 387 baseline, `bsd/vfs/vfs_syscalls.c` at `+117/-5`, `bsd/conf/files` at `+122/-0`), `bsd/dev/sweet_vfs_compat.c` still carries unretired HFS+ compatibility code post-`FS-02`, and `SweetKeyStore.cpp` still uses iOS 16.7 `libaks` selectors (`SYS-03` logged unhandled `ReportCrash AKS sel 142`).

## Goal

Remove all 101 overridden stubs and resolve the 13 non-power unoverridden stubs (porting real implementations or removing dead callers so missing symbols fail at link time), audit `SweetKeyStore` sel 142, and pull modified stock-file churn back comfortably under `xnu-diff-audit.py` headroom targets.

## Steps

1. Strip the 101 already-overridden stubs from `bsd/dev/sweet_krn04_stubs.c` (keeping only temporary stubs explicitly owned by `PWR-01` until `PWR-01` deletes the file completely).
2. Port `sweet_surf_{ledger_adjust,resolve_owner,task_alive}` and `sweet_current_task_main_macho` (from `~/ios-redfin` `osfmk/kern/task.c`), `sweet_sample_task` (`osfmk/kern/exception.c`), `sweet_spi_route_any` (`pexpert/arm/pe_fiq.c`), and `bsd/dev/sweet_vproxy.c` — or cleanly excise dead call sites (such as `thread_bind_cluster_type` under non-`__AMP__` and obsolete `CC_DATACAP_OFF` if unneeded by `TEL-03`).
3. Audit `SweetKeyStore.cpp` for iOS 27.3 `libaks` selector `142` (`ReportCrash`) and check whether `sweet_vfs_compat.c` HFS+ paths (`sweet_rename_swap`, `com.apple.sweet.cpclass` xattr) can be retired or isolated out of `bsd/vfs/vfs_syscalls.c`.
4. Factor excess SWEET logic out of `osfmk/arm64/sleh.c` and `bsd/vfs/vfs_syscalls.c` into standalone `sweet_*` files and verify `python3 tools/xnu-diff-audit.py --check` drops below target thresholds.
5. RAM-boot and verify IOSurface footprint billing (`SweetSurface`), `sweet_sample`, stall SPI routing, zero `AKS sel 142` errors, and normal smoke checks (`verified (driver)` + `verified (userland)`).

## Done when

- Zero overridden stubs and zero non-`PWR-01` unoverridden stubs remain in `sweet_krn04_stubs.c`.
- `SweetSurface` ledger accounting (`phys_footprint`), `sweet_sample_task`, `sweet_spi_route_any`, and `sweet_vproxy` are verified active on a RAM-booted kernel (`verified (driver)` + `verified (userland)`).
- `python3 tools/xnu-diff-audit.py --check` passes with `vfs_syscalls.c` under 100 lines and `sleh.c` at or below its 387-line baseline.

## Stop and report if

- Porting `sweet_surf_ledger_adjust` causes unexpected jetsam kills of `backboardd`, `SpringBoard`, or `WebKit` under iOS 27.3 memory limits.
- Removing `sweet_vfs_compat.c` HFS+ hooks breaks any APFS `MNT_CPROTECT` assumption in `PosterBoard`/`keybagd`.

## Result log
- 2026-12-17 18:21 KRN-05/gemini [r27-93 (F3F52735)]: starting: created ~/wt27/KRN-05 on task/KRN-05; read learnings build L1-L2, surface L1-L2, cellular L1-L8, apfs L1; next: audit AKS sel 142 in 24C69 DSC, retire 114 weak stubs in sweet_krn04_stubs.c, add sweet_task_helpers.c / sweet_emulate.c / sweet_vproxy.c, clean vfs_syscalls.c & pe_fiq.c, verify xnu-diff-audit and build kernel on host
- 2026-12-17 18:40 KRN-05/gemini [r27-93 (F3F52735)]: host build & packaging PASS on task/KRN-05 (31bb8ca -> builds/xnu/task_KRN-05-31bb8ca54b/kernel.development.sweet.gz, 9 s, ISA check ok, sha e70ccc196821, klog PA 0x10209ec78): retired 114 weak stubs (llvm-nm confirms exactly 13 PWR-01 weak stubs remain and all 15 ported/extracted symbols are strong external), dropped sleh.c 394->65 and vfs_syscalls.c 122->83 (xnu-diff-audit PASS: 83/85 files, 2424/3000 churn), wired AKS sel 142 (_aks_get_internal_state) + logged[256], fixed xnu-clang-ccache -MJ stub .o.json; recorded userland L7 & build L3; next: RAM-boot smoke test when phone is free (IOSurface footprint, sweet_sample, stall SPI routing, 0 AKS sel 142 errors)
- 2026-12-17 19:02 KRN-05/gemini [r27-94 (3B92408D)]: merged: task/KRN-05 (54b2f9b) into main (ff01528): retired 114 weak stubs in sweet_krn04_stubs.c (llvm-nm confirms only 13 PWR-01 weak stubs remain), ported sweet_task_helpers.c (IOSurface ledger/owner/sample/main_macho), sweet_vproxy.c, sweet_spi_route_any, extracted sweet_emulate.c (sleh.c 394->65, vfs_syscalls.c 122->83, xnu-diff-audit PASS 83/85 files 2424/3000 churn), wired AppleKeyStore sel 142 (_aks_get_internal_state) + logged[256], fixed xnu-clang-ccache -MJ stub .o.json, adopted r27-94 (3B92408D) in state/redfin.toml; verified (driver+userland) on r27-94 (14m uptime, panic 0 CRASH 0, wake 933->1033, Wi-Fi auto-join + nettest HTTP 200, SweetSurface owned=20 moves=26 + surfinuse PASS + 0 jetsam kills, AKS sel 142 -> 0x0, SPI 32 1-of-N, state diff: no drift, temp_overrides: none)
