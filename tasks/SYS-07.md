# SYS-07: Fix Bluetooth A2DP audio glitches (geniuart TX lost-wakeup stall), verify HFP call audio, ringtone routing, and BLE accessory pairing

| | |
|---|---|
| State | paused |
| Owner | unassigned |
| Branch | `task/SYS-07` (worktree `~/wt27/SYS-07`) |
| Priority | tier 2 of 4 |
| Value / complexity | 4/5 (fixes concrete 1–2 ms lost-wakeup stalls per UART TX FIFO refill causing A2DP audio glitches, fixes a stray `le_rand_addr_set` reset in `sweet_bt.c`, and finishes end-to-end BT A2DP/HFP/ringtone/BLE verification) / 3/5 |
| Phone use | medium (1 `pa27 cycle` RAM boot, live A2DP streaming, HFP phone call, ringtone routing `oslog`, and BLE accessory scan/pair test with `kern.sweet_bt_trace=1`) |
| Owner needed | yes (hands-on BT earphone/headset A2DP listening, incoming ringtone check, HFP two-way call audio check, and real BLE accessory pairing) |
| Depends on | nothing (`KRN-17` touches `bsd/dev/sweet_btbridge.c` ring-wrap & privilege checks — coordinate before merging if `KRN-17` is active) |
| Related | SYS-03, KRN-17, KRN-18 |
| Learnings | `bluetooth`, `audio` |
| Visual check | no |
| Kernel changes | commits on `task/SYS-07` in `xnu/src` (`bsd/dev/sweet_geniuart.c`, `bsd/dev/sweet_bt.c`, optional `bsd/dev/sweet_btbridge.c`) |

## Problem

Owner hands-on testing in `SYS-03` (`tasks/SYS-03.md:50, 53, 57`) confirmed Bluetooth earphones pair and play audio over `bluetoothd` + `sweet_bt.c` + `sweet_btbridge.c`, and SCO (`mSBC` over HCI) opened 5× without kernel errors, but left four open Bluetooth quality/feature gaps:
1. **A2DP audio is glitchy/stuttering** during playback.
2. **Ringtone still plays on the phone speaker** while BT earphones are connected.
3. **HFP two-way call audio** over BT (`bt_sco_hci=1`, mSBC/CVSD over HCI) has not been quality-verified hands-on.
4. **BLE accessory scan/pairing** (GATT/bonding) has not been verified hands-on on iOS 27.3.

A read-only audit of `xnu/src/bsd/dev/{sweet_geniuart.c,sweet_bt.c,sweet_btbridge.c}`, `xnu/src/iokit/Kernel/arm/SweetAudio2.cpp`, and `tools/ios27root/gen-launchd-plist.py` on `main` (`9a0dd5a`) identified **two concrete offline kernel bugs** plus three device-side diagnostic items:

1. **Concrete kernel bug — Lost wakeups in `sweet_geniuart.c:628-678` (`gu_tx()`) cause 1–2 ms stalls per FIFO refill on A2DP TX:**
   - `gu_tx()` waits for `M_ACTIVE` (`:636`) and TX FIFO space (`:667`) via `gu_sleep(&gu.tx_chan, 1000|2000, false)` *after* checking `SE_RD(GENI_STATUS)` / dropping `gu_spin` (`:660`), without calling `assert_wait_deadline()` before the lock-protected hardware check.
   - At 3 Mbaud (`300 B/ms`), the 16-word (64 B) GENI SE5 TX FIFO drains half-empty (`TX_WM = gu.depth / 2 = 32 B`) in **~107 µs** and fully empty in **~213 µs**. When `gu_isr()` (`:434-445`) fires `M_TX_WM_IRQ` / `CMD_DONE` and calls `thread_wakeup(&gu.tx_chan)` in the race window before `gu_tx()` enters `assert_wait_deadline()`, the wakeup is lost and `gu_tx()` sleeps for the entire **1–2 ms timeout** on every refill (~10–16 refills per 600–1000 B A2DP ACL packet -> **10–30 ms stall per packet**!).
   - Notably, `gu_take_mode()` (`sweet_geniuart.c:597-611`) already implements the race-free `assert_wait_deadline` -> `gu_lock()` -> hardware recheck -> `clear_wait` pattern, whereas `gu_tx()` (`:628-678`) and `gu_drain_tx()` (`:682-691`) do not.

2. **Concrete kernel bug — Stray copy-paste reset of BLE random address state (`xnu/src/bsd/dev/sweet_bt.c:1810-1815`):**
   - In `bt_handle_ctrl_pkt()` `EV_CMD_STATUS` handling for `OP_REJECT_SYNC_CONN` (`bt.internal_reject_pending`), lines `1812-1814` erroneously execute `bt.le_rand_addr_set = false; bt.internal_rand_pending = false; wakeup(&bt.rand_chan);`, corrupting BLE random-address tracking if an incoming SCO connection is ever rejected.

3. **Device-gated architecture observations to verify live:**
   - **POSIX vs Skywalk HCI transport (`tools/ios27root/gen-launchd-plist.py:82, 139`, `sweet_btbridge.c:636-643`):** `gen-launchd-plist.py` still forces `BT_HCI_TRANSPORT='H4BC:POSIX:com.apple.uart.bluetooth,3000000'`, bypassing the native Skywalk zero-copy kernel pipe (`com.apple.uart.sk.bluetooth`) already implemented in `sweet_btbridge.c:640-1250`. After fixing `gu_tx()`, A/B test POSIX vs Skywalk transport for A2DP jitter/drops (coordinating with `KRN-17`'s `sweet_btbridge.c` ring-wrap fix).
   - **SCO TX mutex contention (`sweet_bt.c:1407-1420`):** `bt_sco_send_from_rx()` runs inside `bt_rx_loop` and acquires `bt_tx_mtx`, blocking UART RX draining whenever `bt_tx_thread` stalls inside `gu_tx()`. Fixing `gu_tx()`'s lost wakeups directly shortens `bt_tx_mtx` hold times from tens of milliseconds to ~1–3 ms; check `kern.sweet_bt_stats` `sco_tx_underflow` / `sco_tx_overflow` / `sco_rx_bad_crc` during a real HFP call.
   - **Ringtone on speaker while BT connected:** A2DP/HFP audio endpoints are owned by userland `audiomxd` / CoreAudio BT HAL (not `SweetAudio2.cpp`, which only publishes `Speaker`/`Actuator`/`Codec`/`BasebandVoice`). On iOS, ringtones route to speaker + headset or speaker depending on `CallAudioRouting` and HFP in-band ringtone support; capture `oslogshow` for `audiomxd` + `bluetoothd` during ringtone preview / incoming call to separate expected iOS policy from any `VirtualAudio` / `AVAudioSession` routing bug.
   - **BLE accessory pairing (`sweet_bt.c:1716-1724, 1919-1929`):** `bt_vsc_mode=1` rejects BT 5.0 Extended/Periodic LE adv/scan (`0x2035..0x204a`) and clears those bits in `Read_Local_Supported_Commands` (`0x1002`) / `Read_LE_Local_Supported_Features` (`0x2003`) so `bluetoothd` stays on legacy LE (`0x2006..0x200c`), while `bt_compat_mode=1` rewrites `status=0x01` CCs to zeroed 16-byte success. Capture `kern.sweet_bt_trace=1` during a real BLE accessory scan/pair to catch any iOS 27.3 BLE VSCs or masked failures.

## Goal

Eliminate A2DP audio glitches by fixing the `sweet_geniuart.c` TX lost-wakeup race (and `sweet_bt.c:1812` copy-paste bug), then run hands-on A2DP, ringtone routing, HFP voice call, and BLE accessory pairing checks to confirm or fix any remaining device-side gaps.

## Steps

1. **Commit 1 — `xnu/src/bsd/dev/sweet_geniuart.c` & `xnu/src/bsd/dev/sweet_bt.c` (offline Wave 2 kernel patch):**
   - In `sweet_geniuart.c`: add a race-free helper `gu_wait_tx_irq(uint32_t us, bool wait_idle)` (or inline in `gu_tx()` at `:628-678` and `gu_drain_tx()` at `:682-691`) that registers `assert_wait_deadline(&gu.tx_chan, THREAD_UNINT, dl)` **before** taking `gu_lock()`, checks the hardware condition (`(SE_RD(GENI_STATUS) & M_ACTIVE) == 0` or `(SE_RD(TX_FIFO_STATUS) & 0x0fffffffu) < gu.depth`), re-arms `M_TX_WM_IRQ` / `CMD_DONE` under `gu_lock()` if still busy, and calls `clear_wait(current_thread(), THREAD_AWAKENED)` if already ready before `thread_block()`.
   - In `sweet_geniuart.c` (`gu_tx()`): keep `idle` timeout accounting accurate in wall time (ms) rather than iteration count so fast IRQ wakeups never prematurely hit the 1 s CTS timeout (`idle > 500`) on large multi-refill packets.
   - In `sweet_bt.c:1810-1815`: remove the 3 stray lines clearing `bt.le_rand_addr_set` / `bt.internal_rand_pending` / `wakeup(&bt.rand_chan)` inside the `OP_REJECT_SYNC_CONN` `EV_CMD_STATUS` branch.
2. **Build & RAM-boot (`pa27 cycle`):**
   - Verify `python3 tools/xnu-diff-audit.py --check`, cross-compile, and boot cleanly.
   - Confirm `kern.sweet_bt_stats` shows `ready 1`, `3000000 Bd`, `0` TX timeouts/overruns/HW errors.
3. **Hands-on A2DP + Ringtone + HFP + BLE verification (owner-assisted):**
   - **A2DP:** Stream music/audio to BT earphones for 2+ min; confirm zero glitches/stutters and check `kern.sweet_bt_stats` + `kern.sweet_bt_sk_stats`. (If glitches remain, capture `sweet_bt` TX latency & test Skywalk transport by temporarily unsetting `BT_HCI_TRANSPORT`.)
   - **Ringtone routing:** Preview ringtone / trigger incoming call while BT earphones are connected; inspect `oslogshow` (`audiomxd`, `bluetoothd`) to confirm whether ringtone routes to BT + speaker as expected or fails to attach BT route.
   - **HFP call audio:** Place a real call over BT earphones; confirm clear two-way audio (`sco_rx_decoded`, `sco_rx_bad_crc`, `sco_tx_underflow`, `sco_tx_overflow` in `kern.sweet_bt_stats`).
   - **BLE accessory pairing:** Scan and pair a real BLE peripheral with `kern.sweet_bt_trace=1` if any failure occurs; add any missing iOS 27.3 BLE VSC compatibility shim in `sweet_bt.c` if needed.

## Done when

- **verified (driver):**
  - Kernel builds cleanly with 0 new warnings; `python3 tools/xnu-diff-audit.py --check` passes.
  - `gu_tx()` uses race-free `assert_wait` + `gu_lock()` recheck; `kern.sweet_bt_stats` shows 0 `tx_timeouts`, 0 `rx_overruns`, 0 `HW_ERROR`/jams during sustained A2DP + HFP traffic.
- **human-verified:**
  - Owner confirms clean glitch-free A2DP playback, expected ringtone behavior, working two-way HFP call audio, and successful BLE accessory pairing/connection.

## Stop and report if

- Fixing `gu_tx()` exposes a CTS/flow-control storm or `M_TX_WM_IRQ` interrupt storm on SE5 (check `gu.st.irqs` and `gu.st.tx_timeouts` immediately after pairing).
- Ringtone routing or HFP audio requires modifying an iOS userland preference/plist (ask the owner before any userland change per kernel-only rule).

## Result log
- 2026-12-26 12:27 SYS-07/antigravity [r27-staged-1 (F6541C6D)]: landed sweet_geniuart.c gu_tx()/gu_drain_tx() race-free wait/CTS-timeout fix and removed stray sweet_bt.c:1810 le_rand_addr_set reset on main (1d91c32). human-verified Bluetooth working on r27-staged-1 (kern.sweet_bt_ready=1, junk=0, jam=0). Remaining: owner hands-on A2DP audio, HFP call, and BLE checks.
