# KRN-15: Boots that hang or reset at about 50 s: TrustZone calls from the audio, modem, GPU and fingerprint drivers collide

| | |
|---|---|
| State | done |
| Owner | KRN-15/claude |
| Branch | `task/KRN-15` (worktree `~/wt27/KRN-15`) |
| Priority | tier 1 of 4 |
| Value / complexity | 5/5 (about one boot in ten hangs cores or dies, so test boots need repeats and good images look broken) / 3/5 |
| Phone use | heavy: repeated RAM boots |
| Owner needed | no (a boot that dies may need Power + Vol-) |
| Depends on | nothing |
| Related | DSP-22, GPU-42, CPU-01, PWR-25 (each lost boots to this or to something like it) |
| Learnings | `stability` (L2), `tooling` (crash logs) |
| Visual check | no |
| Kernel changes | `xnu/src/bsd/dev/sweet_adsp.c` (`scm`), `sweet_pmem.c` (`pm_smc`), possibly the other `sweet_smc` callers |

## Problem

Some boots go wrong about 48 to 51 s into kernel uptime, on unrelated images; the same image usually boots on the next try.

**A. Cores stuck, phone stays up** (3 of the 62 saved netlogs that reach the modem start, plus stability L2):

| Boot | Image | TrustZone call the audio driver gave up on | Modem's PAS_AUTH_AND_RESET | Stuck |
|---|---|---|---|---|
| 2026-12-18 13:39 (L2) | r27-115 | 48.2 s, step 4, 0x42000201 | called 51.2 s, never returned | CPU0, later CPU6 (GPU) |
| 2026-12-23 13:19 | r27-cpu01-1 | 49.513 s, step 7, 0x42000205 | called 50.790 s, never returned | CPU2 + CPU5 (mask 0x24) |
| 2026-12-24 01:58 | r27-pwr25-6 | 48.415 s, step 4, 0x42000201 | called 51.175 s, never returned | CPU1 + CPU3 (0xa) |
| 2026-12-24 04:06 | r27-gpu42-1 | 48.698 s, step 7, 0x42000205 | called 49.652 s, never returned | CPU1 + CPU3 (0xa) |

The stuck threads are in `kernel_task` and do not answer pings, so nothing on those cores runs again. No modem and no audio
DSP for that boot. The 59 other netlogs have neither the "keeps saying the call was interrupted" line nor a stuck mask;
there the modem's call returns after about 0.4 s.

**B. Boot dies and lands in fastboot, no log** (journal: `boot` without `boot-seen`):

| Boot sent | Image | Then |
|---|---|---|
| 2026-12-23 13:27:53 | r27-cpu01-2 | in fastboot; same image booted before and after |
| 2026-12-24 01:26:48 | r27-pwr25-1 | in fastboot |
| 2026-12-24 02:33:27 | r27-pwr25-6 | in fastboot; same image booted 02:35 |
| 2026-12-24 04:34:11 | r27-gpu42-2 | in fastboot within 90 s; same image booted 04:36 |
| 2026-12-24 13:59:29 | r27-dsp22-3 | in fastboot within 89 s; same image booted 14:03 |

PWR-25's log counts one more death (3 of 5) than the journal shows. Unclear: r27-sys05-3 (2026-12-23 02:49, never seen,
sent back to fastboot after 1 m 46 s) and r27-main (01:20, seen only after 228 s). About 64 of 72 journalled boots were
normal. After the r27-dsp22-3 death `kern.sweet_lastlog` still held an older panic (crash #23), so no panic was recorded:
that fits a reset by TrustZone or a hardware watchdog, but is not proven. **That A and B have one cause is a guess**: they
share the timing and the randomness, nothing more yet.

Evidence is copied to `$PF27/logs/krn-boot-stalls/` (three netlogs of A, three crash bundles of B).

## Likely cause (inferred from the code and the order of the log lines, not tested)

At 46 to 51 s the audio, modem, GPU (zap), Wi-Fi and fingerprint (QSEE) drivers all call TrustZone, on different cores. A
call that an interrupt cuts short returns 1 and must be resumed with the session number until it finishes.

- `sweet_adsp.c scm()` has its own loop: 100 resumes without a pause, preemption enabled (so it may change core), then it
  returns -1 and **leaves the call unfinished in TrustZone**. In all four cases of A it gave up 1 to 3 s before the modem's
  call hung.
- `sweet_pmem.c pm_smc()` (`sweet_smc`, everyone else) resumes up to 100000 times with preemption off.
- Neither takes a lock, so calls overlap. Linux's `qcom_scm` holds one mutex over a whole call with its resumes.

## Goal

Every boot gets through the TrustZone calls: no stuck cores, no silent resets.

## Steps

1. Read stability L2, Linux `qcom_scm-smc.c` (mutex, resume loop, busy retry) and the ios16 learnings on SCM.
2. One path for TrustZone calls: `sweet_adsp.c` uses `sweet_smc`; one lock over a whole call with its resumes. Check who
   calls from where first: a caller that cannot sleep (GPU wake, power, panic) needs another answer than a mutex, and QSEE
   listener calls must be able to re-enter while the fingerprint app waits.
3. Never abandon an interrupted call silently: log the function, core, resume count and duration; warn above some limit.
4. Make a silent death leave a trace: log each TrustZone call's start and end to a place that survives the reset (the
   lastlog carve-out), and read the reset reason (PMIC PON registers) at the next boot.
5. Count: repeat boots before and after the change with a script that classifies each one as good, A or B.

## Done when

- 30 boots in a row of one image with no A and no B (at one in ten, chance alone would give that about 4 % of the time):
  verified (driver), counts in the log.
- Modem, sound, Touch ID, Wi-Fi and GPU work after it: verified (userland).
- If B still happens with A gone, B gets its own task with what step 4 recorded.

## Stop and report if

- The lock deadlocks a boot or the QSEE listeners.
- A fix would need another TrustZone or firmware image: never flash those.

## Result log
- 2026-12-24 14:26 KRN-15/claude [r27-dsp22-3 (E15C548E)]: Brief written from the saved netlogs, crash bundles and the boot journal at the owner's request (2026-12-24). Nothing changed or tested yet. Next: steps 1 and 2
- 2026-12-24 14:50 KRN-15/claude [r27-gpu45-2 (5F66393F)]: Learnings read: stability L2 L6, tooling L6 L20 L50, no ios16 entry on SCM. Done on the branch (7913a28, image r27-krn15-1, not booted yet): sweet_adsp.c uses sweet_smc; sweet_smc holds one mutex over a call with its resumes, no resume limit, warns each second; kern.sweet_tz counts calls, waits and the longest call; sweetlog flushed each second for the first 120 s and the previous boot's last 64 KiB kept (kern.sweet_prevlog, _text), because RAM (alt_ramoops, mirror) is lost on every way through fastboot (kern.sweet_canary). The PON line (kern.sweet_pon) already exists and reads the same on every boot seen, so it cannot tell a B reset. Script: tools/agent/prof/boot-count.sh. Next: wait for the GPU-43/GPU-45 session to free the phone, then first boot, Touch ID/GPU-wake waits on the lock, 30 boots
- 2026-12-24 15:37 KRN-15/claude [r27-krn15-2 (502B0704)]: merged: task/KRN-15 (a846e51). 22 boots of r27-krn15-2 in a row, no A, no B (owner ended the series early instead of 30, 2026-12-24); 4 of the 22 needed 110-141 resumes for the audio DSP and would have been abandoned by the old limit of 100. Case A: verified (driver), mechanism shown. Case B (silent reset): none seen, but 0 of 22 at the old ~1 in 14 rate happens by chance about 20 % of the time, so not proven; the next one leaves kern.sweet_prevlog_text. After it: Wi-Fi HTTPS 200 and SpringBoard/GPU sleep-wake (29 ms, no lock wait) verified (userland); sound played through avplay with the DSP and amplifiers on, modem NAS indications, fingerprint app loaded: verified (driver), Touch ID match not tried (no finger enrolled). Phone left on r27-krn15-2 (RAM boot, includes GPU-45); undo: boot r27-gpu45-2. Nothing flashed
- 2026-12-24 17:38 KRN-15/claude [r27-usb02-1 (F2870873)]: human-verified by the owner in chat (2026-12-24): "it had sound playback and i enrolled finger, tested, unenrolled". So sound playback and Touch ID after the TZ lock change are human-verified; the image on the phone during that test was not checked by the agent. No finger is enrolled now. Still open: case B not proven fixed, cellular call/data not tried. Owner asked for a push to origin
- 2026-12-24 17:45 KRN-15/claude [r27-usb02-1 (F2870873)]: human-verified by the owner in chat (2026-12-24): "a call did just work fine". Checked in the logs (verified, userland): the 17:39:01 call on r27-usb02-1 (F2870873, contains KRN-15) was cellular, not Wi-Fi calling: CommCenter CS: true, VoIP: false, IMSReg false, WiFiReg false; LTE before, 3G (UTRAN) during it; ipsec0/1 carried 0 packets. Audio peaks both ways. Wi-Fi calling was on in Settings but not registered, and no IMS registration (so no VoLTE) at that moment; why was not looked into. Still open for KRN-15: case B not proven fixed
