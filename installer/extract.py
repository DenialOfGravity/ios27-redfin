"""Rootless extractors for user-supplied Apple IPSWs and Google Pixel 5 firmware.

Every extracted proprietary file lives strictly inside the user's build work directory
(never inside git). All extraction runs completely rootless on Linux/WSL using:
  - Python zipfile + BuildManifest.plist + blacktop/ipsw (AEA decrypt, IM4P->ADT)
  - Pure-Python FBPK + mtools mcopy (Pixel 5 radio.img FAT modem partition)
  - Pure-Python Android sparse decoder + e2fsprogs debugfs (Pixel 5 vendor.img ext4)
"""

from __future__ import annotations

import fnmatch
import os
import plistlib
import shutil
import subprocess
import tarfile
import tempfile
import zipfile
from pathlib import Path
from typing import Callable

from . import InstallerError
from .catalog import (
    GPU_BOOT_FW_FILES,
    IOS_DEVICE_CLASS_MAIN,
    MAIN_IPSW_DEFAULTS,
    TOUCHID_IPSW_DEFAULTS,
    find_executable,
)
from .sparse import extract_fbpk_entry, is_sparse, sparse_to_raw

LogFn = Callable[[str], None]


def _run(cmd: list[str], log: LogFn, cwd: Path | None = None, check: bool = True) -> subprocess.CompletedProcess[str]:
    proc = subprocess.run(cmd, cwd=str(cwd) if cwd else None, capture_output=True, text=True)
    if check and proc.returncode != 0:
        err = (proc.stderr or proc.stdout or "").strip()[-1500:]
        raise InstallerError(f"Command failed ({proc.returncode}): {' '.join(cmd)}\n{err}")
    return proc


def _extract_zip_member(zf: zipfile.ZipFile, member: str, dst: Path, log: LogFn) -> Path:
    info = zf.getinfo(member)
    if dst.is_file() and dst.stat().st_size == info.file_size:
        log(f"  cached {dst.name} ({info.file_size // (1024 * 1024)} MiB)")
        return dst
    dst.parent.mkdir(parents=True, exist_ok=True)
    tmp = dst.with_suffix(dst.suffix + ".part")
    log(f"  extracting {member} ({info.file_size // (1024 * 1024)} MiB)...")
    try:
        with zf.open(info, "r") as src, open(tmp, "wb") as out:
            shutil.copyfileobj(src, out, length=4 * 1024 * 1024)
        os.replace(tmp, dst)
    except Exception:
        tmp.unlink(missing_ok=True)
        raise
    return dst


def decrypt_aea_dmg(aea_path: Path, out_dir: Path, log: LogFn, delete_aea_after: bool = True) -> Path:
    """Decrypt an Apple .dmg.aea to .dmg using blacktop/ipsw, removing the .aea copy once done."""
    target = out_dir / aea_path.name[:-4] if aea_path.name.endswith(".aea") else out_dir / (aea_path.stem + ".dmg")
    if target.is_file() and target.stat().st_size > 1_000_000:
        log(f"  cached decrypted {target.name} ({target.stat().st_size // (1024 * 1024)} MiB)")
        if delete_aea_after and aea_path.is_file() and aea_path.parent.resolve() == out_dir.resolve():
            aea_path.unlink(missing_ok=True)
        return target
    ipsw_bin = find_executable(("ipsw",))
    if not ipsw_bin:
        raise InstallerError(
            "Missing 'ipsw' CLI required to decrypt Apple .dmg.aea files. "
            "Install blacktop/ipsw from https://github.com/blacktop/ipsw/releases."
        )
    log(f"  decrypting {aea_path.name} via ipsw fw aea (this fetches Apple's public FCS key if needed)...")
    _run([ipsw_bin, "fw", "aea", "-o", str(out_dir), str(aea_path)], log)
    if not target.is_file():
        # Locate newly written .dmg matching stem
        cands = sorted(out_dir.glob(f"{aea_path.stem}*"))
        dmg = next((c for c in cands if c.suffix == ".dmg" and c.is_file()), None)
        if not dmg:
            raise InstallerError(f"ipsw fw aea succeeded but decrypted DMG not found for {aea_path.name}")
        target = dmg
    # Immediately remove extracted .dmg.aea copy inside work_dir to save ~10 GiB peak storage
    if delete_aea_after and aea_path.is_file() and aea_path.parent.resolve() == out_dir.resolve():
        aea_path.unlink(missing_ok=True)
        log(f"  removed temporary {aea_path.name} (decrypted {target.name} ready)")
    return target


def extract_devicetree_adt(im4p_path: Path, out_adt: Path, log: LogFn) -> Path:
    """Decompress DeviceTree.*.im4p into raw Apple DeviceTree (.adt) using blacktop/ipsw."""
    if out_adt.is_file() and out_adt.stat().st_size > 16384:
        log(f"  cached DeviceTree ADT {out_adt.name} ({out_adt.stat().st_size} bytes)")
        return out_adt
    ipsw_bin = find_executable(("ipsw",))
    if not ipsw_bin:
        raise InstallerError(
            "Missing 'ipsw' CLI required to extract DeviceTree.d421ap.im4p. "
            "Install blacktop/ipsw from https://github.com/blacktop/ipsw/releases."
        )
    out_adt.parent.mkdir(parents=True, exist_ok=True)
    tmp = out_adt.with_suffix(".adt.part")
    log(f"  extracting Apple DeviceTree from {im4p_path.name}...")
    _run([ipsw_bin, "img4", "im4p", "extract", "--output", str(tmp), str(im4p_path)], log)
    os.replace(tmp, out_adt)
    return out_adt


def extract_ipsw_main(
    ipsw_artifacts: list[dict],
    work_dir: Path,
    log: LogFn,
) -> dict[str, Path]:
    """Resolve and unpack the iOS 27.3 (24C69, iPhone12,3 / D421AP) DMGs and DeviceTree ADT.

    Returns dict with keys: os_dmg, sysos_dmg, appos_dmg, d421ap_adt.
    """
    out_dir = work_dir / "ipsw-main"
    out_dir.mkdir(parents=True, exist_ok=True)

    ipsw_zip = next((Path(a["path"]) for a in ipsw_artifacts if a["kind"] == "ipsw"), None)
    ipsw_dir = next((Path(a["path"]) for a in ipsw_artifacts if a["kind"] == "ipsw_dir"), None)
    dt_direct = next((Path(a["path"]) for a in ipsw_artifacts if a["kind"] == "devicetree"), None)

    if ipsw_zip:
        log(f"Unpacking main iOS 27.3 IPSW: {ipsw_zip.name}")
        with zipfile.ZipFile(ipsw_zip, "r") as zf:
            bm = plistlib.loads(zf.read("BuildManifest.plist"))
            manifest = {}
            for bi in bm.get("BuildIdentities", []):
                if str(bi.get("Info", {}).get("DeviceClass", "")).lower() == IOS_DEVICE_CLASS_MAIN:
                    manifest = bi.get("Manifest", {})
                    break
            os_member = manifest.get("OS", {}).get("Info", {}).get("Path") or MAIN_IPSW_DEFAULTS["os_aea"]
            sys_member = manifest.get("Cryptex1,SystemOS", {}).get("Info", {}).get("Path") or MAIN_IPSW_DEFAULTS["sysos_aea"]
            app_member = manifest.get("Cryptex1,AppOS", {}).get("Info", {}).get("Path") or MAIN_IPSW_DEFAULTS["appos_dmg"]
            dt_member = (
                manifest.get("DeviceTree", {}).get("Info", {}).get("Path")
                or MAIN_IPSW_DEFAULTS["devicetree_im4p"]
            )

            def _unpack_and_decrypt(member: str) -> Path:
                raw_name = Path(member).name
                if raw_name.endswith(".aea"):
                    dec_target = out_dir / raw_name[:-4]
                    if dec_target.is_file() and dec_target.stat().st_size > 1_000_000:
                        log(f"  reusing cached decrypted {dec_target.name} ({dec_target.stat().st_size // (1024 * 1024)} MiB)")
                        (out_dir / raw_name).unlink(missing_ok=True)
                        return dec_target
                extracted = _extract_zip_member(zf, member, out_dir / raw_name, log)
                return decrypt_aea_dmg(extracted, out_dir, log, delete_aea_after=True) if extracted.name.endswith(".aea") else extracted

            os_dmg = _unpack_and_decrypt(os_member)
            sys_dmg = _unpack_and_decrypt(sys_member)
            app_dmg = _unpack_and_decrypt(app_member)
            adt_target = out_dir / "d421ap.adt"
            if adt_target.is_file() and adt_target.stat().st_size > 16384:
                log(f"  reusing cached DeviceTree ADT {adt_target.name}")
                adt_path = adt_target
            else:
                dt_raw = _extract_zip_member(zf, dt_member, out_dir / Path(dt_member).name, log)
                adt_path = extract_devicetree_adt(dt_raw, adt_target, log)
                dt_raw.unlink(missing_ok=True)
        return {
            "os_dmg": os_dmg,
            "sysos_dmg": sys_dmg,
            "appos_dmg": app_dmg,
            "d421ap_adt": adt_path,
        }

    if ipsw_dir:
        log(f"Using unpacked iOS 27.3 directory: {ipsw_dir}")
        os_dmg = ipsw_dir / MAIN_IPSW_DEFAULTS["os_dmg"]
        if not os_dmg.is_file():
            os_dmg = decrypt_aea_dmg(ipsw_dir / MAIN_IPSW_DEFAULTS["os_aea"], out_dir, log)
        sys_dmg = ipsw_dir / MAIN_IPSW_DEFAULTS["sysos_dmg"]
        if not sys_dmg.is_file():
            sys_dmg = decrypt_aea_dmg(ipsw_dir / MAIN_IPSW_DEFAULTS["sysos_aea"], out_dir, log)
        app_dmg = ipsw_dir / MAIN_IPSW_DEFAULTS["appos_dmg"]

        dt_src = dt_direct
        if dt_src is None:
            for cand in (
                ipsw_dir / "d421ap.adt",
                ipsw_dir / "DeviceTree.d421ap.adt",
                ipsw_dir / "DeviceTree.d421ap.im4p",
                ipsw_dir / "Firmware" / "all_flash" / "DeviceTree.d421ap.im4p",
            ):
                if cand.is_file():
                    dt_src = cand
                    break
        if dt_src is None:
            raise InstallerError(f"Missing D421AP DeviceTree (.adt or .im4p) in {ipsw_dir}")
        if dt_src.suffix.lower() == ".im4p":
            adt_path = extract_devicetree_adt(dt_src, out_dir / "d421ap.adt", log)
        else:
            adt_path = dt_src
        return {
            "os_dmg": os_dmg,
            "sysos_dmg": sys_dmg,
            "appos_dmg": app_dmg,
            "d421ap_adt": adt_path,
        }

    raise InstallerError("No valid iOS 27.3 (iPhone12,3 / 24C69) IPSW or unpacked DMG directory supplied.")


def extract_ipsw_touchid_sources(
    touchid_artifacts: list[dict],
    work_dir: Path,
    log: LogFn,
) -> dict[str, Path]:
    """Unpack iPhone14,6 24C69 OS + SystemOS DMGs (or return pre-relinked libBKDM1 + mesa plist)."""
    relinked = next((Path(a["path"]) for a in touchid_artifacts if a["kind"] == "relinked_bkdm1"), None)
    mesa_plist = next((Path(a["path"]) for a in touchid_artifacts if a["kind"] == "mesa_plist"), None)
    if relinked and mesa_plist:
        log(f"Using pre-relinked Touch ID files: {relinked.name} + {mesa_plist.name}")
        return {"libbkdm1": relinked, "mesa_plist": mesa_plist}

    ipsw_zip = next((Path(a["path"]) for a in touchid_artifacts if a["kind"] == "ipsw"), None)
    if not ipsw_zip:
        return {}

    out_dir = work_dir / "ipsw-touchid"
    out_dir.mkdir(parents=True, exist_ok=True)
    log(f"Unpacking Touch ID IPSW ({ipsw_zip.name}) for libBKDM1.dylib & biometrickitd.mesa...")
    with zipfile.ZipFile(ipsw_zip, "r") as zf:
        bm = plistlib.loads(zf.read("BuildManifest.plist"))
        manifest = bm["BuildIdentities"][0]["Manifest"]
        os_member = manifest.get("OS", {}).get("Info", {}).get("Path") or TOUCHID_IPSW_DEFAULTS["os_aea"]
        sys_member = (
            manifest.get("Cryptex1,SystemOS", {}).get("Info", {}).get("Path") or TOUCHID_IPSW_DEFAULTS["sysos_aea"]
        )
        def _unpack_tid(member: str) -> Path:
            raw_name = Path(member).name
            if raw_name.endswith(".aea"):
                dec_target = out_dir / raw_name[:-4]
                if dec_target.is_file() and dec_target.stat().st_size > 1_000_000:
                    log(f"  reusing cached decrypted {dec_target.name}")
                    (out_dir / raw_name).unlink(missing_ok=True)
                    return dec_target
            extracted = _extract_zip_member(zf, member, out_dir / raw_name, log)
            return decrypt_aea_dmg(extracted, out_dir, log, delete_aea_after=True) if extracted.name.endswith(".aea") else extracted

        os_dmg = _unpack_tid(os_member)
        sys_dmg = _unpack_tid(sys_member)
    return {"os_dmg": os_dmg, "sysos_dmg": sys_dmg}


# ---- Pixel 5 firmware extraction (factory zip / vendor.img / radio.img / fw dirs) ----

def _debugfs_rdump(vendor_raw: Path, remote_dir: str, local_dst: Path, log: LogFn) -> bool:
    """Use debugfs rdump to recursively extract a directory from an ext4 image rootlessly."""
    debugfs = find_executable(("debugfs",))
    if not debugfs:
        raise InstallerError("Missing 'debugfs' (e2fsprogs) required to extract vendor.img rootlessly.")
    local_dst.mkdir(parents=True, exist_ok=True)
    proc = _run([debugfs, "-R", f"rdump {remote_dir} {local_dst}", str(vendor_raw)], log, check=False)
    return proc.returncode == 0


def _copy_matching(src_dir: Path, dst_dir: Path, patterns: tuple[str, ...]) -> int:
    dst_dir.mkdir(parents=True, exist_ok=True)
    count = 0
    if not src_dir.is_dir():
        return 0
    for item in src_dir.iterdir():
        if not item.is_file():
            continue
        if any(fnmatch.fnmatch(item.name, pat) for pat in patterns):
            shutil.copy2(item, dst_dir / item.name)
            count += 1
    return count


def _extract_vendor_img(vendor_img: Path, stage_root: Path, work_dir: Path, log: LogFn) -> None:
    """Extract all Pixel 5 hardware firmware, VoLTE MCFG, Hexagon sensors/ACDB/ADSP from vendor.img."""
    raw_vendor = vendor_img
    if is_sparse(vendor_img):
        raw_vendor = work_dir / "pixel-extract" / "vendor.raw.img"
        if not raw_vendor.is_file():
            log(f"  un-sparsing {vendor_img.name} -> {raw_vendor.name}...")
            sparse_to_raw(vendor_img, raw_vendor)

    dump_root = work_dir / "pixel-extract" / "vendor-dump"
    fw_dump = dump_root / "firmware"
    if not (fw_dump / "a650_gmu.bin").is_file():
        log("  extracting /firmware, /etc/sensors, /etc/acdbdata, /dsp/adsp, /rfs/.../mbn from vendor.img...")
        _debugfs_rdump(raw_vendor, "/firmware", dump_root, log)
        _debugfs_rdump(raw_vendor, "/etc/sensors", dump_root / "etc", log)
        _debugfs_rdump(raw_vendor, "/etc/acdbdata", dump_root / "etc", log)
        _debugfs_rdump(raw_vendor, "/dsp/adsp", dump_root / "dsp", log)
        _debugfs_rdump(raw_vendor, "/rfs/msm/mpss/readonly/vendor/mbn/mcfg_sw", dump_root / "mbn", log)

    # 1. Boot ADT GPU firmware (gpufw/) + rootfs fw/
    n_gpu = _copy_matching(fw_dump, stage_root / "gpufw", ("a650_gmu.bin", "a650_sqe.fw", "a620_zap.*"))
    _copy_matching(fw_dump, stage_root / "fw", ("a650_gmu.bin", "a650_sqe.fw", "a620_zap.*"))

    # 2. ADSP, Speaker Amps, Bluetooth, Camera ICP
    n_adsp = _copy_matching(
        fw_dump,
        stage_root / "fw",
        (
            "adsp.mdt",
            "adsp.b[0-9][0-9]",
            "adspr.jsn",
            "adsps.jsn",
            "adspua.jsn",
            "crbtfw*.tlv",
            "crnv*.bin",
            "CAMERA_ICP.elf",
            "*cs35l41*.wmfw",
            "*cs35l41*.bin",
        ),
    )

    # 3. WLAN firmware (vendor copy of wlanmdsp.mbn, modemuw.jsn, bdwlan*redfin.bin -> fw/modem/)
    n_wlan = _copy_matching(
        fw_dump,
        stage_root / "fw" / "modem",
        ("wlanmdsp.mbn", "modemuw.jsn", "bdwlan*redfin.bin"),
    )

    # 4. IPA firmware -> fw/ipa/
    n_ipa = _copy_matching(fw_dump, stage_root / "fw" / "ipa", ("ipa_fws.*",))

    # 5. Venus video firmware -> fw/venus/
    n_venus = _copy_matching(fw_dump, stage_root / "fw" / "venus", ("venus.mdt", "venus.b[0-9][0-9]"))

    # 6. Touch ID FPC TrustZone TA -> fpc/ta/
    n_fpc = _copy_matching(fw_dump, stage_root / "fpc" / "ta", ("fpctzappfingerprint.*",))

    # 7. VoLTE carrier profiles (mcfg_sw) -> fw/mbn/mcfg_sw/
    mbn_src = dump_root / "mbn" / "mcfg_sw"
    if mbn_src.is_dir():
        shutil.copytree(mbn_src, stage_root / "fw" / "mbn" / "mcfg_sw", dirs_exist_ok=True)

    # 8. Hexagon sensors, ACDB audio calibration, and ADSP shared libraries
    for src_sub, dst_sub in (
        (dump_root / "etc" / "sensors", stage_root / "hexagon" / "vendor" / "etc" / "sensors"),
        (dump_root / "etc" / "acdbdata", stage_root / "hexagon" / "vendor" / "etc" / "acdbdata"),
        (dump_root / "dsp" / "adsp", stage_root / "hexagon" / "usr" / "lib" / "qcom" / "adsp"),
    ):
        if src_sub.is_dir():
            shutil.copytree(src_sub, dst_sub, dirs_exist_ok=True)

    log(
        f"  vendor.img staged: gpu={n_gpu}, adsp/bt/spk/icp={n_adsp}, wlan={n_wlan}, "
        f"ipa={n_ipa}, venus={n_venus}, fpc_ta={n_fpc}"
    )


def _extract_radio_img(radio_img: Path, stage_root: Path, work_dir: Path, log: LogFn) -> None:
    """Extract Pixel 5 modem.mdt/.bNN, modemr.jsn, and 59 RFC modules from radio-redfin-*.img."""
    mcopy = find_executable(("mcopy",))
    mdir = find_executable(("mdir",))
    if not mcopy or not mdir:
        raise InstallerError("Missing 'mtools' (mcopy/mdir) required to read Pixel 5 radio.img rootlessly.")

    modem_fat = work_dir / "pixel-extract" / "modem.fat"
    if not modem_fat.is_file():
        log(f"  unpacking FBPK modem partition from {radio_img.name}...")
        extract_fbpk_entry(radio_img, modem_fat, entry_name="modem")

    modem_dst = stage_root / "fw" / "modem"
    modem_dst.mkdir(parents=True, exist_ok=True)

    # Extract ::/image/* (modem.mdt, modem.bNN, modemr.jsn — never overwrite vendor wlanmdsp/bdwlan!)
    with tempfile.TemporaryDirectory(prefix="ios27-radio-") as td:
        tmp = Path(td)
        _run([mcopy, "-n", "-i", str(modem_fat), "::/image/*", str(tmp)], log, check=False)
        n_modem = _copy_matching(tmp, modem_dst, ("modem.mdt", "modem.b[0-9][0-9]", "modemr.jsn"))
        # Copy wlanmdsp/modemuw/bdwlan ONLY if vendor didn't already provide them
        for fn in ("wlanmdsp.mbn", "modemuw.jsn", "bdwlan-redfin.bin", "bdwlan-u-redfin.bin"):
            if (tmp / fn).is_file() and not (modem_dst / fn).is_file():
                shutil.copy2(tmp / fn, modem_dst / fn)

        rfc_tmp = tmp / "rfc"
        rfc_tmp.mkdir()
        _run([mcopy, "-n", "-i", str(modem_fat), "::/image/modem_pr/so/*.mbn", str(rfc_tmp)], log, check=False)
        n_rfc = 0
        for f in rfc_tmp.iterdir():
            if f.is_file() and f.suffix.lower() == ".mbn":
                # tftp.c serves /readonly/firmware/image/modem_pr/so/NAME flat lowercased in /var/local/fw/modem/
                shutil.copy2(f, modem_dst / f.name.lower())
                n_rfc += 1
    log(f"  radio.img staged: modem={n_modem} files, RFC modules={n_rfc} .mbn files")


def _merge_fw_directory(src: Path, stage_root: Path, log: LogFn) -> None:
    """Merge a pre-extracted firmware directory (fw-redfin/ or structured bundle) into stage_root."""
    log(f"  merging pre-extracted firmware folder: {src}")
    fw_dst = stage_root / "fw"
    fw_dst.mkdir(parents=True, exist_ok=True)

    # Support both flat fw-redfin/ layout and structured {fw/, gpufw/, hexagon/, fpc/} layout
    if (src / "fw").is_dir():
        shutil.copytree(src / "fw", fw_dst, dirs_exist_ok=True)
    if (src / "gpufw").is_dir():
        shutil.copytree(src / "gpufw", stage_root / "gpufw", dirs_exist_ok=True)
    if (src / "hexagon").is_dir():
        shutil.copytree(src / "hexagon", stage_root / "hexagon", dirs_exist_ok=True)
    if (src / "fpc").is_dir():
        shutil.copytree(src / "fpc", stage_root / "fpc", dirs_exist_ok=True)

    # Flat fw-redfin/ files at top level
    _copy_matching(src, stage_root / "gpufw", ("a650_gmu.bin", "a650_sqe.fw", "a620_zap.*"))
    _copy_matching(
        src,
        fw_dst,
        (
            "a650_*",
            "a620_*",
            "adsp.*",
            "adsp*.jsn",
            "crbtfw*",
            "crnv*",
            "CAMERA_ICP.elf",
            "*cs35l41*",
        ),
    )
    for sub in ("modem", "ipa", "venus", "mbn", "rmtfs"):
        if (src / sub).is_dir():
            shutil.copytree(src / sub, fw_dst / sub, dirs_exist_ok=True)
    if (src / "fpc" / "ta").is_dir():
        shutil.copytree(src / "fpc" / "ta", stage_root / "fpc" / "ta", dirs_exist_ok=True)
    elif any(src.glob("fpctzappfingerprint.*")):
        _copy_matching(src, stage_root / "fpc" / "ta", ("fpctzappfingerprint.*",))


def _merge_device_unique(artifacts: list[dict], stage_root: Path, work_dir: Path, log: LogFn) -> None:
    """Merge per-device unique files (rmtfs EFS, persist/sensors, persist/data, soc0, speaker cal)."""
    if not artifacts:
        return
    log("Merging per-device Pixel 5 calibration & modem EFS files...")
    rmtfs_dst = stage_root / "fw" / "rmtfs"
    rmtfs_dst.mkdir(parents=True, exist_ok=True)

    for art in artifacts:
        p = Path(art["path"])
        kind = art["kind"]
        if kind == "rmtfs_img":
            shutil.copy2(p, rmtfs_dst / p.name.lower())
        elif kind == "device_backup_tar":
            unpacked = work_dir / "pixel-extract" / ("dev-" + p.stem)
            unpacked.mkdir(parents=True, exist_ok=True)
            with tarfile.open(p, "r:*") as tf:
                safe_members = [m for m in tf.getmembers() if not m.name.startswith("/") and ".." not in Path(m.name).parts]
                tf.extractall(unpacked, members=safe_members)
            _merge_device_backup_dir(unpacked, stage_root, log)
        elif kind == "device_backup_dir":
            _merge_device_backup_dir(p, stage_root, log)


def _merge_device_backup_dir(src: Path, stage_root: Path, log: LogFn) -> None:
    rmtfs_dst = stage_root / "fw" / "rmtfs"
    rmtfs_dst.mkdir(parents=True, exist_ok=True)

    # rmtfs images
    for cand_dir in (src / "rmtfs", src / "fw" / "rmtfs", src):
        if cand_dir.is_dir():
            for fn in ("modemst1.img", "modemst2.img", "fsg.img", "fsc.img"):
                if (cand_dir / fn).is_file():
                    shutil.copy2(cand_dir / fn, rmtfs_dst / fn)

    # persist/sensors -> hexagon/persist/sensors
    for cand in (src / "hexagon" / "persist" / "sensors", src / "persist" / "sensors", src / "sensors"):
        if cand.is_dir():
            shutil.copytree(cand, stage_root / "hexagon" / "persist" / "sensors", dirs_exist_ok=True)
            break

    # persist/data -> tz/persist/data (QSEE listener for Touch ID/Keymaster)
    for cand in (src / "tz" / "persist" / "data", src / "persist" / "data"):
        if cand.is_dir():
            shutil.copytree(cand, stage_root / "tz" / "persist" / "data", dirs_exist_ok=True)
            break

    # sys/devices/soc0 -> hexagon/sys/devices/soc0
    for cand in (src / "hexagon" / "sys" / "devices" / "soc0", src / "sys" / "devices" / "soc0", src / "soc0"):
        if cand.is_dir():
            shutil.copytree(cand, stage_root / "hexagon" / "sys" / "devices" / "soc0", dirs_exist_ok=True)
            break

    # Optional CS35L41 speaker calibration
    for cand in (src / "cs35l41-audio.cal", src / "fw" / "cs35l41-audio.cal"):
        if cand.is_file():
            (stage_root / "fw").mkdir(parents=True, exist_ok=True)
            shutil.copy2(cand, stage_root / "fw" / "cs35l41-audio.cal")
            break


def extract_pixel_firmware(
    factory_artifacts: list[dict],
    device_artifacts: list[dict],
    work_dir: Path,
    log: LogFn,
) -> Path:
    """Extract and organize all Pixel 5 firmware & calibration into work_dir/firmware-stage/.

    Stage layout:
      gpufw/        -> embedded into boot ADT (--gpufw)
      fw/           -> installed at /private/var/local/fw/
      hexagon/      -> installed at /private/var/local/hexagon/
      fpc/ta/       -> installed at /private/var/local/fpc/ta/
      tz/persist/   -> installed at /private/var/local/tz/persist/
    """
    stage = work_dir / "firmware-stage"
    stage.mkdir(parents=True, exist_ok=True)
    px_work = work_dir / "pixel-extract"
    px_work.mkdir(parents=True, exist_ok=True)

    # 1. Factory ZIP (highest priority all-in-one source)
    fzip = next((a for a in factory_artifacts if a["kind"] == "factory_zip"), None)
    if fzip:
        zp = Path(fzip["path"])
        log(f"Extracting Pixel 5 firmware from Google factory image: {zp.name}")
        with zipfile.ZipFile(zp, "r") as zf:
            radio_member = fzip["details"]["radio_entry"]
            img_zip_member = fzip["details"]["image_zip_entry"]
            radio_img = _extract_zip_member(zf, radio_member, px_work / Path(radio_member).name, log)
            inner_zip = _extract_zip_member(zf, img_zip_member, px_work / Path(img_zip_member).name, log)
        with zipfile.ZipFile(inner_zip, "r") as z2:
            vendor_img = _extract_zip_member(z2, "vendor.img", px_work / "vendor.img", log)
        _extract_vendor_img(vendor_img, stage, work_dir, log)
        _extract_radio_img(radio_img, stage, work_dir, log)

    # 2. Inner image-redfin-*.zip
    for a in factory_artifacts:
        if a["kind"] == "image_zip" and not fzip:
            with zipfile.ZipFile(a["path"], "r") as z2:
                vendor_img = _extract_zip_member(z2, "vendor.img", px_work / "vendor.img", log)
            _extract_vendor_img(vendor_img, stage, work_dir, log)

    # 3. Standalone vendor.img / radio.img
    for a in factory_artifacts:
        if a["kind"] == "vendor_img" and not fzip:
            _extract_vendor_img(Path(a["path"]), stage, work_dir, log)
        elif a["kind"] == "radio_img" and not fzip:
            _extract_radio_img(Path(a["path"]), stage, work_dir, log)

    # 4. Pre-extracted firmware dirs / tars (merged on top so user overrides win)
    for a in factory_artifacts:
        if a["kind"] == "fw_tar":
            unpacked = px_work / ("fw-" + Path(a["path"]).stem)
            unpacked.mkdir(parents=True, exist_ok=True)
            with tarfile.open(a["path"], "r:*") as tf:
                safe_members = [m for m in tf.getmembers() if not m.name.startswith("/") and ".." not in Path(m.name).parts]
                tf.extractall(unpacked, members=safe_members)
            _merge_fw_directory(unpacked, stage, log)
        elif a["kind"] == "fw_dir":
            _merge_fw_directory(Path(a["path"]), stage, log)

    # 5. Per-device unique files (rmtfs, persist, soc0)
    _merge_device_unique(device_artifacts, stage, work_dir, log)

    # Verify minimum required GPU boot firmware is present
    missing_gpu = [f for f in GPU_BOOT_FW_FILES if not (stage / "gpufw" / f).is_file()]
    if missing_gpu:
        raise InstallerError(
            f"Missing required Pixel 5 Adreno 620 boot firmware files: {', '.join(missing_gpu)}. "
            "Supply a Google Pixel 5 factory image ZIP, vendor.img, or pull firmware from your Pixel 5."
        )

    # Immediately remove ~3.5 GiB of temporary extracted factory archives/images once staged
    shutil.rmtree(px_work, ignore_errors=True)
    log("  cleaned temporary pixel-extract workspace (~3.5 GiB freed)")

    return stage
