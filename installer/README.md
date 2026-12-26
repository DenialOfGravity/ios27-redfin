# NamiOS Installer

End-user builder and flasher for running **NamiOS (iOS 27.3 `24C69`)** natively on supported Qualcomm Snapdragon
devices (reference device: **Google Pixel 5 `redfin`**, driven by `devices/<codename>/device.toml`, override via
`NAMI_DEVICE`) — with both a **local drag-and-drop Web UI** and a **CLI**.

> **Zero proprietary files are shipped in this repository or in open-source release packs.**
> Users supply their own Apple IPSW(s) and Pixel 5 firmware; the installer validates, extracts, patches, and builds a ready-to-flash **TWRP ZIP** and **AVB-signed v3 `boot.img`** locally on your machine.

---

## Quick Start

### Option 1: User-Friendly Web UI (Recommended)

```bash
./installer/ios27-installer ui
# or: python3 -m installer ui
```

This starts a local server on `http://127.0.0.1:8766` and opens the installer in your browser:
1. **Drag & drop** your proprietary files/folders (or link existing paths with zero copy).
2. *(Optional)* Connect your Pixel 5 over USB (Android ADB or TWRP) and click **Pull Firmware & Calibration** to pull your phone's firmware + unique `/persist` calibration & modem EFS (read-only).
3. Pick **Single-Boot (`userdata`, recommended)** or **Dedicated Partition (`ios27`)** and click **Build Flashable Image**.
4. Flash via **TWRP** (`*-twrp.zip`), test safely in RAM (`fastboot boot`), or flash directly over USB.

### Option 2: Command-Line Interface (CLI)

```bash
# 1. Print the exact list of files you need to get and where to put them
./installer/ios27-installer guide

# 2. Check your inputs folder, host tools, and free disk space
./installer/ios27-installer check --inputs ~/ios27-redfin-installer/inputs

# 3. (Optional) Read-only pull of firmware + calibration/EFS from your Pixel 5 in TWRP
./installer/ios27-installer pull-device --out ~/ios27-redfin-installer/inputs/pixel5-pulled

# 4. Run the complete rootless build -> TWRP ZIP + boot.img + APFS rootfs
./installer/ios27-installer build --inputs ~/ios27-redfin-installer/inputs --output ~/ios27-redfin-installer/out

# 5. Safe RAM-only test boot (writes NOTHING to flash)
./installer/ios27-installer flash --mode ram-boot --output ~/ios27-redfin-installer/out

# 6. Copy the TWRP ZIP to your Pixel 5 in TWRP, or flash directly over USB
./installer/ios27-installer flash --mode push-twrp-zip --output ~/ios27-redfin-installer/out
# Or direct USB install (asks for confirmation; streams directly from the TWRP ZIP):
./installer/ios27-installer flash --mode flash-full --output ~/ios27-redfin-installer/out

# 7. Manually clear temporary work cache anytime (builds also auto-clean by default)
./installer/ios27-installer clean
```

---

## What Proprietary Files You Need to Bring

| File | Required? | Where to get it | What it provides |
|---|---|---|---|
| **iOS 27.3 IPSW (`iPhone12,3` / iPhone 11 Pro, build `24C69`)** | **Required** | Official Apple IPSW (`iPhone12,3,iPhone12,5_27.3_24C69_Restore.ipsw`) | OS rootfs, SystemOS & AppOS Cryptexes, `D421AP` DeviceTree |
| **Google Pixel 5 (`redfin`) Stock Firmware** | **Required** | Official Google Pixel 5 factory image ZIP (`redfin-up1a.*-factory-*.zip`) from `developers.google.com/android/images#redfin`, **or** pull directly from your Pixel 5 via USB | Adreno 620 GPU, Hexagon ADSP, CS35L41 amps, WCN3990 Wi-Fi, WCN3998 BT, MPSS modem + 59 RFCs, IPA, VoLTE MCFG, Venus video, Camera ICP, FPC Touch ID TA, Sensors/ACDB |
| **Open-Source NamiOS Build Pack** | **Required** | Auto-detected from a local NamiOS build checkout, **or** drop an `ios27-redfin-oss-*.tar.gz` release pack (zero proprietary files) | `kernel.*.nami` (SM7250 XNU), boot shim, `NamiMetal.bundle` (Mesa 25.0.7), RedwoodAudio, `NamiHaptics.dylib`, `NamiFPS.dylib`, `namictl`, `namifpcd`, iOS 27 shims, `bluetool`, shell/SSH tools, `pacstrip` |
| **Per-Device Pixel 5 Calibration & Modem EFS** | Recommended | Pull read-only from your own Pixel 5 in TWRP (`pull-device` / Web UI button) — cannot be downloaded | `modemst1`/`modemst2`/`fsg`/`fsc` (IMEI & cellular NV), `/persist/sensors` factory calibration, `/persist/data` (QSEE), `soc0` |
| **iOS 27.3 Touch ID IPSW (`iPhone14,6` / iPhone SE 3rd gen, `24C69`)** | Optional | Official Apple IPSW (`iPhone14,6_27.3_24C69_Restore.ipsw`) | Extracts and relinks `/usr/lib/libBKDM1.dylib` (1.4 MB) + `biometrickitd.mesa` so the rear fingerprint sensor works as Touch ID |
| **SSH Public Key (`*.pub`)** | Optional | Your `~/.ssh/id_ed25519.pub` (auto-detected if present) | Root/mobile SSH over USB Ethernet (`192.168.7.2`) |
| **TWRP Image (`twrp-*-redfin.img`)** | Optional | Official TWRP for Pixel 5 (`twrp.me/google/googlepixel5.html`) | One-click `fastboot boot` into TWRP from the installer |

---

## Host Requirements (Linux / WSL2)

The entire build runs **rootless** (no `sudo` required):
- Python 3.11+ (stdlib only — no `pip` dependencies)
- [`apfs-fuse`](https://github.com/sgan81/apfs-fuse) + `fusermount3` (read-only mount of Apple APFS DMGs)
- [`ipsw`](https://github.com/blacktop/ipsw/releases) (AEA `.dmg.aea` decryption + `DeviceTree.im4p` decompression)
- `rsync`, `e2fsprogs` (`debugfs`), `mtools` (`mcopy`, `mdir`)
- `gcc` + `libssl-dev` (only if compiling `tools/pacstrip/pacstrip.c` on the fly)
- `ldid` (only needed when building with the optional `iPhone14,6` Touch ID IPSW)
- `adb` + `fastboot` (only needed for USB device pull or direct flashing)
- At least **55 GiB** free disk space in the work/output directory

Run `./installer/ios27-installer check` to verify every tool and check disk space automatically.

---

## Output Artifacts & Flashing Safety

Every build produces:
- `ios27-redfin-24C69-<partition>-twrp.zip` — Standard TWRP-flashable ZIP containing `META-INF/com/google/android/update-binary`, AVB-signed `boot.img`, and chunked gzip APFS slices (streams directly to UFS without filling `/tmp` RAM and skips empty zero regions).
- `ios27-redfin-24C69-<partition>-boot.img` — AVB-signed v3 Pixel 5 boot image (for safe RAM-only `fastboot boot` testing or direct flashing).
- `ios27-redfin-24C69-<partition>.apfs.img` — Native R/W APFS rootfs image (`iOSRoot27`).
- *(Optional `--sparse`)* `ios27-redfin-24C69-<partition>.simg` — Android sparse image for direct `fastboot flash`.

**Hard safety guardrails:**
- Both the TWRP `update-binary` and the PC flasher verify `redfin` (Pixel 5) before writing anything.
- Only `boot`, `boot_a`, `boot_b`, `userdata`, and `ios27` may ever be written. Bootloader (`abl`/`xbl`), `tz`, `modem`, `vendor`, `persist`, and EFS partitions are **strictly forbidden** and never touched.
- Bootloader relocking is never invoked.

---

## For Maintainers: Building a Clean Open-Source Release Pack (`pack-oss`)

End users shouldn't have to install Xcode SDKs or compile LLVM/XNU/Mesa from scratch. Maintainers can package the compiled open-source artifacts from a local `ios27-redfin` build into a clean, redistributable tarball:

```bash
./installer/ios27-installer pack-oss --output ~/ios27-redfin-installer/dist/ios27-redfin-oss.tar.gz
```

`pack-oss` includes **only** compiled MIT/APSL-2.0 code from this repository (`kernel.development.sweet`, `shim-Image.lz4`, `HakiosMetal.bundle`, `RedwoodAudio.driver`, `SweetHaptics.dylib`, `SweetFPS.dylib`, `ios27-shims/*.dylib`, allowlisted open-source `/var/local/bin` tools, `hm-env.default`, and `pacstrip`) plus a SHA-256 `ios27-oss-manifest.json`, and enforces a strict proprietary-file denylist so no Apple, Google, Qualcomm, or device-private file can ever enter the archive.
