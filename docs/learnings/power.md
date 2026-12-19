# Learnings: power

Hints from working sessions, not verified documentation: each entry says what was seen, on which image, how (evidence) and how sure. Check before relying on one; add `confirmed` or `CONTRADICTED` under it (`pa27 learn power --confirm N` / `--contradict N WHY`) instead of editing it.

### L1 · 2026-12-19 21:24 · PWR-02/gemini · r27-156 (3E090C02) · observed
On iOS 27.3 SM7250, the idle Home Screen renders at 11.4 Hz (89.1 ms = 8 vsyncs) from the Clock icon sweeping second hand inside backboardd render-server (ca-rs, 0 SpringBoard commits). Calling sweet_cpufreq_frame() unconditionally in AppleCLCD::swap() caused kern.sweet_gov_framehold=65 (300 ms hold) to re-arm every 89 ms and pin silver 1804 / gold 1478 / prime 1766 MHz under w gov 1 (clpc=3). Gating sweet_cpufreq_frame() on <50 ms frame spacing plus booting flamecpufreq=2 sweetgov=4060, kern.sweet_clpc=7, kern.sweet_gpu_dcvs_floor=275, and serial=1 (disables 58.8/s serial_keyboard_poll in serial_general.c:57) scales idle clocks to 576/652/806 MHz + GPU 275 MHz and cuts idle die temperature from ~58.4-60.7 C (r27-154) to 46.1 C (r27-156) without regressing realuse-bench smoothness (note: unlike ios16/gpu L3, GPU DCVS floor 275 MHz with touch/SwapEnd boost holds 625 MHz during active gestures).
Evidence: r27-154 framecap (--help-1219-203242, Clock rect 320,1120 128x32), job-20261219-201950-3c6b0e (Phase A-D A/B), r27-155/r27-156 task/PWR-02 079de8e..876e743 (settled 46.1 C, 576/652/806 MHz, GPU 275 MHz)

### L2 · 2026-12-19 23:07 · PWR-01/antigravity · r27-159 (3A74D2B3) · observed
On xnu-12377.121.6 SM7250, SweetCPU::initCPU() must send self-SGI1 (signalCPU(this)) unconditionally on CPU 0 as well as secondaries; without it BootCpuData stays SIGPdisabled forever, causing cpu_idle() to skip WFI/PSCI on CPU 0 (c0:0), IOCPUSleepKernel to panic in ml_cpu_down (cpu_signal of cpu 0 failure 5), and S2R resume to hang in ml_wait_for_cpu_signal_to_enable(). Also haltCPU() omits processor_exit() because xnu-12377 IOCPUSleepKernel calls processor_sleep() directly.
Evidence: task/PWR-01 commit 42734cc on r27-158 (D2EFB1EA): c0:10409, 20 syssleeps, 0 CPU off/on errors

### L3 · 2026-12-19 23:07 · PWR-01/antigravity · r27-159 (3A74D2B3) · observed
ios16/power L3, L4, L5, L6, L8, L11 and ios16/stability L3 (PWR-12) all hold on iOS 27.3 (xnu-12377.121.6): PSCI CPU idle Mode 2 (kern.sweet_idle=2, rail-PC 0x40000004 on CPUs 1-7, broadcast timer 0x17c21000 SPI 8) and AP system sleep Modes 1-3 (kern.sweet_syssleep=3, PSCI AOSS 0x4100c244, GICv3 wake-SPI routing, start.s reset_vector whitelist, IOPMrootDomain sweet_display_off guard + 3000 ms idle sleep, kern.sweet_vsync_cont=1) run cleanly with 0 PSCI errors and 0 s clock drift. With default kern.sweet_syssleep_poll_ms=200, very brief (<200 ms) power-button taps during sleep can fall between polls; holding ~250-300 ms wakes cleanly.
Evidence: r27-158 (D2EFB1EA): 516k PSCI idle resumes, 20 syssleeps (5 WFI + 3 Cluster PC + 12 AOSS, psci aoss=185, rpmh_fl=12, err=0, 0s drift); r27-159 (3A74D2B3): defaults sweet_idle=2, sweet_syssleep=3

### L4 · 2026-12-19 23:07 · PWR-01/antigravity · r27-159 (3A74D2B3) · observed
On iOS 27.3, phone/ios27-shims/sweet_backlight_shim.c hooks -[SBBacklightIdleTimer _effectiveTimeoutForBaseTimeout:] to add +24 h unless boot-arg sb_idle_normal=1 is set; adding sb_idle_normal=1 restores normal SpringBoard display auto-lock (display off at ~60 s idle on Lock Screen) while preserving BLSHOSDisplayInterface transition completion.
Evidence: r27-159 (3A74D2B3, cmdlines/r27-pwr01.cmdline): klog 'sweet: backlight: sb_idle_normal=1 set; idle timer left unchanged' at 57.3s and automatic SWEET FB: display off at 117.8s
