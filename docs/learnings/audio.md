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

### L4 · 2026-12-26 13:16 · SYS-08/antigravity · r27-sys08-2 (651B7BE2) · observed
On redfin (sound=4, kern.sweet_pm_idle bit 0x20), sweet_sound.c's ADSP playback latency is governed by four mechanisms: (1) queued period depth (default was 8 x 960 = 160 ms; 3 x 256 = 16 ms matches CoreAudio's 256/512/1024-frame IO cycles with zero beat drift and 0 underflows/short-reads even at 100% boot CPU when feeder_thread runs at priority 92); (2) idle_pause silence backlog—if ios_sink() pushes silent Speaker::doIO() frames into ring[] while feeder_thread is asleep in idle_pause (2 s timeout), up to 32768 frames (682 ms) of silence accumulate before the first real click; (3) CS35L41 cold wake takes ~14 ms at 400 kHz SE9 using its built-in hardware digital volume ramp (vs ~99 ms at 100 kHz with the legacy 5x8 ms software fade loop), and IOAudio2 Speaker::startIO() fires ~1 s before the first keystroke so pre-warming amps on StartIO removes cold-start delay; (4) QUPv3 SE9 (0x98c000, shared by DRV2624 0x5a and CS35L41 0x40/0x41) runs cleanly at 400 kHz Fast Mode (SE_MCLK=(2<<4)|1, SE_SCL=(5<<20)|(12<<10)|24, 3.2x faster OTP/amp I2C, <0.5 ms DRV2624 drive).
Evidence: r27-sys08-2 (task/SYS-08 54537be): 1998/1998 256-fr periods 0 err/0 underflow/0 short at 91-100% boot CPU; CS35L41 ON 14 ms (84.527->84.541), OFF 9 ms; DRV2624 drive <0.5 ms (64.341->64.341); OTP unpack 91 ms/amp vs 295 ms at 100 kHz
