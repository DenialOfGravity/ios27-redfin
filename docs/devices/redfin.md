# Google Pixel 5 (iOS 27.3) (redfin): status

Made by `tools/docs-gen.py redfin` from [devices/redfin/device.conf](../../devices/redfin/device.conf); edit that file, not this page.

| | |
|---|---|
| title | Google Pixel 5 (iOS 27.3) |
| vendor | Google |
| soc | sm7250 (lito, Snapdragon 765G, Adreno 620) |
| ios | iOS 27.3 (24C69, iPhone 11 Pro iPhone12,3 / D421AP userland) |
| kernel | xnu-12377.121.6 (APSL-2.0, tagged xnu-12377.121.6-base) |
| boot | RAM-only fastboot boot (shim + XNU payload) |
| firmware | devices/redfin/pull-firmware.sh (output fw-redfin/, git-ignored) |
| soc-args | devices/redfin/pull-soc.sh + tools/soc-args.py --check |
| work | tasks/INDEX.md |

## Subsystems

17 works, 1 partial, 0 missing (of 18).

| Subsystem | State | Notes |
|---|---|---|
| pacstrip | works | offline arm64e->arm64 rewriter + Cortex-A76 LDAPR/LDAPUR->LDAR + fips26 HMAC verified on 24C69 81-subcache DSC |
| boot | works | xnu-12377.121.6 cross-build + SM7250 early boot + 8-core AMP (PSCI + PoC flush; Edge E=CPU0-5 A55, P=CPU6-7 A76, SweetCLPC placement, KRN-07) + USB Ethernet/netlog |
| storage | works | UFS (sda20 ios27) + 36 GiB native in-kernel R/W APFS rootfs (FS-01/FS-02, sweet_apfs) + 8 GiB shared region / Slide Info v5 |
| userland | works | PID 1 launchd + FIPSPOST + AppleKeyStore + Sandbox/AMFI + SpringBoard Lock/Home/NC/CC + 1st-party apps (Settings/Calendar/Photos/Clock/Notes/Safari) + Dropbear SSH (USR-03/USR-04) |
| display | works | SweetFramebuffer (iOS 27.3 SwapEnd 0x830 +0x88, tribuf=1, MDP direct scanout, UBWC, AppleARMBacklight 16.16 nits + TCS3701 Auto-Brightness & slider, DSP-19) + SweetSurface (v403) + SweetM2Scaler + SweetHID |
| gpu | works | Adreno 620 kernel stack (GMU/ZAP/SMMU/LLCC/DCVS) + HakiosMetal (Mesa 25.0.7, AIR 2.9, iOS 27 Liquid Glass + 3D Celosia PosterBoard wallpaper, USR-04) |
| power | works | SweetBattery (PM7250B SPMI fuel gauge, real %/mV/mA/temp) + sweet_charger (SDP 900 mA ICL / 2000 mA FCC / BCL) + sweet_wakeprof + SM7250 PSCI CPU idle (kern.sweet_idle=2, rail-PC 0x40000004) + AOSS system sleep (kern.sweet_syssleep=3, PSCI 0x4100c244, GICv3 wake-SPIs, IOPMrootDomain idle sleep + sweet_display_off guard) + normal auto-lock (sb_idle_normal=1, PWR-01) |
| haptics | works | DRV2624 LRA over QUPv3 SE9 I2C + PM7250B GPIO1 (sweet_haptic, sweethaptic=2) + SweetHaptics.dylib injected into SpringBoard/Preferences (SYS-01); iOS 27 haptic server needs AHSFirmwareReadyNotifier (SweetAudio2, SYS-03 r27-73): CoreHaptics/UIFeedback reach the Actuator |
| sensors | works | SweetHID* + /dev/redwood-motion + kernel SEE worker on ADSP QRTR SNS 400 with /var/local/hexagon registry: 6/6 physical sensors live (accel, gyro, als, prox, compass, pressure) |
| audio | works | Hexagon ADSP + CS35L41 stereo speakers (0x40/0x41) + sound=4/mic=1 + SweetIOAudio2 (kern.sweet_ioaudio2=1) + RedwoodAudio.driver HAL + audiomxd live playback verified (r27-62/63); mic records via VirtualAudio BuiltInMicSelection=1 (SYS-03 r27-73) |
| wifi | works | WCN3990 via MPSS WLFW QMI + sweet_wlan + redwood_apple80211 27.x + RedwoodWLAN: en0 attached, wifid scanning (64 BSS), WPA2 4-way handshake + DHCP + NTP verified live from Settings (r27-63) |
| bluetooth | works | WCN3998 in-kernel bring-up (3 Mbps, kern.sweet_bt_ready=1) + bluetool -R + BTBR + iOS 27.3 bluetoothd live and stable (0xfe3b/0xfe47 0xd4-byte EnhancedProfilingStats CC fix, 373+ HCI pkts, 0 crashes on r27-65) |
| video | works | SweetVenus IOService + sweet_venus (kern.sweet_venus_kernel=1) + sweet_vmmu (/dev/vmmu, kern.sweet_vmmu=1) + SweetVideoMMU + venus.mdt/b00..b04 staged and initialized live on r27-66 (SYS-01 Stage D) |
| nfc | works | ST54J probed over SE7 I2C (sweet_nfc + SweetNFC, NCI 0x20, fw 0x02037831, CORE_INIT ok, kern.sweet_nfc_id=4) (SYS-01 Stage E) |
| cellular | works | MPSS + autonomous IPA (dp stage 2) + RFC 549_38_0.mbn (DMS radio_ifs=6, dms_mode=0 online) + kernel UIM P1 physical SIM slot switch & mode-5 split release (sweet_qmux.c) + CommCenter single-SIM patches (7/10 NAS ports, 0 MsimBackoff) + kPostponementTicket dict: live SIM PIN unlock, fast registration (0 bbresets), voice calls, SMS (TEL-02), and pdp_ip0 mobile data (WDS StartNetworkInterface, nettest HTTP 200, Safari with Wi-Fi off) human-verified on r27-148 (TEL-03); VoLTE calls through the modem's own IMS (sweet_ims.c, carrier files in /var/local/fw/mbn) human-verified on r27-tel06-5 (TEL-06) |
| location | works | in-kernel QMI_LOC/PDS bridge (sweet_loc.c) + locationd CLEurekaController (kern.sweet_locd_qmi, TEL-04): verified 3D GNSS fix across GPS/Galileo/GLONASS/BeiDou (24 SVs, 5 m accuracy, 1.0 s TTFF, 29 PDS fixes into locationd, 0 errors on rtr-0003); default-on enablement and owner outdoor Maps check tracked in TEL-08 |
| touchid | works | rear FPC sensor through sweet_fpc + sweet_fpcd + sweet_qsee + SweetMesa + SweetACM, with one library of the iPhone14,6 24C69 cache, libBKDM1, relinked and redirected (FS-07; boot-args sweettouchid=1 sweetdsc=6, MKIMAGE_ADT_MESA=1, /private/var/local/dsc-alt/libBKDM1.dylib); owner on r27-fs07-1: no regression. Before that, with the whole second cache (sweetdsc=3): enrollment, unlock and wrong-finger lockout human-verified on r27-sys05-11, finger removal and passcode removal on r27-sys05-13 (SYS-05) |
| camera | partial | sweet_cam (/dev/redwood-camera, camcc PLL0 1200 MHz, titan top GDSC) + sweet_torch (PM8150L flash LED, 100 mA) + sweet_icp (Titan 175 ICP M1 probe_ok in 39 ms, fw 0x1000100, PING_ACK ok, 0 faults) live on r27-66; awaits sensor tables & cameracaptured/D421AP wiring (SYS-02); torch: Control Centre Flashlight works via SweetHaptics AVFlashlight hooks + ADT camera-flash (SYS-03 r27-73); camera capture not ported |
