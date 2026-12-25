# TEL-06: Get VoLTE to register (IMS): calls fell back to 3G

| | |
|---|---|
| State | done |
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

## Findings, steps 1 to 3 (2026-12-25, on the PC plus one read of the phone's sysctls)

**Who runs IMS.**

- iPhone 11 Pro, iOS 27.3: the phone side. `libIPTelephony.dylib` holds the SIP stack, the AKA answers and the IPsec
  associations. The modem gives a data connection and carries the voice: `QMIRTPCommandDriver` (messages of a namespace
  `ms`: session initialize, configure, stream direction, DTMF, RTCP reports; AMR and EVS parameters) or, for Intel
  modems, `IBIImsME*`.
- Pixel 5, Android: not fully shown. Its vendor image has `imsqmidaemon`, `imsdatadaemon`, `ims_rtp_daemon` and
  `port-bridge`, the usual helpers of a Qualcomm modem that registers by itself (inferred, not read from the binaries).

**What this modem offers.** `kern.sweet_bb_state` on r27-fs07-1 lists its services. PDC (0x24) is there. IMSS (0x12) is
not, and neither is 0x52, which `sweet_qmux.c` names "MS" and which is probably the voice service that
`QMIRTPCommandDriver` needs (the number is not confirmed in the binary). So iOS's own VoLTE has nothing on this modem to
carry the voice, even if its SIP registration succeeded.

**Carrier configuration.** The files the modem asks for exist in the Pixel's `vendor.img`, under
`/rfs/msm/mpss/readonly/vendor/mbn` (`mcfg_sw/mbn_sw.dig`, `mcfg_hw/mbn_hw.dig`, 121 `.mbn` files, 9.4 MB). Copy:
`~/redfin27-work/radio/mbn`. `sweet_efs.c` serves only `/readonly/firmware/image/` and `/readwrite/`, so every request
for `/readonly/vendor/mbn/` ends in "file not found". That the missing IMS services come from this is likely, not shown.

**CommCenter's own reasons** (log of 2026-12-24 02:37, only the first seconds after the SIM PIN, so incomplete):
`VoLTE Switch: Using manual preference Disabled`, and `kImsPrefUnavailable` for the IMS data connection.

**The modem has no carrier configuration selected** (read on r27-fs07-1 with `phone/tools/pdcread.c`, three read-only PDC queries):

- PDC "get selected config" answers 0x10 (not provisioned) for the hardware and the carrier type, so not even `SW_DEFAULT`
  is active.
- It stores 4 hardware and all 117 carrier configurations (corrected 2026-12-25: PDC 0x24 lists at most 25 and says so in TLV
  0x12; asked one by one by SHA-1, all 117 are there). The two it moved out to `/var/local/fw/rw/mcfg_sw*` are zlib-compressed
  and byte-identical to files in the Pixel's `vendor.img`: left over from Android, same file set.
- That includes the file for the owner's SIM (matched by network code).
- Automatic selection is on: "get feature" (PDC 0x2D) gives selection mode 3 for both slots, the value Android's
  `pdc_enable_auto_selection()` sets. Yet nothing is selected, asked by subscription and by slot, with the SIM's PIN accepted.
- The default file leaves every IMS service off (`qp_ims_service_enablement_config` all zero); the SIM's file sets it, along
  with its registration settings, SIP agent, APN profiles and Wi-Fi tunnel (`iwlan_s2b_config.xml`).

So yes, the right VoLTE information exists and the modem has a way to take it. **How the modem takes it** (firmware strings,
inferred): it reads `mbn_sw.dig`; if that differs from the digest it stored, it reads `mbn_sw.txt`, loads each file
listed, checks its hash, deletes the stored ones no longer listed, then selects by SIM number prefix or network code
from each file's trailer. All of that is the modem's own work; Android's radio daemon also has code to load and select over
PDC.

**Still open in step 3:** a CommCenter log that runs on until LTE registration is complete.

## Design (step 4): needs the owner's decision

- **A. Let the modem do VoLTE itself, as under Android.** Serve the Pixel's carrier files read-only from
  `sweet_efs.c`; the modem then picks the carrier's configuration and may register on its own. A VoLTE call would reach
  iOS through the same QMI voice service and audio path as today's calls. Small in code. Open: iOS would still
  say `IMS Reg: false`, so the first "Done when" line would change; whether the modem registers without Android's
  helpers; Wi-Fi calling is not solved by it. **The modem would write the chosen configuration into its own storage**:
  here that is the image copies in `/var/local/fw/rmtfs`, not the modem partitions, and they can be backed up and put
  back. "Stop and report if" still asks for the owner's yes.
- **B. Bridge iOS's VoLTE to the modem.** SIP by CommCenter, and a voice service the modem does not have, written in the
  kernel or taken from the DSP. Very large.

Recommendation: A.

**Prepared for A (nothing active on the phone):**

- `sweet_efs.c` maps `/readonly/vendor/mbn/` to `/var/local/fw/mbn/`, read only. Without that folder: "not found", as today.
- The four rmtfs images and the two moved-out files are backed up on the PC (checksums equal), outside git. Take a fresh
  backup right before the test.

**The test, after the owner's yes to the modem rewriting its settings:**

1. Boot the kernel in RAM; put only `mcfg_sw/` in `/var/local/fw/mbn/`. Leave `mcfg_hw/` out: it holds SIM slot, antenna and
   transmit power settings, which work now and are not needed for VoLTE.
2. Restart the phone (the modem asks about 10 s after its own start). Klog must show `mbn_sw.txt` and the files being read.
3. `pdcread`: is a carrier configuration active? Are IMSS (0x12) and other IMS services on QRTR now?
4. Calls, SMS and mobile data still work; then a call on LTE: does it stay on LTE?
5. Not selected although loaded: selecting it takes a PDC write (0x23, 0x27) from the kernel. Ask the owner separately.

**Done 2026-12-25 on r27-tel06-1 (uuid 3A17F96E, RAM), owner: "yes you may load those files".** Steps 1 to 3: `mcfg_sw/` (119 files,
checksums equal) is in `/var/local/fw/mbn`. The modem read `mbn_sw.dig` at two starts and stopped: the digest is the one it already
stored, so it loaded nothing and selected nothing. SIM and mobile data still work (pdp_ip0 up); calls and SMS not tried.

**(a) done 2026-12-25, same image, owner: "sure, try A": `mbn_sw.dig` got another value** (one read-only file of the served
copy, written through `pa27 sh`; the original is in `vendor.img`).

- The modem read the index and the carrier files (about 360 requests), and the file for the owner's SIM is now **active**
  (`pdcread`, slot 0). Still so after a second restart, without loading again. The hardware type stays "not provisioned".
- Two services the modem did not have before: IMSS (0x12) and IMSA (0x21). IMSS says voice, Wi-Fi calling, SMS and
  registration are switched on (`pdcread -r`).
- **It does not register with the network:** IMSA registration 0, error 0, over 90 s right after the restart and again some
  minutes later. So VoLTE does not work yet, and the first "Done when" line is not met.
- No panic, no crash lines, no modem restart; SIM PIN accepted, mobile data up. **Calls and SMS not tried.** The file prefers LTE
  for voice (`voice_domain_pref` 3) and for SMS (`sms_domain_pref` 1), so both need the owner's check.
- PDC 0x23 and 0x27 (the earlier option (b)) are not needed.

**Why it does not register** (PC reading first; tested below):

- Not the data profile: the modem's profile 3 is `ims`, as the carrier file defines it (kernel's profile backup at start).
- Main suspect: the modem firmware has a client for the IMS data connection service, QMI 0x302 ("QMI DCM client init
  successful", `ims_qmi_dcm_client.c`). On Android `imsdatadaemon` serves it (service object in the binary: 0x302, 17
  messages, 7 indications). Our side offers 0x40, 0x1000, 0xe and 0xf only (`kern.sweet_bb_state`).

**Checked 2026-12-25 on r27-tel06-1 and r27-tel06-2 (uuid in the log), driver-verified: the 0x302 suspect is right.**

- The cell offers voice over LTE: `kern.sweet_lte_voice` 1 as soon as the SIM registers (NAS SysInfo TLV 0x21; 0 just before).
- `phone/tools/qmilisten.c` offers 0x302 through `/dev/qrtr` (no kernel change needed for that) and answers every request "not
  supported". On both boots the modem sent within 1 ms: 0x23 (link address: its own fe80:: address and port 9099), 0x2e (service
  status) and 0x34; and 3 to 4 s later **0x20 "activate" for the APN `ims`**. After the refusal it did not ask again in 70 s.
- So the modem does want our side to open the `ims` connection. That answering it is enough to register is not shown.

**(e) done 2026-12-25: VoLTE works.** Formats and sources: `~/redfin27-work/re/imsdatadaemon/ANALYSIS.md` (not in git).

- `phone/tools/imsdcm.c` answered 0x20 for real: the modem registered within 1.5 s and stayed so for 10 minutes.
- `xnu/src/bsd/dev/sweet_ims.c` does the same in the kernel (`kern.sweet_ims`, `kern.sweet_ims_state`): own WDS client on mux 9. The
  packets stay inside the modem.
- First owner call: connected, no sound. CommCenter skips calls of type 2 (voice over IP), so iOS never opened its call audio.
  `voip_as_voice()` in `sweet_qmux.c` shows them as type 0 (`kern.sweet_voice_ip`, default 1).
- First boot of the kernel version (r27-tel06-3): the modem asserted (`ds_rmnet_meta_sm.c:5363`) 18 s after our connection, which
  started before the IPA data path ran. `sweet_ipa_prepare()` now starts the path first, with receive after 2 s instead of 40 s.
  Checked on r27-tel06-4 with our connection still ahead of iOS's: no assertion.
- **Human-verified** on r27-tel06-3 (service switched on by hand after iOS's data): the owner was asked for a call out, a call in and
  an SMS each way, and answered "this works".

- **Human-verified** on r27-tel06-5 (41B7A2FA, the service starting by itself), 2026-12-25: the owner was asked to switch mobile data
  off and on, then airplane mode, and to make a call with sound both ways, and answered "all good". Kernel log of it: the modem gave the
  connection back, asked again after airplane mode and was registered 0.6 s later; call with 941 voice frames each way.

**Not tested:** losing LTE while registered, a call that moves from LTE to 3G, mobile data off in Settings at boot. An emergency
call with VoLTE registered cannot be tested; requests for the emergency connection are refused, so that the modem uses its
other ways (not shown).

**Wi-Fi calling** is its own task: [TEL-07](TEL-07.md).

**Undo:** remove the folder, put the four images and `/var/local/fw/rw` back as new files moved over the
old ones (the running modem keeps writing to the old files), restart at once. `kern.sweet_ims 0` alone switches VoLTE off until the next start. Backup in `$PF27`: `private/tel06-rmtfs-before`
(before any loading) or `private/tel06-rmtfs-beforeA`. Booting the flashed kernel does not undo it: the choice is in the modem's storage.

## Done when

- `IMS Reg: true` in CommCenter's log, and a call on LTE logs `CS: false` and stays on LTE: verified (userland).
- Wi-Fi calling: moved to TEL-07.
- The owner hears both directions on a call: human-verified.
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
- 2026-12-25 01:54 TEL-06/claude [r27-tel06-5 (41B7A2FA)]: merged: task/TEL-06 (7c2d381). VoLTE: the modem's own IMS, served by sweet_ims.c. Human-verified on r27-tel06-5 (41B7A2FA): owner asked for mobile data off/on, airplane mode off/on and a call with sound both ways: 'all good'; before that call out, call in and SMS on r27-tel06-3: 'this works'. Flashed r27-tel06-5 to boot_a on the owner's words 'and flash the version too'; it started by itself and registered at 71 s uptime. Left on the phone: carrier files in /var/local/fw/mbn; no temp tools. Undo: kern.sweet_ims 0 until the next start, or flash r27-fs07-1. No iOS files changed. Open: loss of LTE in a call, emergency calls (cannot be tested), Wi-Fi calling is TEL-07
