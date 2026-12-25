# SYS-04: Port camera capture and hardware video decode userland to iOS 27.3

| | |
|---|---|
| State | paused |
| Owner | unassigned |
| Branch | `task/SYS-04` (worktree `~/wt27/SYS-04`) |
| Priority | tier 2 of 4 |
| Value / complexity | 4/5 (working Camera app, preview/capture and hardware H.264/HEVC playback) / 4/5 |
| Phone use | heavy (live camera preview/capture and video decode tests via `pa27`) |
| Owner needed | yes (hands-on check of camera preview/photo quality and video playback) |
| Depends on | SYS-03 |
| Related | SYS-01, SYS-02 |
| Learnings | `audio` (L3 flashlight / ADT camera-flash), `userland`, `state`, `macho` |
| Visual check | yes (camera preview and video frames; UBWC scanout off while checking) |
| Kernel changes | likely (ISP/camera/Venus glue on `task/SYS-04` in `xnu/src`) |

## Problem

Split out of SYS-03 (closed 2026-12-16). The torch works on r27-73 (Control Centre FlashlightModule via
`SweetHaptics` AVFlashlight stand-in -> `kern.sweet_torch`; ADT `/product/camera flash=1` from
`MKIMAGE_ADT_FLASH=1`), but camera capture and hardware video decode are not ported:

- The ADT has no `/arm-io/isp`, so Camera.app is hidden; launching it from Control Centre crashes it.
- The iOS 16 path (`phone/audio` `camera_device.c` (~4,900 lines) / `inject_media.c` inside mediaserverd)
  targets iOS 16 Celestial/CMCapture internals and has no iOS 27.3 equivalent yet. Sensor tables
  (`camera-imx363.tab`, `camera-imx481.tab`, `camera-imx355.tab`) are not staged.
- VideoToolbox -> `SweetVenus` hardware decode (`vtvenus`) is not wired; the venus/qsee daemons were not ported.

## Goal

Camera.app shows a live preview and takes photos on the rear and front sensors, and AVPlayer/VideoToolbox
decode H.264/HEVC on Venus, with the torch still working.

## Steps

1. Find where iOS 27.3 capture lives now (cameracaptured / CMCapture in the shared cache) and pick the
   injection point; decide what of `camera_device.c` carries over.
2. Stage the sensor tables and add the `/arm-io/isp` + camera ADT nodes behind an mkimage switch.
3. Wire preview/capture for one sensor end-to-end, then the others; keep the FlashlightModule working.
4. Wire VideoToolbox -> `SweetVenus` decode and verify with `vtdecode` / `avplay`.
5. Promote everything into `state/redfin.toml` (0 drift) and update `devices/redfin/device.conf`.

## Done when

- Owner signs off on camera preview/photo and hardware video playback.
- `pa27 state diff` shows no drift.

## Stop and report if

- Any camera, ISP or torch test shows a thermal or electrical fault, or needs a firmware-partition change.

### Audit findings to fold in (from Pass 2A, `~/redfin27-scratch/gpu-audit-report.md`)

- **M28 (`phone/tools/vtdecode.m:72-75, 140-150, 177-178, 274-294, 321`):** check `fseek()`/`ftell() >= 0` in `--raw` mode (negative `ftell()` wraps `len + 4` to `3` before `fread()`), check `raw_luma != NULL`, check `ph == 0 || pw <= raw_luma_cap / ph` and `pw <= bpr`, guard `fd != NULL` and `dt > 0`, and `CFRelease()` `hw` and `s`.
- **Minor (`phone/tools/venus_h264.c:11-24, 41-47, 104-119, 141-158`):** synchronize `crc_tab` lazy init in `crc32_buf()` (check `venusd`/`venusc` callers), add overflow guards in `sps_parse()` (`wmb * 16`, `hmu * 16`, `(l + rr) * ux`) plus `cx + cw <= w` / `cy + ch <= h`, and avoid `uint32_t` truncation of `alen` in `split_aus()`.

## Result log
- 2026-12-20 04:05 RE/antigravity [r27-165 (8990739E)]: decomps ready for SYS-04: ~/redfin27-work/re/{cmcapture,videotoolbox}/ANALYSIS.md (zword v0.2.3 full sweeps: CMCapture 39,409 fns, VideoToolbox 9,263 fns; 0 failed)
- 2026-12-20 04:10 RE/antigravity [r27-165 (8990739E)]: daemon decomps ready for SYS-04: ~/redfin27-work/re/{applecamerad,cameracaptured,mediaplaybackd}/ (applecamerad 1,440 fns, cameracaptured 53 fns, mediaplaybackd 13 fns; 0 failed)
- 2026-12-20 04:38 RE/antigravity [r27-166 (800BD665)]: extracted & swept Pixel 5 factory-zip vendor HALs (0 failed): camera.lito.so (8,365 fns), com.qti.chi.override.so (1,883), camera-provider (545), libcamxifestriping (71), libcamxncs (330), libqcodec2_v4l2codec.so (2,363), libOmxVdec.so (436); see ~/redfin27-work/re/vendor-camera-lito/ANALYSIS.md and vendor-qcodec2-v4l2/ANALYSIS.md
- 2026-12-20 04:41 RE/antigravity [r27-167 (E8A82F18)]: mined vendor HAL decomps: camera.lito.so drives /dev/media* (CAM_QUERY_CAP/CAM_ACQUIRE_DEV) + CSLHWICPKMD*/CSLHwCPASKMD*/CSLHwCSIPhy*/CSLHwActuator* for imx355/363/481; libOmxVdec/libqcodec2_v4l2codec open /dev/video32 (dec) & /dev/video33 (enc) with NV12_512/UBWC/TP10_UBWC/P010_VENUS, HEVC/VP8/VP9, and HDR10+ extradata alignment
- 2026-12-25 00:09 SYS-04/claude [r27-fs07-1 (6580E14A)]: Read: userland L21 L24, macho L1, shims L1, ios16/display L7 L13 L16 L20. Found that video decode and most of the camera were built on 2026-12-20 and never committed; only copies were on the phone, now also in PF27/sys04/phone-old. Decode verified (userland) on r27-fs07-1: H.264 1080p 57 fps in videocodecd against 14 in software, 300/300 pictures equal; HEVC 8/10-bit 74 fps (count only). Camera: SweetCamera.dylib inserted for a minute gives iOS both cameras (verified userland), preview and photo not tried, setting restored. On task/SYS-04 (d6ab3c5): decoder and encoder source and build, vtdecode --plugin, M28 and SPS parser fixes (fuzzed on the PC), rewritten task. The decompilations and ~/ref trees named above are no longer on the PC. No userland file changed, nothing left on the phone, no reboot. next: owner: does the 2026-12-20 camera source exist? else rebuild from ios-redfin; then enable, preview and photo test
- 2026-12-25 00:22 SYS-04/claude [r27-fs07-1 (6580E14A)]: Camera source rebuild evaluated (PC only): moderate. 128 of 156 functions same as ios-redfin 96c45b3, 14 changed, 13 new (2,000 instructions), decompile readably; table in tasks/SYS-04.md (1e07d22). Next: try preview and a photo with the old binary with the owner, then rebuild [no new learnings: evaluation only; the comparison is in the task file]
- 2026-12-25 02:13 SYS-04/claude [r27-sys04-2 (269C6FC5)]: Read: userland L24 L63, camera L1, surface (use counts), ios16 display L16 L20. Found and fixed two kernel faults that spoiled hardware video in apps: (1) a surface's mach port held no use count, so the decoder's pool reused a picture's buffer before mediaplaybackd read it; (2) the scaler moved YUV and scaled pictures one pixel right. Verified (userland) on r27-sys04-1: HEVC 8 and 10 bit 180/180 bit-exact in 6 runs (177 and 174 with the count off, same boot), encoder app route 45.9 dB H.264 / 40.5 dB HEVC (27 dB before). Next: r27-sys04-2 (preload default 5) with the plug-ins built from git, then the owner's playback check.
- 2026-12-25 02:19 SYS-04/claude [r27-sys04-2 (269C6FC5)]: Video is ready for the owner's test on r27-sys04-2 (RAM boot, task/SYS-04 300e0db; merge-check ok; base r27-tel06-5, the flashed fallback). Verified (userland): plug-ins built from git, HEVC 8/10-bit 180/180 bit-exact, avplay 180 shown 0 dropped, 1080p encode 45.2 dB H.264 / 39.5 dB HEVC, 0 dropped; no panic, Wi-Fi HTTP 200. Userland change made: the two ExampleIPB plug-ins in /System/Library/Video{De,En}coders replaced by the git builds (in the branch's manifest); undo: the *.st-prev files beside them. Left on the phone: the RAM kernel and the plug-ins; test files removed. Next: OWNER ACTION play a few videos (Photos, Safari), then merge; flashing r27-sys04-2 needs the owner's yes. Camera untouched.
- 2026-12-25 02:22 SYS-04/claude [r27-sys04-2 (269C6FC5)]: Paused by the owner, who is reprioritizing. OWNER TEST FAILED on r27-sys04-2: video does not play in Safari. Not merged, not flashed. Lead (inferred): Safari sends one frame and waits, the decoder holds the picture until more input (logs in $PF27/sys04/safari-fail-20261225; steps in tasks/SYS-04.md on task/SYS-04). The two kernel fixes are verified (userland) and stay on the branch. PHONE RELEASED: no lease, no temp entries, any session may reboot it. Left on it: RAM kernel r27-sys04-2 (a restart returns to flashed r27-tel06-5) and the git-built video plug-ins; undo: the *.st-prev files beside them. Camera untouched.
- 2026-12-25 10:45 SYS-04/antigravity [rtr-0003 (4C7FCC71)]: Read: userland L66-L67, hmetal L58, ios16/display L20. Host RE proved WebCore VideoMediaSampleRenderer (0x1a208725c) decodes in 1-sample lockstep while sweet_venus.c left IRIS1 in display-order buffering, plus vtvenus sync-decode token drop and independent 320 MB WebKit.GPU cap. Committed 250eac2 (HFI_OUTPUT_ORDER_DECODE default on via kern.sweet_venus_dec_order, vtvenus sync wait, vtdecode --lockstep/--sync). Verified (userland) on rtr-0003 (4C7FCC71, base r27-tel06-5): 1080p --lockstep via videocodecd reproduces exact AU 0 2000 ms timeout at dec_order=0 and passes 10/10 in 0.80 s at dec_order=1; --sync passes 15/15; 720p CRCs 10/10 bit-exact; 0 panics/CRASH. Temp /var/local/tmp test files removed. Note: SV_P_CONTINUE_XFER (0x1203001) logs harmless 0x1008 in klog (drop before merge). Next: deploy updated vtvenus plugin + owner Safari video test + camera rebuild.
- 2026-12-25 15:06 SYS-04/antigravity [r27-sys04-5 (9F338C4F)]: Camera.app 1x default + 0.5x Ultra Wide (IMX481) + 2x Telephoto + clean HEIC stills verified (userland) on r27-sys04-5 (9F338C4F): fixed D421 BackTriple/DualWide sync group + stream sync/GDC/IntermediateTap props + HAKIOS_METAL_ALL=1 + default 2x2 binned preview (~10-12 fps) + fast fixed-point unzoomed ISP in phone/camera/ (commit 8c57747), fixed SweetSurfaceSendRight sel 35 options&3 pool deadlock (687d77c), and fixed 24C69 AppleM2ScalerCSCDriver 0x1b0 TransformSurfaceData layout (e682ba3a) so 1x (IMG_0031), 0.5x (IMG_0036), and 2x (IMG_0037) HEIC stills and Photos thumbnails match viewfinder pixel-for-pixel (128/128 HW WB2 blits, 0 CPU fallbacks). Front Camera flip (IMX355) verified streaming cleanly (0 pool stalls); panel check confirmed DPU vig0 direct scanout + dma0 UI overlay. Read learnings: camera L1, ios16/camera L3-L5. Left on phone: RAM-booted r27-sys04-5 (undo: fastboot boot r27-tel06-5), installed /var/local/lib/SweetCamera.dylib sha 5737c098d95b25a3 (backup: /var/local/lib/SweetCamera.dylib.st-prev and .pre-sys04) armed in kern.sweet_exec_inject for cameracaptured (undo: restore backup + remove SweetCamera entry from kern.sweet_exec_inject). All temp test files, camera-log/pace, UBWC override, and awake mode cleaned/restored. Next: owner hands-on camera/photo check + decide on merging task/SYS-04 into main (note default-base + train fix already committed on main at 8c43fee).
- 2026-12-25 15:51 SYS-04/antigravity [r27-sys04-5 (9F338C4F)]: fixed HakiosMetal purgeVolatileOnly mutex self-deadlock (912a3d7, 497/497 host tests, Home Screen responsive after Camera exit), Video 1x zoom (d37d6f9, FES formats + sync ZoomFactor, HD 30 1x/.5/2 verified + IMG_0044.MOV), and 12MP still latency (2417ms -> 624ms, 3.87x faster; 12MP NEON demosaic 321ms -> 98ms); deployed HakiosMetal.bundle + SweetCamera.dylib atomically on r27-sys04-5 (backups .pre-sys04); ready for owner test + clean-room sweet_ife.c NV12 pixel path
