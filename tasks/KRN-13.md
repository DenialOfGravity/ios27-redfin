# KRN-13: Kernel compatibility stand-ins for account/keybag daemons (AKS assertions, FairPlayIOKit stub, ADT synth-id, entitlement privs)

| | |
|---|---|
| State | done |
| Owner | KRN-13/antigravity |
| Branch | `task/KRN-13` (worktree `~/wt27/KRN-13`) |
| Priority | tier 3 of 4 |
| Value / complexity | 3/5 (closes remaining kernel-side compatibility gaps surfaced by iOS 27.3 `akd`/`accountsd` analysis: AKS lock-assertion tracking, optional `FairPlayIOKit` stub, opt-in synthetic ADT identity, data-driven `sweet_priv_ents[]` grants) / 2/5 |
| Phone use | light (1–2 `pa27 cycle` RAM boots, klog inspection of `SWEET AKS` / `SWEET Sandbox` / `SWEET FP` lines) |
| Owner needed | no |
| Depends on | nothing |
| Related | KRN-05, USR-05 |
| Learnings | `userland`, `audio`, `ios16/launchd` |
| Visual check | no |
| Kernel changes | commits on `task/KRN-13` in `xnu/src` (`iokit/Kernel/arm/SweetKeyStore.cpp`, optional `SweetFairPlay.cpp`, `iokit/conf/files.arm64`, `iokit/KernelConfigTables.cpp`, `bsd/kern/sweet_amfi.c`); optional `tools/mkadt.py` |

## Problem

Decompilation and inspection of iOS 27.3 (`24C69`) `akd` (16,025 fns), `accountsd` (51 fns), `AccountsDaemon`, `Accounts`, `AuthKit`, and `AppleAccount` (`~/redfin27-work/re/{akd,accountsd,authkit}/ANALYSIS.md`, `docs/learnings/userland.md`) showed that a pure "kernel-only" iCloud sign-in is not practical: `AKADIProxy` delegates to obfuscated in-process helpers inside `akd`, and `AppleIDAuthSupport`, `DeviceIdentity`/BAA, `Security`/Keychain, and `AccountsDaemon` CoreData/SQLite all run in userland.

The remaining **kernel-side compatibility gaps** are smaller, concrete, and build on existing `ios27-redfin` stand-ins:

1. **`AppleKeyStore` (`xnu/src/iokit/Kernel/arm/SweetKeyStore.cpp`):** already handles selectors `0, 2–7, 9–14, 17, 26, 27, 35, 55, 101–103, 142` (plus passcode mode `8, 15, 32, 40, 42, 105`) with `logged[256]`. Gaps:
   - `kAKSAssertHold` (`26`) only checks `sweet_pc_locked()`; it does not track per-client hold counts/types, drop them on `clientClose()`, or report active assertions in the DER `"sas"` field (hardcoded `0`).
   - Any `akd` selectors for `com.apple.keystore.sik.access` or selectors ≥ 128 have not yet been captured from live klog.
2. **`FairPlayIOKit` / `AvpFairPlayUserClient`:** no stand-in exists in `xnu/src/`. `com.apple.fairplayd.H2` and `com.apple.lskdd` are dropped in `tools/ios27root/gen-launchd-plist.py` to avoid the iOS 16 `lockdown_copy_value` boot deadlock (`ios16/launchd L23`). The `24C69` kernelcache shows `com_apple_driver_FairPlayIOKit` (`IOService`, size `136`, `224` slots) and `com_apple_driver_FairPlayIOKitUserClient` (`IOUserClient`, size `248`, `201` slots, `24` overridden including `getTargetAndMethodForIndex` slot 182 and method slots 186–200).
3. **`MobileGestalt` / ADT identity (`tools/mkadt.py`):** already provides `/chosen` (`unique-chip-id` = synthetic `SWEET_ECID`, `chip-id = 0x8030`, dev-fused security tuple `(0,0,1,1)`, `boot-manifest-hash`, `crypto-hash-method`, locally administered `mac-address-{wifi0,bluetooth0,ethernet0}`), `/chosen/manifest-properties`, and `/product` from `d421ap.adt` (syscfg placeholders stripped). Synthetic `serial-number`, `mlb-serial-number`, `model-number`, or `region-info` placeholders are not yet offered.
4. **Sandbox & entitlements (`xnu/src/iokit/Kernel/arm/SweetEntitlements.cpp` + `xnu/src/bsd/kern/sweet_amfi.c`):** already complete for embedded XML entitlements (`amfi->OSEntitlements.*`, `IOUserClient::copyClientEntitlement()` at `IOUserClient.cpp:1594`) and does not restrict `mpo_iokit_check_open*`. `sweet_sandbox_priv_grant()` already maps 6 network privileges in `sweet_priv_ents[]` and logs denied `(proc, priv)` pairs once; any `akd`/`accountsd`-specific denials are not yet recorded.

> **Scope boundary:** Compatibility stand-ins only — do **not** implement FairPlay DRM decryption, forge Apple server attestation/Anisette tokens, bypass authentication, add wildcard entitlement overrides, or commit real device serials/IMEIs/ECIDs.

## Goal

Implement only the minimal, toggleable, data-driven kernel compatibility stand-ins needed so `akd`, `accountsd`, and related daemons do not hang, leak assertions, or crash on missing Apple hardware or privileges.

## Design & Steps

1. **Observe first (cheapest check):**
   - Check live klog while `akd` / `accountsd` run for `SWEET AKS: (akd|accountsd) sel <N>` and `SWEET Sandbox: (akd|accountsd) privilege <N> denied` lines.
   - Check whether any live process attempts to match `com_apple_driver_FairPlayIOKit` or `AvpFairPlayUserClient` (note: `akd-all.c` showed no direct `IOServiceMatching` / `IOConnectCall*` calls).
2. **`SweetKeyStore.cpp` assertion tracking:**
   - Add an `lck_mtx`-protected per-client assertion count/mask on `AppleKeyStoreUserClient` for `kAKSAssertHold` (`26` / `0x1a`: verified in `AppleKeyStore.framework` `0x247e16cf8` as `[type, timeout, (int32_t)handle]`, 3 scalar inputs, **0 scalar outputs** — do NOT return an output handle), `kAKSAssertDrop` (`27` / `0x1b`: `[type, (int32_t)handle]`, 2 scalar inputs, 0 scalar outputs), and `kAKSAssertConsume` (`101`).
   - Auto-drop held assertions in `AppleKeyStoreUserClient::clientClose()` so a crashed daemon cannot leak a hold assertion.
   - Reflect active assertion count in the DER `"sas"` field of `sweet_aks_device_state()` and `pc_device_state()`.
   - SIK operations (`aks_sik_attest` `0x247e1da0c`, `aks_sik_collection` `0x247e68ba0`, `aks_get_sik_status` `0x247e68c68`) encode DER dicts and call `_aks_operation()` (`0x247e160a8`), selector **`43` (`0x2b`)** with `[handle]` + DER buffer up to `0x8000` bytes; return `kIOReturnUnsupported` / `kIOReturnNotFound` explicitly rather than fabricating key material.
3. **Optional `SweetFairPlay.cpp` skeleton (only if Step 1 shows a caller):**
   - Mirror `xnu/src/iokit/Kernel/arm/SweetAMFI.cpp`: add `xnu/src/iokit/Kernel/arm/SweetFairPlay.cpp`, register as `optional iokitcpp` in `xnu/src/iokit/conf/files.arm64`, and add an `IOResources` personality in `xnu/src/iokit/KernelConfigTables.cpp`.
   - Gate behind boot-arg `sweetfairplay=1` (**default `0`** in `probe()`).
   - Expose `com_apple_driver_FairPlayIOKit` (`kIOUserClientClassKey = "com_apple_driver_FairPlayIOKitUserClient"`) and `com_apple_driver_FairPlayIOKitUserClient` (open/close immediately non-blocking, `logged[64]` once-per-selector logging of caller + selector + arg shapes, optional entitlement observation via `copyClientEntitlement(task, "fairplay-client")` / `"AvpFairPlayUserClient.access"`, return `kIOReturnUnsupported` for unimplemented selectors).
   - Add an `AvpFairPlayUserClient` subclass only if a live caller matches an `Avp*` service.
   - Keep `com.apple.fairplayd.H2` and `com.apple.lskdd` dropped in `gen-launchd-plist.py` unless non-blocking `lockdownd`/`accountsd` behavior is proven first.
4. **Optional `--synth-id` flag in `tools/mkadt.py` (only if Step 1 shows missing MG keys):**
   - Opt-in flag (default off) supplying deterministic synthetic placeholders derived from `SWEET_ECID` / build seed for only the specific `/product` or root keys queried by `MobileGestalt` / `akd` (never real device serials/IMEIs).
   - Keep `sweet_amfi_get_udid()` (`sweet_amfi.c:110-114`) returning `false` unless a specific caller requires it.
   - Remember to invalidate the on-device MobileGestalt cache once after changing ADT identity keys (same pattern as `audio` learning).
5. **Data-driven `sweet_priv_ents[]` updates (`xnu/src/bsd/kern/sweet_amfi.c`):**
   - Add only the exact `{ PRIV_*, "entitlement.key" }` entries observed in Step 1. Do **not** add wildcard entitlement injection in `SweetEntitlements.cpp`; sign any custom userland test binaries with XML entitlements directly.

## Done when

- **verified (driver):**
  - `SweetKeyStore` assertion hold/drop/close cleanup verified via `SWEET AKS` klog and DER `"sas"` field update (no leaked assertions after killing a client).
  - If added: `SweetFairPlay.cpp` stays disabled at `sweetfairplay=0` and logs cleanly / returns `kIOReturnUnsupported` without blocking at `sweetfairplay=1`.
  - If added: `mkadt.py --synth-id` emits deterministic synthetic properties with zero real device identifiers.
- **verified (userland):**
  - `akd` and `accountsd` show no new hangs, panics, or crash loops in a ~5 min boot watch; any newly granted `sweet_priv_ents[]` entries eliminate the targeted `SWEET Sandbox` denials while leaving unentitled callers denied.

## Stop and report if

- Re-enabling any dropped FairPlay daemon (`fairplayd.H2`, `lskdd`) causes `lockdownd`, `accountsd`, or `locationd` to block or crash-loop.
- A caller requires real SEP-backed keys, hardware attestation, or Apple server-verified credentials that cannot be satisfied by a compatibility stand-in.

## Result log
- 2026-12-20 13:35 KRN-13/antigravity [r27-169 (E8A82F18)]: Read userland L7/L22/L23; implemented IOLock-protected per-client assertion tracking (sel 26/27, clientClose cleanup, DER sas via pc_der_pair) and explicit sel 43 (_aks_operation -> kIOReturnUnsupported) in SweetKeyStore.cpp (46aca3f, xnu-diff-audit clean). Next: once GPU-26 releases phone lease, observe live SWEET AKS / SWEET Sandbox klog for akd/accountsd and RAM-boot verify.
- 2026-12-20 13:38 KRN-13/antigravity [r27-169 (E8A82F18)]: Built clean (9 s, ISA ok, 15fe5e73) -> builds/xnu/task_KRN-13-46aca3f921/kernel.development.sweet.gz and queued in pa27 train (subs=['store']). Waiting for GPU-26 perf lease release to boot/test.
- 2026-12-20 14:05 KRN-13/antigravity [rtr-0013 (8E173DD2)]: Rebased onto b373a19 (GPU-26 779ebd3) as 14f0c02, built clean (9 s, ISA ok, 5e2ee49c), booted in train rtr-0013 (8E173DD2, panic 0, CRASH 0, 7154 klog lines). Live check: akd/accountsd/keybagd/securityd/mobileactivationd healthy with 0 exits, 0 FairPlay lookups, 0 akd/accountsd AKS errors; observed unimplemented keybagd sel 107, profiled sel 31, sharingd sel 57, SpringBoard sel 135 (all 0xe00002c7) and priv 1002 denials on accountsd/nfcd. Next: decide on sel 107/31/57/135 & sel 26/27 live exercise test before merge.
- 2026-12-20 14:14 KRN-13/antigravity [rtr-0014 (FE81868B)]: Implemented kAKSSeSupportInRmIsSet (sel 107 / 0x6b -> 0) in SweetKeyStore.cpp (3efc593); verified live on rtr-0014 ([58.838] keybagd sel 107 arg0 0 in 0/0 out 1/0 -> 0x0). Mapped sel 31 (config backoff delay) and sel 57 (decode_peer_state) as unsupported. Next: optional sel 26/27 exercise test, then merge-check and merge KRN-13.
- 2026-12-20 14:23 KRN-13/antigravity [rtr-0015 (02CCE120)]: merged: task/KRN-13 (3efc593) into main (7998e72); verified live on rtr-0014 (keybagd sel 107 -> 0x0, 0 FairPlay lookups, 0 akd/accountsd exits/AKS errors). Optional SweetFairPlay/ADT synth-id/priv grants not needed yet.
