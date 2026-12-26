"""Smart input scanner and classifier for user-supplied proprietary and OSS files.

Inspects arbitrary files and directories (via headers, ZIP central directories,
BuildManifest.plist, FBPK headers, ext4 superblocks, and OSS manifests) without
decompressing multi-gigabyte archives just to classify them.
"""

from __future__ import annotations

import json
import os
import plistlib
import shutil
import tarfile
import zipfile
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any

from . import REPO_ROOT, default_pf27_dir
from .catalog import (
    INPUT_SLOTS,
    IOS_BUILD,
    IOS_PRODUCT_MAIN,
    IOS_PRODUCT_TOUCHID,
    MAIN_IPSW_DEFAULTS,
    check_host_tools,
)
from .sparse import is_fbpk, is_sparse, parse_fbpk

SSH_KEY_PREFIXES = (
    "ssh-ed25519 ",
    "ssh-rsa ",
    "ecdsa-sha2-nistp256 ",
    "ecdsa-sha2-nistp384 ",
    "ecdsa-sha2-nistp521 ",
    "sk-ssh-ed25519@openssh.com ",
    "sk-ecdsa-sha2-nistp256@openssh.com ",
)


@dataclass
class DetectedArtifact:
    slot: str
    kind: str  # e.g. "ipsw", "ipsw_dir", "factory_zip", "vendor_img", "radio_img", "fw_dir", "oss_pack", "oss_local", ...
    path: str
    size_bytes: int = 0
    details: dict[str, Any] = field(default_factory=dict)

    def to_dict(self) -> dict[str, Any]:
        return {
            "slot": self.slot,
            "kind": self.kind,
            "path": self.path,
            "size_bytes": self.size_bytes,
            "details": self.details,
        }


def inspect_ipsw_zip(path: Path) -> DetectedArtifact | None:
    """Inspect an .ipsw ZIP via BuildManifest.plist without extracting it."""
    if not zipfile.is_zipfile(path):
        return None
    try:
        with zipfile.ZipFile(path, "r") as zf:
            names = set(zf.namelist())
            if "BuildManifest.plist" not in names:
                return None
            bm = plistlib.loads(zf.read("BuildManifest.plist"))
    except Exception:
        return None

    version = str(bm.get("ProductVersion", ""))
    build = str(bm.get("ProductBuildVersion", ""))
    products = [str(p) for p in bm.get("SupportedProductTypes", [])]

    details: dict[str, Any] = {
        "product_version": version,
        "build": build,
        "products": products,
        "build_match": build == IOS_BUILD,
    }

    # Parse manifest paths for the matching identity
    def _manifest_paths(want_class: str) -> dict[str, str]:
        for bi in bm.get("BuildIdentities", []):
            dc = str(bi.get("Info", {}).get("DeviceClass", "")).lower()
            if dc == want_class:
                m = bi.get("Manifest", {})
                out = {}
                for k in ("OS", "Cryptex1,SystemOS", "Cryptex1,AppOS", "DeviceTree"):
                    p = m.get(k, {}).get("Info", {}).get("Path")
                    if p:
                        out[k] = p
                return out
        return {}

    if IOS_PRODUCT_MAIN in products:
        details["manifest_paths"] = _manifest_paths("d421ap")
        return DetectedArtifact(
            slot="ipsw_main",
            kind="ipsw",
            path=str(path),
            size_bytes=path.stat().st_size,
            details=details,
        )
    if IOS_PRODUCT_TOUCHID in products or "iPhone19,4" in products:
        dc = "d49ap" if IOS_PRODUCT_TOUCHID in products else ""
        details["manifest_paths"] = _manifest_paths(dc) if dc else {}
        return DetectedArtifact(
            slot="ipsw_touchid",
            kind="ipsw",
            path=str(path),
            size_bytes=path.stat().st_size,
            details=details,
        )
    return DetectedArtifact(
        slot="unrecognized",
        kind="wrong_ipsw",
        path=str(path),
        size_bytes=path.stat().st_size,
        details={
            **details,
            "reason": (
                f"IPSW is for {products} (iOS {version} {build}); expected "
                f"{IOS_PRODUCT_MAIN} ({IOS_BUILD}) or optional Touch ID {IOS_PRODUCT_TOUCHID} ({IOS_BUILD})."
            ),
        },
    )


def inspect_zip_file(path: Path) -> DetectedArtifact | None:
    """Classify a .zip file (Pixel 5 factory image, inner image zip, OSS pack, or IPSW)."""
    if path.suffix.lower() == ".ipsw":
        return inspect_ipsw_zip(path)
    if not zipfile.is_zipfile(path):
        return None
    try:
        with zipfile.ZipFile(path, "r") as zf:
            names = zf.namelist()
    except Exception:
        return None

    name_set = set(names)
    if "BuildManifest.plist" in name_set:
        return inspect_ipsw_zip(path)

    # OSS pack zip?
    for n in names:
        if n == "ios27-oss-manifest.json" or n.endswith("/ios27-oss-manifest.json"):
            try:
                with zipfile.ZipFile(path, "r") as zf:
                    manifest = json.loads(zf.read(n).decode("utf-8"))
                return DetectedArtifact(
                    slot="oss_bundle",
                    kind="oss_zip",
                    path=str(path),
                    size_bytes=path.stat().st_size,
                    details={
                        "version": manifest.get("version", ""),
                        "git_sha": manifest.get("git_sha", ""),
                        "components": sorted(manifest.get("files", {}).keys()),
                    },
                )
            except Exception:
                pass

    # Google Pixel 5 factory image zip?
    has_radio = any("radio-redfin-" in n.lower() and n.lower().endswith(".img") for n in names)
    has_inner_img_zip = any("image-redfin-" in n.lower() and n.lower().endswith(".zip") for n in names)
    if has_radio and has_inner_img_zip:
        radio_entry = next(n for n in names if "radio-redfin-" in n.lower() and n.lower().endswith(".img"))
        inner_entry = next(n for n in names if "image-redfin-" in n.lower() and n.lower().endswith(".zip"))
        return DetectedArtifact(
            slot="pixel_factory",
            kind="factory_zip",
            path=str(path),
            size_bytes=path.stat().st_size,
            details={"radio_entry": radio_entry, "image_zip_entry": inner_entry},
        )

    # Inner image-redfin-*.zip?
    if "vendor.img" in name_set and "android-info.txt" in name_set:
        return DetectedArtifact(
            slot="pixel_factory",
            kind="image_zip",
            path=str(path),
            size_bytes=path.stat().st_size,
            details={"contains_vendor_img": True},
        )

    return None


def inspect_tar_file(path: Path) -> DetectedArtifact | None:
    """Classify a .tar / .tar.gz / .tgz / .tar.xz archive (OSS pack or device backup)."""
    try:
        with tarfile.open(path, "r:*") as tf:
            members = tf.getnames()
            for m in members[:50]:
                clean = m.lstrip("./")
                if clean == "ios27-oss-manifest.json" or clean.endswith("/ios27-oss-manifest.json"):
                    mf = tf.extractfile(m)
                    manifest = json.loads(mf.read().decode("utf-8")) if mf else {}
                    return DetectedArtifact(
                        slot="oss_bundle",
                        kind="oss_tar",
                        path=str(path),
                        size_bytes=path.stat().st_size,
                        details={
                            "version": manifest.get("version", ""),
                            "git_sha": manifest.get("git_sha", ""),
                            "components": sorted(manifest.get("files", {}).keys()),
                        },
                    )
    except Exception:
        return None

    lower_members = [m.lower().lstrip("./") for m in members]
    has_rmtfs = any("modemst1.img" in m for m in lower_members)
    has_persist = any("persist/sensors" in m or "als.csv" in m for m in lower_members)
    if has_rmtfs or has_persist:
        return DetectedArtifact(
            slot="pixel_device_unique",
            kind="device_backup_tar",
            path=str(path),
            size_bytes=path.stat().st_size,
            details={"has_rmtfs": has_rmtfs, "has_persist": has_persist, "entries": len(members)},
        )

    has_fw = any("a650_gmu.bin" in m or "adsp.mdt" in m or "modem.mdt" in m for m in lower_members)
    if has_fw:
        return DetectedArtifact(
            slot="pixel_factory",
            kind="fw_tar",
            path=str(path),
            size_bytes=path.stat().st_size,
            details={"entries": len(members)},
        )
    return None


def _is_ext4_image(path: Path) -> bool:
    try:
        with open(path, "rb") as f:
            f.seek(1024 + 56)
            return f.read(2) == b"\x53\xef"
    except OSError:
        return False


def _is_android_boot_image(path: Path) -> bool:
    try:
        with open(path, "rb") as f:
            return f.read(8) == b"ANDROID!"
    except OSError:
        return False


def inspect_file(path: Path) -> DetectedArtifact | None:
    """Classify a single file."""
    if not path.is_file():
        return None
    name = path.name
    lname = name.lower()

    if lname.endswith((".ipsw", ".zip")):
        return inspect_zip_file(path)

    if lname.endswith((".tar", ".tar.gz", ".tgz", ".tar.xz", ".txz")):
        return inspect_tar_file(path)

    if lname.endswith(".pub") and path.stat().st_size < 65536:
        try:
            txt = path.read_text(encoding="utf-8", errors="replace").strip()
            first = next((ln.strip() for ln in txt.splitlines() if ln.strip() and not ln.startswith("#")), "")
            if first.startswith(SSH_KEY_PREFIXES):
                parts = first.split()
                return DetectedArtifact(
                    slot="ssh_pubkey",
                    kind="ssh_pub",
                    path=str(path),
                    size_bytes=path.stat().st_size,
                    details={"key_type": parts[0], "comment": parts[2] if len(parts) > 2 else ""},
                )
        except OSError:
            pass

    if lname == "libbkdm1.dylib":
        return DetectedArtifact(
            slot="ipsw_touchid",
            kind="relinked_bkdm1",
            path=str(path),
            size_bytes=path.stat().st_size,
            details={"file": name},
        )

    if lname in ("com.apple.biometrickitd.mesa.plist", "biometrickitd.mesa.plist"):
        return DetectedArtifact(
            slot="ipsw_touchid",
            kind="mesa_plist",
            path=str(path),
            size_bytes=path.stat().st_size,
            details={"file": name},
        )

    if lname.endswith(".img"):
        if "twrp" in lname and _is_android_boot_image(path):
            return DetectedArtifact(
                slot="twrp_img",
                kind="twrp_boot_img",
                path=str(path),
                size_bytes=path.stat().st_size,
                details={"redfin_named": "redfin" in lname},
            )
        if is_fbpk(path):
            try:
                ver_str, entries = parse_fbpk(path)
                if any(e.name == "modem" for e in entries):
                    return DetectedArtifact(
                        slot="pixel_factory",
                        kind="radio_img",
                        path=str(path),
                        size_bytes=path.stat().st_size,
                        details={"fbpk_version": ver_str, "entries": [e.name for e in entries]},
                    )
            except Exception:
                pass
        if "vendor" in lname and (_is_ext4_image(path) or is_sparse(path)):
            return DetectedArtifact(
                slot="pixel_factory",
                kind="vendor_img",
                path=str(path),
                size_bytes=path.stat().st_size,
                details={"sparse": is_sparse(path), "ext4": _is_ext4_image(path)},
            )
        if lname in ("modemst1.img", "modemst2.img", "fsg.img", "fsc.img"):
            return DetectedArtifact(
                slot="pixel_device_unique",
                kind="rmtfs_img",
                path=str(path),
                size_bytes=path.stat().st_size,
                details={"partition": path.stem},
            )

    if lname in ("d421ap.adt", "devicetree.d421ap.adt", "devicetree.d421ap.im4p"):
        return DetectedArtifact(
            slot="ipsw_main",
            kind="devicetree",
            path=str(path),
            size_bytes=path.stat().st_size,
            details={"file": name},
        )

    return None


def inspect_directory(dir_path: Path) -> list[DetectedArtifact]:
    """Inspect a directory for unpacked IPSWs, firmware trees, device backups, or OSS packs."""
    found: list[DetectedArtifact] = []
    if not dir_path.is_dir():
        return found

    # Check if this directory itself is an OSS bundle directory
    oss_mf = dir_path / "ios27-oss-manifest.json"
    if oss_mf.is_file():
        try:
            manifest = json.loads(oss_mf.read_text(encoding="utf-8"))
            found.append(
                DetectedArtifact(
                    slot="oss_bundle",
                    kind="oss_dir",
                    path=str(dir_path),
                    details={
                        "version": manifest.get("version", ""),
                        "git_sha": manifest.get("git_sha", ""),
                        "components": sorted(manifest.get("files", {}).keys()),
                    },
                )
            )
            return found
        except Exception:
            pass

    # Check if this directory is an unpacked iOS 27.3 24C69 IPSW directory
    has_os = (dir_path / MAIN_IPSW_DEFAULTS["os_dmg"]).is_file() or (dir_path / MAIN_IPSW_DEFAULTS["os_aea"]).is_file()
    has_sys = (dir_path / MAIN_IPSW_DEFAULTS["sysos_dmg"]).is_file() or (
        dir_path / MAIN_IPSW_DEFAULTS["sysos_aea"]
    ).is_file()
    has_app = (dir_path / MAIN_IPSW_DEFAULTS["appos_dmg"]).is_file()
    if has_os and has_sys and has_app:
        dt_candidates = [
            dir_path / "d421ap.adt",
            dir_path / "DeviceTree.d421ap.adt",
            dir_path / "DeviceTree.d421ap.im4p",
            dir_path / "Firmware" / "all_flash" / "DeviceTree.d421ap.im4p",
        ]
        dt = next((str(c) for c in dt_candidates if c.is_file()), None)
        found.append(
            DetectedArtifact(
                slot="ipsw_main",
                kind="ipsw_dir",
                path=str(dir_path),
                details={
                    "decrypted": (dir_path / MAIN_IPSW_DEFAULTS["os_dmg"]).is_file()
                    and (dir_path / MAIN_IPSW_DEFAULTS["sysos_dmg"]).is_file(),
                    "devicetree": dt,
                },
            )
        )

    # Check if directory is a pre-extracted Pixel 5 firmware folder
    fw_markers = [
        dir_path / "a650_gmu.bin",
        dir_path / "fw" / "adsp.mdt",
        dir_path / "adsp.mdt",
        dir_path / "gpufw" / "a650_gmu.bin",
        dir_path / "modem" / "modem.mdt",
    ]
    if any(m.is_file() for m in fw_markers):
        found.append(
            DetectedArtifact(
                slot="pixel_factory",
                kind="fw_dir",
                path=str(dir_path),
                details={
                    "has_gpu": (dir_path / "a650_gmu.bin").is_file() or (dir_path / "gpufw" / "a650_gmu.bin").is_file(),
                    "has_adsp": (dir_path / "adsp.mdt").is_file() or (dir_path / "fw" / "adsp.mdt").is_file(),
                    "has_modem": (dir_path / "modem" / "modem.mdt").is_file()
                    or (dir_path / "fw" / "modem" / "modem.mdt").is_file(),
                    "has_hexagon": (dir_path / "hexagon").is_dir() or (dir_path / "vendor" / "etc" / "sensors").is_dir(),
                },
            )
        )

    # Check if directory holds per-device calibration / rmtfs backup
    rmtfs_dir = dir_path / "rmtfs" if (dir_path / "rmtfs").is_dir() else dir_path
    rmtfs_present = [
        n for n in ("modemst1.img", "modemst2.img", "fsg.img", "fsc.img") if (rmtfs_dir / n).is_file()
    ]
    persist_present = (
        (dir_path / "persist" / "sensors").is_dir()
        or (dir_path / "hexagon" / "persist" / "sensors").is_dir()
        or (dir_path / "sensors" / "als.csv").is_file()
    )
    if rmtfs_present or persist_present:
        found.append(
            DetectedArtifact(
                slot="pixel_device_unique",
                kind="device_backup_dir",
                path=str(dir_path),
                details={
                    "rmtfs_files": rmtfs_present,
                    "has_persist_sensors": persist_present,
                    "has_soc0": (dir_path / "sys" / "devices" / "soc0").is_dir()
                    or (dir_path / "hexagon" / "sys" / "devices" / "soc0").is_dir()
                    or (dir_path / "soc0").is_dir(),
                },
            )
        )

    return found


def detect_local_oss_checkout(repo_root: Path = REPO_ROOT, pf27_dir: Path | None = None) -> DetectedArtifact | None:
    """Detect whether this machine already has a local ios27-redfin repo + built OSS artifacts."""
    from .oss_pack import discover_local_oss_sources

    pf = pf27_dir or default_pf27_dir()
    info = discover_local_oss_sources(repo_root=repo_root, pf27_dir=pf)
    if not info["ready"]:
        return None
    return DetectedArtifact(
        slot="oss_bundle",
        kind="oss_local",
        path=str(pf),
        details=info,
    )


def scan_inputs(
    input_dir: Path | None = None,
    extra_paths: list[Path] | None = None,
    repo_root: Path = REPO_ROOT,
    pf27_dir: Path | None = None,
    work_dir: Path | None = None,
) -> dict[str, Any]:
    """Scan an inputs directory + optional extra paths + local OSS/SSH/TWRP auto-discovery.

    Returns a complete JSON-serializable report for both the CLI and Web UI.
    """
    artifacts: list[DetectedArtifact] = []
    seen_paths: set[str] = set()

    def _add(art: DetectedArtifact | None) -> None:
        if art is None:
            return
        key = f"{art.slot}:{art.kind}:{os.path.realpath(art.path)}"
        if key not in seen_paths:
            seen_paths.add(key)
            artifacts.append(art)

    roots: list[Path] = []
    if input_dir and input_dir.exists():
        roots.append(input_dir)
    if extra_paths:
        roots.extend([p for p in extra_paths if p.exists()])

    for root in roots:
        if root.is_file():
            _add(inspect_file(root))
            continue
        for a in inspect_directory(root):
            _add(a)
        # Walk up to depth 3 to keep scans fast even with large unpacked directories
        base_depth = len(root.resolve().parts)
        for dp, dns, fns in os.walk(root):
            cur = Path(dp)
            depth = len(cur.resolve().parts) - base_depth
            # Skip huge unpacked OS/DSC trees if present inside inputs
            dns[:] = [
                d
                for d in dns
                if not d.startswith(".")
                and d not in ("System", "usr", "Library", "Applications", "private", "dsc-out", "dsc-stripped")
            ]
            if depth > 0:
                for a in inspect_directory(cur):
                    _add(a)
            for fn in sorted(fns):
                if fn.startswith("."):
                    continue
                _add(inspect_file(cur / fn))
            if depth >= 3:
                dns[:] = []

    # Auto-detect local open-source build if user didn't drop an OSS bundle
    if not any(a.slot == "oss_bundle" for a in artifacts):
        _add(detect_local_oss_checkout(repo_root=repo_root, pf27_dir=pf27_dir))

    # Auto-detect SSH pubkey from ~/.ssh if none provided
    if not any(a.slot == "ssh_pubkey" for a in artifacts):
        ssh_dir = Path.home() / ".ssh"
        for cand in ("id_ed25519.pub", "id_rsa.pub", "redfin-claude.pub"):
            p = ssh_dir / cand
            if p.is_file():
                art = inspect_file(p)
                if art:
                    art.details["auto_detected"] = True
                    _add(art)
                    break

    # Auto-detect TWRP image in PF27 if none provided
    if not any(a.slot == "twrp_img" for a in artifacts):
        pf = pf27_dir or default_pf27_dir()
        if pf.is_dir():
            for cand in sorted(pf.glob("twrp*redfin*.img")):
                art = inspect_file(cand)
                if art:
                    art.details["auto_detected"] = True
                    _add(art)
                    break

    # Organize by slot and evaluate readiness
    by_slot: dict[str, list[DetectedArtifact]] = {s.id: [] for s in INPUT_SLOTS}
    unrecognized: list[DetectedArtifact] = []
    for a in artifacts:
        if a.slot in by_slot:
            by_slot[a.slot].append(a)
        else:
            unrecognized.append(a)

    slots_out: list[dict[str, Any]] = []
    required_missing: list[str] = []
    warnings: list[str] = []

    for spec in INPUT_SLOTS:
        items = by_slot[spec.id]
        status = "missing"
        note = ""
        if items:
            if spec.id == "ipsw_main":
                ipsw = next((x for x in items if x.kind == "ipsw"), None)
                ipsw_dir = next((x for x in items if x.kind == "ipsw_dir"), None)
                if ipsw:
                    if ipsw.details.get("build_match"):
                        status = "ready"
                        note = f"Verified {IOS_PRODUCT_MAIN} iOS {ipsw.details.get('product_version')} ({IOS_BUILD})"
                    else:
                        status = "warning"
                        note = f"Build is {ipsw.details.get('build')}, expected {IOS_BUILD}"
                        warnings.append(f"Main IPSW build mismatch: {note}")
                elif ipsw_dir:
                    if ipsw_dir.details.get("devicetree") or any(x.kind == "devicetree" for x in items):
                        status = "ready"
                        note = "Unpacked 24C69 DMGs + DeviceTree found"
                    else:
                        status = "partial"
                        note = "Unpacked DMGs found, missing d421ap.adt / DeviceTree.d421ap.im4p"
                else:
                    status = "partial"
                    note = "Found DeviceTree only; still need the iPhone12,3 24C69 IPSW or 3 DMGs"
            elif spec.id == "pixel_factory":
                kinds = {x.kind for x in items}
                if "factory_zip" in kinds or "fw_dir" in kinds or "fw_tar" in kinds:
                    status = "ready"
                    note = "Complete Pixel 5 vendor + modem firmware source ready"
                elif ("vendor_img" in kinds or "image_zip" in kinds) and "radio_img" in kinds:
                    status = "ready"
                    note = "Pixel 5 vendor.img + radio.img ready"
                elif "vendor_img" in kinds or "image_zip" in kinds:
                    status = "partial"
                    note = "Found vendor.img (GPU/ADSP/Wi-Fi/BT/IPA/Venus); add radio-redfin-*.img for Cellular modem"
                    warnings.append("Pixel 5 radio-redfin-*.img missing: cellular modem firmware will be skipped.")
                elif "radio_img" in kinds:
                    status = "partial"
                    note = "Found radio.img only; still need Pixel 5 factory zip or vendor.img for GPU/ADSP/Wi-Fi"
            elif spec.id == "ipsw_touchid":
                kinds = {x.kind for x in items}
                if "ipsw" in kinds or ("relinked_bkdm1" in kinds and "mesa_plist" in kinds):
                    status = "ready"
                    note = "Touch ID enabled (libBKDM1 + biometrickitd.mesa)"
                else:
                    status = "partial"
                    note = "Need both libBKDM1.dylib and com.apple.biometrickitd.mesa.plist (or full iPhone14,6 IPSW)"
            elif spec.id == "pixel_device_unique":
                has_rmtfs = any(
                    x.kind == "rmtfs_img"
                    or x.details.get("has_rmtfs")
                    or len(x.details.get("rmtfs_files", [])) == 4
                    for x in items
                )
                has_persist = any(x.details.get("has_persist_sensors") or x.details.get("has_persist") for x in items)
                if has_rmtfs and has_persist:
                    status = "ready"
                    note = "Modem EFS (rmtfs) + /persist sensor calibration ready"
                else:
                    status = "partial"
                    parts = []
                    if has_rmtfs:
                        parts.append("Modem EFS")
                    if has_persist:
                        parts.append("/persist sensors")
                    note = f"Partial device pull ({', '.join(parts) or 'some files'})"
            else:
                status = "ready"
                if spec.id == "oss_bundle":
                    k = items[0].kind
                    note = (
                        "Using local ios27-redfin build artifacts"
                        if k == "oss_local"
                        else f"Using prebuilt open-source pack ({items[0].details.get('git_sha', 'verified')})"
                    )
                elif spec.id == "ssh_pubkey":
                    note = f"{items[0].details.get('key_type', 'SSH key')} ({Path(items[0].path).name})"
                elif spec.id == "twrp_img":
                    note = f"TWRP image ready ({Path(items[0].path).name})"

        if spec.required and status not in ("ready", "warning"):
            required_missing.append(spec.id)

        slots_out.append(
            {
                "id": spec.id,
                "title": spec.title,
                "required": spec.required,
                "category": spec.category,
                "summary": spec.summary,
                "where_to_get": spec.where_to_get,
                "accepted_formats": list(spec.accepted_formats),
                "enables": spec.enables,
                "status": status,
                "note": note,
                "artifacts": [a.to_dict() for a in items],
            }
        )

    # Host tool and disk checks
    tools = [t.to_dict() for t in check_host_tools()]
    check_path = work_dir or input_dir or Path.home()
    try:
        while not check_path.exists() and check_path.parent != check_path:
            check_path = check_path.parent
        du = shutil.disk_usage(check_path)
        free_gb = round(du.free / (1024**3), 1)
    except OSError:
        free_gb = 0.0

    disk_ok = free_gb >= 45.0
    if not disk_ok:
        warnings.append(f"Only {free_gb} GiB free at {check_path}; recommend at least 55 GiB for IPSW + APFS build.")

    can_build = len(required_missing) == 0
    return {
        "can_build": can_build,
        "required_missing": required_missing,
        "warnings": warnings,
        "slots": slots_out,
        "unrecognized": [a.to_dict() for a in unrecognized],
        "tools": tools,
        "disk": {
            "path": str(check_path),
            "free_gb": free_gb,
            "recommended_gb": 55.0,
            "ok": disk_ok,
        },
        "touchid_available": any(s["id"] == "ipsw_touchid" and s["status"] == "ready" for s in slots_out),
    }
