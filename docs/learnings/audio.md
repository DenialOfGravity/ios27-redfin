# Learnings: audio

Hints from working sessions, not verified documentation: each entry says what was seen, on which image, how (evidence) and how sure. Check before relying on one; add `confirmed` or `CONTRADICTED` under it (`pa27 learn audio --confirm N` / `--contradict N WHY`) instead of editing it.

### L1 · 2026-12-16 12:21 · SYS-03/claude · r27-71 (461ACBA8) · observed
iOS 27.3 haptics: audiomxd's HapticServerManager (AudioToolbox) never starts com.apple.audio.hapticd until IOServiceMatching("AHSFirmwareReadyNotifier") matches (IOServiceFirstMatch) plus the haptics VAD routed to the Actuator; without it every CHHapticEngine/UIFeedbackGenerator client logs 'Initial XPC call to server timed out' and nothing buzzes. SweetAudio2 now publishes an empty AHSFirmwareReadyNotifier IOService next to the 5 IOAudio2 devices (boot-arg ahsready=0 disables).
Evidence: task/SYS-03 1760ad5; r27-71: SpringBoard engine Activating->Running in 60 ms, klog 'SWEET AUDIO: actuator 256 frames, peak 8306 -> level 96'
- confirmed 2026-12-16 14:11 by SYS-03/claude on r27-73 (002308F4)

### L2 · 2026-12-16 12:21 · SYS-03/claude · r27-71 (461ACBA8) · observed
iOS 27.3 mic: VirtualAudio (/Library/Audio/Plug-Ins/HAL/VirtualAudio.plugin, NOT in the shared cache) RoutingHandler_Record_N51.cpp:224 throws 'could not get input device' (AudioQueueStart -66628, 'Route change failed: nort') when the built-in mic port is Codec-owned and translatedSubPorts.size() > Device_Codec_Aspen max input channels, a constant 2 set in its ctor (field +0x35c; IOAudio2 stream channel count is ignored, raising it to 4 did nothing). Real D421 mics go through AOP. Fix: com.apple.audio.virtualaudio BuiltInMicSelection=1 (RunTimeDefaults bitmask, bit0 primary/1 back/2 front/3 side) -> 'Selecting sub-port imic', records fine. Managed as a [[flag]] plist in state/redfin.toml.
Evidence: VirtualAudio d085c ldr w9,[x25,#0x35c] / 1f6598 str #2; d33c8 pref read (key 0x76e850, domain 0x76e2b0); mic_test 156768 frames on r27-71
- confirmed 2026-12-16 14:11 by SYS-03/claude on r27-73 (002308F4)

### L3 · 2026-12-16 12:48 · SYS-03/claude · r27-73 (002308F4) · observed
iOS 27.3 flashlight: Control Centre's FlashlightModule needs MobileGestalt camera-flash (UIRequiredDeviceCapabilities) = ADT /product/camera flash=1 (mkimage MKIMAGE_ADT_FLASH=1; r27-73+ inherit it), then the MG cache moved aside once and the module added via CC 'Add a Control' (saved layouts lack it). -[AVFlashlight init] returns nil without mediaserverd's FigFlashlight (AVFlashlight.m:115) so SBUIFlashlightController stays unavailable: SweetHaptics.dylib (SpringBoard) makes a stand-in AVFlashlight and answers isAvailable/flashlightLevel/setFlashlightLevel:withError: with kern.sweet_torch (0..1000, CTLFLAG_ANYBODY), re-arming every 100 s under sweettorch_secs.
Evidence: task/SYS-03 4e57ac6, r27-73: CC Flashlight tap -> kern.sweet_torch 850, again -> 0
- confirmed 2026-12-16 14:11 by SYS-03/claude on r27-73 (002308F4)
