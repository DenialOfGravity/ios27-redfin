# Learnings: userland

Hints from working sessions, not verified documentation: each entry says what was seen, on which image, how (evidence) and how sure. Check before relying on one; add `confirmed` or `CONTRADICTED` under it (`pa27 learn userland --confirm N` / `--contradict N WHY`) instead of editing it.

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

### L6 · 2026-12-16 12:24 · SYS-03/claude · r27-71 (461ACBA8) · observed
locationd's spin (L4) root: its threads block in libARI (ice::Client::start -> AriHost::RegisterClient -> AriClientXpc::registerClient semaphore_wait; ActorList::registerActor mutex; 9 threads in dispatch_sync kevent_id) because no ARI server answers (BasebandChipset=ice19, no baseband: SYS-02). The busy thread is libdispatch __DISPATCH_WAIT_FOR_ENQUEUER__ from _dispatch_lane_drain_barrier_waiter: thread_switch(0, OSLOCK_DEPRESS) ~5e8 iterations, yield target not found (no thread has TSD 0x7a == the queue). Not a kernel scheduler bug: fix with cellular/ARI (SYS-02) or keep locationd off ARI.
Evidence: r27-71: pstack -r 502 (thread 1 x0=0 x1=4, saved x19=queue 0x107d34fb0), a2s of threads 2/8/12; mgask BasebandChipset
- confirmed 2026-12-16 18:47 by SYS-02/gemini on r27-80 (7F8B7903)

### L7 · 2026-12-17 18:40 · KRN-05/gemini · r27-93 (F3F52735) · observed
On iOS 27.3 (24C69), AppleKeyStore user-client selector 142 (0x8e) is _aks_get_internal_state (called by dasd and ReportCrashService with in 1/0 out 0/4096), which passes the returned DER buffer directly to _decode_extended_state like selectors 17 and 35. Because SweetKeyStore.cpp sized its log throttle array at logged[128], any iOS 27 selector >= 128 bypassed throttling and spammed IOLog on every call until wired to sweet_aks_device_state()/pc_device_state() and widened to logged[256].
Evidence: 24C69 cryptex-os.dmg DSC AppleKeyStore disasm (_aks_get_internal_state 0x247e16c34 mov w1,#0x8e -> _decode_extended_state); cycle-r27-88-klog.txt SWEET AKS sel 142; task/KRN-05 0503985

### L8 · 2026-12-18 00:54 · DSP-05/claude · r27-94 (3B92408D) · observed
The userland L4/L6 locationd spin (one thread in _pthread_yield_to_enqueuer_4dispatch, about 98% of a core) still happens on iOS 27.3 with cellular up: on r27-94 CommCenter (pid 93) and abm-helper (268) were running and the SIM was registered (TEL-02), yet a respawned locationd (pid 546, started about 3 min after boot) spun at 98.3%. So binding the baseband (SYS-02's fix for L6) does not reliably give locationd's libARI registration a server; it depends on the boot. Same-day snapshots: 0% on r27-86, r27-91 and r27-92; 84% on r27-88; 94% on r27-93 and r27-94. Whether the 0% boots kept their first locationd and the spinning ones respawned it is unchecked. The spin takes a little core and lifts SoC temperature, so absolute CPU and frame-pacing numbers from spinning boots are worse even in same-boot A/Bs.
Evidence: r27-94 (3B92408D) pa27 sh ps (locationd 546 98.3%, CommCenter 93, abm-helper 268); pa27 sh pstack 546 + a2s 0x19c87a64c = _pthread_yield_to_enqueuer_4dispatch+0x88 (thread 2), syscall_thread_switch; logs/mcp-out batch_read-1217-101444 / 165631 / 174838 (0%), batch-1217-133651 (84%), batch-1217-184424 and crashes/gpu14-f16off-drop mon-now.json (94%)

### L9 · 2026-12-18 01:49 · DSP-05/claude · r27-97 (0C378C13) · observed
iOS 27.3 locationd's boot crash (userland L8, hid L2) is the same fault every time, clock right or not. About 260 s after launch it takes SIGBUS: EXC_BAD_ACCESS KERN_PROTECTION_FAILURE writing 0x1f77f0a5c, which is CoreFoundation __AUTH_CONST.__cfstring inside the constant CFString 'com.apple.deleted_helper' (unslid 0x1e1fd4a40). The write is at pc _dispatch_set_priority_and_voucher_slow+252, called from _dispatch_lane_serial_drain: libdispatch is releasing the previous thread voucher, and that 'voucher' pointer points into a read-only CFString, so a bogus voucher is installed on one of locationd's serial queues. It repeats on each relaunch (5-9 exits in about 50 s) until launchd throttles it ('Too many corpses being created'); the surviving instance is the one userland L8 sometimes saw spinning. No .ips report is written on this port. Since task/DSP-05 b12d459 the SWEET EXIT line in kern_exit.c prints exc/code/sub/pc/lr, which is how this was found.
Evidence: r27-96 klog [262.749]-[309.567] EXIT locationd[69..513] signal 10 | exc 1 code 0x2 sub 0x1f77f0a5c pc 0x1c5386bb8 lr 0x1c538b9c8; phone a2s 520 (shared cache slide 0x1581c000); ipsw dyld a2s ~/redfin27-work/dsc 0x1e1fd4a5c (__AUTH_CONST.__cfstring), 0x1afb6abb8, 0x1afb6f9c8; r27-95 klog EXIT locationd x5 at 255-268 s + Too many corpses
