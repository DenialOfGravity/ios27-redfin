# Learnings: hid

Hints from working sessions, not verified documentation: each entry says what was seen, on which image, how (evidence) and how sure. Check before relying on one; add `confirmed` or `CONTRADICTED` under it (`pa27 learn hid --confirm N` / `--contradict N WHY`) instead of editing it.

### L1 · 2026-12-15 18:42 · AGT-01/antigravity · r27-55 (B371D859) · observed
iOS 26/27 IOKit.framework/backboardd require hid-abi26 IOHIDEvent serialization (Digitizer 0xa0 B, Pointer 0x30 B, Translation 0x28 B with IEEE double coords and per-child IOHIDSystemQueueElement headers); iOS 16 float layout silently breaks touch input.
Evidence: USR-03 r27-51 commit 82481da (IOHIDEvent.cpp)

### L2 · 2026-12-16 01:28 · SYS-01/antigravity · r27-58 (448F7830) · observed
Registering SweetHIDDeviceMotion/SweetHIDDeviceMotion10/AppleSPUTimesync on iOS 27.3 causes locationd to crash immediately on boot (t=94s SIGSEGV -> SIGBUS loop); deferring them in KernelConfigTables.cpp keeps locationd alive at boot (note: locationd still exits later around t=3m when other SweetHID* sensor services are present without hid-abi26 motion serialization / sensd).
Evidence: SYS-01 Stage A r27-57 vs r27-58 (netlog-20261216-011113.txt L1727 vs netlog-20261216-012344.txt)
