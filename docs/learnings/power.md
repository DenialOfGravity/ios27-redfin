# Learnings: power

Hints from working sessions, not verified documentation: each entry says what was seen, on which image, how (evidence) and how sure. Check before relying on one; add `confirmed` or `CONTRADICTED` under it (`pa27 learn power --confirm N` / `--contradict N WHY`) instead of editing it.

### L1 · 2026-12-19 21:24 · PWR-02/gemini · r27-156 (3E090C02) · observed
On iOS 27.3 SM7250, the idle Home Screen renders at 11.4 Hz (89.1 ms = 8 vsyncs) from the Clock icon sweeping second hand inside backboardd render-server (ca-rs, 0 SpringBoard commits). Calling sweet_cpufreq_frame() unconditionally in AppleCLCD::swap() caused kern.sweet_gov_framehold=65 (300 ms hold) to re-arm every 89 ms and pin silver 1804 / gold 1478 / prime 1766 MHz under w gov 1 (clpc=3). Gating sweet_cpufreq_frame() on <50 ms frame spacing plus booting flamecpufreq=2 sweetgov=4060, kern.sweet_clpc=7, kern.sweet_gpu_dcvs_floor=275, and serial=1 (disables 58.8/s serial_keyboard_poll in serial_general.c:57) scales idle clocks to 576/652/806 MHz + GPU 275 MHz and cuts idle die temperature from ~58.4-60.7 C (r27-154) to 46.1 C (r27-156) without regressing realuse-bench smoothness (note: unlike ios16/gpu L3, GPU DCVS floor 275 MHz with touch/SwapEnd boost holds 625 MHz during active gestures).
Evidence: r27-154 framecap (--help-1219-203242, Clock rect 320,1120 128x32), job-20261219-201950-3c6b0e (Phase A-D A/B), r27-155/r27-156 task/PWR-02 079de8e..876e743 (settled 46.1 C, 576/652/806 MHz, GPU 275 MHz)

### L2 · 2026-12-19 23:07 · PWR-01/antigravity · r27-159 (3A74D2B3) · observed
On xnu-12377.121.6 SM7250, SweetCPU::initCPU() must send self-SGI1 (signalCPU(this)) unconditionally on CPU 0 as well as secondaries; without it BootCpuData stays SIGPdisabled forever, causing cpu_idle() to skip WFI/PSCI on CPU 0 (c0:0), IOCPUSleepKernel to panic in ml_cpu_down (cpu_signal of cpu 0 failure 5), and S2R resume to hang in ml_wait_for_cpu_signal_to_enable(). Also haltCPU() omits processor_exit() because xnu-12377 IOCPUSleepKernel calls processor_sleep() directly.
Evidence: task/PWR-01 commit 42734cc on r27-158 (D2EFB1EA): c0:10409, 20 syssleeps, 0 CPU off/on errors
