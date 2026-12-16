# Learnings: audio

Hints from working sessions, not verified documentation: each entry says what was seen, on which image, how (evidence) and how sure. Check before relying on one; add `confirmed` or `CONTRADICTED` under it (`pa learn audio --confirm N` / `--contradict N WHY`) instead of editing it.

### L1 · 2026-12-16 12:21 · SYS-03/claude · r27-71 (461ACBA8) · observed
iOS 27.3 haptics: audiomxd's HapticServerManager (AudioToolbox) never starts com.apple.audio.hapticd until IOServiceMatching("AHSFirmwareReadyNotifier") matches (IOServiceFirstMatch) plus the haptics VAD routed to the Actuator; without it every CHHapticEngine/UIFeedbackGenerator client logs 'Initial XPC call to server timed out' and nothing buzzes. SweetAudio2 now publishes an empty AHSFirmwareReadyNotifier IOService next to the 5 IOAudio2 devices (boot-arg ahsready=0 disables).
Evidence: task/SYS-03 1760ad5; r27-71: SpringBoard engine Activating->Running in 60 ms, klog 'SWEET AUDIO: actuator 256 frames, peak 8306 -> level 96'
