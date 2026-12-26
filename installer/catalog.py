"""Authoritative catalog of proprietary inputs, open-source artifacts, firmware groups,
host prerequisites, and canonical boot/ADT defaults for ios27-redfin (Pixel 5, iOS 27.3).

Every proprietary file listed here is supplied by the end user; nothing proprietary is
included in this repository or in prebuilt open-source release packs.
"""

from __future__ import annotations

import os
import shutil
import tomllib
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any

_REPO_ROOT = Path(__file__).resolve().parent.parent
_DEVICES_DIR = _REPO_ROOT / "devices"


@dataclass(frozen=True)
class DeviceProfile:
    codename: str
    model: str
    vendor: str
    soc: str
    soc_codename: str
    soc_marketing: str
    gpu: str
    gpu_chip_id: int
    ios_version: str
    ios_build: str
    ios_product_main: str
    ios_device_class_main: str
    ios_product_touchid: str
    ios_device_class_touchid: str
    boot_partition_size: int
    boot_header_version: str
    boot_os_version: str
    boot_os_patch_level: str
    boot_header_cmdline: str
    boot_avb_salt: str
    minimal_cmdline: tuple[str, ...]
    touchid_cmdline: tuple[str, ...]
    boot_defaults: dict[str, str]
    adt_config: dict[str, Any]
    gpu_boot_fw_files: tuple[str, ...]
    wlan_board_data: str
    modem_rfc: str
    factory_hint: str
    soc_addrs: dict[str, int]

    @property
    def base_bootargs(self) -> list[str]:
        return [*self.minimal_cmdline, *(f"{k}={v}" for k, v in self.boot_defaults.items())]


def list_device_profiles(devices_dir: Path | None = None) -> list[str]:
    root = devices_dir or _DEVICES_DIR
    if not root.is_dir():
        return []
    return sorted(
        p.name for p in root.iterdir()
        if p.is_dir() and (p / "device.toml").is_file()
    )


def load_device_profile(codename: str = "redfin", devices_dir: Path | None = None) -> DeviceProfile:
    root = devices_dir or _DEVICES_DIR
    toml_path = root / codename / "device.toml"
    if not toml_path.is_file():
        raise FileNotFoundError(f"Unknown NamiOS device pack '{codename}' (missing {toml_path})")
    with toml_path.open("rb") as f:
        raw = tomllib.load(f)
    dev = raw["device"]
    ios = raw["ios"]
    boot = raw["boot"]
    adt = dict(raw["adt"])
    fw = raw["firmware"]
    soc_addrs = {k: int(v) for k, v in raw.get("soc", {}).get("addrs", {}).items()}
    return DeviceProfile(
        codename=str(dev["codename"]),
        model=str(dev["model"]),
        vendor=str(dev["vendor"]),
        soc=str(dev["soc"]),
        soc_codename=str(dev.get("soc_codename", "")),
        soc_marketing=str(dev.get("soc_marketing", "")),
        gpu=str(dev["gpu"]),
        gpu_chip_id=int(dev["gpu_chip_id"]),
        ios_version=str(ios["version"]),
        ios_build=str(ios["build"]),
        ios_product_main=str(ios["product_main"]),
        ios_device_class_main=str(ios["device_class_main"]),
        ios_product_touchid=str(ios["product_touchid"]),
        ios_device_class_touchid=str(ios["device_class_touchid"]),
        boot_partition_size=int(boot["partition_size"]),
        boot_header_version=str(boot["header_version"]),
        boot_os_version=str(boot["os_version"]),
        boot_os_patch_level=str(boot["os_patch_level"]),
        boot_header_cmdline=str(boot["header_cmdline"]),
        boot_avb_salt=str(boot["avb_salt"]),
        minimal_cmdline=tuple(str(x) for x in boot["minimal_cmdline"]),
        touchid_cmdline=tuple(str(x) for x in boot.get("touchid_cmdline", ())),
        boot_defaults={str(k): str(v) for k, v in boot.get("defaults", {}).items()},
        adt_config=adt,
        gpu_boot_fw_files=tuple(str(x) for x in fw["gpu_boot_files"]),
        wlan_board_data=str(fw.get("wlan_board_data", "")),
        modem_rfc=str(fw.get("modem_rfc", "")),
        factory_hint=str(fw.get("factory_hint", "")),
        soc_addrs=soc_addrs,
    )


ACTIVE_DEVICE: DeviceProfile = load_device_profile(os.environ.get("NAMI_DEVICE", "redfin"))

# Target iOS release & device profile (derived from devices/<NAMI_DEVICE>/device.toml)
IOS_VERSION = ACTIVE_DEVICE.ios_version
IOS_BUILD = ACTIVE_DEVICE.ios_build
IOS_PRODUCT_MAIN = ACTIVE_DEVICE.ios_product_main
IOS_DEVICE_CLASS_MAIN = ACTIVE_DEVICE.ios_device_class_main
IOS_PRODUCT_TOUCHID = ACTIVE_DEVICE.ios_product_touchid
IOS_DEVICE_CLASS_TOUCHID = ACTIVE_DEVICE.ios_device_class_touchid
PIXEL_CODENAME = ACTIVE_DEVICE.codename
PIXEL_MODEL = ACTIVE_DEVICE.model

# Known 24C69 filenames (fallback if BuildManifest.plist is absent in unpacked folders)
MAIN_IPSW_DEFAULTS = {
    "os_dmg": "141-81209-101.dmg",
    "os_aea": "141-81209-101.dmg.aea",
    "sysos_dmg": "141-81129-109.dmg",
    "sysos_aea": "141-81129-109.dmg.aea",
    "appos_dmg": "141-82350-110.dmg",
    "devicetree_im4p": "Firmware/all_flash/DeviceTree.d421ap.im4p",
    "devicetree_adt": "d421ap.adt",
}

TOUCHID_IPSW_DEFAULTS = {
    "os_dmg": "141-82506-101.dmg",
    "os_aea": "141-82506-101.dmg.aea",
    "sysos_dmg": "141-81412-109.dmg",
    "sysos_aea": "141-81412-109.dmg.aea",
}

# Boot image v3 / AVB parameters (from devices/<NAMI_DEVICE>/device.toml)
BOOT_PARTITION_SIZE = ACTIVE_DEVICE.boot_partition_size
BOOT_HEADER_VERSION = ACTIVE_DEVICE.boot_header_version
BOOT_OS_VERSION = ACTIVE_DEVICE.boot_os_version
BOOT_OS_PATCH_LEVEL = ACTIVE_DEVICE.boot_os_patch_level
BOOT_HEADER_CMDLINE = ACTIVE_DEVICE.boot_header_cmdline
BOOT_AVB_SALT = ACTIVE_DEVICE.boot_avb_salt

# Canonical [adt] settings (from devices/<NAMI_DEVICE>/device.toml)
DEFAULT_ADT_CONFIG: dict[str, Any] = {
    k: v for k, v in ACTIVE_DEVICE.adt_config.items() if k != "mesa"
}

# Canonical XNU boot-args (full list for compatibility; minimal list when kernel board defaults are active)
MINIMAL_BOOTARGS = list(ACTIVE_DEVICE.minimal_cmdline)
BASE_BOOTARGS = ACTIVE_DEVICE.base_bootargs


def build_cmdline(
    partition_name: str = "userdata",
    enable_touchid: bool = False,
    extra_args: list[str] | None = None,
    minimal: bool = False,
    device: DeviceProfile | None = None,
) -> str:
    """Build the canonical XNU boot-args line from a NamiOS device pack.

    With minimal=True, emits only the minimal override flags (relying on the
    kernel's compiled-in [boot.defaults] from nami_board_gen.h).
    """
    prof = device or ACTIVE_DEVICE
    args = list(prof.minimal_cmdline) if minimal else prof.base_bootargs
    # Insert ufsroot immediately after rd=ufsroot0
    rd_idx = args.index("rd=ufsroot0")
    args.insert(rd_idx + 1, f"ufsroot={partition_name}")
    if enable_touchid:
        args.extend(prof.touchid_cmdline)
    if extra_args:
        # Replace matching key=val args cleanly (XNU honors the first occurrence)
        extra_keys = {a.split("=", 1)[0] for a in extra_args if a.strip()}
        args = [a for a in args if a.split("=", 1)[0] not in extra_keys]
        args.extend([a.strip() for a in extra_args if a.strip()])
    return " ".join(args)


# Required GPU firmware files embedded into boot ADT by tools/mkpayload.py --gpufw
GPU_BOOT_FW_FILES = ACTIVE_DEVICE.gpu_boot_fw_files


@dataclass(frozen=True)
class InputSlotSpec:
    id: str
    title: str
    required: bool
    category: str  # "apple", "google_qualcomm", "device_unique", "oss", "optional"
    summary: str
    where_to_get: str
    accepted_formats: tuple[str, ...]
    enables: str


INPUT_SLOTS: tuple[InputSlotSpec, ...] = (
    InputSlotSpec(
        id="ipsw_main",
        title="iOS 27.3 IPSW (iPhone 11 Pro — iPhone12,3, build 24C69)",
        required=True,
        category="apple",
        summary=(
            "Apple's official iOS 27.3 (24C69) restore image for iPhone 11 Pro "
            "(iPhone12,3 / D421AP). Provides the OS rootfs, SystemOS & AppOS Cryptexes, "
            "and D421AP DeviceTree."
        ),
        where_to_get=(
            "Download iPhone12,3,iPhone12,5_27.3_24C69_Restore.ipsw directly from Apple "
            "(e.g. via ipsw.me for iPhone 11 Pro, iOS 27.3 / 24C69). You may drop the "
            ".ipsw file directly or a folder containing the 3 decrypted DMGs + d421ap.adt."
        ),
        accepted_formats=(
            "iPhone12,3,iPhone12,5_27.3_24C69_Restore.ipsw",
            "Folder with 141-81209-101.dmg, 141-81129-109.dmg, 141-82350-110.dmg + d421ap.adt",
        ),
        enables="Core iOS 27.3 operating system, frameworks, apps, and Apple DeviceTree",
    ),
    InputSlotSpec(
        id="pixel_factory",
        title="Google Pixel 5 (redfin) Stock Firmware",
        required=True,
        category="google_qualcomm",
        summary=(
            "Qualcomm/Google hardware firmware for Snapdragon 765G: Adreno 620 GPU, "
            "Hexagon ADSP, stereo speakers (CS35L41), Wi-Fi (WCN3990), Bluetooth (WCN3998), "
            "Modem + RF cards, IPA, VoLTE carrier profiles (MCFG), Venus video, Camera ICP, "
            "and Fingerprint TZ TA."
        ),
        where_to_get=(
            "Easiest: download the official Google Pixel 5 (redfin) factory image ZIP "
            "(UP1A.231105.001.B2) from developers.google.com/android/images#redfin and drop "
            "the ZIP here. Alternatively, click 'Pull from Pixel 5' with your phone connected "
            "over USB in Android (ADB) or TWRP, or drop an extracted vendor.img + radio.img / fw-redfin folder."
        ),
        accepted_formats=(
            "redfin-up1a.*-factory-*.zip (Google Pixel 5 factory image)",
            "image-redfin-*.zip + radio-redfin-*.img",
            "vendor.img + radio-redfin-*.img",
            "Pre-pulled fw-redfin/ + hexagon/ folder (or live ADB/TWRP pull)",
        ),
        enables="GPU acceleration, Wi-Fi, Bluetooth, Audio, Cellular/VoLTE, Video, Sensors, Touch ID TA",
    ),
    InputSlotSpec(
        id="oss_bundle",
        title="ios27-redfin Open-Source Build Pack",
        required=True,
        category="oss",
        summary=(
            "Compiled open-source ios27-redfin components (ZERO proprietary files): "
            "SM7250 XNU kernel, boot shim, HakiosMetal (Mesa 25.0.7), RedwoodAudio HAL, "
            "SweetHaptics, SweetFPS, iOS 27 shims, bluetool, SSH/shell tools, and pacstrip."
        ),
        where_to_get=(
            "Auto-detected if you have a local ios27-redfin build checkout, OR drop an "
            "ios27-redfin-oss-*.tar.gz release pack (maintainers build it with "
            "'ios27-installer pack-oss')."
        ),
        accepted_formats=(
            "ios27-redfin-oss-*.tar.gz / .tar.xz / .zip (prebuilt open-source release pack)",
            "Auto-detected from local ios27-redfin repo + ~/ios27-redfin-data/builds",
        ),
        enables="XNU kernel, bootloader shim, Adreno Metal driver, audio/haptics/FPS/UI shims",
    ),
    InputSlotSpec(
        id="pixel_device_unique",
        title="Your Pixel 5 Per-Device Calibration & Modem EFS (Recommended)",
        required=False,
        category="device_unique",
        summary=(
            "Hardware-unique files from your own Pixel 5: modem EFS partitions "
            "(modemst1, modemst2, fsg, fsc — hold your IMEI & radio NV) and /persist "
            "factory sensor/speaker calibration + /sys/devices/soc0."
        ),
        where_to_get=(
            "Cannot be downloaded because these files are unique to your physical phone. "
            "Boot your Pixel 5 into TWRP, connect USB, and click 'Pull from Pixel 5' "
            "(read-only) — or drop a previously pulled device-backup.tar.gz / folder."
        ),
        accepted_formats=(
            "Live read-only TWRP pull via USB ('Pull from Pixel 5')",
            "device-backup/ folder or .tar.gz containing rmtfs/*.img + persist/ + soc0/",
        ),
        enables="Cellular SIM/calls/VoLTE/mobile data, factory-calibrated ALS/gyro/accel sensors, TrustZone persist",
    ),
    InputSlotSpec(
        id="ipsw_touchid",
        title="iOS 27.3 Touch ID IPSW (iPhone SE 3rd gen — iPhone14,6, build 24C69)",
        required=False,
        category="apple",
        summary=(
            "Optional second iOS 27.3 (24C69) IPSW for a Touch ID iPhone (iPhone14,6). "
            "Only 1 library (libBKDM1.dylib, 1.4 MB relinked via dsc-relink.py) and the "
            "biometrickitd.mesa launchd job are extracted so the Pixel 5 rear fingerprint "
            "sensor works as Touch ID."
        ),
        where_to_get=(
            "Download iPhone14,6_27.3_24C69_Restore.ipsw from Apple (ipsw.me -> iPhone SE "
            "3rd gen -> iOS 27.3 / 24C69), OR drop pre-relinked libBKDM1.dylib + "
            "com.apple.biometrickitd.mesa.plist."
        ),
        accepted_formats=(
            "iPhone14,6_27.3_24C69_Restore.ipsw",
            "Folder containing pre-relinked libBKDM1.dylib + mesa launchd plist",
        ),
        enables="Rear fingerprint sensor as Apple Touch ID (enrolment, unlock, Rest Finger to Open)",
    ),
    InputSlotSpec(
        id="ssh_pubkey",
        title="SSH Public Key (Optional)",
        required=False,
        category="optional",
        summary=(
            "Installed into /private/var/root/.ssh/authorized_keys and mobile's "
            "authorized_keys so you can SSH over USB Ethernet (192.168.7.2) with Dropbear."
        ),
        where_to_get=(
            "Drop your ~/.ssh/id_ed25519.pub (or id_rsa.pub) file, paste your public key "
            "in the UI, or let the installer auto-detect ~/.ssh/*.pub."
        ),
        accepted_formats=("*.pub (OpenSSH public key)",),
        enables="Passwordless root/mobile SSH access over USB Ethernet (192.168.7.2)",
    ),
    InputSlotSpec(
        id="twrp_img",
        title="TWRP Recovery Image for Pixel 5 (Optional)",
        required=False,
        category="optional",
        summary=(
            "Official TWRP image for Pixel 5 (redfin). Used only if you want the installer "
            "to automatically RAM-boot TWRP over Fastboot for pulling device files or "
            "direct flashing."
        ),
        where_to_get=(
            "Download twrp-3.7.0_11-0-redfin.img (or newer for redfin) from "
            "https://twrp.me/google/googlepixel5.html."
        ),
        accepted_formats=("twrp-*-redfin.img",),
        enables="One-click RAM boot into TWRP for firmware pull and direct USB flashing",
    ),
)

INPUT_SLOT_MAP: dict[str, InputSlotSpec] = {s.id: s for s in INPUT_SLOTS}


@dataclass(frozen=True)
class FirmwareGroupSpec:
    id: str
    label: str
    required_for_boot: bool
    source: str  # "vendor", "radio", "device_unique"
    description: str
    expected_files: tuple[str, ...]  # relative to staged fw root or hexagon/fpc root


FIRMWARE_GROUPS: tuple[FirmwareGroupSpec, ...] = (
    FirmwareGroupSpec(
        id="gpu",
        label="Adreno 620 GPU",
        required_for_boot=True,
        source="vendor",
        description="GMU, SQE microcode, and ZAP shader embedded in boot ADT",
        expected_files=("gpufw/a650_gmu.bin", "gpufw/a650_sqe.fw", "gpufw/a620_zap.mdt", "gpufw/a620_zap.b02"),
    ),
    FirmwareGroupSpec(
        id="adsp",
        label="Hexagon ADSP & Speakers",
        required_for_boot=False,
        source="vendor",
        description="Audio DSP, PD JSON tables, and CS35L41 stereo speaker firmware",
        expected_files=("fw/adsp.mdt", "fw/adspr.jsn", "fw/adsps.jsn", "fw/adspua.jsn"),
    ),
    FirmwareGroupSpec(
        id="wifi",
        label="Wi-Fi (WCN3990)",
        required_for_boot=False,
        source="vendor",
        description="WLAN user PD and Pixel 5 board data (bdwlan-redfin.bin)",
        expected_files=("fw/modem/wlanmdsp.mbn", "fw/modem/modemuw.jsn", "fw/modem/bdwlan-redfin.bin"),
    ),
    FirmwareGroupSpec(
        id="bluetooth",
        label="Bluetooth (WCN3998)",
        required_for_boot=False,
        source="vendor",
        description="Rampatch TLV and NVM calibration binaries",
        expected_files=("fw/crbtfw32.tlv", "fw/crnv32.bin"),
    ),
    FirmwareGroupSpec(
        id="modem",
        label="Cellular Modem & RF Cards",
        required_for_boot=False,
        source="radio",
        description="MPSS modem firmware and per-board RFC modules (549_38_0.mbn)",
        expected_files=("fw/modem/modem.mdt", "fw/modem/modemr.jsn", "fw/modem/549_38_0.mbn"),
    ),
    FirmwareGroupSpec(
        id="ipa_volte",
        label="IPA Cellular Data & VoLTE MCFG",
        required_for_boot=False,
        source="vendor",
        description="IPA offload firmware and carrier VoLTE MCFG profiles",
        expected_files=("fw/ipa/ipa_fws.mdt", "fw/mbn/mcfg_sw/mbn_sw.dig"),
    ),
    FirmwareGroupSpec(
        id="venus_cam",
        label="Venus Video & Camera ICP",
        required_for_boot=False,
        source="vendor",
        description="Hardware H.264/HEVC video decoder (Venus) and Titan 175 ICP",
        expected_files=("fw/venus/venus.mdt", "fw/CAMERA_ICP.elf"),
    ),
    FirmwareGroupSpec(
        id="fpc_ta",
        label="Touch ID TrustZone TA",
        required_for_boot=False,
        source="vendor",
        description="FPC fingerprint Trusted Application (fpctzappfingerprint)",
        expected_files=("fpc/ta/fpctzappfingerprint.mdt",),
    ),
    FirmwareGroupSpec(
        id="hexagon_vendor",
        label="Sensors Registry & ACDB",
        required_for_boot=False,
        source="vendor",
        description="ADSP sensor configs, ACDB audio calibration, and DSP shared libs",
        expected_files=("hexagon/vendor/etc/sensors/sns_reg_config", "hexagon/vendor/etc/acdbdata/General_cal.acdb"),
    ),
    FirmwareGroupSpec(
        id="rmtfs_efs",
        label="Per-Device Modem EFS (IMEI)",
        required_for_boot=False,
        source="device_unique",
        description="Your phone's modemst1/modemst2/fsg/fsc images for SIM & cellular",
        expected_files=(
            "fw/rmtfs/modemst1.img",
            "fw/rmtfs/modemst2.img",
            "fw/rmtfs/fsg.img",
            "fw/rmtfs/fsc.img",
        ),
    ),
    FirmwareGroupSpec(
        id="persist_cal",
        label="Per-Device /persist Calibration",
        required_for_boot=False,
        source="device_unique",
        description="Your phone's factory sensor calibration and TrustZone persist data",
        expected_files=("hexagon/persist/sensors/als.csv",),
    ),
)


@dataclass
class ToolCheck:
    name: str
    path: str | None
    required_for: str
    install_hint: str
    available: bool = field(init=False)

    def __post_init__(self) -> None:
        self.available = self.path is not None

    def to_dict(self) -> dict[str, Any]:
        return {
            "name": self.name,
            "path": self.path,
            "available": self.available,
            "required_for": self.required_for,
            "install_hint": self.install_hint,
        }


def find_executable(names: tuple[str, ...]) -> str | None:
    extra_dirs = [
        str(Path.home() / "bin"),
        "/usr/sbin",
        "/sbin",
        "/usr/local/bin",
        str(Path.home() / "redfin27-build" / "toolchain" / "bin"),
        str(Path.home() / "redfin-build" / "toolchain" / "bin"),
    ]
    path_env = os.environ.get("PATH", "")
    search_path = os.pathsep.join([path_env, *extra_dirs])
    for name in names:
        hit = shutil.which(name, path=search_path)
        if hit:
            return hit
    return None


def check_host_tools() -> list[ToolCheck]:
    """Probe host binaries required for rootless extraction, building, and flashing."""
    specs = [
        (
            "apfs-fuse",
            ("apfs-fuse",),
            "Mounting decrypted Apple APFS DMGs (rootless)",
            "Install apfs-fuse (https://github.com/sgan81/apfs-fuse) and ensure fusermount3 is installed",
        ),
        (
            "ipsw",
            ("ipsw",),
            "Decrypting Apple .dmg.aea files and extracting DeviceTree.im4p",
            "Install blacktop/ipsw (https://github.com/blacktop/ipsw/releases)",
        ),
        (
            "rsync",
            ("rsync",),
            "Staging iOS 27.3 rootfs and Cryptex trees",
            "sudo apt install rsync",
        ),
        (
            "debugfs",
            ("debugfs",),
            "Rootless extraction of Google Pixel 5 vendor.img (ext4)",
            "sudo apt install e2fsprogs",
        ),
        (
            "mcopy",
            ("mcopy",),
            "Rootless extraction of Pixel 5 radio.img (FAT modem partition)",
            "sudo apt install mtools",
        ),
        (
            "gcc",
            ("gcc", "clang"),
            "Compiling tools/pacstrip if not already in the open-source pack",
            "sudo apt install gcc libssl-dev",
        ),
        (
            "ldid",
            ("ldid",),
            "Ad-hoc codesigning relinked libBKDM1.dylib (only needed for Touch ID IPSW)",
            "Install ProcursusTeam/ldid (or run tools/agent/localbuild/setup.sh ldid)",
        ),
        (
            "adb",
            ("adb", "adb.exe"),
            "Pulling firmware/calibration from Pixel 5 & TWRP direct flashing",
            "sudo apt install adb (or Android Platform Tools)",
        ),
        (
            "fastboot",
            ("fastboot", "fastboot.exe"),
            "Booting TWRP, RAM-boot testing, and flashing boot.img",
            "sudo apt install fastboot (or Android Platform Tools)",
        ),
    ]
    return [ToolCheck(name=n, path=find_executable(bins), required_for=req, install_hint=hint) for n, bins, req, hint in specs]
