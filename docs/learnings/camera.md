# Learnings: camera

Hints from working sessions, not verified documentation: each entry says what was seen, on which image, how (evidence) and how sure. Check before relying on one; add `confirmed` or `CONTRADICTED` under it (`pa27 learn camera --confirm N` / `--contradict N WHY`) instead of editing it.

### L1 · 2026-12-25 00:08 · SYS-04/claude · r27-fs07-1 (6580E14A) · observed
On iOS 27.3 the capture stack runs in cameracaptured and has no camera unless a library stands in for Apple's ISP device vendor: with /var/local/lib/SweetCamera.dylib inserted (kern.sweet_exec_inject entry 'SweetCamera.dylib cameracaptured', then restart cameracaptured) AVCaptureDevice lists a back camera with 10 formats and a front one with 6; without it 0 devices. No /arm-io/isp device tree node is needed for that. pa27 state set refuses the sysctl's value because of the ';', so set and restore it in one pa27 sh call
Evidence: camera_avtest on r27-fs07-1 (6580E14A), before and after; PF27/sys04/phone-old/camera.log
