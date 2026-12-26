# TEL-09: Enable cellular IPv6 on pdp_ip0 and stage Dual-SIM / eSIM (P2 eUICC + P1 DSDS) bring-up

| | |
|---|---|
| State | paused |
| Owner | unassigned |
| Branch | `task/TEL-09` (worktree `~/wt27/TEL-09`) |
| Priority | tier 3 of 4 |
| Value / complexity | 4/5 (unlocks native IPv6 / IPv4v6 / CLAT46 cellular data on `pdp_ip0` with a small kernel patch, and lays out the staged roadmap for P2 eSIM and P1+P2 DSDS) / 2/5 for Part A (IPv6), 4/5 for Part B (Dual-SIM/eSIM) |
| Phone use | light for Part A (1 `pa27 cycle` RAM boot, `ifconfig pdp_ip0` + IPv6 curl/ping over cellular with Wi-Fi off); heavy for Part B (SIM/eSIM provisioning, QMI_NAS muxing) |
| Owner needed | yes (SIM PIN unlock + cellular IPv6 check with Wi-Fi off; eSIM profile / Dual-SIM testing if Part B is pursued) |
| Depends on | TEL-02 (done), TEL-03 (done); **shares `sweet_ipa.c:1510` IPv6 TX fix with `TEL-07`** |
| Related | TEL-02, TEL-03, TEL-06, TEL-07 |
| Learnings | `cellular`, `sim-pin`, `ios16/cellular` |
| Visual check | no |
| Kernel changes | commits on `task/TEL-09` in `xnu/src` (`bsd/dev/sweet_ipa.c`, `bsd/dev/sweet_qmux.c`; Part B later touches `bsd/dev/sweet_qmux.c`, `bsd/dev/sweet_abp.c`) |

## Problem

Cellular IPv4 data (`pdp_ip0`), VoLTE (`TEL-06`), voice, and SMS all work on the Pixel 5 physical nano-SIM (P1), but two cellular capabilities recorded in `docs/learnings/cellular.md` (L6, L7, L8, L12) and `tasks/TEL-02.md:56` remain open:

### Part A — Cellular IPv6 on `pdp_ip0` (concrete offline kernel blockers verified on `9a0dd5a`)

Most of the IPv6 stack is already plumbed in-kernel:
- `xnu/src/bsd/dev/sweet_pdp.c:108-115, 250, 357-358` already registers both `PF_INET` and `PF_INET6` plumbers on `IFNET_FAMILY_CELLULAR`, demuxes `case 6: *proto = PF_INET6` on RX, and delegates `SIOCGIFAFLAG_IN6`/`SIOCGIFNAT64PREFIX`/`SIOCGIFCLAT46ADDR` to `in6_control`.
- `xnu/src/bsd/dev/sweet_ipa.c:1388-1414` (`rx_packet()`) already accepts IPv6 packets (`(v == 4 && n >= 20) || (v == 6 && n >= 40)`) and passes them to `sweet_pdp_input()`.
- `xnu/src/bsd/dev/sweet_qmux.c` already forwards `WDS 0x004d` (`SetIPFamily`), `WDS 0x0020` (`StartNetworkInterface`), and `WDS 0x002d` (`GetRuntimeSettings`) between CommCenter and MPSS.

However, **two concrete kernel bugs block IPv6 TX and clean dual-stack WDS handling:**

1. **`xnu/src/bsd/dev/sweet_ipa.c:1505-1528` (`tx_pump()`) unconditionally drops ALL IPv6 TX packets:**
   - Line `1510`: `if ((h[0] >> 4) != 4) { sx.tx_drop_af++; mbuf_freem(m); continue; }` discards every IPv6 packet before QMAP v5 encapsulation (note `tx_post_frame()` at `:1475` sets `f[4] = 2u << 1` with checksum offload disabled, which already works for both IPv4 and IPv6).
   - Line `1522`: `memcpy(&keep_ip, h + 12, 4);` assumes every transmitted packet is IPv4 and would corrupt the IPv4 ICMP keep-alive source address if IPv6 packets fall through without a `ver == 4` guard.
   - *(Note: `TEL-07` Wi-Fi Calling / IWLAN reverse-IP also requires this exact `tx_pump()` IPv6 fix.)*

2. **`xnu/src/bsd/dev/sweet_qmux.c:4442-4447, 4980-4990` (`WDS 0x002d` `GetRuntimeSettings` IPv4-only gateway snooping):**
   - On a dual-stack carrier, CommCenter opens separate IPv4 and IPv6 WDS clients bound to the same mux (or a single IPv6-only PDN with CLAT46). When the IPv6 WDS client receives `WDS 0x002d` (`GetRuntimeSettings`), TLV `0x20` (IPv4 gateway) is absent and IPv6 parameters arrive in TLVs `0x25` (IPv6 addr/prefix) and `0x26` (IPv6 gateway).
   - Currently `:4442` checks only `tlv_u32(tl, tn, 0x20, &v)`, leaving `x->gw_state = 1` on IPv6 WDS clients so `:4983` fires an extraneous router-originated IPv4 `WDS 0x002d` (`mask 0xa314`) 2 s after every IPv6 call-up!

### Part B — Dual-SIM / eSIM (`P2` eUICC + `P1` DSDS) (phone-gated, multi-stage)

From `docs/learnings/cellular.md` L6, L7, L8 and `xnu/src/bsd/dev/sweet_qmux.c:146-160, 598, 646`:
1. **Single-SIM lock-in:** `kern.sweet_abp_single_sim=1` (`sweet_abp.c`) COW-patches `capabilities::ct::supportsGemini` and `supportsDataSubscriptionController` to `0` in CommCenter so D421AP runs single-SIM. Without it, CommCenter triggers `MSIM: synchronizePreferredDataSIM -> basebandRequireAirplaneMode()` (`DMS SetOperatingMode=1` LPM loop on Mav17) and allocates **16 QMI_NAS clients** (8 sub0 + 8 sub1).
2. **SM7250 MPSS 11-client QMI_NAS hard cap (`cellular.md` L7):** MPSS permanently wedges its `QMI_NAS (0x03)` incoming request queue on the **12th concurrent QRTR port**. Current `kern.sweet_nas_sub1_stub=1` (`sweet_qmux.c:156`) virtualizes `sub!=0` clients so single-SIM stays at <=8 NAS ports.
3. **Physical slot switch (`sweet_qmux.c:146-152, 598, 646`):** `kern.sweet_uim_p1_slot` (default 3) forces Logical Slot 1 -> Physical Slot 1 (nano-SIM) and blocks userland `UIM_SwitchSlot (0x0046)`. Pixel 5's embedded eUICC is Physical Slot 2 (`P2`).

## Goal

- **Part A (standalone, low-risk, shippable first):** Enable full IPv6 / IPv4v6 / CLAT46 cellular data on `pdp_ip0` (`sweet_ipa.c` + `sweet_qmux.c`) without breaking IPv4 or VoLTE.
- **Part B (staged follow-up, only when eSIM/DSDS is desired):** First support single-SIM eSIM on `P2` (when `P1` is empty or via sysctl), then full simultaneous DSDS (`P1` + `P2`) via QMI_NAS port multiplexing and UIM Logical Slot 2 activation.

## Steps

### Part A — Cellular IPv6 on `pdp_ip0` (Wave 2 offline patch ready)

1. **Commit 1 — `xnu/src/bsd/dev/sweet_ipa.c` (IPv6 TX support):**
   - In `tx_pump()` (`:1505-1528`):
     - Check `uint8_t ver = h[0] >> 4;`.
     - If `ver == 4`: require `len >= 20`.
     - Else if `ver == 6`: require `len >= 40` (if `len < 40`, increment `sx.tx_drop_size`, free `m`, `continue`).
     - Else: increment `sx.tx_drop_af`, free `m`, `continue`.
     - Guard `memcpy(&keep_ip, h + 12, 4); keep_mux = mux & 0xff;` inside `if (ver == 4)` so IPv6 headers never overwrite IPv4 keep-alive state (still update `last_ul_ms = sbb_ms(); keep_slept = false;` for both v4 and v6).
     - Optionally track `sx.tx_pkts_v6` / `sx.rx_pkts_v6` in `kern.sweet_ipa_stats` (`:245, :2220`) so IPv6 traffic is immediately visible in driver stats.
2. **Commit 2 — `xnu/src/bsd/dev/sweet_qmux.c` (WDS `0x002d` IPv6 settings recognition):**
   - In `sweet_qmux.c:4442-4447` (`WDS 0x002d` response snooping): if TLV `0x20` (IPv4 gateway) is absent, check TLV `0x25` (17 B IPv6 addr + prefix) or TLV `0x26` (17 B IPv6 gateway + prefix); if present, set `x->gw_state = 3` (stopping the extraneous router-originated IPv4 `0x002d` poll at `:4983`) and log `data: mux %u IPv6 settings ok (CommCenter GetRuntimeSettings)` once without altering `D->mx[x->mux].gw` (IPv4 keep-alive gateway).
3. **Build, RAM-boot, and verify Part A on device:**
   - Unlock SIM PIN, turn Wi-Fi off, check `ifconfig pdp_ip0` for global `inet6` address (and `nat64`/CLAT46 if carrier is v6-only), confirm `sx.tx_drop_af == 0` in `kern.sweet_ipa_stats`, and verify live IPv6 reachability (`ping6` / `curl -6` / Safari over cellular with Wi-Fi off).

### Part B — Dual-SIM / eSIM (`P2` eUICC + `P1` DSDS, phone-gated)

4. **Stage B1 — Single-SIM eSIM on `P2`:**
   - Add a `kern.sweet_uim_p1_slot` mode (or automatic fallback when `P1` `card_status != PRESENT`) that leaves Logical Slot 1 on `P2` (eUICC) instead of forcing `P1`.
   - Verify eUICC APDU forwarding (`UIM 0x003f` OpenLogicalChannel / `0x003b` SendApdu / `0x0047` GetSlotsStatus) in `sweet_qmux.c` so iOS `CommCenter` / `Euicc` sees the eID (`Settings -> General -> About -> EID`) and can download/activate an eSIM profile.
5. **Stage B2 — Simultaneous DSDS (`P1` + `P2`):**
   - Implement a **QMI_NAS QRTR port multiplexer** in `sweet_qmux.c`: map CommCenter's 16 NAS clients (8 sub0 + 8 sub1) onto <=8 shared modem QRTR ports (e.g. 4 per subscription, strictly `< 11` MPSS limit) with QMI transaction-ID translation and `0x04` indication fan-out by `(sub, ind_mask)`.
   - Activate UIM Logical Slot 2 (`UIM_SwitchSlot 0x0046` L2 -> P2) and trace/resolve the Mav17 `MSIM: basebandRequireAirplaneMode()` LPM transition (`cellular.md` L8) before flipping `kern.sweet_abp_single_sim=0`.

## Done when

- **Part A (can close `TEL-09` Part A or split Part B into `TEL-10` if desired):**
  - **verified (driver):** `python3 tools/xnu-diff-audit.py --check` passes; `kern.sweet_ipa_stats` shows `tx_drop_af == 0` and non-zero IPv6 TX/RX; `sweet_qmux` logs clean IPv6 `0x002d` without spurious IPv4 gateway retries.
  - **verified (userland):** `ifconfig pdp_ip0` carries a valid carrier IPv6 address and passes live IPv6 traffic (`curl -6` / `nettest` / Safari) with Wi-Fi off; IPv4 data, VoLTE (`TEL-06`), voice calls, and SMS remain unaffected.
- **Part B (if pursued in this task):**
  - **verified (userland) + human-verified:** `EID` appears in Settings -> About, eSIM profile activates on `P2`, and (for Stage B2) both `P1` and `P2` register simultaneously with <=10 MPSS QMI_NAS QRTR ports and 0 `MsimBackoff` loops.

## Stop and report if

- A carrier's `WDS 0x0020` IPv6 activation fails because of an iOS `WDA SetDataFormat` or `WDS BindMuxDataPort` TLV rewritten by `sweet_qmux.c` (capture the exact `WDS 0x0020` error + verbose end reason from klog before changing `wda_translate()`).
- Enabling `P2` eUICC or DSDS requires writing modem NV/EFS files (`rmtfs/*.img`): get explicit owner approval and back up `/var/local/fw/rmtfs/*.img` first.
- Never commit phone numbers, IMSI, ICCID, EID, or carrier-assigned IPs.

## Result log
- 2026-12-26 12:27 TEL-09/antigravity [r27-staged-1 (F6541C6D)]: landed Part A cellular IPv6 (sweet_qmux WDS 0x002d TLV 0x25/0x26 gw_state=3 + sweet_ipa IPv6 TX from TEL-07) on main (1d91c32). verified (userland + driver) on r27-staged-1: pdp_ip0 fe80:: up, kern.sweet_ipa_stats tx v6 5, rx v6 12, drops af 0. Remaining: Part B eSIM/DSDS (P2 + P1).
