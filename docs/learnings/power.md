# Learnings: power

Hints from working sessions, not verified documentation: each entry says what was seen, on which image, how (evidence) and how sure. Check before relying on one; add `confirmed` or `CONTRADICTED` under it (`pa27 learn power --confirm N` / `--contradict N WHY`) instead of editing it.

### L1 · 2026-12-19 21:24 · PWR-02/gemini · r27-156 (3E090C02) · observed
On iOS 27.3 SM7250, the idle Home Screen renders at 11.4 Hz (89.1 ms = 8 vsyncs) from the Clock icon sweeping second hand inside backboardd render-server (ca-rs, 0 SpringBoard commits). Calling sweet_cpufreq_frame() unconditionally in AppleCLCD::swap() caused kern.sweet_gov_framehold=65 (300 ms hold) to re-arm every 89 ms and pin silver 1804 / gold 1478 / prime 1766 MHz under w gov 1 (clpc=3). Gating sweet_cpufreq_frame() on <50 ms frame spacing plus booting flamecpufreq=2 sweetgov=4060, kern.sweet_clpc=7, kern.sweet_gpu_dcvs_floor=275, and serial=1 (disables 58.8/s serial_keyboard_poll in serial_general.c:57) scales idle clocks to 576/652/806 MHz + GPU 275 MHz and cuts idle die temperature from ~58.4-60.7 C (r27-154) to 46.1 C (r27-156) without regressing realuse-bench smoothness (note: unlike ios16/gpu L3, GPU DCVS floor 275 MHz with touch/SwapEnd boost holds 625 MHz during active gestures).
Evidence: r27-154 framecap (--help-1219-203242, Clock rect 320,1120 128x32), job-20261219-201950-3c6b0e (Phase A-D A/B), r27-155/r27-156 task/PWR-02 079de8e..876e743 (settled 46.1 C, 576/652/806 MHz, GPU 275 MHz)
- CONTRADICTED 2026-12-25 11:13 by GPU-47/antigravity on rtr-0003 (4C7FCC71): kern.sweet_clpc=7 superseded by GPU-24 (perf L40, a10f288): pins Gold/Prime at 652/806 MHz during active drags; default reverted to sweet_clpc=3 (sweet_clpc.c:658). Frame-spacing gate and dcvs_floor=275 still hold.

### L2 · 2026-12-19 23:07 · PWR-01/antigravity · r27-159 (3A74D2B3) · observed
On xnu-12377.121.6 SM7250, SweetCPU::initCPU() must send self-SGI1 (signalCPU(this)) unconditionally on CPU 0 as well as secondaries; without it BootCpuData stays SIGPdisabled forever, causing cpu_idle() to skip WFI/PSCI on CPU 0 (c0:0), IOCPUSleepKernel to panic in ml_cpu_down (cpu_signal of cpu 0 failure 5), and S2R resume to hang in ml_wait_for_cpu_signal_to_enable(). Also haltCPU() omits processor_exit() because xnu-12377 IOCPUSleepKernel calls processor_sleep() directly.
Evidence: task/PWR-01 commit 42734cc on r27-158 (D2EFB1EA): c0:10409, 20 syssleeps, 0 CPU off/on errors

### L3 · 2026-12-19 23:07 · PWR-01/antigravity · r27-159 (3A74D2B3) · observed
ios16/power L3, L4, L5, L6, L8, L11 and ios16/stability L3 (PWR-12) all hold on iOS 27.3 (xnu-12377.121.6): PSCI CPU idle Mode 2 (kern.sweet_idle=2, rail-PC 0x40000004 on CPUs 1-7, broadcast timer 0x17c21000 SPI 8) and AP system sleep Modes 1-3 (kern.sweet_syssleep=3, PSCI AOSS 0x4100c244, GICv3 wake-SPI routing, start.s reset_vector whitelist, IOPMrootDomain sweet_display_off guard + 3000 ms idle sleep, kern.sweet_vsync_cont=1) run cleanly with 0 PSCI errors and 0 s clock drift. With default kern.sweet_syssleep_poll_ms=200, very brief (<200 ms) power-button taps during sleep can fall between polls; holding ~250-300 ms wakes cleanly.
Evidence: r27-158 (D2EFB1EA): 516k PSCI idle resumes, 20 syssleeps (5 WFI + 3 Cluster PC + 12 AOSS, psci aoss=185, rpmh_fl=12, err=0, 0s drift); r27-159 (3A74D2B3): defaults sweet_idle=2, sweet_syssleep=3

### L4 · 2026-12-19 23:07 · PWR-01/antigravity · r27-159 (3A74D2B3) · observed
On iOS 27.3, phone/ios27-shims/sweet_backlight_shim.c hooks -[SBBacklightIdleTimer _effectiveTimeoutForBaseTimeout:] to add +24 h unless boot-arg sb_idle_normal=1 is set; adding sb_idle_normal=1 restores normal SpringBoard display auto-lock (display off at ~60 s idle on Lock Screen) while preserving BLSHOSDisplayInterface transition completion.
Evidence: r27-159 (3A74D2B3, cmdlines/r27-pwr01.cmdline): klog 'sweet: backlight: sb_idle_normal=1 set; idle timer left unchanged' at 57.3s and automatic SWEET FB: display off at 117.8s

### L5 · 2026-12-20 03:38 · GPU-26/antigravity · r27-164 (0A8E6889) · observed
On iOS 27.3 with tb24=1 (24 MHz mach_absolute_time over 19.2 MHz QTimer), sweet_power.c's PSCI idle broadcast timer (SWEET_BC_FRAME_PA 0x17c21000 SPI 8, kern.sweet_idle=2 from power L3) drifts +0.25x uptime into the future because sweet_bc_off = mach_absolute_time() - cnt mixes 24 MHz and 19.2 MHz units and sweet_bc_program_locked() writes hw = min - sweet_bc_off directly to the 19.2 MHz CVAL register (~510 s late at 35 min uptime). Any CPU entering PSCI rail-PC (>=4.0 ms A55 / >=5.55 ms A76 sleep) loses its local QTimer and never wakes from the broadcast timer, stalling sleeping threads (even pri-92 kernel threads) for 100-657 ms until an unrelated IRQ wakes the core; setting kern.sweet_idle=0 drops SWEET REPLAY late max from 476-651 ms to 74-90 us across all 8640 samples.
Evidence: gpu26-stall.swtr (224ms/144ms stalls with all 8 CPUs 95-99% idle ending in 30-50us rtclock_intr cascade); sweet_power.c:227,249,436; live proof gpu26-idle0-proof (sctl kern.sweet_idle 0): home-full late max 476377->74us, home-today 651294->89us, settings-top 581016->90us (stalls100 2->0, h3+ 0.0%), switcher 511551->82us (stalls100 7->0, h3+ 0.0%)
- CONTRADICTED 2026-12-25 11:13 by GPU-47/antigravity on rtr-0003 (4C7FCC71): Fixed in PWR-20 (3ed7159, power L15): sweet_power.c:267-302 converts 24 MHz deadlines to 19.2 MHz QTimer via sweet_bc_abs_to_hw(); kern.sweet_idle=2 is active again.

### L6 · 2026-12-23 03:47 · SYS-05/claude · r27-sys05-9 (41BD6D56) · observed
The PM7250B QG SDAM values SweetBattery trusts (0xb147 SOC, 0xb148/0xb149 temperature) are leftovers from the last Android boot: nothing under iOS updates them, so they read SOC 97% and 27.9 C on every boot and at any load. SweetBattery seeds SOC from 0xb147 whenever it is within 15 points of the voltage estimate, so a boot at a real ~83% shows 97%, and below ~82% it silently switches to the voltage estimate (a jump between reboots). The published battery Temperature is the same frozen value, so iOS never sees the battery heat up; only the charger's own JEITA zone (0x100d) is live. The coulomb counter also caps each interval at 20 s, so drain across a longer poll gap (system sleep) is not counted.
Evidence: netlogs 2026-12-23 01:18-03:46: 10 boots all b147=61 b148=17 b149=01, 181 samples sdam-temp 27.9; 02:54 boot 'ocv est 82% count 97%'; 01:18 boot est 67% seeded from voltage; SweetBattery.cpp poll() useSdam and ms > 4*kPollMs. The sleep-drain part is read from the code, not observed

### L7 · 2026-12-23 08:10 · GPU-32/claude · r27-gpu32-3 (AF98B793) · observed
On a cabled phone with the display off, iOS enters AP system sleep and the USB interrupt (intid 272) wakes it again, about every 6 s; each cycle is awake for only ~0.3 s, spent entering and leaving sleep. sweetmon/pa27 snap then shows kernel_task ~95% although the phone is asleep ~95% of wall time, trace transfers and ssh time out, and debug.noidle=1 does not help because it only blocks the idle timer of a phone that is already awake. For an idle measurement run pa27 wake first, set debug.noidle 1, then pa27 sleep; read kern.sweet_syssleep_stats (sleeps, wakes by usb/wlan/alm) before blaming a thread.
Evidence: r27-gpu32-3: netlog-20261223-074613 113 sleeps, asleep 741 s vs awake 38 s; kern.sweet_syssleep_stats sleeps=122 usb=98 wlan=19 alm=5; snap kernel_task 96-99% flapping vs 2.0% awake, display off, noidle 1
- confirmed 2026-12-23 18:58 by PWR-20/claude on r27-pwr20-3b (7FB713C7)

### L8 · 2026-12-23 18:36 · PWR-21/claude · r27-pwr20-3b (12810544) · observed
The PM7250B battery thermistor can be read live through its ADC5 (SID 2, 0x3100): write USR_DIG_PARAM 0x3142=0x18 (ratiometric, decimation 840), 0x3143=0x80, channel 0x3144=0x4a, settle 0x3145=2, enable 0x3146=0x80, request 0x3147=0x80, poll 0x3108 bits 1:0 == 1, result at 0x3150/51; mV = code*1875/0x70e4, then the 100k Alium table. EE 0 owns that APID, so writes work. Absolute channels (0x84 VBAT_SNS /3, 0x08 USB_IN /16) use 0x3142=0x28. Unlike SDAM 0xb148 (power L6) this moves.
Evidence: r27-pwr21-3/-4 kern.sweet_batt_adc: therm 941 mV = 24.8 C, 25.4 C after 25 s at 0.8 A, 27.2 C later; vbat_adc 4434 vs QG 4435 mV, 4311 vs 4311; sweet_charger.c adc_read(), commit 3d4cd7e

### L9 · 2026-12-23 18:36 · PWR-21/claude · r27-pwr20-3b (12810544) · observed
The PM7250B QG gauge samples V and I every 0.3 s by itself: running sums at 0x4888 (V, 24 bit) and 0x488b (I, signed 24 bit, 305.176 uA, negative = charging) with their sample count at 0x488e; every 256 samples (76.8 s) the averages go to ring slot (count-1)%8 at 0x4890/0x48a0, count in 0x480a bits 3:0. It wraps without any acknowledgement and goes on through AP system sleep, so charge over sleeps up to ~10 min can be read afterwards. With the cell disconnected (terminated or charging disabled, USB in) it still reads 13..25 mA of charge: that is its zero error.
Evidence: r27-pwr21-1: 431 samples in 126 s mostly asleep; r27-pwr21-3 page 0x48 dump: count 3 -> slot 1/2 with older boot values in slots 3-7; charging off by policy at 56 C: raw +23..+26 mA

### L10 · 2026-12-23 18:36 · PWR-21/claude · r27-pwr20-3b (12810544) · observed
SMB5 (PM7250B) does not power the phone from USB when the float voltage 0x1070 is below the cell's own voltage: CHGR_STATUS_1 0x1006 goes to 7 (disabled) with 0x1042=1 and the battery carries the whole load with the cable in. A charge policy that picks a voltage step must use the unloaded voltage (a full cell sags ~200 mV at 1.2 A), else a load spike strands it on battery until it drains to that step. With 0x1042=0 instead, USB carries the load and the battery stays at ~0 mA.
Evidence: r27-pwr21-3: FV 4300 with cell 4312 mV open 4.39 V: -629 mA, state disabled, plugged; r27-pwr21-4: 0x1042=0 at pretended 56/47/5 C: +8 mA; fix 198d860

### L11 · 2026-12-23 18:36 · PWR-21/claude · r27-pwr20-3b (12810544) · observed
USBIN_CMD_IL 0x1340 bit 0 (USB input suspend) runs the Pixel 5 from its battery with the cable in: 0x1310 bit 4 (plugged) stays 1 and the USB data link stays up, so discharge can be tested over the same cable. kern.sweet_chg_suspend_s=N does it for a bounded time, but its timer needs awake CPUs.
Evidence: r27-pwr21-3: kern.sweet_chg_suspend_s 25: ssh over USB alive, -570..-1249 mA, sweet_power_external 1, ended by itself at 25 s

### L12 · 2026-12-23 18:36 · PWR-21/claude · r27-pwr20-3b (12810544) · inferred
powerd takes the battery percentage as CurrentCapacity*100/MaxCapacity of any IOPMPowerSource (clamped 1..100) and derives its low-battery warnings from that; SpringBoard acts on AtCriticalLevel itself: shutdown on battery, restart on external power. So a kernel battery must set AtCriticalLevel only without external power and with real voltage evidence. Battery health needs a separate AppleSmartBatteryPack service (ID 0, BatteryData dictionary).
Evidence: decompile of 24C69 powerd and SpringBoard SBChargingController updateBatteryState:; ~/redfin27-work/re/powerd/ANALYSIS.md

### L13 · 2026-12-23 18:36 · PWR-21/claude · r27-pwr20-3b (12810544) · observed
Android's cycle count in the QG SDAM is 8 buckets of 16 bit at 0xb158, one count per 1 percent of charge gained in that bucket, so cycles = sum/100 (817 here), not an average of 8. SDAM bytes 0xb1a5..0xb1bb are used by neither qg-reg.h nor ABL, keep their value across a fastboot reboot and are writable by EE 0: SweetBattery keeps its charge record there.
Evidence: r27-pwr21-1 page dump buckets 8804..11795, google,qg-cycle-disable in the stock dt; r27-pwr21-3 -> -4: record 98.65 % found 69 s old after reboot

### L14 · 2026-12-23 18:58 · PWR-20/claude · r27-pwr20-3b (7FB713C7) · observed
On the Pixel 5 every PM8150/PM7250B interrupt arrives on one line: PMIC peripheral -> SPMI arbiter v5 (status 0x0e700000, one bit per APID; clear/enable in the channel at 0x0c600000 + 0x10000*APID) -> PDC 0x0b220000 pin 1 -> GIC SPI 481 = INTID 513, level high. It wakes CPU0 out of PSCI AOSS sleep (0x4100c244) as long as the PDC pin and 513 are enabled. A PMIC source latches a rising edge in the PMIC and in the arbiter, so a power key tap shorter than any poll is kept: KPDPWR is PPID 0x008 bit 0 (APID 210), USBIN plug-in PPID 0x213 bit 4 (APID 229), RTC alarm PPID 0x061 bit 1 (APID 216). Only polling the key in sleep loses taps that fall between two polls.
Evidence: r27-pwr20-3b: 5 of 5 AOSS sleeps ended by intid 513 within about 1 ms of the event (kern.sweet_syssleep_log); xnu/src/bsd/dev/sweet_keys.c, sweet_gic_sleep.c, commit 3ed7159

### L15 · 2026-12-23 18:58 · PWR-20/claude · r27-pwr20-3b (7FB713C7) · observed
With tb24=1 the kernel's ticks (mach_absolute_time, ml_get_hwclock) are 24 MHz but CNTV_CVAL and the 0x17c21000 frame timer compare with the raw 19.2 MHz counter. A deadline written in kernel ticks fires 5/4 late when it is a delta, and practically never when it is an absolute value. In the AP sleep loop this made the 200 ms power key poll run every 250 ms and left the WFI fallback timer dead; convert with sweet_bc_abs_to_hw() before writing any hardware timer.
Evidence: old kernel stats: 509145 ms / 2170 AOSS rounds = 234 ms per 200 ms poll; the dead WFI timer was found by reading sweet_power.c, not seen to fail; commit 3ed7159

### L16 · 2026-12-23 18:58 · PWR-20/claude · r27-pwr20-3b (7FB713C7) · observed
The PM8150 RTC alarm (peripheral 0x61) can stand in for a finger on the power key in sleep tests: it uses the same arbiter/PDC/INTID 513 path. kern.sweet_keys_test=N arms it N s ahead and injects one 20 ms tap when it fires; -1 fires KPDPWR's own interrupt now. The alarm is armed by keys_thread only after it has seen a second tick (up to about 1 s), so allow sleep at least 3 s after arming and check klog for 'armed'; a new arm replaces the old one, so a loop that re-arms faster than its delay never fires. It fires at the end of the programmed second.
Evidence: r27-pwr20-3b klog 'SWEET KEYS: test rtc: ... armed'; 10-tap loop re-armed every 13 s with 22 s alarms gave 0 wakes, one arm per round gave 4 of 4

### L17 · 2026-12-23 18:58 · PWR-20/claude · r27-pwr20-3b (7FB713C7) · observed
A cabled phone that sleeps with USB outside the wake mask (kern.sweet_syssleep_wake without its USB bit) cannot be reached by ssh, pa27 or fastboot until a power key press or an alarm ends the sleep. Tests that allow sleep on the cable must wake themselves: kern.sweet_sleep_on_ac=N (N > 1) allows it for N s and then programs its own wake; 1 stays until reset. With 0 (default) IOPMrootDomain holds the driver assertion 'SWEET external power' while sweet_power_external() is not 0, so display off and PSCI CPU idle still happen but AP system sleep does not.
Evidence: r27-pwr20-1a: phone unreachable 17:43-18:23 on 2026-12-23 with sleep_on_ac=1, wake mask 3; r27-pwr20-3b: display off 4 min on the cable = 0 sleeps, timed override ended itself in every run

### L18 · 2026-12-23 20:21 · PWR-21/claude · r27-pwr21-5 (3CB13076) · observed
On the Pixel 5 the stock v2 (discharge) OCV table with the z1 resistance gives a state of charge from voltage under a ~1.2 A load that stays within 2.7 percent of the QG charge count from 100 to 63 percent at 27..37 C. The v1 table is the charging one and reads about 6 percent low mid-range on discharge. After the load ended the voltage said 59.4 +-2.7 percent where the count, dividing by Android's learned 4148 mAh, said 62.9: the real capacity is probably nearer 3800 mAh, and the resting voltage has to correct the count as the cell empties.
Evidence: r27-pwr21-5 (3CB13076), kern.sweet_chg_suspend_s run of 78 min, 1538 mAh; netlog-20261223-185942.txt SWEET BATTERY lines; tools/tests/battery_model_test.cpp worn-cell case

### L19 · 2026-12-23 20:35 · PWR-22/claude · r27-pwr2021-1 (9F3B189A) · observed
NAS indication 0x0051 (SigInfo) is what ends AP sleep every few seconds on cellular: 170 of 178 modem wakes began with it, all to one CommCenter NAS client. It is not in CommCenter's sleep list for NAS (0x3c 0x4c 0x74 0x85 0x10a 0x555f 0x5560). Its source switch is TLV 0x19 of NAS Register Indications 0x0003 (0x13 -> 0x24, 0x18 -> 0x4e, 0x1a -> 0x53).
Evidence: kern.sweet_modem_wakes / sweet_modem_msgs on r27-pwr22-1, kern.uuid 5ACEBDB9, 385 sleeps over two 180 s windows

### L20 · 2026-12-23 20:35 · PWR-22/claude · r27-pwr2021-1 (9F3B189A) · observed
Cellular data does not come through IPCC INTID 261: received packets raise the IPA GSI interrupt SPI 432 = INTID 464 (level), which our polled IPA driver keeps masked. Without arming it for sleep (IEOB mask for event ring 2, GSI type bit 3) a push over cellular has no wake source of its own and only gets in when something else wakes the AP. TX completions share that event ring and raise it too.
Evidence: sweet_ipa.c sweet_ipa_syssleep_enter; stock redfin DT gsi-irq; data= wakes 203 in kern.sweet_syssleep_stats on r27-pwr22-1

### L21 · 2026-12-23 22:08 · PWR-23/claude · r27-pwr22-2 (F9E0DADB) · observed
A PM7250B/redfin cell voltage keeps moving for 30..50 minutes after a current change (polarisation about 25 mOhm settling in 3 min plus 40 mOhm in 15 min, on top of the 0.12 ohm of the stock z1 table), so 'voltage - current x resistance' read within minutes of unplugging or of a load ending is off to one side: after charging at 1.2 A it said 67 mV (6 percent) too much, 40 mV after 5 min, 5 mV after 30 min; after 78 min at 1.2 A discharge it said 34 mV (2.5 percent) too little 55 s into the rest. Weighing such an estimate by an uncertainty taken from the present (small) current makes the gauge wrong: PWR-21's rule added 4.1 percent that way in the owner's test and took 2.9 off after the load run. Without those corrections the count with 4148 mAh meets the settled voltage within 1 percent, so the 3800 mAh estimated from the first minute of rest was this effect, not a worn cell. Measure capacity only between anchors rested 30 min or more.
Evidence: logs/klog-r27-pwr2021-1b-owner-test.txt and logs/netlog-20261223-185942.txt, replayed in tools/tests/battery_model_test.cpp recorded(); xnu SweetBatteryModel.h struct Polar

### L22 · 2026-12-23 22:08 · PWR-23/claude · r27-pwr22-2 (F9E0DADB) · inferred
iOS 27.3 Settings > Battery Health gets Maximum Capacity only from powerd's IOPS description (BatteryPacks[].BatteryHealth, Battery Service State/Flags), and powerd keeps a health record only when -[PackAuthManager authStateForPack:] is 1 or 2: an AppleAuthCPRelay service below the AppleSmartBatteryPack must report isTrustedForUI (absent = -1 -> flag 0x800000, status 0xe00002d8, no health keys at all; false -> service state 12, 'could not be verified as a genuine Apple battery'). It also needs a non-empty pack Serial. The 'authentication not supported' escape (MobileGestalt DeviceSupportsBatteryModuleAuthentication, D6/BMDrlb8V3WSiqL8gL+w) is hard-wired true for device class iPhone in libMobileGestalt, not read from the registry. So no registry data without Apple's battery authentication can make the percentage appear; percent would be ceil(NominalChargeCapacity / DesignCapacity x 100).
Evidence: disassembly notes ~/redfin27-work/re/powerd/ANALYSIS.md and re/batteryui/ANALYSIS.md (sub_10004e1c0, sub_10004e50c, BatteryHealthUIInformation init)
- CONTRADICTED 2026-12-24 02:21 by PWR-25/claude on r27-pwr25-6 (C5BC58B6): Maximum Capacity does show without Apple's battery authentication: when MobileGestalt says the device has no such feature (handler and cache slot, in powerd and Settings), powerd keeps the health record with service state 5 and Settings prints the capacity next to 'unable to determine battery health'. r27-pwr25-6 screenshot.

### L23 · 2026-12-23 22:08 · PWR-23/claude · r27-pwr22-2 (F9E0DADB) · inferred
iOS 27.3 battery clients expect IOPMPowerSource (BatteryPackCount) > AppleSmartBatteryPack (number ID, dictionary BatteryData) > AppleSmartBatteryBank (BankID, BatteryData). powerd matches the pack by class and ID, not as a power source, so it never adds a second battery; powerlogd merges pack and bank data into the source's snapshot and logs per pack only when the source has BatteryPackCount; without it it uses the source alone. Missing Qmax reads as 0. powerd writes DateOfFirstUse and IsCharging/ExternalConnected = false to the source with IORegistryEntrySetCFProperty, so a source must refuse writes (setProperties) instead of accepting any dictionary.
Evidence: powerd 0x10004a0f0..0x10004bb30, 0x10004d1e4, 0x10005d984; PowerlogCore enrichedSmartBatterySnapshotFromIOEntry:; ~/redfin27-work/re/powerd/ANALYSIS.md

### L24 · 2026-12-23 22:15 · PWR-22/claude · r27-pwr22-2 (F9E0DADB) · inferred
Once the display is lit while the kernel is in dark wake (capability 0x9: after a modem, alarm or USB wake, or when a cable assertion stops the return to sleep), the phone does not system-sleep again after the display goes off, unless the kernel is promoted to full wake (0xf). IOPMrootDomain::requestUserActive only sends powerd a message; in dark wake evaluatePolicy() clears every flag except its own stimuli, so powerd's setAggressiveness no longer starts the idle timer. Only reportUserInput (kStimulusDarkWakeActivityTickle) promotes. Sign in the klog: 'FB: display on' after the last sleep with no 'CapabilityChange: will 0x0->0xf' (or 0x9->0xf), then 'display off' and no 'Sleep Reason'. kIOPMAllowSleep sent to receivePowerNotification does nothing in this XNU.
Evidence: netlog-20261223-{015416,052134,074613,131027,145517,172329,203713}.txt, klog-r27-pwr2021-1b-owner-test.txt; IOPMrootDomain.cpp evaluatePolicy, requestUserActive, handlePowerNotification; fix not booted yet
- confirmed 2026-12-23 23:11 by PWR-22/claude on r27-next-1 (99FD252F)

### L25 · 2026-12-23 23:15 · PWR-23/claude · r27-next-1 (99FD252F) · observed
thermalmonitord writes AppleChargeRateLimitIndex (OSNumber 0..7) to the IOPMPowerSource as its charge limit for heat: the index comes from ChargeLimitTable in /System/Library/ThermalMonitor/D421AP-Info.plist (maxLIs 101,89,69,59,49,39,29,19), so 0 means no limit. It writes only while IsCharging and only when the index differs from the last one IORegistryEntrySetCFProperty returned 0 for; that starts at -1. A power source that refuses the write is therefore asked again every 5 s for as long as it charges. The current behind 1..7 is not in thermalmonitord.
Evidence: thermalmonitord 24C69 0x100043818 (compare 0x100043930, set 0x1000439d0, store on success 0x100043a94), init 0x100043550; klog r27-next-1 99FD252F every 5 s from 76.9 s

### L26 · 2026-12-23 23:15 · PWR-23/claude · r27-next-1 (99FD252F) · inferred
Settings > Battery's usage card (the level graph and app list) spins forever without com.apple.PerfPowerServices, which gen-launchd-plist.py drops from the launchd plist (STEP11_DROP): no battery property from the kernel can fill it. Battery Health & Charging is a separate path: powerd finds AppleSmartBatteryPack, logs 'Battery health auth gate check (authState=-1)' and 'Not initializing due to auth not passing', and the page then keeps its spinner without end, with no 'not available' text and no genuine-part message.
Evidence: r27-next-1 99FD252F: ps shows no PerfPowerServices; oslog powerd-1223-230913, Preferences-1223-230934; shots pwr23-battery-1223-231356, pwr23-health-1223-231415. Cause of the usage spinner is inferred: PerfPowerServices was not re-enabled to test

### L27 · 2026-12-24 01:13 · PWR-23/claude · r27-next-4 (125081D5) · observed
iOS 27.3 thermalmonitord sets the charge rate limit as an index on the battery service, and index 0 means no limit, not an invalid value. If the kernel refuses it, thermalmonitord retries every 5 s for as long as it runs; accept 0 without touching a charger register. Indexes 1 to 7 are real limits.
Evidence: d6962e8 (SweetBattery); klog of CF2AAEA1 at 77.330: one 'iOS charge rate limit index 0 (none) accepted, nothing to change' and no retries; before the fix a refusal every 5 s on 99FD252F

### L28 · 2026-12-24 02:05 · PWR-25/claude · r27-pwr25-6 (C5BC58B6) · observed
MobileGestalt (iOS 27.3) answers a key from the slot table in com.apple.MobileGestalt.plist CacheData before it calls the key's handler: slot values are 8 bytes at index*8, valid flags at 0x1680+index, and the index is the s16 at +0x3a of the key's 0x48-byte row in libMobileGestalt __AUTH_CONST (name +0, handler +8, flags +0x38, type +0x3c). Such keys are not findable by name in the plist, and patching the handler has no effect until the row's index is made invalid (-1).
Evidence: PWR-25: DeviceSupportsBatteryModuleAuthentication slot 185 = 1; r27-pwr25-2 handler patched, powerd still authState -1; r27-pwr25-3 row index off, powerd logs authState=2

### L29 · 2026-12-24 02:05 · PWR-25/claude · r27-pwr25-6 (C5BC58B6) · observed
Settings > Battery Health on iOS 27.3 needs four things in turn: powerd authState 1 or 2, a pack Serial plus NominalChargeCapacity, a non-zero performance management state (CPMSAgent isCPMSSupported, or com.apple.thermalmonitor.ageAwareMitigationState 1..3; 0 = spinner for ever), and powerd not in its iPhone 11 recalibration (model list sub_10000d0e0, service flag 0x80000000, shows the baseline capacity: 0 % here). Without WeightedRa in BatteryData powerd sets flag 0x2000000 = service state 5, and Settings says it cannot determine battery health but still shows the capacity row.
Evidence: PWR-25: ~/redfin27-work/re/powerd, re/batteryui, re/thermalmonitord; powerd debug oslog and Settings screenshots on r27-pwr25-4 and -5

### L30 · 2026-12-26 12:26 · KRN-18/antigravity · r27-staged-1 (F6541C6D) · observed
In sweet_charger.c, bcl_tick() previously ran inside sweet_charger_tick() (every 5th 1 s tick, only after 20 s boot dump, and skipped when sweetchgpol=0); exporting sweet_bcl_tick() on a dedicated 1 s path with bcl_lock keeps brownout protection active at 1 s from boot regardless of sweetchgpol.
Evidence: xnu/src/bsd/dev/sweet_charger.c + sweet_thermal.c verified live on r27-staged-1 (1d91c32)

### L31 · 2026-12-26 12:26 · PWR-26/antigravity · r27-staged-1 (F6541C6D) · observed
sweet_spmi.c SID-2 read allowlist omitted peripheral 0x17 (PM7250B PDPHY), causing kern.sweet_chg_state to print pdphy=00:00; adding peripheral==0x17 exposes real silicon ID pdphy=02:68 alongside DCIN_INT_RT_STS (0x1410).
Evidence: r27-staged-1 (1d91c32): kern.sweet_chg_state reports pdphy=02:68 dcin=0(0mA)
