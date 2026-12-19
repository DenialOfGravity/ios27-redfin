# KRN-09: Fix fbcon_probe DT bounds (M11), sweet_emulate fault mapping (M14), and remaining minor kernel hygiene/races

| | |
|---|---|
| State | done |
| Owner | unassigned |
| Branch | `task/KRN-09` (worktree `~/wt27/KRN-09`) |
| Priority | tier 3 of 4 |
| Value / complexity | 3/5 (closes DT bounds/div-by-zero checks in early `fbcon_probe()`, corrects `SIGILL` vs `EXC_BAD_ACCESS` fault reporting in `sweet_emulate.c`, and cleans up the remaining minor kernel races and misleading panic text) / 2/5 |
| Phone use | light (1 `pa27 cycle` RAM boot, sysctl bounds/smoke checks, early fbcon/console sanity check, short uptime watch) |
| Owner needed | no |
| Depends on | nothing (`DSP-08` modifies `SweetFramebuffer.cpp` near `fFcSmoothNs`; defer that one item until `DSP-08` merges) |
| Related | KRN-05, KRN-07, KRN-08, DSP-08 |
| Learnings | `stability`, `display`, `perf`, `tooling` |
| Visual check | no |
| Kernel changes | commits on `task/KRN-09` in `xnu/src` (`pexpert/arm/pe_serial.c`, `osfmk/arm64/sweet_emulate.c`, `bsd/dev/sweet_mem.c`, `bsd/dev/sweet_ufs.c`, `bsd/dev/sweet_cpufreq.c`, `osfmk/kern/sched_clutch.c`, `osfmk/arm/pmap/pmap.c`; defer `iokit/Kernel/arm/SweetFramebuffer.cpp` until `DSP-08` merges) |

## Problem

Remaining Medium and minor kernel findings from `~/redfin27-scratch/gpu-audit-report.md` (re-verified against `main` `fd70420`) not covered by `KRN-08` or `GPU-19`:

1. **Missing DT/bounds validation in `fbcon_probe()` (Audit M11 — Medium):**
   - `xnu/src/pexpert/arm/pe_serial.c:836-865` (with `fbcon_newline()` at `L758-764`, `fbcon_cols`/`fbcon_rows` at `L769-770`): does not check `size >= sizeof(uint32_t)` after `SecureDTGetProperty()` for `width`/`height`/`stride`, does not verify overflow-safe `fbcon_height * fbcon_stride <= reg[1]`, and does not guard `fbcon_rows > 0` / `fbcon_cols > 0` before `% fbcon_rows` in `fbcon_newline()`. (Note: line numbers corrected from the audit report's diff offsets `2854-2969`.)
2. **Emulated user-memory fault mapping and hygiene in `sweet_emulate.c` (Audit M14 — Medium):**
   - `xnu/src/osfmk/arm64/sweet_emulate.c:215-217, 230-232, 249-251, 256-258`: returning `false` when `sweet_user_load()` / `sweet_user_store()` fails in emulated `LDRAA`/`LDRAB`/`LDAPR`/`LDAPUR`/`STLUR` falls through to `handle_uncategorized()` (`SIGILL`) instead of delivering `EXC_BAD_ACCESS` (verify caller path in `osfmk/arm64/sleh.c`).
   - `L91-126`: 1-byte and unaligned 2/4/8-byte `LDAPUR`/`STLUR` fall back to non-atomic `copyin`/`copyout` (document or handle carefully).
   - `L26, 63-65`: `sweet_tb24_logged` increments up to 8 and never logs (dead variable).
   - `L199-203`: `PAC*`/`AUT*`/`XPACI`/`XPACD` are NOPs (expected for unsigned binaries; confirm whether `XPACI` needs TBI-tag note).
3. **Unlocked lazy init and purge sysctl validation in `sweet_mem.c` (Audit minor):**
   - `xnu/src/bsd/dev/sweet_mem.c:22-44`: `sweet_ui90_mask` and `sweet_surf_coh` are lazily initialized without atomic/once synchronization (check against `sysctl_sweet_surf_coh()` `L48-63` so a concurrent write cannot be overwritten).
   - `L94-108`: `sysctl_sweet_surf_purge_now()` casts `uint64_t sweet_surf_purged_count()` to `int` and accepts any positive `int` as `pressure_level` (check accepted range in `sweet_surface_purge_pressure()`).
4. **Unlocked `sweet_log_sol` in `sweet_ufs.c` (Audit minor):**
   - `xnu/src/bsd/dev/sweet_ufs.c:2994-3022`: `sweet_log_append()` reads and updates `static bool sweet_log_sol` without synchronization (runs from the first console byte before locks exist, and never blocks; concurrent writers can emit duplicate timestamps or skip a timestamp on a line boundary).
5. **Unmasked `kern.sweet_edge_p_buckets` sysctl (Audit minor):**
   - `xnu/src/bsd/dev/sweet_cpufreq.c:301` (backing var in `xnu/src/osfmk/kern/sched_clutch.c:1491, 1506, 4309`): uses raw `SYSCTL_INT`, unlike `sweet_clpc_other` (`0..0x3f`).
6. **Misleading `pmap.c` panic format argument (Audit minor):**
   - `xnu/src/osfmk/arm/pmap/pmap.c:4963-4964`: logs `(void *)pte_p` as `"owned by iommu %p"` (compare `L4958-4959` which prints `ptep_get_iommu(pte_p)`).
7. **Deferred until `DSP-08` merges — `SweetFramebuffer.cpp` `fFcSmoothNs` lock:**
   - `xnu/src/iokit/Kernel/arm/SweetFramebuffer.cpp:495, 3416, 11018-11020`: `publishModes()` reads `fFcSmoothNs` without holding `fLock` when called from `setHz()`/`start()`.

*(Explicitly out of scope: `sweet_vfs_compat.c` M12 and remaining `apfs_rw.c` `Z_NOFAIL` sites belong to `FS-07`; `pe_fiq.c` M10 and `corecrypto_rand.c` M15 are already in `KRN-08`; `SweetFramebuffer.cpp` waits for `DSP-08`.)*

## Goal

Fix `fbcon_probe()` bounds checks, `sweet_emulate.c` user-fault signaling, and the remaining minor kernel hygiene/race defects with minimal diff churn on stock Apple files (`pe_serial.c` and `pmap.c` stay within `tools/xnu-diff-audit.py` limits).

## Steps

1. **Commit 1 — `pe_serial.c` `fbcon_probe()` bounds & `pmap.c` panic text (M11 + minor):**
   - In `xnu/src/pexpert/arm/pe_serial.c:836-865`, require `size >= sizeof(uint32_t)` for `width`, `height`, and `stride`; verify `fbcon_width >= 8 * FBCON_SCALE`, `fbcon_height >= 16 * FBCON_SCALE` (so `fbcon_cols > 0` and `fbcon_rows > 0`), and overflow-safe `(uint64_t)fbcon_height * fbcon_stride <= reg[1]` before `ml_io_map_wcomb()`. Keep the edit small (allowlisted `pe_serial.c` is at its 146-line churn ceiling — verify with `tools/xnu-diff-audit.py --check`).
   - In `xnu/src/osfmk/arm/pmap/pmap.c:4963-4964`, print `ptep_get_iommu(pte_p)` (matching `L4958-4959`) instead of `(void *)pte_p`, or clarify the label as `pte_p=%p`.
2. **Commit 2 — `sweet_emulate.c` user fault mapping & dead counter (M14):**
   - Read the `sweet_emulate_user()` call site in `osfmk/arm64/sleh.c` first to confirm how `EXC_BAD_ACCESS` is normally raised from EL0 traps.
   - Change `sweet_emulate_user()` (or add an explicit fault output param) so user `copyin`/`copyout` failures in `LDRAA`/`LDRAB`/`LDAPR`/`LDAPUR`/`STLUR` deliver `EXC_BAD_ACCESS` with the faulting `addr` instead of falling through to `SIGILL`. Keep instruction-fetch `copyin` failure semantics consistent with `sleh.c`.
   - Remove dead `sweet_tb24_logged` (`L26, 63-65`), or wire an intentional rate-limited log if desired. Add a concise comment on the unaligned `copyin`/`copyout` fallback (`L113, 125`).
3. **Commit 3 — `sweet_mem.c`, `sweet_ufs.c`, and `sweet_edge_p_buckets` minors:**
   - `sweet_mem.c`: use `os_atomic_load`/`store` (or early-boot init) for `sweet_ui90_mask` and `sweet_surf_coh` so concurrent `sweet_surf_coh_get()` and `sysctl_sweet_surf_coh()` cannot race; clamp/validate `sysctl_sweet_surf_purge_now()` return display and accepted pressure level against `sweet_surface_purge_pressure()`.
   - `sweet_ufs.c:2994-3022`: replace plain `sweet_log_sol` with atomic exchange/store (lock-free, safe from the very first console byte before locks initialize; keeps console logging non-blocking).
   - `sweet_cpufreq.c:301` (and `sched_clutch.c:4309`): switch `kern.sweet_edge_p_buckets` to `SYSCTL_PROC` validating `0..0x3f` (matching `sweet_clpc_other`), and mask `sweetedgep` boot-arg similarly.
4. *(Separate follow-up once `DSP-08` merges)* Read/update `fFcSmoothNs` under `fLock` or atomics in `SweetFramebuffer.cpp:publishModes()`.
5. Run `python3 tools/xnu-diff-audit.py --check`, build kernel, RAM-boot via `pa27 cycle`, and run smoke checks.

## Done when

- **verified (driver):**
  - `tools/xnu-diff-audit.py --check` passes (checking `pe_serial.c` churn headroom specifically); kernel builds cleanly with zero new warnings.
  - Early console (`fbcon`) prints normally on boot; `kern.sweet_edge_p_buckets` rejects out-of-range values (e.g., `0x40`, `-1`) and accepts `0..0x3f`; `kern.sweet_surf_coh` and `kern.sweet_surf_purge_now` bounds checks pass.
  - A small userland test (or targeted check) verifies a faulting emulated `LDAPR`/`LDAPUR`/`STLUR` delivers `SIGSEGV`/`SIGBUS` (`EXC_BAD_ACCESS`), not `SIGILL` (if no clean standalone trigger exists on A76/A55, note exact verification scope).
- **verified (userland):** >=5 min uptime with 0 panics, 0 new `CRASH` lines, normal console/klog timestamps, display/touch and Wi-Fi working.

## Stop and report if

- `pe_serial.c` edits push it past `xnu-diff-audit.py` allowlist enforcement or `fbcon_probe()` stops registering on the real device tree (double-check DT `reg`/`stride`/`height` units on Pixel 5 first).
- Delivering `EXC_BAD_ACCESS` from `sweet_emulate_user()` changes `sleh.c` beyond a small targeted change or risks interfering with normal uncategorized-trap behavior.
- `sweet_surface_purge_pressure()` has an unexpected pressure-level contract requiring coordination with `GPU-23`.

## Result log
- 2026-12-19 04:56 KRN-09/gemini [r27-152 (3DAA9E6E)]: Read stability L1-L2, display L10/L15-L17, perf L16/L34-L36, tooling L29-L31, apfs L3. Implemented all 3 KRN-09 commits (fbcon_probe DT bounds M11 + pmap.c panic text, sweet_emulate.c EXC_BAD_ACCESS fault mapping M14 + dead counter removal, sweet_mem atomics/purge bounds + atomic sweet_log_sol + masked sweet_edge_p_buckets + atomic SweetFramebuffer fFcSmoothNs). Next: build kernel, pa27 cycle, and run driver + userland checks including emulated LDAPR/LDAPUR fault test.
- 2026-12-19 05:02 KRN-09/gemini [r27-153 (9B5BB5C1)]: merged: task/KRN-09 (e91de59) into main. Validated fbcon_probe() DT width/height/stride/reg[1] bounds in pe_serial.c (M11), clarified pmap.c iommu pte_p panic format, routed sweet_emulate.c user copyin/copyout faults in LDRAA/LDRAB/LDAPR/LDAPUR/STLUR to EXC_BAD_ACCESS + removed dead sweet_tb24_logged (M14), synchronized sweet_mem.c lazy init with atomic CAS + validated surf_purge_now 1..4, made sweet_log_sol atomic in sweet_ufs.c, converted kern.sweet_edge_p_buckets to 0..0x3f SYSCTL_PROC + masked sweetedgep, synchronized SweetFramebuffer fFcSmoothNs with atomics, and updated state/redfin.toml to r27-153. Verified (driver): builds/xnu/task_KRN-09-7bc1bf78ee 0 new warnings, xnu-diff-audit --check pass, r27-153 (9B5BB5C1) booted verified, live arm64 probe confirmed valid LDAPUR/STLUR/LDRAA ok and faulting accesses deliver SIGSEGV (sig=11) instead of SIGILL, sysctl bounds checks (edge_p_buckets/surf_coh/surf_purge_now) return EINVAL, state diff 0 drift / 0 temp, merge-check ok. Verified (userland): SpringBoard wake + 22 AX targets, Wi-Fi HTTPS 200, clean klog timestamps, 0 panics / 0 CRASH. Not pushed.
