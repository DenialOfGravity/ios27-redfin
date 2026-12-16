# Learnings: tooling

Hints from working sessions, not verified documentation: each entry says what was seen, on which image, how (evidence) and how sure. Check before relying on one; add `confirmed` or `CONTRADICTED` under it (`pa learn tooling --confirm N` / `--contradict N WHY`) instead of editing it.

### L1 · 2026-12-16 14:51 · AGT-02/claude · r27-73 (002308F4) · observed
~/.bashrc and ~/.profile source ~/.config/ios-redfin/env, so every WSL shell exports iOS 16's PF/P (/mnt/d/ClaudeProjects/iOS_Pixel5). Any ios27 tool that reads PF/P straight from os.environ writes into the iOS 16 workspace: resolve it with tools/agent/pf_env.py get_pf()/env_pf() or source tools/agent/pf-env.sh, both of which drop iOS_Pixel5 values.
Evidence: grep ios-redfin ~/.bashrc ~/.profile; before 3747999 palock.pf_dir()/touch-replay P() returned iOS_Pixel5 with P/PF set from the shell, after: ~/ios27-redfin-data

### L2 · 2026-12-16 14:51 · AGT-02/claude · r27-73 (002308F4) · observed
track.py (pa27 checkpoint/learn/newtask) always commits to REPO_MAIN (default ~/ios27-redfin on main), even when run from a ~/wt27 worktree: its own edits only take effect after merge, and testing changes to it needs REPO_MAIN=<scratch clone> or it writes real checkpoints and learnings to main.
Evidence: tools/agent/track.py REPO/commit_to_main; AGT-02 tests ran with REPO_MAIN=scratch clone

### L3 · 2026-12-16 14:51 · AGT-02/claude · r27-73 (002308F4) · inferred
phone-agent.sh's inbox action 'files put|get|read' calls tools/flame-files.py, which does not exist in ios27-redfin (only tools/flame-cmd.py does), so inbox file requests from old iOS 16 bench scripts cannot work; use pa27 put/get and pa27 shot (pmem-dump over SSH) instead.
Evidence: tools/agent/phone-agent.sh files) case; ls tools/ (no flame-files.py) at a980f21

### L4 · 2026-12-16 14:51 · AGT-02/claude · r27-73 (002308F4) · observed
Each repo's phone-agent.sh watcher logs any boot it did not request through its own pa as 'UNEXPECTED BOOT (no pa boot before it)' in its own journal. So an ios-redfin (iOS 16) watcher left running during iOS 27 work fills /mnt/d/.../iOS_Pixel5/logs/journal.jsonl with iOS 27 boots of 'unknown kernel'; run only ~/ios27-redfin/tools/agent/phone-agent.sh.
Evidence: iOS 16 journal 2026-12-15: 33 UNEXPECTED BOOT lines by phone-agent (agent) while iOS 27 r27-4x..5x booted; ps shows only the ios27 watcher on 12-16

### L5 · 2026-12-16 17:09 · GPU-09/claude · r27-76 (87A389DA) · observed
An unfiltered sweettrace on iOS 27.3 records ~730k kdebug events/s (5 s = 3.67 M events, 235 MB) and ~55 % of them are DBG_MACH_SCHED codes no host reader uses (MACH_SCHED_THREAD_SELECT 0x48 alone 25 %, DISPATCH 0x20, CHANGE_PRIORITY 0x27, CHOOSE_PROCESSOR 0x18, WAIT/BLOCK, MOVED, REMOTE_DEFERRED_AST); kdebug's typefilter is per class/subclass, so they can only be dropped in user space. sweet-trace.py, sweet-cpu.py and swtr_perfetto.py read only MACH_SCHED 0x00/0x02/0x06/0x09 from that subclass. sweettrace 3 drops the rest by default (-A keeps all) and pa trace compresses with 'sweetmon -Z' (standard LZ4 frame, host 'lz4 -d') before the pull: 3 s = 63 MB -> 15 MB, pulled in 0.6 s. Pulling the raw 235 MB file over USB-Ethernet lost the link at 139 MB.
Evidence: logs/traces/gpu09-t1-1216-164634 (trace.swtr.part 138907638 B, sweettrace.out 3670754 events); gpu09-t2-1216-170225 (981850 events, 1522027 sched filtered, 62976712 -> 15180201 B); task/GPU-09 sweettrace 3

### L6 · 2026-12-16 17:22 · GPU-09/claude · r27-76 (87A389DA) · observed
pa27 to-fastboot has a USB path and a Wi-Fi path. Over USB it sends 'reboot' to the kernel command server (udp 192.168.7.2:5141, tools/flame-cmd.py), which only listens on the USB gadget, so a wedged USB link (usb L1) leaves no kernel-level reset. Without USB it runs /var/local/bin/sweetctl reboot over ssh on the Wi-Fi address (ios16/boot L2: lands in fastboot while kern.sweet_reboot_fastboot=1). On iOS 27.3 r27-76 with the USB gadget wedged, that Wi-Fi path stalled partway: within seconds sshd refused connections, ping still answered for 60+ s, the screen stayed frozen on Settings and touch was dead, and the SoC never reset, so the owner had to hold Power+Vol-. ios16/boot L2 does not hold as-is on iOS 27.3 in this state (cause not found: the shutdown may block on the wedged USB endpoint or another driver's shutdown hook). Until fixed, treat Wi-Fi to-fastboot as unreliable when USB is wedged.
Evidence: 2026-12-16 ~17:50: pa27 to-fastboot printed 'sweetctl reboot over Wi-Fi'; ping 192.168.0.238 up 60 s, ssh port 22 refused, fastboot devices empty; owner: still showing Settings, non-responsive

### L7 · 2026-12-16 18:52 · GPU-09/claude · r27-80 (7F8B7903) · observed
The kernel command server (udp 192.168.7.2:5141, bsd/dev/sweet_usb.c) handles tap/swipe/rtc/reboot itself and passes everything else to sweet_poke_run(). On iOS 27 kernels up to r27-80 sweet_usb.c still carried KRN-02's static stub of that function, which only prints 'SWEET CMD: poke not enabled in KRN-02', although KRN-04 later ported the real runner (bsd/dev/sweet_poke.c, built standard). The stub shadows it inside sweet_usb.c, so every poke line is dropped: 'p prof start NAME HZ SECS' (kernel PC sampler 0991, osfmk/arm64/sweet_prof.c), 'p fs', and r/w/m register lines. Symptom: the sweetmon collector's prof trace fails with 'no SWEET PROF: start line 15 s after the poke'. Fix on task/GPU-09 81725db: replace the stub with an extern declaration. Separate pitfall in pa trace: sweettrace prints a 'sweettrace: N s, kernel buffer ...' start line and a 'sweettrace: N events in ...' summary line; waiting for '^sweettrace:' matches the start line and pulls a 4 KB partial file (sweet-trace.py then dies with 'iterative unpacking requires a buffer of a multiple of 64 bytes'); wait for '^sweettrace: [0-9]* events' (85d3dd5).
Evidence: klog [1875.700] SWEET CMD: 30 bytes: p prof start backboardd 1000 4 / SWEET CMD: poke not enabled in KRN-02; trace gpu09-p1 4096 bytes

### L8 · 2026-12-16 22:49 · GPU-09/claude · rtr-0002 (AE258D37) · observed
A bare 'pa' in a repo script resolves through PATH to ~/bin/pa, the iOS 16 tool for ~/ios-redfin, which AGENTS.md forbids for this phone. tools/agent/prof/prof.sh, lastlog.sh, nfc-on.sh and tid-bringup.sh were carried over from ios-redfin calling bare 'pa sh/state/get/wake/key/swipe'; running them would have driven the iOS 16 tooling against this phone. Scripts that call pa must define pa() as this checkout's tools/agent/pa (as abshots.sh already did; fixed in GPU-09 2f78209). Check with: grep -nE '(^|[ ;(])pa (sh|state|get|wake|key|swipe|tap|revert|pull)' tools/agent/*.sh tools/agent/prof/*.sh
Evidence: type pa -> /home/rorya/bin/pa; GPU-09 2f78209
