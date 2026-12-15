# xnu/src: the ios27-redfin kernel source

`xnu/src/` is seeded directly from Apple's open-source **`xnu-12377.121.6`** (macOS 26 / Darwin 25–26,
APSL-2.0), tagged at `xnu-12377.121.6-base`.

All port changes live as regular git commits in `xnu/src/` (no `.patch` series checked into git).
Keep the `xnu-12377.121.6-base` tag intact so the full kernel delta against stock Apple XNU can
always be audited and exported cleanly:

```sh
git diff --stat xnu-12377.121.6-base -- xnu/src/
python3 tools/xnu-diff-audit.py --check
```

## Baseline Delta (Post KRN-01 / KRN-02)

Measured on `main` against `xnu-12377.121.6-base`:

| Category | Files | Insertions | Deletions | Notes |
|---|---:|---:|---:|---|
| Added (`A`) | 196 | +125,786 | -0 | Isolated `Sweet*`/`sweet_*` drivers, `sweet_hfs`, `sweet_libpthread`, BearSSL, external headers, `MASTER.arm64.sweet.MacOSX` |
| Modified (`M`) | 69 | +2,170 | -68 | Stock Apple files (2,238 lines total churn; 126,952 B / ~124 KB across 8 topic patches) |
| Deleted (`D`) | 0 | +0 | -0 | Never delete stock Apple files |
| **Total** | **265** | **+127,956** | **-68** | |

### Topic Buckets for Modified Stock Apple Files

Every modified stock Apple file is classified by `tools/xnu-diff-audit.py` into one of 8 ordered
topic buckets (0 files in `other`):

| # | Topic | Files | +Ins | -Del | Total | Patch Size | Scope |
|---|---|---:|---:|---:|---:|---:|---|
| 01 | `build` | 16 | +185 | -27 | 212 | 21,986 B | Makefiles, `makedefs/`, `config/MASTER`, `*/conf/files*`, host/toolchain portability |
| 02 | `arm64-platform` | 19 | +1,132 | -13 | 1,145 | 55,326 B | `pexpert/`, `osfmk/arm*`, `osfmk/console/`, `bsd/dev/arm/` (SM7250 bring-up, GICv3, traps, fbcon) |
| 03 | `iokit-hooks` | 5 | +64 | -2 | 66 | 5,195 B | IOKit matching, init, and platform driver hooks (`iokit/`) |
| 04 | `crypto` | 6 | +432 | -9 | 441 | 18,258 B | BearSSL/PRNG fallback hooks (`libkern/crypto/`, `osfmk/prng/`) |
| 05 | `mach` | 3 | +34 | -6 | 40 | 2,755 B | Mach IPC (`mach_port.c`), kernel debug, and `printf` hooks |
| 06 | `vm-shared-region` | 4 | +53 | -4 | 57 | 5,164 B | Shared cache slide clamp, dyld pager, non-PAC arm64e VM fixups |
| 07 | `bsd-process` | 10 | +139 | -6 | 145 | 9,981 B | BSD init/shutdown, iOS 27 syscalls (`dup3`, `aio_*`), `posix_spawn`, `pthread`, sysctl |
| 08 | `vfs-amfi-sandbox` | 6 | +131 | -1 | 132 | 8,287 B | VFS, code signing, trustcache, lockdown mode, AMFI hooks |

Guard classification across the 69 modified stock Apple files:
- `sweet-guarded`: 36 (`#if`/`#ifdef` referencing `ARM64_BOARD_CONFIG_SWEET`, `SWEET`, `SWEET_HFS`, or `CONFIG_SWEET`)
- `arch-guarded`: 6 (`!defined(APPLE_ARM64_ARCH_FAMILY)`, `!defined(HAS_APPLE_PAC)`, `!__has_feature(ptrauth_calls)`, `defined(__arm64__)`)
- `build/table`: 14 (Makefiles, `conf/files*`, `config/MASTER`, `syscalls.master`, `makesyscalls.sh`)
- `unguarded`: 13 (mostly iOS 27 ABI / generic Linux-host compatibility edits)

## Apple-File Hygiene Rules (for `FS-01`, `KRN-04`, `DSP-01`, `GPU-01`, `SYS-01`)

To keep `xnu/src/` mechanically rebaseable onto future Apple XNU releases (iOS 27.x / iOS 28):

1. **Isolate new code in `Sweet*` / `sweet_*` files.** All SM7250 / Pixel 5 drivers, filesystem
   ports, and platform helpers MUST live in newly added (`A`) files registered via 1-line entries
   in `*/conf/files*`.
2. **Keep stock Apple edits minimal.** Limit inline changes in existing Apple files (`M`) to thin
   1–5 line call-out hooks into `sweet_*` helpers. Do not exceed **100 changed lines (`ins + del`)**
   in any newly edited stock Apple file.
3. **Guard platform-specific edits.** Wrap SM7250-specific hooks in
   `#if defined(ARM64_BOARD_CONFIG_SWEET)` (or `#if defined(CONFIG_SWEET)` / `#if SWEET_*` where
   appropriate). Use arch guards (`!defined(HAS_APPLE_PAC)`, `!defined(APPLE_ARM64_ARCH_FAMILY)`)
   for generic non-Apple ARM64 behavior.
4. **Never delete stock Apple files (`D`).** Disable unused Apple modules in `config/MASTER*` or
   `*/conf/files*` instead.
5. **Respect the merge budgets.** `tools/xnu-diff-audit.py --check` enforces:
   - Modified stock Apple files: `<= 85` (baseline: `69`)
   - Total modified stock Apple churn: `<= 3,000` lines (baseline: `2,238`)
   - Per-file limit: `<= 100` changed lines (`ins + del`), except the 6 grandfathered KRN-01/KRN-02
     files pinned at their exact baseline caps so they cannot grow further:
     - `xnu/src/osfmk/arm64/sleh.c` (`<= 387` — PAC/arm64e trap emulation; post-`USR-01` extraction candidate)
     - `xnu/src/osfmk/prng/prng_random.c` (`<= 148` — BearSSL/ChaCha PRNG fallback)
     - `xnu/src/pexpert/arm/pe_serial.c` (`<= 146` — SWEET framebuffer console backend)
     - `xnu/src/pexpert/arm/pe_fiq.c` (`<= 144` — SM7250 GICv3 redistributor/FIQ init)
     - `xnu/src/osfmk/arm64/cpu.c` (`<= 102` — SM7250 PSCI secondary CPU start)
     - `xnu/src/osfmk/arm64/start.s` (`<= 101` — SM7250 early boot / MMU markers)
   - Zero uncategorized (`other`) modified Apple files (add an explicit topic rule in
     `tools/xnu-diff-audit.py` if a new subsystem is genuinely needed).
   - Every topic patch applies cleanly in isolation and sequentially via `git apply --check`
     against `xnu-12377.121.6-base`.

## Pre-Merge Audit Commands

Run before merging any kernel task branch into `main`:

```sh
# Full per-topic and per-file audit + budget/rebaseability check (must exit 0)
python3 tools/xnu-diff-audit.py --check

# Compact summary check against HEAD (ignoring unstaged working-tree edits)
python3 tools/xnu-diff-audit.py --target HEAD --summary --check

# Export per-topic patch series and verify `git apply --check` against stock base
python3 tools/xnu-diff-audit.py --export-patches /tmp/xnu-patches
rm -rf /tmp/xnu-patches

# Machine-readable JSON report
python3 tools/xnu-diff-audit.py --check --json
```
