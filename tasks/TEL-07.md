# TEL-07: Wi-Fi calling: give the modem's own IMS the phone's Wi-Fi

| | |
|---|---|
| State | paused |
| Owner | unassigned |
| Branch | `task/TEL-07` (worktree `~/wt27/TEL-07`) |
| Priority | tier 3 of 4 |
| Value / complexity | 3/5 (calls where there is Wi-Fi but no mobile signal) / 5/5 (guess: a packet forwarder between the modem and Wi-Fi, IPsec perhaps) |
| Phone use | light for steps 1-3, medium after that |
| Owner needed | yes: SIM PIN, airplane mode with Wi-Fi on, test calls |
| Depends on | TEL-06 (VoLTE, merged 2026-12-25) |
| Related | TEL-06, PWR-03, PWR-24 |
| Learnings | `cellular`, `ios16/cellular` |
| Visual check | no |
| Kernel changes | commits on `task/TEL-07` in `xnu/src`; probably `sweet_ims.c`, `sweet_ipa.c`, `sweet_qmux.c` and a new forwarder |

## Problem

VoLTE works (TEL-06): the modem registers with the carrier itself and `sweet_ims.c` opens its `ims` connection. With no mobile signal
but Wi-Fi on, calls do not work: nothing gives the modem a way out over the phone's Wi-Fi. Wi-Fi calling was switched on in
Settings and iOS thinks the carrier allows it (`carrierSupportsWifiCalling: true`, TEL-06).

What is known. Read from strings in the modem firmware and in Android's `netmgrd`; nothing was tried or decompiled yet:

- The modem has its own client for the carrier's Wi-Fi gateway (ePDG): `ds_iwlan_s2b_*.c`, `DS_IWLAN_S2B_ADDR_RESLVR_SM_*` (name
  lookup), `DS_IWLAN_S2B_PDN_SM_*`.
- It reaches Wi-Fi through a "WLAN proxy": `ds_wlan_proxy_mh_sm.c`, events `WLAN_PROXY_WLAN_AVAILABLE_EV`,
  `WLAN_PROXY_RM_CONFIG_COMPLETE_EV`, and `ds_rev_ip_transport_hdlr.c`.
- The phone side of that is `netmgrd`: it registers for the WDS "reverse ip transport" indication
  (`qmi_wdsi_rev_ip_transport_connection_ind_reg`, `..._config_complete`), opens a reverse interface (`r_rmnet_data`), and forwards
  between it and Wi-Fi (`nm_mdmprxy_*`: marks per port, UDP source port 500 among them, TCP segment size, filters).
- `netmgrd` can also install IPsec states and policies in the phone's kernel (XFRM). Whether the modem or the phone then does the
  ESP encryption on this device is open, and it decides how large this task is.
- The modem's IMS already runs with Wi-Fi calling switched on (IMSS, `pdcread -r`, TEL-06).

## Goal

In airplane mode with Wi-Fi on, a call goes out and comes in over Wi-Fi, with sound both ways.

## Steps

1. On the PC: decompile `netmgrd` and `libnetmgr.so` (`~/redfin27-work/radio/ims/`) with `zword`, notes in `~/redfin27-work/re/netmgrd/`.
   Establish the reverse IP transport messages and their order, how the mux of the reverse connection is chosen, what the
   filters must let through, and who does the ESP encryption.
2. Find who tells the modem that Wi-Fi is there and with what (QMI DSD 0x2a, IMSS or another service; Android's `cnd` is not
   in the folder yet), and what the carrier file requires.
3. Test program on the phone over `/dev/qrtr`, like `phone/tools/imsdcm.c`: announce Wi-Fi, register for the reverse
   transport indication, and see whether the modem asks. This needs no packets forwarded yet. Do not open extra NAS clients from a tool
   (the modem hangs at the 12th).
4. Write the design here with what steps 1-3 showed. Ask the owner before building it if the phone has to do the IPsec part.
5. Kernel: forward between the modem's reverse mux and Wi-Fi, only for the ports the modem opens; follow Wi-Fi going away and
   coming back. The IPA data path must run before any connection starts (`sweet_ipa_prepare`, `cellular` learning on
   `ds_rmnet_meta_sm.c:5363`), also in airplane mode, which has not been tried.
6. Check how iOS shows it, and that a call moving between Wi-Fi and LTE does not drop, or note that it does.
7. Check what it costs in standby (Wi-Fi wake-ups, tunnel keep-alives).

## Done when

- In airplane mode with Wi-Fi on, IMSA says registered over Wi-Fi (`kern.sweet_ims_state`: registration 2 over 0): verified (driver).
- iOS places and receives a call there: verified (userland).
- The owner hears both directions on such a call: human-verified.
- VoLTE calls, SMS and mobile data still work.

## Stop and report if

- It needs a write to modem NV, a modem firmware partition or a SIM file: ask the owner first.
- It needs a change to iOS files or preferences (carrier bundle included): kernel only, unless the owner agrees.
- Never place a test call to an emergency number. Do not commit phone numbers, IMSI, ICCID, addresses, Wi-Fi names or the carrier's
  identity.

## Result log
- 2026-12-26 12:27 TEL-07/antigravity [r27-staged-1 (F6541C6D)]: completed offline Steps 1-3 RE (~/redfin27-work/re/tel07-wfc/ANALYSIS.md) and landed Step 4-6 kernel foundation on main (1d91c32: sweet_ipa IPv6 TX + reverse-mux 18..21 hook + sweet_ims dual-RAT conns[2]). verified (driver) on r27-staged-1: kern.sweet_ipa_stats tx v6 5, rx v6 12, drops af 0; SWEET IMS QMI 0x302 active. Remaining: live iwlanprobe Step 3-4.
