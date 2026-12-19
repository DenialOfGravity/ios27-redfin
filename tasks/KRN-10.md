# KRN-10: Harden kernel TCP/UDP servers (H10), fix replay stack OOB (H11), and harden poke/files/usb/pmem/vmmu

| | |
|---|---|
| State | done |
| Owner | unassigned |
| Branch | `task/KRN-10` (worktree `~/wt27/KRN-10`) |
| Priority | tier 1 of 4 |
| Value / complexity | 5/5 (closes unauthenticated `INADDR_ANY` kernel-privilege TCP 2223 / UDP 5141 exposure, a signed-overflow stack OOB in USB touch replay, a `/dev/pmem` negative-offset wrap, a `SweetVideoMMU`/`SweetSurface` pin race, and `sweet_poke`/`sweet_files`/`sweet_usb` concurrency/wedge bugs) / 3/5 |
| Phone use | medium (1–2 `pa27 cycle` RAM boots, USB `ue0` file/cmd smoke checks, `touch-replay` bounds checks, `/dev/pmem` and `/dev/vmmu` negative-case checks, short uptime watch) |
| Owner needed | no |
| Depends on | nothing (`KRN-08` and `GPU-19` already merged on `main`) |
| Related | KRN-08, KRN-09, USB-01, USR-10, SYS-04 |
| Learnings | `usb`, `stability`, `surface`, `tooling` |
| Visual check | no |
| Kernel changes | commits on `task/KRN-10` in `xnu/src` (`bsd/dev/sweet_files.c`, `bsd/dev/sweet_usb.c`, `bsd/dev/sweet_poke.c`, `bsd/dev/sweet_pmem.c`, `bsd/dev/sweet_vmmu.c`, `iokit/Kernel/arm/SweetVideoMMU.cpp`) |

## Problem

Pass 2B of the read-only defensive codebase audit (`~/redfin27-scratch/gpu-audit-report.md`, audited at `7890024` / `72a4c4b`; verified unchanged through `main` `9078c33` except `SweetSurface.cpp` +1 line after `GPU-19` `9295f03`) identified two High and six Medium defects in kernel control, memory, network, and SMMU paths:

1. **Unauthenticated `INADDR_ANY` kernel-privilege servers (Audit H10 — High):**
   - `xnu/src/bsd/dev/sweet_files.c:411-412`: TCP `2223` binds `htonl(INADDR_ANY)` with no authentication, peer-IP check, or interface check, executing `PUT`/`GET`/`READ`/`MKDIR`/`LINK`/`RM`/`CHMOD` under `vfs_context_kernel()`.
   - `xnu/src/bsd/dev/sweet_usb.c:2720-2721, 2822`: UDP `5141` binds `htonl(INADDR_ANY)` with no interface/source filtering, executing `sweet_poke_run()`, synthetic touch/key/replay, `sync`, `panic`, `reboot`, and `hardreboot`. (Note: `tools/agent/sweetmon/collector.py:2190`, `exp-run.py:197`, and `touch-replay.py:318` send to broadcast `192.168.7.255`; `labtrace.sh:16` sends to `192.168.7.2`; `phone/sweetctl/sweetctl.c:693` sends `p scanout corners` to `127.0.0.1:5141`.)
2. **Signed `int` overflow in `ud_num()` bypassing `ud_replay_cmd()` bounds checks (Audit H11 — High):**
   - `xnu/src/bsd/dev/sweet_usb.c:2444-2454, 2554-2555, 2583-2586, 2654-2661`: `ud_num()` parses digits into signed `int` without overflow guards; negative wraparound bypasses `f > UD_RP_ORIENT` and `d`/`x`/`y` upper-bound checks, truncates to `(uint8_t)f`, and lets `ud_rp_thread()` index stack arrays `down[10]`, `lx[10]`, and `ly[10]` out of bounds.
3. **Unlocked `poke_map[POKE_MAPS]` race and delay overflow in `sweet_poke.c` (Audit M33 — Medium):**
   - `xnu/src/bsd/dev/sweet_poke.c:45-62, 83`: shared between `poke_thread()` (boot script) and `ud_cmd_thread()` (UDP `5141`) without a lock; writes `.va` (L56) before `.page` (L57), and `poke_sleep_ms()` overflows `(int)ms * 1000` for `ms > 2,147,483`.
4. **`sweet_files.c` allocation, loop, truncation, and TOCTOU defects (Audit M34 — Medium):**
   - `xnu/src/bsd/dev/sweet_files.c:100-110, 143-161, 174-190, 214-248, 343-344, 363-364, 404, 450-468`: unchecked `sf_buf = kalloc_data(...)` (L404); infinite loop in `sf_send()` if `sock_send()` returns `0` with `sent == 0`; silent `sf_line()` truncation at 1,099 B leaving remainder as payload; unchecked `sf_dec()`/`strtoul()` (malformed `PUT` can truncate target to 0 B); `sf_put()` drains full `size` on `vnode_open()` failure and calls path-based `sf_setattr()` after `vnode_close()`; unlocked `sf_req`/counter reads in `sweet_files_cmd()`.
5. **`sweet_usb.c` `nl_send_polled()` concurrency races and stale TRB scan (Audit M35 — Medium):**
   - `xnu/src/bsd/dev/sweet_usb.c:1593-1719, 2742, 2816`: `sweet_netlog_polled()` / `nl_send_polled()` touch `DEPCMDPAR0..2(EP_TX)`/`DEPCMD(EP_TX)` and `ud_rsc[EP_TX]`/`ud_xact[EP_TX]`/`ud_tx_trb`/`ud.tx_busy` without `ud.lock` or an in-flight guard during live `reboot`/`hardreboot` (and IRQ/`panic`), share unlocked `static buf[4096], pl[NL_PAYLOAD]`, and scan stale `ud_txb_va` TRBs in `nl_tx_hw_busy()` even during single-TRB TX.
6. **`sweet_usb.c` single-TRB `tx_busy` wedge, `key MS` overflow, and latent `used[2]` OOB (Audit M36 — Medium):**
   - `xnu/src/bsd/dev/sweet_usb.c:873, 1207-1208, 1412-1417, 2765-2775, 2907-2927`: single-TRB `ud_tx_kick_locked()` ignores `ud_epcmd()` error (wedges `ud.tx_busy` until the 3 s watchdog; `ud_rx_arm()` sets `ud_rx_ring_active` before checking `ud_epcmd()`); `key N [MS]` overflows signed `int ms` bypassing `ms > 5000`; latent `used[2]` (128-bit) OOB if SMMU reports `ncb > 128` (SM7250 has `<= 128`).
7. **`sweet_pmem.c` negative `VCHR` offset wraps `pa + n` past Venus window guard (Audit M37 — Medium):**
   - `xnu/src/bsd/dev/sweet_pmem.c:226, 228, 238, 244`: confirmed reachable via `vfs_vnops.c:1171, 1380` and `spec_vnops.c:583, 603, 725, 748` (root-only `/dev/pmem` `0600`). Negative `off_t` at the top page below 2^64 wraps `pa + n` to `0`, bypassing line 238 when `pm_venus != 0` and producing an out-of-range kernel VA at line 244.
8. **`sweet_vmmu.c` + `SweetVideoMMU.cpp` L1 validation, locking, clone, and `pinCount` defects (Audit M40 — Medium):**
   - `xnu/src/bsd/dev/sweet_vmmu.c:225-249, 270-277, 404, 619-642`: `vmu_attach()` takes unvalidated `TTBR0` when `a->l1 == 0` and `vmu_l1_fix()` maps it via `ml_io_map_unmappable(..., VM_WIMG_IO)` without checking `vmu_l1 != 0` or `!pmap_valid_address(vmu_l1)`; `vmu_drop()` calls `sweet_vmmu_unpin()` while holding `sweet_vmmu_lock`; `vmu_clone()` drops `sweet_vmmu_lock` without reserving the minor.
   - `xnu/src/iokit/Kernel/arm/SweetVideoMMU.cpp:81, 86-90` vs. `xnu/src/iokit/Kernel/arm/SweetSurface.cpp:1739, 1798-1810` (shifted +1 line after `GPU-19` `9295f03`): `sweet_vmmu_pin_surface()` increments `s->pinCount` and reads/retains `s->memory` without `sweet_surface_lock`, leaving a narrow TOCTOU window against purge/release.
9. **Adjacent minors in these files:**
   - `sweet_pmem.c:413, 517-518`: `(unsigned)size` truncation in `flush_dcache64()`; `sysctl_sweet_venus` leaves `pm_venus = value` if `pm_ven_map()` fails.
   - `sweet_usb.c:607-616, 1553, 1579, 2183, 2382, 2468-2474, 2625-2626, 2969-2974, 3320, 3338-3355`: raw `SYSCTL_INT` handlers, `ud_touch_cmd()` `ms` cap / `(x2 - x1) * i` overflow, `ud_tx_diag()` 1 ms poll under `ud.lock`, `ud_replay_cmd("begin ")` freeing old buffer before validating `n`, unchecked `pmap_find_phys() != 0` under `sweetusbsmmu=1`, unlocked `ud_netlog_thread()` reads, boot-time `KMA_PERMANENT` leak if `pmap_find_phys() == 0`.
   - `sweet_files.c:268-276` & `sweet_poke.c:88-123, 217`: `sf_get()` advances `off += chunk` on short read; `poke_num()` ignores `uint64_t` overflow and `case '@'` multiplies `a * POKE_TICKS_S` unchecked.
   - `sweet_vmmu.c:252, 670-672, 728, 1274, 1303, 1389-1396, 1468`: `VMMU_SYNC` skips `client` ownership check; `vmu_attach()` does not reject `MDP_SMMU_CB` (CB2); `sysctl_sweet_vmmu` reads `vmu_nents` unlocked; plain reads of `mdp_mmu_on`; stale slot metadata on eviction `mdp_set_ptes_locked()` failure.

## Goal

Eliminate unauthenticated non-USB exposure on kernel debug servers, close the replay stack OOB and `/dev/pmem` negative-offset wrap, and harden `sweet_poke.c`, `sweet_files.c`, `sweet_usb.c`, and `sweet_vmmu.c`/`SweetVideoMMU.cpp` without breaking `pa27` USB Ethernet tooling or `SweetControl` corners toggle.

## Steps

1. **Commit 1 — `sweet_files.c` + `sweet_poke.c` (H10 TCP 2223, M34, M33, minors):**
   - Bind TCP `2223` to `192.168.7.2` and verify peer subnet `192.168.7.0/24` (optional lab boot-arg if `INADDR_ANY` is ever needed for bring-up).
   - Check `sf_buf != NULL`, return `EPIPE` on `sent == 0`, return `ENAMETOOLONG` on missing `'\n'`, strictly validate mode/offset/size before opening/truncating, bail cleanly on `vnode_open()` failure, apply `vnode_setattr(vp, ...)` before `vnode_close()`, fix `sf_get()` short-read offset advance, and snapshot `sf_req`/counters under `sweet_files_lock`.
   - Guard `poke_map[]` with a mutex (writing `.page` before `.va`), clamp `poke_sleep_ms()` (or use `uint64_t` `delay_for_interval()`), and check `uint64_t` overflow in `poke_num()` / `case '@'`.
2. **Commit 2 — `sweet_usb.c` (H10 UDP 5141, H11, M35, M36, minors):**
   - Enable `IP_RECVIF` and check incoming interface (`ue0`) + source subnet `192.168.7.0/24` so broadcast `192.168.7.255` from `tools/agent/` continues working; restrict loopback `127.0.0.1` strictly to `p scanout corners` (matching `sweetctl.c:693`; optionally note follow-up sysctl migration). Keep an opt-in lab boot-arg if needed.
   - Change `ud_num()` to parse into `uint64_t` rejecting overflow, require `f >= 0 && f <= UD_RP_ORIENT && d >= 0 && x >= 0 && y >= 0` in `ud_replay_cmd()`, validate `n` before freeing old buffer in `begin`, and guard `if (s->f < 10)` in `ud_rp_thread()`.
   - Gate non-panic `sweet_netlog_polled()`/`nl_send_polled()` with an atomic `nl_in_flight` flag and `lck_mtx_try_lock(ud.lock)`, scan `ud_txb_va` only when `ud_tx_trb == ud_txb_va`, return `int` from `ud_start_trb()` clearing `ud.tx_busy`/`ud_rx_ring_active` on error, clamp `ms` inside the digit loop in `key` and `ud_touch_cmd()`, bound `c < 128` / `ncb <= 128` in `ud_smmu_setup()`, and clean up the `sweet_usb.c` minors above.
3. **Commit 3 — `sweet_pmem.c`, `sweet_vmmu.c`, and `SweetVideoMMU.cpp` (M37, M40, minors):**
   - Reject `uio_offset(uio) < 0` with `EINVAL` in `pm_rw()`, rewrite line 238 as `pa >= PM_VEN_PA && pa < PM_VEN_PA + PM_VEN_LEN && n <= (PM_VEN_PA + PM_VEN_LEN) - pa`, avoid `(unsigned)size` truncation at line 413, and revert `pm_venus` if `pm_ven_map()` fails.
   - Reject `vmu_l1 == 0` or `pmap_valid_address(vmu_l1)` in `vmu_attach()`/`vmu_l1_fix()`, reject `MDP_SMMU_CB` in `vmu_attach()`, add `client` check in `VMMU_SYNC`, defer `sweet_vmmu_unpin()` outside `sweet_vmmu_lock`, reserve minors cleanly in `vmu_clone()`, use atomics on `mdp_mmu_on`, and fix `SweetVideoMMU.cpp:86-90` to read/retain `s->memory` (and check `pinCount`) under `sweet_surface_lock`.
4. Build kernel, run `python3 tools/xnu-diff-audit.py --check`, RAM-boot via `pa27 cycle`, and run smoke checks.

## Done when

- **verified (driver):**
  - Kernel builds cleanly with zero new warnings; `tools/xnu-diff-audit.py --check` passes.
  - USB `ue0` tooling (`pa27 status`, `pa27 put`/`get` over TCP `2223`, UDP `5141` broadcast/unicast `p` / `replay` / `tap`, and `sweetctl corners`) continues working normally, while non-`ue0` / unexpected loopback commands are rejected.
  - Invalid/out-of-range `replay add`, `key` duration, `/dev/pmem` negative-offset reads/writes, and invalid `/dev/vmmu` `TTBR0`/sync requests fail cleanly with expected errors and zero panics.
  - Normal `reboot` / `hardreboot` logs flush cleanly with no DWC3 TX wedge.
- **verified (userland):** >=5 min uptime on `pa27` with 0 panics, 0 new `CRASH` lines, normal USB transfer speed, display/touch, Wi-Fi, and `SweetControl` corners toggle working.

## Stop and report if

- `IP_RECVIF` filtering on UDP `5141` blocks any legitimate `pa27` / `sweetmon` / `labtrace.sh` / `touch-replay.py` call site (check all callers in `tools/` before committing).
- Locking `sweet_surface_lock` inside `sweet_vmmu_pin_surface()` introduces a lock-order conflict with `sweet_owner_lock` or `sweet_mdpmmu_lock` (inspect `SweetSurface.cpp` lock ordering first).
- Any change to `sweet_netlog_polled()` suppresses panic-time crash flushes (keep panic path lockless/guarded separately from live `reboot`).

## Result log
- 2026-12-19 01:46 KRN-10/gemini [rtr-0008 (1979D8DD)]: Read learnings usb L1-L4, tooling L3/L6/L7/L11, stability L1-L2, surface L1-L2. Committed 3 hardening commits on task/KRN-10 (sweet_files/sweet_poke, sweet_usb, sweet_pmem/sweet_vmmu/SweetVideoMMU/SweetSurface). Next: build kernel and RAM-boot via pa27 cycle for smoke checks.
- 2026-12-19 01:56 KRN-10/gemini [r27-146 (276152D0)]: merged: task/KRN-10 (9244839, merge c89db24) verified (driver+userland) on r27-146 (276152D0, 316.5 s uptime, 0 panics, 0 CRASH): TCP 2223 bound to 192.168.7.2 + subnet check + M34 fixes; UDP 5141 IP_RECVIF ue0/lo0 filtering + H11 replay OOB + M35/M36 netlog/TRB/SMMU/key/sysctl fixes; sweet_poke M33; sweet_pmem M37 negative-offset/wrap; sweet_vmmu + SweetVideoMMU/SweetSurface M40 L1/CB2/sync/unpin/pinCount fixes.
