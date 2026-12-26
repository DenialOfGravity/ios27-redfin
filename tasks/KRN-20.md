# KRN-20: Switch kernel build from DEVELOPMENT to RELEASE configuration

| | |
|---|---|
| State | todo |
| Owner | unassigned |
| Branch | `task/KRN-20` (worktree `~/wt27/KRN-20`) |
| Priority | tier 2 of 4 |
| Value / complexity | 4/5 (removes `DEVELOPMENT` XNU assertions, `zleaks`, `config_vnguard`, extra lock/zone/telemetry instrumentation, and debug branches across every syscall, trap, and context switch — expected ~10–15% kernel CPU & thermal reduction — while retaining safe bring-up diagnostics, crash logging, and codesigning hooks) / 3/5 |
| Phone use | medium (incremental `RELEASE` kernel compile, RAM-boot verification via `pa27 cycle`, A/B cold-boot + UI/syscall/thermal benchmark vs. `DEVELOPMENT`, >=10 min stability soak) |
| Owner needed | optional (hands-on feel check + explicit approval if/when promoting `RELEASE` to the flashed boot slot) |
| Depends on | nothing |
| Related | `KRN-19`, `GPU-51`, `SYS-09`, `SYS-10`, `USR-18` |
| Learnings | `perf`, `stability`, `tooling`, `build` |
| Visual check | no |
| Kernel changes | commits on `task/KRN-20` in `xnu/src` (`config/MASTER.arm64.sweet.MacOSX`, `#if DEVELOPMENT || DEBUG` audit in modified stock files and `sweet_*` drivers) + `tools/agent/localbuild/xnu.sh`, `tools/agent/mkimage.py`, `tools/agent/state.py`, `installer/oss_pack.py`, `installer/builder.py` |

## Problem

`ios27-redfin` has built and booted `KERNEL_CONFIG=DEVELOPMENT` (`kernel.development.sweet`, hardcoded in `tools/agent/localbuild/xnu.sh:16, 330`) since initial bring-up.

Inspecting `xnu/src/config/MASTER.arm64.sweet.MacOSX` shows that `DEVELOPMENT` enables substantial runtime overhead that `RELEASE` strips out:
- `KERNEL_DEV` vs `KERNEL_RELEASE`: `development` (`#if DEVELOPMENT`), `config_proc_resource_limits`, `config_ext_paniclog` (vs `release`).
- `BSD_DEV` vs `BSD_RELEASE`: `config_vnguard`.
- `PERF_DBG_DEV` vs `PERF_DBG_RELEASE`: `zleaks`, `alternate_debugger` (vs `ist_kdebug`).
- `MACH_DEV` vs `MACH_RELEASE`: `config_io_accounting`, `config_task_suspend_stats`.
- `NETWORKING_DEV` vs `NETWORKING_RELEASE`: `packet_mangler`, `if_headless`, `kctl_test`.
- `VM_DEV` vs `VM_RELEASE`: `dynamic_codesigning`.
- Across stock XNU (`osfmk/`, `bsd/`, `iokit/`), `DEVELOPMENT` keeps thousands of extra assertions, zone/lock checks, syscall debug checks (`bsd/dev/arm/systemcalls.c`, `bsd/kern/kern_exec.c`, `bsd/kern/kern_cs.c`, `bsd/kern/kern_descrip.c`, `bsd/kern/kern_event.c`), and verbose diagnostic paths active on every trap, IPC, and VM operation.

However, flipping `KERNEL_CONFIG=RELEASE` blindly will break Pixel 5 bring-up unless we audit every `#if DEVELOPMENT || DEBUG` / `DYNAMIC_CODESIGNING` dependency first:
1. **Codesigning / AMFI / exec-injection:** `dynamic_codesigning` (used by `sweet_abp.c`, `CS_DEBUGGED`, `sweet_exec_inject.c`, `cs_enforcement_disable` / boot-arg overrides, `bsd/kern/kern_cs.c`, `bsd/kern/kern_exec.c`) may be gated on `DEVELOPMENT || DEBUG` or `DYNAMIC_CODESIGNING`.
2. **Boot-args & `kern.sweet_*` sysctls:** Some XNU `PE_parse_boot_argn` / `kern.bootargs` / sysctl write permissions and `bsd_init.c` paths are `#if DEVELOPMENT || DEBUG`-gated.
3. **Crash & klog observability:** We must preserve `sweet_klog` (UDP netlog + `SWEETLOG` persistent UFS flush for `kern.sweet_prevlog`), panic strings/backtraces, and `pa27` symbolization (`irq-pc.py`, `spindump-sym.py`, `sweet-prof.py`, `wake-top.sh`).
4. **Hardcoded `kernel.development.sweet` paths across host tooling:** `tools/agent/localbuild/xnu.sh`, `tools/agent/mkimage.py`, `tools/agent/state.py`, `tools/agent/phone-agent.sh`, `tools/agent/irq-pc.py`, `tools/agent/pwr-drain.sh`, `tools/agent/spindump-sym.py`, `tools/agent/sweet-prof.py`, `tools/agent/wake-top.sh`, `tools/agent/test_hk05.py`, `installer/oss_pack.py`, `installer/builder.py`, and `installer/tests/test_installer.py` all hardcode `kernel.development.sweet(.gz)`.

## Goal

1. Make `KERNEL_CONFIG=RELEASE` (`kernel.release.sweet`) build cleanly and boot to full iOS 27.3 functionality on Pixel 5 with zero feature or diagnostic regressions (including `sweet_exec_inject`, App Store `sapd`/re-hash, `sweet_klog`/`SWEETLOG`, `kern.sweet_*` sysctls, and `pa27` tooling).
2. Keep `KERNEL_CONFIG=DEVELOPMENT` selectable via an environment/CLI flag (e.g. `XNU_KERNEL_CONFIG=DEVELOPMENT`) for heavy kernel debugging when needed, while supporting `RELEASE` as the default fast/daily build once verified.
3. Quantify the real CPU, thermal, boot-time, and UI/syscall latency gains of `RELEASE` vs `DEVELOPMENT` on Pixel 5.

## Steps

1. **Audit all `DEVELOPMENT` / `DEBUG` / `DYNAMIC_CODESIGNING` dependencies in `xnu/src/`:**
   - Review every `#if DEVELOPMENT` / `#if DEBUG` / `#if DYNAMIC_CODESIGNING` touched by or interacting with `git diff xnu-12377.121.6-base -- xnu/src/` (especially `bsd_init.c`, `kern_cs.c`, `kern_exec.c`, `kern_sysctl.c`, `vm_map.c`, `sweet_abp.c`, `sweet_exec_inject.c`, `sweet_klog`, `SweetFPKext`, `SweetKeyStore`, `pexpert/`).
   - Check `xnu/src/config/MASTER.arm64.sweet.MacOSX` `RELEASE` definition: confirm whether `dynamic_codesigning` (or a minimal `ARM64_BOARD_CONFIG_SWEET` carve-out) and `config_ext_paniclog` are needed in `RELEASE` so App Store exec-inject/re-hash, `sweet_abp`, and panic logs stay 100% functional.
   - Verify `bsd/kern/kern_sysctl.c` / `PE_parse_boot_argn` still allow our required `boot-args` and `kern.sweet_*` sysctls under `RELEASE`.
2. **Support `RELEASE` and `DEVELOPMENT` cleanly in build & host tooling:**
   - Parameterize `KERNEL_CONFIG` in `tools/agent/localbuild/xnu.sh` (e.g. `KERNEL_CONFIG=${XNU_KERNEL_CONFIG:-RELEASE}` once verified, keeping `DEVELOPMENT` opt-in; emit `kernel.<config>.sweet(.gz)` or keep clean discovery).
   - Update `tools/agent/mkimage.py`, `tools/agent/state.py`, `tools/agent/phone-agent.sh`, `tools/agent/{irq-pc.py,pwr-drain.sh,spindump-sym.py,sweet-prof.py,wake-top.sh}`, `tools/agent/test_hk05.py`, and `installer/{oss_pack.py,builder.py,tests/test_installer.py}` to accept both `kernel.release.sweet(.gz)` and `kernel.development.sweet(.gz)` cleanly without breaking older build directories.
   - Run `python3 tools/xnu-diff-audit.py --check` and existing host unit tests (`test_hk05.py`, `installer/tests/test_installer.py`).
3. **Compile & RAM-boot verify `RELEASE` kernel:**
   - Build a `RELEASE` kernel via `pa27 build xnu` (with `XNU_KERNEL_CONFIG=RELEASE`), make an image, and RAM-boot via `pa27 cycle` (keeping the flashed boot slot untouched).
   - Verify full subsystem health: APFS R/W, `sweet_klog` + `kern.sweet_prevlog`, `kern.sweet_*` sysctls (`sctl`), Wi-Fi, cellular, Touch ID, audio/haptics, Metal/Liquid Glass, `sweet_exec_inject` shims (brightness/poster/Apple Account), and App Store app launch (`sapd` + `sweetfpcd`).
   - Intentionally verify panic/crash logging still produces readable symbols/backtraces (or verify `klog` + `spindump-sym.py` symbolization against `kernel.release.sweet.gz`).
4. **A/B benchmark `RELEASE` vs `DEVELOPMENT` (same commit, identical userland):**
   - Compare kernel binary size, cold-boot `t = 0..330 s` total CPU & peak temperature, steady-state idle CPU/power, syscall microbenchmark (`getpid`/Mach IPC/VM fault), and UI transition latency (Spotlight/Messages/Home scroll) across `DEVELOPMENT` vs `RELEASE`.
   - Record concrete numbers and all `DEVELOPMENT`-only pitfalls discovered in `docs/learnings/perf.md` / `docs/learnings/build.md`.

## Done when

- **verified (driver):**
  - `KERNEL_CONFIG=RELEASE` builds cleanly with 0 new warnings and `python3 tools/xnu-diff-audit.py --check` passes.
  - RAM-booted `RELEASE` image reaches `verified` state with >=10 min clean uptime (`panic 0`, `CRASH 0`), working `sweet_klog` / `kern.sweet_prevlog`, working `kern.sweet_*` sysctls, and working host symbolization/tooling (`pa27`, `mkimage.py`, `installer` tests pass).
- **verified (userland):**
  - All userland subsystems work identically to `DEVELOPMENT` (SpringBoard/Liquid Glass, Wi-Fi, cellular, Touch ID, audio/haptics, exec-injected iOS 27 shims, downloaded App Store apps).
  - A/B benchmark vs `DEVELOPMENT` at the same commit is logged in the Result log showing measured CPU/latency/thermal delta.

## Stop and report if

- Switching to `RELEASE` silently drops panic backtraces, `sweet_klog` / `SWEETLOG` persistence, or `kern.bootargs` parsing — fix observability before declaring `RELEASE` viable.
- `RELEASE` breaks App Store app execution (`sweet_abp` / `CS_DEBUGGED` / `dynamic_codesigning`) or `sweet_exec_inject` — identify the exact `#if DEVELOPMENT` guard rather than weakening security unnecessarily.
- A/B measurements show unexpected regression or instability (e.g. a race hidden by `DEVELOPMENT` lock/assertion timing) — capture `kern.sweet_prevlog_text` / crash log and fix the underlying race first.

## Result log

- 2026-12-26: Created to track switching from `kernel.development.sweet` (`DEVELOPMENT`) to a `RELEASE` XNU build and removing `DEVELOPMENT` instrumentation overhead across the kernel and host tooling.
