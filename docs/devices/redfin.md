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

10 works, 2 partial, 4 missing (of 16).

| Subsystem | State | Notes |
|---|---|---|
| pacstrip | works | offline arm64e->arm64 rewriter + Cortex-A76 LDAPR/LDAPUR->LDAR + fips26 HMAC verified on 24C69 81-subcache DSC |
| boot | works | xnu-12377.121.6 cross-build + SM7250 early boot + 8-core SMP (PSCI + PoC flush) + USB Ethernet/netlog |
| storage | works | UFS (sda20 ios27) + 36 GiB native in-kernel R/W APFS rootfs (FS-01/FS-02, sweet_apfs) + 8 GiB shared region / Slide Info v5 |
| userland | works | PID 1 launchd + FIPSPOST + AppleKeyStore + Sandbox/AMFI + SpringBoard Lock/Home/NC/CC + 1st-party apps (Settings/Calendar/Photos/Clock/Notes/Safari) + Dropbear SSH (USR-03/USR-04) |
| display | works | SweetFramebuffer (iOS 27.3 SwapEnd 0x830 +0x88, tribuf=1, sweetblmin, MDP direct scanout, UBWC) + SweetSurface (v403) + SweetM2Scaler + SweetHID |
| gpu | works | Adreno 620 kernel stack (GMU/ZAP/SMMU/LLCC/DCVS) + HakiosMetal (Mesa 25.0.7, AIR 2.9, iOS 27 Liquid Glass + 3D Celosia PosterBoard wallpaper, USR-04) |
| power | works | SweetBattery (PM7250B SPMI fuel gauge, real %/mV/mA/temp) + sweet_charger (SDP 900 mA ICL / 2000 mA FCC / BCL) + sweet_wakeprof (SYS-01 Stage A) |
| haptics | works | DRV2624 LRA over QUPv3 SE9 I2C + PM7250B GPIO1 (sweet_haptic, kern.sweet_haptic) + SweetHaptics.dylib (SYS-01 Stage A) |
| audio | works | Hexagon ADSP booted (37.7 ms, GLINK IPCRTR+apr_audio_svc, 11 QRTR services) + CS35L41 + sweet_audio/sound/guard/mic/voice + SweetAudio2 + /dev/redwood-audio/fastrpc (SYS-01 Stage C) |
| bluetooth | works | WCN3998 in-kernel bring-up (sweet_bt + sweet_geniuart SE5 3 Mbps + crbtfw32/crnv32 + sweet_btbridge + SweetBTNub + bluetool, kern.sweet_bt_ready=1; re-enabling bluetoothd next) |
| sensors | partial | SweetHID* + /dev/redwood-motion + kernel SEE worker live on ADSP QRTR SNS 400 (mag_cal/gyro_cal online; physical sensors await /var/local/hexagon registry) |
| wifi | partial | sweet_wlan + flame_wlan + redwood_apple80211 27.x (5528/656/540 B + kern_event cluster) + RedwoodWLAN ported (SMMU/rails/crypto ok; WLFW QMI awaits MPSS/modem.mdt in Stage E) |
| camera | missing | SweetCam / Titan 175 ICP + cameracaptured/applecamerad (Phase 4) |
| video | missing | SweetVenus H.264/HEVC10 + VideoToolbox (Phase 4) |
| cellular | missing | SweetABP / QMI modem bridge (Phase 4) |
| touchid | missing | SweetMesa / QSEECOM / passcode ACM GCM unwrap (Phase 4) |
