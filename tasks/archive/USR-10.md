# USR-10: Fix sweettrace format string (M24), sweetmon bind/auth/validation (M25), tool OOB/overflows, and Knobs.json drift (M30)

| | |
|---|---|
| State | done |
| Owner | unassigned |
| Branch | `task/USR-10` (worktree `~/wt27/USR-10`) |
| Priority | tier 2 of 4 |
| Value / complexity | 4/5 (fixes a format-string bug in `sweettrace -s`, hardens root `/dev/pmem` daemon `sweetmon`, removes hardcoded iOS 16 `BL` jump in `lsreg -p`, fixes stack/heap OOB bugs in `membw` and `imgdump`, and syncs `Knobs.json` with live kernel/Metal defaults) / 2/5 |
| Phone use | light (userland-only builds and deploys via `pa27`; no kernel reboot required) |
| Owner needed | no |
| Depends on | nothing (`USR-09` already merged on `main` via `a444831`, touching `sweetctl.c`/`main.m`, not `Knobs.json`) |
| Related | USR-09, SYS-04, TEL-03, KRN-10 |
| Learnings | `tooling`, `userland`, `state`, `usb` |
| Visual check | no |
| Kernel changes | none (userland only: `phone/tools/`, `phone/sweetctl/app/Knobs.json`, `phone/sweetctl/build.sh`; note `M28`/`venus_h264.c` tracked in `SYS-04` and `pdptest.c` in `TEL-03`) |

## Problem

Pass 2A of the read-only defensive codebase audit (`~/redfin27-scratch/gpu-audit-report.md`, audited at `7890024`; verified unchanged at `main` `9078c33`) found six Medium defects and minor hygiene gaps in `phone/tools/` and `phone/sweetctl/`:

1. **`sweettrace.c` format-string bug in `-s` rotate mode (Audit M24 — Medium):**
   - `phone/tools/sweettrace.c:396-397`: `rot_open()` passes user `-o` path `rf.pat` directly as the format string to `snprintf(rf.path, sizeof(rf.path), rf.pat, rf.idx)` whenever `'%'` is present.
2. **`sweetmon.c` `INADDR_ANY:5150` exposure, auth rate-limit, and input validation (Audit M25 — Medium):**
   - `phone/tools/sweetmon.c:1025, 1073, 1314, 1707, 2026, 2080, 2176-2186, 2401-2414, 2448-2459, 2586`: binds `INADDR_ANY:5150` (Wi-Fi `en0` + USB `ue0`) with plaintext token auth; `-k TOKEN` exposes token in argv; `read_key()` opens `/var/local/sweetmon.key` without `O_NOFOLLOW` or root/`0600` checks and truncates >255 B silently; `c->bad` resets per connection with no reconnect backoff; `cmd_pmem()`/`cmd_klog()` use `strtoull(..., NULL, 0)` without `endptr`/`errno` or `UINT64_MAX` wrap checks on `pa + off` / `pa + 8 + off`; `klog_poll()` omits `t >= kl.total`.
3. **`lsreg.m -p` hardcoded iOS 16 (`20H392`) `BL` offset on iOS 27.3 (Audit M26 — Medium):**
   - `phone/tools/lsreg.m:35-38, 55-72`: dereferences `imp + 0x28` assuming iOS 16 `-[LSApplicationWorkspace registerPlugin:]` layout and branches to that offset under `lsreg-ents.plist`'s broad entitlements; `LSREG_UID` uses unchecked `atoi()` and ignores `setgid()`/`setuid()` returns.
4. **`membw.c` stack buffer overflow and unchecked allocation/math (Audit M27 — Medium):**
   - `phone/tools/membw.c:38-42, 49-65, 69`: unchecked `threads = atoi(argv[1])` indexes `t[64]`/`j[64]` (`<= 0` divides by zero); `n = (size_t)atoi(argv[2]) << 20` sign-extends negatives; unchecked `malloc(n)`; unchecked `t1 - t0` / `t2 - t1`.
5. **`imgdump.c grep` unbounded `strlen()`/`printf()` past `__TEXT` section end (Audit M29 — Medium):**
   - `phone/tools/imgdump.c:48, 52-62, 233-244`: searches non-text `__TEXT` sections without guaranteeing NUL termination, then calls `printf("%.120s", b)` and `strlen(b)` unbounded to `end`; `slide()` underflows if `_dyld_get_shared_cache_range()` returns `NULL`; `write_out()` leaks `fd` and skips short-write/`EINTR` loops.
6. **`Knobs.json` range and default drift vs. live kernel and `HakiosMetal` (Audit M30 — Medium):**
   - `phone/sweetctl/app/Knobs.json:230-238, 282-292, 493-530, 1016-1044, 1064-1114, 1184-1204`:
     - `usbpoll` `max: 10000` vs. `sweet_usb.c:521` (`50..1000`, `0` off).
     - `vsynclock` `max: 7` vs. `sweet_fb_sysctl.c:175` (`0..1`; comment L157/162 also says `0` while code initializes `1`).
     - `wifisig` `default: 3` omitting bit `0x20` (`32`, `RSSI_BOUNDS`) vs. `redwood_apple80211.c:345` (`wifi_sig = 35`).
     - `cm`/`chg`/`chgsdp` defaults `0`/`0`/`500` vs. kernel `sweet_cm = 3`, `k9_on = 1`, `k9_sdp_ma = 900`.
     - `hm.deadfill` (`default: 1`, omits `0` vs. `render.cpp:712` default `2` on `__APPLE__`), `hm.cull` (`default: 0` vs. `render.cpp:720` default `2` on `__APPLE__`), `hm.defer` (`default: 0`, omits `2` vs. `HMPluginCommandBuffer.m:104` and `hm-env.default:20`).
7. **Pass 2A minor tool/build hygiene:**
   - `sweetmon.c:108-120, 233-250, 504, 531, 1493-1502, 1577-1579, 1699-1703, 1886-1893, 1914-1924, 1946-1963, 2343-2348, 2464`: `pmem_worker()` 4 MiB `z.blk` leak on `lzf_begin()` error; `drain()` `memcpy(..., 0)` with `ev == NULL`; negative `sub` in `tf_allow()`; `c *= 2` overflow guards; `swt_reduce()` `(nt + 1)` 64-bit / `swt_sort()` check; `cmd_trace()` `kbuf` validation and double `R` reply on `trace abort`; `tok_eq()` length comparison; `set_nb()` `F_GETFL < 0`; `-l LOGFILE` `O_NOFOLLOW`/warning; `port` range check; `klog_pump()` return check; free `kbuf` on `klog off`.
   - `sweettrace.c:262-267, 337-346, 390, 412-413, 448, 550, 712-725, 744-773, 800-806, 817-827, 859`: `rot_open()` `fclose(rf.f)` on header write error; `drain()` `memcpy(..., 0)` / `-m 0`; `qmax` overflow check; unchecked `strdup()`; negative `sub`; `__uint128_t` in `dur`/`abs_ns()`; clamped `end_abs - start_abs`; `seg_dropped` width; open output after `KERN_KDREMOVE`; `endptr`/`errno` checks.
   - `sweetstate.c:70-101, 124, 164, 184-190`, `xtrafetch.m:89`, `uiprobe.m:15-18, 223-233, 274, 295`, `tprobe.c:135-137, 168-181, 254`, `tsample.c:39-41, 132, 151, 161-169`, `prefs.m:18-21, 26-35`, `netsvc.m:48-65`, `nettest.m:16, 28-34, 42-55`, `openapp.m:34-37, 55`, `oslog.m:49-54, 60-66`, `oslogshow.m:51, 73, 101-102`, `psx.c:36-47`, `mgask.c:27-37`, `autolock.m:35-39`, `avplay.m:21, 31`, `mic_test.m:69, 102-103, 187-189`, `simpin.c:19-44`, and `phone/sweetctl/build.sh:16, 23` (`-Werror` and `plutil` check).

*(Out of scope here: `M28` `vtdecode.m` + `venus_h264.c` are noted in `SYS-04`, and `pdptest.c` in `TEL-03`.)*

## Goal

Close the format-string, exposure/validation, hardcoded-offset, stack/section-overread, and `Knobs.json` drift defects across `phone/tools/` and `phone/sweetctl/` with zero kernel changes and backwards compatibility for `pa27` collectors.

## Steps

1. **Commit 1 — `sweettrace.c` & `sweetmon.c` (M24, M25 + minors):**
   - Validate `rf.pat` in `sweettrace.c` to allow at most one integer placeholder (or expand manually), plus fix `rot_open()`, `drain()`, overflow, `strdup()`, and `strtoul()` minors.
   - In `sweetmon.c`, default bind to `192.168.7.2` / `127.0.0.1` with an explicit `--bind 0.0.0.0` opt-in for Wi-Fi workflows (check `tools/agent/sweetmon/collector.py` and `README.md` before changing the default!), add reconnect auth backoff, harden `read_key()` (`O_NOFOLLOW`, root/`0600`, reject truncated lines), validate `pa`/`kbuf`/`port` with `endptr`/`errno` + overflow guards, require `t >= kl.total` in `klog_poll()`, and fix the `sweetmon.c` minors.
2. **Commit 2 — `lsreg.m`, `membw.c`, `imgdump.c`, and smaller `phone/tools/` minors (M26, M27, M29 + minors):**
   - Disable the hardcoded iOS 16 `+0x28` `BL` jump in `lsreg.m -p` on iOS 27+ (call `[ws registerPlugin:u]` directly) and validate `LSREG_UID` + `setgid()`/`setuid()`.
   - Bound `1 <= threads <= 64`, `1 <= mb <= 4096`, `malloc()`, and timing deltas in `membw.c`.
   - Bound `imgdump.c grep` with `strnlen(b, (size_t)(end - b))`, guard `slide()` against `NULL`, and loop/close `fd` cleanly in `write_out()`.
   - Apply the concise defensive fixes to `sweetstate.c`, `xtrafetch.m`, `uiprobe.m`, `tprobe.c`, `tsample.c`, `prefs.m`, `netsvc.m`, `nettest.m`, `openapp.m`, `oslog.m`, `oslogshow.m`, `psx.c`, `mgask.c`, `autolock.m`, `avplay.m`, `mic_test.m`, and `simpin.c` (do not add `simpin` to `build.sh`).
3. **Commit 3 — `phone/sweetctl/app/Knobs.json` & `build.sh` (M30 + minors):**
   - Fix `usbpoll`, `vsynclock`, `wifisig`, `cm`, `chg`, `chgsdp`, `hm.deadfill`, `hm.cull`, and `hm.defer` ranges/options/defaults to match current kernel and `HakiosMetal` code; flag legacy iOS 16 `mtl2-*` entries clearly (or confirm before removing).
   - Enable `-Werror` in `phone/sweetctl/build.sh` and remove `|| true` on `plutil` conversion failure (or log clearly when failing).
4. Build with `bash phone/tools/build.sh` (includes `sweetctl/build.sh`), run host tests (including `tools/agent/sweetmon/e2e-test.sh` if applicable), deploy to phone, and smoke-test.

## Done when

- **verified (driver):**
  - `phone/tools/build.sh` and `phone/sweetctl/build.sh` build cleanly with zero new warnings; `Knobs.json` validates cleanly against live `xnu/src` sysctls.
  - Host check / `sweetmon` `e2e-test.sh` passes; `sweettrace -s` rejects unsupported format strings in `-o` while accepting normal `%03d` patterns; `membw` rejects `threads=0`/`65`; `sweetmon` rejects invalid `pa` strings and non-`0600`/symlinked keyfiles.
- **verified (userland):** `pa27 snap`, `pa27 trace`, `pa27 ui`, `imgdump grep`, `lsreg -l`, and `SweetControl.app` (`usbpoll`/`vsynclock`/`wifisig`) work live with 0 new `CRASH`es and 0 drift after updating `state/redfin.toml` if binaries are promoted.

## Stop and report if

- Any active workflow launches `sweetmon -D` over Wi-Fi (`en0`) without `--bind 0.0.0.0` (verify startup script / launchd plist before flipping the default bind address).
- `sweetctl` or `Knobs.json` contains phone-local overrides at `/var/local/sweetctl/knobs.json` that differ from the repo file.
- `lsreg -p` is relied upon by an active plugin workflow needing an iOS 27-specific symbol lookup.

## Result log
- 2026-12-19 04:14 USR-10/gemini [r27-151 (B039D71A)]: merged: task/USR-10 (8fb413b) into main. Fixed sweettrace -s format string (M24), hardened sweetmon default USB bind/keyfile/auth-backoff/PA validation (M25) + collector.py Wi-Fi --bind opt-in, removed lsreg -p iOS 16 BL jump (M26), bounded membw (M27) and imgdump grep (M29), fixed Pass 2A phone/tools minors, synced Knobs.json ranges/defaults (M30), enabled -Werror in sweetctl/build.sh, removed rebuilt tools from ios27-bootstrap.sha256, and updated state/redfin.toml (21 tools). Verified (driver): phone/tools & sweetctl build clean with 0 new warnings; ios27-userland f04d6d7f56 built; e2e-test.sh 49/50 pass (1 pre-existing speed/ping timing race); state apply & diff 0 drift, 0 cs_invalid_page. Verified (userland): live phone checks on r27-151 confirmed sweettrace -s rejects %s/%n and accepts %03u, membw rejects 0/65, sweetmon rejects bad-perm/symlink keyfiles + invalid/wrapping PA/klog strings and refuses Wi-Fi:5150 while USB:5150 serves pa27 snap/trace/ui (22 targets), imgdump grep, lsreg -l, live sysctls match Knobs.json, 0 CRASH/panic. Not pushed.
