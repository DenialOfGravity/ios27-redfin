# Learnings: userland

Hints from working sessions, not verified documentation: each entry says what was seen, on which image, how (evidence) and how sure. Check before relying on one; add `confirmed` or `CONTRADICTED` under it (`pa learn userland --confirm N` / `--contradict N WHY`) instead of editing it.

### L1 · 2026-12-15 18:20 · USR-04/gemini · r27-55 (B371D859) · observed
On iOS 27.3 (24C69) without hardware watchdog/Wi-Fi/SEP, dropping com.apple.watchdogd, com.apple.wifip2pd, com.apple.spaceattributiond, com.apple.SepUpdateTimer, com.apple.prngseedd, and com.apple.securityresearchdeviceinit in tools/ios27root/gen-usr02-patch.py eliminates >500 crash-loop spawns per 30 min with zero UI impact. Remaining periodic crashers (MessagesBlastDoorService, IDSBlastDoorService) are sandbox/entitlement related.
Evidence: netlog-20261215-172809.txt (500+ spawns) vs netlog-20261215-180415.txt (0 spawns for dropped daemons)

### L2 · 2026-12-16 03:59 · USR-05/claude · r27-68 (0295B52C) · observed
iOS 27.3 BlastDoor (Messages/IDSBlastDoorService) calls sandbox_check(getpid(), NULL, 0) in BlastDoorServer.resume(sandboxID:) and fatalError("BlastDoor cannot run unsandboxed.") (SIGTRAP, sig 5) on 0. They are sandboxed at exec by entitlement com.apple.private.sandbox.profile:embedded (no op 0/1/30 syscall), so the stand-in must answer op 2 NULL from that entitlement; boot-arg sweetsbreport=1 alone does NOT help. No .ips is written (ReportCrashService AKS sel 142 fails + 'Too many corpses'): disassemble the 24C69 shared cache (ipsw dyld disass) instead.
Evidence: USR-05 9492bc7; r27-68 netlog-20261216-034347: 0 BlastDoor exits in 11 min vs ~15 on r27-66/67

### L3 · 2026-12-16 03:59 · USR-05/claude · r27-68 (0295B52C) · observed
terminusd traps (sig 5) right after 'SWEET Sandbox: terminusd privilege 10004 denied' (PRIV_NET_PRIVILEGED_NECP_POLICIES): mpo_priv_grant must grant entitled network privs (com.apple.private.necp.policies/.match, network.statistics, socket-delegate, interface-control, traffic-class) as Sandbox.kext does. Remaining denials (1002 GLOBAL_PROC_INFO, 12010/12011 skywalk observe, 1007 darkboot) did not crash anything.
Evidence: USR-05 9492bc7; r27-68: 0 terminusd exits

### L4 · 2026-12-16 11:23 · SYS-03/claude · r27-70 (376FC232) · observed
iOS 27.3 locationd burns 87-99% of a core all boot: one thread (thread #2 of 15) spins in libsystem_pthread _pthread_yield_to_enqueuer_4dispatch <- libdispatch (tsample/pstack + a2s symbolication), i.e. a dispatch queue drain waiting forever for an enqueuer thread that never publishes its item. Also raises SoC temp (61 -> 73 C). Not yet root-caused (candidates: the enqueuer is a suspended/never-scheduled thread, or a SweetHIDDeviceMotion/locationd client wait, see hid L2).
Evidence: r27-70 tsample 449 200 2000 (thread #2 94.9%), pstack 449, a2s 0x190b8664c 0x1c01c4f80; pa snap top CPU locationd 99%
- confirmed 2026-12-16 12:24 by SYS-03/claude on r27-71 (461ACBA8)

### L5 · 2026-12-16 12:21 · SYS-03/claude · r27-71 (461ACBA8) · observed
pimg PID (phone/tools, SYS-03) lists a process's non-shared-cache images with load addresses from dyld_all_image_infos: the way to find plugins (e.g. audiomxd's /Library/Audio/Plug-Ins/HAL/VirtualAudio.plugin) whose strings grep of the dyld cache never finds. /Library lives on the system DMG (mnt-sys/root/Library).
Evidence: pimg 122 on r27-71
