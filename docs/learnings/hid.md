# Learnings: hid

Hints from working sessions, not verified documentation: each entry says what was seen, on which image, how (evidence) and how sure. Check before relying on one; add `confirmed` or `CONTRADICTED` under it (`pa27 learn hid --confirm N` / `--contradict N WHY`) instead of editing it.

### L1 · 2026-12-15 18:42 · AGT-01/antigravity · r27-55 (B371D859) · observed
iOS 26/27 IOKit.framework/backboardd require hid-abi26 IOHIDEvent serialization (Digitizer 0xa0 B, Pointer 0x30 B, Translation 0x28 B with IEEE double coords and per-child IOHIDSystemQueueElement headers); iOS 16 float layout silently breaks touch input.
Evidence: USR-03 r27-51 commit 82481da (IOHIDEvent.cpp)

### L2 · 2026-12-16 01:28 · SYS-01/antigravity · r27-58 (448F7830) · observed
Registering SweetHIDDeviceMotion/SweetHIDDeviceMotion10/AppleSPUTimesync on iOS 27.3 causes locationd to crash immediately on boot (t=94s SIGSEGV -> SIGBUS loop); deferring them in KernelConfigTables.cpp keeps locationd alive at boot (note: locationd still exits later around t=3m when other SweetHID* sensor services are present without hid-abi26 motion serialization / sensd).
Evidence: SYS-01 Stage A r27-57 vs r27-58 (netlog-20261216-011113.txt L1727 vs netlog-20261216-012344.txt)

### L3 · 2026-12-19 21:24 · PWR-02/gemini · r27-156 (3E090C02) · observed
On iOS 27.3, backboardd opens all 6 SweetHIDSensor services at boot (DeviceOpenedByEventSystem=true, clients=1) without setting ReportInterval on gyro, compass, or pressure, and sets als ReportInterval=400000 us while sweet_sensors.c previously subscribed als via unbatched SNS_MSG_ONCHANGE_CONFIG (~52 Hz, 95% dropped by kern.sweet_als_throttle=1). That drove ~260/s ADSP GLINK IPCC IRQs (INTID 261) and ~334/s _ss_thread/_link_thread wakeups while idle. With kern.sweet_sensors_demand=1 (sweet_sensors.c), requiring ReportInterval (or orient_want/dm_want) to start streaming sensors and passing als ReportInterval as ADSP batch_period_us + NO_WAKEUP (accepted with bfb=0) cuts idle ADSP IPCC IRQs by ~95% (260/s -> 14/s) while Auto-Brightness and on-demand Compass (ReportInterval 25000 -> 0 us) work cleanly.
Evidence: r27-154 /dev/redwood-motion + wake-top.sh (333.6/s ADSP, 260/s INTID 261) vs r27-155/r27-156 task/PWR-02 079de8e (als=on(400ms,nw) bfb=0, 14.3/s ADSP, 14.8/s INTID 261, ALS fake ramp + com.apple.compass live wake/teardown)
