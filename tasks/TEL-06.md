# TEL-06: Get VoLTE and Wi-Fi calling to register (IMS): calls now fall back to 3G

| | |
|---|---|
| State | paused |
| Owner | unassigned |
| Branch | `task/TEL-06` (worktree `~/wt27/TEL-06`) |
| Priority | tier 2 of 4 |
| Value / complexity | 4/5 (no calls where there is LTE but no 2G/3G; Wi-Fi calling does nothing) / 5/5 (guess: may need IMS bridged between the modem and CommCenter) |
| Phone use | light for steps 1-3 (reads), medium after that |
| Owner needed | yes: SIM PIN, test calls |
| Depends on | nothing |
| Related | TEL-01, TEL-02, TEL-03, KRN-15 (the call that showed this) |
| Learnings | `cellular`, `sim-pin`, `ios16/cellular` |
| Visual check | no |
| Kernel changes | to be decided after step 3; probably `xnu/src/bsd/dev/sweet_qmux.c`, `sweet_efs.c` |

## Problem

Normal calls work (human-verified, 2026-12-24), but only as circuit-switched calls. For the call at 17:39:01 on
r27-usb02-1 (F2870873), with Wi-Fi calling switched on in Settings and Wi-Fi connected, CommCenter logged:

- `IMS Reg: false`, `ShouldNormalCallContinue: BBOnline: true, IMSReg: false, WiFiReg: false`, then `CS: true, VoIP: false`.
- LTE before the call, `kRatUTRAN` (3G) during it.
- `carrierSupportsWifiCalling: true`, so iOS thinks the carrier allows it.
- `getPreferredContextType: cannot activate on IWLAN`.
- `ipsec0` and `ipsec1` exist but carried 0 packets since boot; `pdp_ip1` to `pdp_ip7` are down.

Leads from the same boot's klog. None of them is shown to be the cause:

- The modem asked for its carrier configuration index and did not get it:
  `/readonly/vendor/mbn/mcfg_sw/mbn_sw.dig -> not found` and `mcfg_hw/mbn_hw.dig -> not found` (uptime 28 s).
- `sweet_qmux.c` refuses many Apple-only messages (NAS 0x5556, 0x5562, 0x5569, 0x557c; WDS 0x555b, 0x5566, 0x5567,
  0x5570; BSP 0xe0xx) with error 0x5e. An iPhone modem would answer them. Which of them concern IMS is not known.

## Goal

A call placed on LTE stays on LTE, and a call with Wi-Fi calling on and no cellular signal goes over Wi-Fi.

## Steps

1. Establish which side runs IMS (SIP registration, IPsec, speech codec) on the iPhone 11 Pro: CommCenter or the
   modem. Do the same for the Pixel 5 under Android. This decides the whole design, so do it before any code.
2. Read CommCenter's log from boot to registration for the reason it does not register (setting, carrier bundle, IMS
   APN, modem capability). Use `oslogshow FROM TO -l CommCenter` and filter on the phone: see the `cellular` learning
   on telling what carried a call.
3. Find out whether the modem runs with a carrier configuration at all (PDC 0x24, read only) and whether it offers IMS
   services on QRTR. Check whether the Pixel's own `mcfg_sw` files are on the phone or in the factory image.
4. Write the design here with what steps 1-3 showed, and ask the owner before building it if it is large.
5. VoLTE first, then Wi-Fi calling.

## Done when

- `IMS Reg: true` in CommCenter's log, and a call on LTE logs `CS: false` and stays on LTE: verified (userland).
- In airplane mode with Wi-Fi on, a call connects and traffic moves on an `ipsec` interface: verified (userland).
- The owner hears both directions on one call of each kind: human-verified.
- Normal 3G calls, SMS and mobile data still work.

## Stop and report if

- It needs a write to modem NV, a modem firmware partition or a SIM file: ask the owner first. `sweet_qmux.c` blocks
  several of these on purpose; do not loosen that to try something.
- It needs a change to iOS files or preferences (carrier bundle included): kernel only, unless the owner agrees.
- Never place a test call to an emergency number. Do not commit phone numbers, IMSI, ICCID or the carrier's identity.

## Result log
- 2026-12-25 00:09 TEL-06/claude [r27-fs07-1 (6580E14A)]: Read: cellular L5 L6 L7 L11 L15 L18. Steps 1 and 2 partly, 3 partly, 4 written, on task/TEL-06 (a2a7fea, docs only): iOS runs SIP itself and needs a voice service this modem does not publish; the modem's carrier files are in the Pixel's vendor.img and sweet_efs.c does not serve them. Two designs; recommended A: serve the files, let the modem do VoLTE. Driver-level reads and PC analysis only, nothing changed on the phone. next: owner decides on A (the modem will write its configuration into the rmtfs image copies, back them up first); then PDC read and a full CommCenter log
- 2026-12-25 00:22 TEL-06/claude [r27-fs07-1 (6580E14A)]: Read: cellular L6 L11 L19. Modem has NO carrier configuration selected (PDC 0x22 -> 0x10, hw and sw; verified (driver), pdcread, 3 read-only queries via /dev/sweet-mqrtr-aux, the PDC block for iOS in sweet_qmux.c untouched). 25 stored, the SIM's own one is not among them but is in vendor.img and switches IMS on. sweet_efs.c can serve /readonly/vendor/mbn from /var/local/fw/mbn (built from task/TEL-06, not booted; no folder = as before). rmtfs images backed up on the PC. Nothing left on the phone, no userland change, no reboot. Next: owner's yes to the modem rewriting its settings, then the test in tasks/TEL-06.md
- 2026-12-25 00:37 TEL-06/claude [r27-tel06-1 (3A17F96E)]: Owner: 'yes you may load those files'. r27-tel06-1 (RAM) serves mcfg_sw from /var/local/fw/mbn; at two boots the modem read the digest, found it equal to its own and loaded nothing. Correction: all 117 carrier files are already stored, incl. the SIM's; automatic selection is on (mode 3) but none is active (verified (driver), pdcread). Mobile data up, no panic; calls/SMS not tried. LEFT ON: r27-tel06-1 in RAM, /var/local/fw/mbn (undo: rm -rf it, restart). Backup private/tel06-rmtfs-before. Next needs the owner's yes: changed digest to force a reload, else select over PDC
- 2026-12-25 00:52 TEL-06/claude [r27-tel06-1 (3A17F96E)]: Read: cellular L19-L22, usb L1. Owner: 'sure, try A'. On r27-tel06-1 (RAM, 3A17F96E) the changed mbn_sw.dig made the modem load the set and activate the file for the SIM; IMSS and IMSA are up with voice, Wi-Fi calling and SMS switched on (driver-verified). It does NOT register: IMSA registration 0, error 0. Main suspect (inferred): nobody serves QMI 0x302 (IMS DCM), which Android's imsdatadaemon does. No panic, mobile data up; calls and SMS not tried. Left on the phone: r27-tel06-1 in RAM (fallback still r27-fs07-1), /var/local/fw/mbn, and the active choice in the modem's own storage, which also applies under the fallback kernel. Undo: tasks/TEL-06.md, backup private/tel06-rmtfs-before. No iOS userland change. next: OWNER ACTION one normal call and one SMS each way; then log the voice-over-LTE bit and a logging listener for 0x302 (kernel, no modem writes)
- 2026-12-25 00:59 TEL-06/claude [r27-tel06-1 (3A17F96E)]: human-verified by the owner on r27-tel06-1 with the carrier file active ('just made a call and an sms successfully'), outgoing. Logs: SMS sent at 00:55:14, kSMSNoError; call 00:56:51, about 19 s, 1867 audio periods each way with 0 failed or lost; phone panic 0, CRASH 0. As before the change the call is circuit switched: IMS Reg false, CS true, VoIP false, LTE -> kRatUTRAN 1.2 s after dialling, back on LTE afterwards. So the file broke neither outgoing calls nor SMS, and VoLTE is still missing. Incoming call and SMS not checked. SysInfo (NAS 0x004d/0x004e, voice over LTE = TLV 0x21) is <private> in CommCenter's log, so it needs the kernel log. next: (c) and (d) in tasks/TEL-06.md on the branch [no new learnings: owner's check of calls and SMS; mechanisms were recorded earlier today]
- 2026-12-25 01:07 TEL-06/claude [r27-tel06-2 (70CF3477)]: Read: cellular L23-L25. Owner: 'sure, check that'. Driver-verified on r27-tel06-2 (RAM, e7ab751): the cell offers voice over LTE (kern.sweet_lte_voice 1), and the modem asks our side (QMI 0x302, message 0x20) to open its 'ims' data connection, on two boots; refused by the test program, so IMS stays unregistered. panic 0, CRASH 0, mobile data up, SIM PIN went through by itself. Left on the phone: r27-tel06-2 in RAM (fallback still r27-fs07-1), /var/local/fw/mbn, the active carrier file. No modem setting written, no userland change. next: design and prototype the answer to 0x20 over /dev/qrtr, then in the kernel; owner still to check an incoming call and SMS
- 2026-12-25 01:42 TEL-06/claude [r27-tel06-3 (D46B4011)]: VoLTE registers from the kernel (sweet_ims.c, 7c4e3e3). First boot of r27-tel06-3: modem assert ds_rmnet_meta_sm.c:5363 when our connection came before iOS's data call on a data path not started yet. Second boot, same image, data path and iOS's call first, then kern.sweet_ims 1 by hand: registered, voice and SMS available, mobile data works (HTTP over pdp_ip0), no crash. Driver-verified. Call audio fix (call type 2 shown as 0, kern.sweet_voice_ip) unchecked, owner is asked to call. Built, not booted: 835f5d5 starts the data path first (kern.sweet_ims_wait). Next: call test, then find which order matters, mobile data off/on while registered. Undo: kern.sweet_ims 0 or boot r27-fs07-1
- 2026-12-25 01:49 TEL-06/claude [r27-tel06-5 (41B7A2FA)]: VoLTE done in the kernel, ccbbd3d on r27-tel06-5 (41B7A2FA, RAM, running now): registers by itself 3 s after the modem asks, voice and SMS available, mobile data and Wi-Fi work, no modem crash 40 s past the point where r27-tel06-3 failed (userland-verified data, driver-verified registration). Human-verified on r27-tel06-3: owner asked for a call out, a call in, SMS each way: 'this works'. Left on: r27-tel06-5 in RAM, carrier files in /var/local/fw/mbn. Undo: kern.sweet_ims 0, or restart to the flashed r27-fs07-1. Next: owner switches mobile data and airplane mode while registered, then merge; flash only on the owner's yes. Wi-Fi calling: modem has its own client (WLAN proxy + reverse IP transport), needs a packet forwarder in the kernel; not started
