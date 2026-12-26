# USR-12: Small iOS service bugs: photo analysis, display wear, icon service, widgets, Spotlight image memory

| | |
|---|---|
| State | done |
| Owner | unassigned |
| Branch | `task/USR-12` (worktree `~/wt27/USR-12`) |
| Priority | - |
| Value / complexity | 3/5 (photo search, late icons, blank widgets) / 3/5 (A, B, G small; C, E medium; D, F open) |
| Phone use | light: a boot and a few minutes per part |
| Owner needed | no (a look at icons and widgets at the end; an OK before a deliberate panic in G) |
| Depends on | nothing |
| Related | GPU-32, SYS-05, PWR-25, GPU-30 |
| Learnings | `userland`, `hmetal`, `tooling` |
| Visual check | yes for C, D and E |
| Kernel changes | commits on `task/USR-12` in `xnu/src` |

## Problem

Small faults found in the logs of 2026-12-23/24, none of them fixed. They are independent: each part can be done, merged and
closed alone. Order = expected value for the effort. Log lines: `EXIT`, `EXITBT` (stack) and `EXITMEM` (memory at a kill).
Numbers are from r27-pwr25-7, first 13 min of uptime (netlog-20261224-025010.txt), unless said otherwise.

| Part | Fault | Seen as | Known so far |
|---|---|---|---|
| A | `mediaanalysisd` SIGSEGV, 7 times | photo search / recognition cannot finish | `IOSurfaceClientUpdateNonBulkValueCache` + 716 -> `CFDictionaryGetValue` on something that is not a CF object, reached from Vision's crop and scale through `CVPixelBuffer::copyAttachments` -> `IOSurfaceClientCopyAllValues` |
| B | `IOMFB_bics_daemon` SIGSEGV, 15 times (about every 10 s, then slower) | nothing visible; wasted work. It seems to be the OLED wear service | `CFDataGetLength` on a bad object, called from the daemon's main at Mach-O + 0x18b4. Before 2026-12-24 it crashed once per boot. Something started asking for it again at 392 s; PerfPowerServices came back that night, so check that first (not proven) |
| C | `iconservicesagent` killed 2-3 times after a boot | icons late or blank, first one up to 14 s | 42.5 MB of ordinary heap when idle, limit 15 MB; 2.4 MB if it has drawn nothing. Not the GPU pool. Suspect: our shader compiler inside it (userland L49, hmetal L57) |
| D | Widgets killed by the widget watchdog (FindMy 18, Calendar 4, Weather 2 in the 12 boot logs of 2026-12-24 02:00-03:00) | blank widgets, mostly after a boot | why they are slow is unknown |
| E | Spotlight and Phone hit HakiosMetal's 320 MB limit | maybe missing images or a stutter | Espresso (machine learning) loads many tiny images; we round every array layer up to 4 KB, even one of 8 bytes. `refused texture asked for by:` in the klog. ios16/gpu L25 (64-byte pitch for narrow arrays) is a lead |
| F | `chronod`, `replicatord`, sometimes `contextstored` abort at boot, then work | widgets later after a boot | they ask for the main display before backboardd has one: `query_displays` aborts (userland L50) |
| G | Kernel panics do not reach the USB log | the last lines before a panic are missing on the PC | `sweet_netlog_panic_flush` (`bsd/dev/sweet_usb.c`) has no caller |

Seen once, only watch: `InputUI` jump to 0 in `+[NSXPCInterface interfaceWithProtocol:]` (netlog-20261224-023152); CommCenter abort
in `handleInterfaceChange` about 77 s after boot; speech voices (`SiriAUSP`, `MacinTalkAUSP`) missing their start-up time limit.

## Goal

A to E no longer happen in normal use, F and G if they turn out cheap. Kernel or HakiosMetal changes only.

## Steps

1. A: compare what IOSurface's client in 24C69 expects from the "copy all values" / bulk attachments call with what our kernel
   returns (selector, struct size, count, the non-bulk dictionary). `SWEET SURF: ... sel N` lines name calls we do not serve.
2. B: read the daemon around + 0x18b4: which IOMobileFramebuffer / registry property it reads as data. Give it a valid one, or
   the answer "not supported" it knows how to handle. Do not invent wear data. Find who starts it.
3. C: measure the heap after a run of icons (compiler arenas, caches), free it when the last command buffer is done and
   nothing has come for about 1 s. Raising Apple's limit is not the fix.
4. E: pack small array layers (check the alignment rules of the A620 for sampling and image access), keep 4 KB where needed.
5. D: only after C (widgets wait for icons and shaders too): trace one slow FindMy start and see what it waits for.
6. F: time from backboardd's start to its first display list; see whether our display driver can publish sooner.
7. G: call the flush from the panic path, with a guard against a second panic and a time limit. Test with a deliberate panic
   (ask the owner first: it takes the phone down).

## Done when

- A, B: no EXIT with signal 11 of these two in 15 min of uptime with the phone in use; a photo search or subject lift works.
- C: no idle kill of `iconservicesagent` in the first 5 min after a boot, and icons still drawn correctly.
- D: FindMy, Calendar and Weather widgets show content on the first try after a boot (screenshot).
- E: no `refused texture` line after opening Phone and Spotlight, no wrong pixels in either.
- Each part says in the log how it was checked, or why it was dropped.

## Stop and report if

- A fix would need a change to iOS files, preferences or caches on the phone (ask the owner first).
- E changes how ordinary app textures look or costs frame time.

## Result log
- 2026-12-24 03:19 USR-12/claude [r27-pwr25-7 (57DA9FBB)]: A, B, E, G written and building in one kernel + driver. Read: userland L49 L50, hmetal L57 L58 L61-L65, surface L1 L2, ios16/iosurface L4 L5, ios16/gpu L25. Next: boot the combined image, count exits and refused textures. Nothing verified yet.
- 2026-12-24 03:41 USR-12/claude [r27-usr12-1 (95D1EDF7)]: r27-usr12-1 + driver aa697df0a4 (temp override), one boot, 18 min. A verified (userland): 0 signal 11 exits of mediaanalysisd, photo search returns results, a photo offers a liftable subject. B verified (userland): IOMFB_bics_daemon started once and stayed up. E verified (userland): no refused texture opening Spotlight and Phone, Spotlight peak 74 MB (319 before), network output byte-identical with HM_HEAP_ALIAS=0/1, both screens look right. C: no idle kill this boot, but none in the 17 logs of 12-24 before it either: only while the icon cache refills; no change made (HM_FE_MEMO/HM_STAGE_MEMO off did not lower icostress memory, one sample each); icostress 8/204 damaged as before (5-8). D, F dropped: widgets still killed once at 98-117 s, boot CPU load + thermal cap, relaunch works. G built, NOT tested: needs a deliberate panic. New, not from this task: GPU Vision networks give wrong results and fault on the second request (visiontest). Next: owner's answer on the panic test, then merge + promote the driver.
- 2026-12-24 03:51 USR-12/claude [r27-usr12-1 (95D1EDF7)]: merged: task/USR-12 (b074c66) as a5bcba6; r27-usr12-1 booted verified twice (RAM only, boot slot untouched), driver aa697df0a4 in the manifest. A, B, E verified (userland), G verified: owner-approved panic, text in the PC netlog at once (twice, harmless) and in the UFS record. C not reproduced (0 kills, 2 boots), no change. D, F not fixed: boot CPU load + thermal cap starve the widgets; first tries still killed, relaunch works. Open: GPU Vision networks wrong + GPU fault on a second request (hmetal learning, phone/tools/visiontest.m).
