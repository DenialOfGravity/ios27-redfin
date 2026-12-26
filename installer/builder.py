"""End-to-end rootless ios27-redfin build pipeline (APFS rootfs + AVB boot.img + TWRP ZIP).

Reuses the battle-tested repository tools (tools/mkapfs.py, tools/mkadt.py, tools/mkpayload.py,
tools/launchd-fips-noverify.py, tools/ios27root/gen-launchd-plist.py, tools/dsc-relink.py,
tools/pacstrip/pacstrip.c, tools/agent/vendor/{mkbootimg,avb}) while orchestrating all user-supplied
proprietary inputs completely outside git.
"""

from __future__ import annotations

import concurrent.futures
import datetime
import hashlib
import importlib
import json
import os
import plistlib
import shutil
import stat
import struct
import subprocess
import sys
import tempfile
import time
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any, Callable

from . import InstallerError, REPO_ROOT, __version__
from .catalog import (
    BOOT_AVB_SALT,
    BOOT_HEADER_CMDLINE,
    BOOT_HEADER_VERSION,
    BOOT_OS_PATCH_LEVEL,
    BOOT_OS_VERSION,
    BOOT_PARTITION_SIZE,
    DEFAULT_ADT_CONFIG,
    IOS_BUILD,
    IOS_VERSION,
    build_cmdline,
    find_executable,
)
from .extract import extract_ipsw_main, extract_ipsw_touchid_sources, extract_pixel_firmware
from .oss_pack import TOYBOX_LINKS, ensure_pacstrip, find_staged_kernel, resolve_oss_bundle, sha256_file
from .scanner import scan_inputs
from .sparse import raw_to_sparse
from .twrp import build_twrp_zip

LogFn = Callable[[str], None]
StageFn = Callable[[str, int, str], None]  # (stage_id, overall_percent, detail)


@dataclass
class BuildConfig:
    input_dir: Path
    output_dir: Path
    work_dir: Path
    partition_name: str = "userdata"  # "userdata" (single-boot default) or "ios27"
    apfs_size_gb: int = 36
    enable_touchid: bool = True  # auto-downgraded to False if Touch ID IPSW/files not provided
    make_twrp_zip: bool = True
    make_sparse_img: bool = False  # optional rootfs.simg for direct fastboot flash
    keep_raw_apfs: bool = False    # keep 36+ GiB raw .apfs.img alongside TWRP ZIP
    auto_clean: bool = True        # delete work/ temporary files after a successful build
    gzip_level: int = 1
    extra_bootargs: list[str] = field(default_factory=list)
    extra_input_paths: list[Path] = field(default_factory=list)
    repo_root: Path = REPO_ROOT
    pf27_dir: Path | None = None
    keep_stage: bool = False


def clean_work_dir(work_dir: Path, log: LogFn | None = None) -> int:
    """Delete all temporary extracted/cached files inside work_dir. Returns bytes freed."""
    if not work_dir.is_dir():
        return 0
    freed = 0
    for item in list(work_dir.iterdir()):
        try:
            if item.is_dir() and not item.is_symlink():
                for f in item.rglob("*"):
                    if f.is_file() and not f.is_symlink():
                        freed += f.stat().st_size
                shutil.rmtree(item)
            else:
                if item.is_file() and not item.is_symlink():
                    freed += item.stat().st_size
                item.unlink(missing_ok=True)
        except OSError:
            pass
    if log:
        log(f"Cleaned work directory ({freed / (1024**3):.2f} GiB freed)")
    return freed


def dir_size_bytes(path: Path) -> int:
    """Return total apparent file bytes inside a directory (fast, symlink-safe)."""
    if not path.is_dir():
        return 0
    total = 0
    for dp, _dns, fns in os.walk(path):
        for fn in fns:
            try:
                st = os.lstat(os.path.join(dp, fn))
                if stat.S_ISREG(st.st_mode):
                    total += st.st_size
            except OSError:
                pass
    return total


class _ApfsMount:
    """Context manager for rootless apfs-fuse read-only DMG mounts with guaranteed unmount."""

    def __init__(self, dmg: Path, mount_dir: Path, link_dir: Path, tag: str) -> None:
        self.dmg = dmg
        self.mount_dir = mount_dir
        self.link_path = link_dir / f"{tag}.dmg"
        self.mounted = False

    def __enter__(self) -> Path:
        apfs_fuse = find_executable(("apfs-fuse",))
        if not apfs_fuse:
            raise InstallerError("Missing 'apfs-fuse' required to mount Apple APFS DMGs rootlessly.")
        self.mount_dir.mkdir(parents=True, exist_ok=True)
        # Symlink without commas so FUSE -o option parsing never breaks on iPhone12,3 paths
        if self.link_path.exists() or self.link_path.is_symlink():
            self.link_path.unlink()
        os.symlink(self.dmg.resolve(), self.link_path)
        r = subprocess.run([apfs_fuse, str(self.link_path), str(self.mount_dir)], capture_output=True, text=True)
        if r.returncode != 0:
            raise InstallerError(f"apfs-fuse failed for {self.dmg.name}: {r.stderr.strip()}")
        self.mounted = True
        root_sub = self.mount_dir / "root"
        return root_sub if root_sub.is_dir() else self.mount_dir

    def __exit__(self, *_exc: object) -> None:
        if self.mounted:
            for cmd in (["fusermount3", "-u", str(self.mount_dir)], ["fusermount", "-u", str(self.mount_dir)]):
                if shutil.which(cmd[0]):
                    r = subprocess.run(cmd, capture_output=True)
                    if r.returncode == 0:
                        break
            self.mounted = False
        self.link_path.unlink(missing_ok=True)


def _run(cmd: list[str], log: LogFn, env: dict[str, str] | None = None, cwd: Path | None = None) -> str:
    proc = subprocess.run(cmd, capture_output=True, text=True, env=env, cwd=str(cwd) if cwd else None)
    if proc.returncode != 0:
        err = (proc.stderr or proc.stdout or "").strip()[-2000:]
        raise InstallerError(f"Command failed ({proc.returncode}): {' '.join(cmd)}\n{err}")
    return proc.stdout


def _record_tree_manifest(src_dir: Path, prefix: str, manifest_path: Path) -> None:
    prefix = prefix.strip("/")
    with open(manifest_path, "a", encoding="utf-8", errors="surrogateescape") as out:
        if not prefix:
            st = os.lstat(src_dir)
            out.write(f"{st.st_mode:o}\t{st.st_uid}\t{st.st_gid}\t.\n")
        for dp, dns, fns in os.walk(src_dir):
            for nm in dns + fns:
                p = os.path.join(dp, nm)
                rel = os.path.relpath(p, src_dir)
                if rel == ".fseventsd" or rel.startswith(".fseventsd/"):
                    continue
                full_rel = f"{prefix}/{rel}" if prefix else rel
                try:
                    st = os.lstat(p)
                except OSError:
                    continue
                out.write(f"{st.st_mode:o}\t{st.st_uid}\t{st.st_gid}\t{full_rel}\n")


_PRESERVED_DIR_MODES: dict[str, int] = {
    "private/var/local/hmetal/cache": 0o1777,
    "private/var/db/hakios-metal-cache": 0o1777,
}


def _record_fixed_tree_manifest(src_dir: Path, root_dir: Path, manifest_path: Path, uid: int = 0, gid: int = 0) -> None:
    lines: list[str] = []
    for dp, dns, fns in os.walk(src_dir):
        for nm in dns:
            p = Path(dp) / nm
            rel = p.relative_to(root_dir).as_posix()
            dmode = _PRESERVED_DIR_MODES.get(rel, 0o755)
            lines.append(f"{stat.S_IFDIR | dmode:o}\t{uid}\t{gid}\t{rel}\n")
        for nm in fns:
            p = Path(dp) / nm
            rel = p.relative_to(root_dir).as_posix()
            if p.is_symlink():
                lines.append(f"{stat.S_IFLNK | 0o777:o}\t{uid}\t{gid}\t{rel}\t{os.readlink(p)}\n")
            else:
                mode = p.stat().st_mode & 0o7777
                if rel.endswith(("/namictl", "/sweetctl")):
                    mode = 0o4755
                lines.append(f"{stat.S_IFREG | mode:o}\t{uid}\t{gid}\t{rel}\n")
    with open(manifest_path, "a", encoding="utf-8", errors="surrogateescape") as out:
        out.writelines(lines)


def _inst_dir(root: Path, manifest: Path, uid: int, gid: int, mode: int, *rels: str) -> None:
    with open(manifest, "a", encoding="utf-8", errors="surrogateescape") as mf:
        for rel in rels:
            rel_clean = rel.strip("/")
            d = root / rel_clean
            d.mkdir(parents=True, exist_ok=True)
            os.chmod(d, 0o755)
            mf.write(f"{stat.S_IFDIR | mode:o}\t{uid}\t{gid}\t{rel_clean}\n")


def _inst_file_bytes(root: Path, manifest: Path, uid: int, gid: int, mode: int, rel: str, data: bytes) -> None:
    rel_clean = rel.strip("/")
    dst = root / rel_clean
    dst.parent.mkdir(parents=True, exist_ok=True)
    dst.write_bytes(data)
    os.chmod(dst, mode | 0o600)
    with open(manifest, "a", encoding="utf-8", errors="surrogateescape") as mf:
        mf.write(f"{stat.S_IFREG | mode:o}\t{uid}\t{gid}\t{rel_clean}\n")


def _inst_symlink(root: Path, manifest: Path, target: str, rel: str) -> None:
    rel_clean = rel.strip("/")
    dst = root / rel_clean
    dst.parent.mkdir(parents=True, exist_ok=True)
    if dst.exists() or dst.is_symlink():
        dst.unlink()
    os.symlink(target, dst)
    with open(manifest, "a", encoding="utf-8", errors="surrogateescape") as mf:
        mf.write(f"{stat.S_IFLNK | 0o777:o}\t0\t0\t{rel_clean}\t{target}\n")


def _pacstrip_all_machos(root: Path, pacstrip: Path, log: LogFn) -> int:
    """Rewrite all standalone arm64e Mach-O binaries in rootfs + Cryptexes in parallel."""
    targets: list[tuple[Path, os.stat_result]] = []
    seen_inodes: set[tuple[int, int]] = set()

    for dp, _dns, fns in os.walk(root):
        for fn in fns:
            if fn.startswith("dyld_shared_cache_arm64e"):
                continue
            p = Path(dp) / fn
            try:
                st = os.lstat(p)
            except OSError:
                continue
            if not stat.S_ISREG(st.st_mode) or st.st_size < 4096:
                continue
            ino = (st.st_dev, st.st_ino)
            if ino in seen_inodes:
                continue
            try:
                with open(p, "rb") as f:
                    hdr = f.read(12)
            except OSError:
                continue
            if len(hdr) < 12:
                continue
            magic, cputype, cpusub = struct.unpack_from("<III", hdr, 0)
            if magic == 0xFEEDFACF and cputype == 0x0100000C and (cpusub & 0xFF) == 2:
                seen_inodes.add(ino)
                targets.append((p, st))

    def strip_one(item: tuple[Path, os.stat_result]) -> tuple[bool, Path, str]:
        p, st = item
        tmp = p.with_name(p.name + ".pacstrip")
        r = subprocess.run([str(pacstrip), "macho", str(p), str(tmp)], capture_output=True, text=True)
        if r.returncode != 0:
            tmp.unlink(missing_ok=True)
            return (False, p, r.stderr.strip())
        data = tmp.read_bytes()
        with open(p, "r+b") as dst:
            dst.write(data)
            dst.truncate(len(data))
        tmp.unlink(missing_ok=True)
        os.chmod(p, (st.st_mode & 0o7777) | 0o600)
        return (True, p, "")

    ok = 0
    fails: list[tuple[Path, str]] = []
    with concurrent.futures.ThreadPoolExecutor(max_workers=os.cpu_count() or 8) as ex:
        for success, p, err in ex.map(strip_one, targets):
            if success:
                ok += 1
            else:
                fails.append((p, err))

    log(f"  pacstrip macho: {ok}/{len(targets)} arm64e binaries stripped ({len(fails)} failed)")
    if fails:
        preview = "\n".join(f"  {p}: {e}" for p, e in fails[:10])
        raise InstallerError(f"pacstrip failed on {len(fails)} Mach-O binary(ies):\n{preview}")
    return ok


def _prepare_touchid_files(
    touchid_sources: dict[str, Path],
    main_dsc_dir: Path,
    deployed_launchd_plist: Path,
    work_dir: Path,
    pacstrip: Path,
    repo_root: Path,
    log: LogFn,
) -> tuple[Path, Path]:
    """Produce (libBKDM1.dylib, alt_launchd.plist) for Touch ID (FS-07: sweetdsc=6)."""
    out_dir = work_dir / "touchid-stage"
    out_dir.mkdir(parents=True, exist_ok=True)
    out_dylib = out_dir / "libBKDM1.dylib"
    out_plist = out_dir / "launchd.plist"

    if "libbkdm1" in touchid_sources and "mesa_plist" in touchid_sources:
        shutil.copy2(touchid_sources["libbkdm1"], out_dylib)
        gen_plist = repo_root / "tools" / "ios27root" / "gen-launchd-plist.py"
        _run(
            [
                sys.executable,
                "-I",
                str(gen_plist),
                "--add-mesa",
                str(deployed_launchd_plist),
                str(touchid_sources["mesa_plist"]),
                str(out_plist),
            ],
            log,
        )
        return out_dylib, out_plist

    # Full iPhone14,6 24C69 IPSW path: mount SystemOS + OS, strip SE DSC, dsc-relink libBKDM1, sign, extract mesa job
    ldid = find_executable(("ldid",))
    if not ldid:
        raise InstallerError("Missing 'ldid' required to ad-hoc sign relinked libBKDM1.dylib for Touch ID.")

    se_dsc_stripped = work_dir / "dsc-touchid-stripped"
    mesa_job_path = out_dir / "com.apple.biometrickitd.mesa.plist"

    with tempfile.TemporaryDirectory(prefix="ios27-tid-mnt-") as mnt_base_s:
        mnt_base = Path(mnt_base_s)
        if not (se_dsc_stripped / "dyld_shared_cache_arm64e").is_file():
            se_dsc_stripped.mkdir(parents=True, exist_ok=True)
            with _ApfsMount(touchid_sources["sysos_dmg"], mnt_base / "se-sys", mnt_base, "se-sys") as se_sys:
                dsc_src = se_sys / "System" / "Library" / "Caches" / "com.apple.dyld"
                subcaches = sorted(str(p) for p in dsc_src.glob("dyld_shared_cache_arm64e*"))
                if not subcaches:
                    raise InstallerError("Touch ID IPSW SystemOS DMG does not contain dyld_shared_cache_arm64e*")
                log(f"  stripping Touch ID IPSW DSC ({len(subcaches)} files) for libBKDM1.dylib...")
                _run([str(pacstrip), "cache", str(se_dsc_stripped), *subcaches], log)

        # Extract com.apple.biometrickitd.mesa job from Touch ID IPSW stock launchd.plist
        if not mesa_job_path.is_file():
            with _ApfsMount(touchid_sources["os_dmg"], mnt_base / "se-os", mnt_base, "se-os") as se_os:
                se_lp = se_os / "System" / "Library" / "xpc" / "launchd.plist"
                with open(se_lp, "rb") as f:
                    d = plistlib.load(f)
                mesa_job = d.get("LaunchDaemons", {}).get("/System/Library/LaunchDaemons/com.apple.biometrickitd.mesa.plist")
                if not isinstance(mesa_job, dict):
                    raise InstallerError("Touch ID IPSW launchd.plist does not contain com.apple.biometrickitd.mesa")
                with open(mesa_job_path, "wb") as f:
                    plistlib.dump(mesa_job, f, fmt=plistlib.FMT_BINARY)

    if not out_dylib.is_file():
        log("  relinking standalone /usr/lib/libBKDM1.dylib against main D421AP cache via tools/dsc-relink.py...")
        relink = repo_root / "tools" / "dsc-relink.py"
        _run(
            [
                sys.executable,
                "-I",
                str(relink),
                str(se_dsc_stripped / "dyld_shared_cache_arm64e"),
                "/usr/lib/libBKDM1.dylib",
                str(out_dylib),
                "--target",
                str(main_dsc_dir / "dyld_shared_cache_arm64e"),
            ],
            log,
        )
        _run([ldid, "-Cadhoc", "-S", str(out_dylib)], log)

    gen_plist = repo_root / "tools" / "ios27root" / "gen-launchd-plist.py"
    _run(
        [
            sys.executable,
            "-I",
            str(gen_plist),
            "--add-mesa",
            str(deployed_launchd_plist),
            str(mesa_job_path),
            str(out_plist),
        ],
        log,
    )
    return out_dylib, out_plist


def build_boot_image(
    kernel_path: Path,
    shim_lz4_path: Path,
    d421ap_adt_path: Path,
    gpufw_dir: Path,
    output_boot_img: Path,
    cmdline: str,
    enable_touchid: bool = False,
    repo_root: Path = REPO_ROOT,
    log: LogFn = print,
) -> dict[str, Any]:
    """Build a complete AVB-signed v3 Pixel 5 boot.img from scratch (no base image required).

    Pipeline:
      1. tools/mkadt.py (base SM7250 + D421AP /product + Pixel 5 buttons + flash + optional mesa)
      2. Enforce canonical [adt] properties (H12, exclaves=0, osenvironment=32, mav17, optional Touch ID label)
      3. tools/mkpayload.py (resolve chained fixups, embed GPU fw in /chosen/gpufw,*, cmdline -> SWEETXNU)
      4. tools/agent/vendor/mkbootimg/mkbootimg.py (header_version 3, shim-Image.lz4 + SWEETXNU ramdisk)
      5. tools/agent/vendor/avb/avbtool.py (add_hash_footer, 96 MiB boot partition, algorithm NONE)
    """
    tools_dir = repo_root / "tools"
    mkb_py = tools_dir / "agent" / "vendor" / "mkbootimg" / "mkbootimg.py"
    avb_py = tools_dir / "agent" / "vendor" / "avb" / "avbtool.py"
    mkpayload_py = tools_dir / "mkpayload.py"
    mkadt_py = tools_dir / "mkadt.py"
    for req in (mkb_py, avb_py, mkpayload_py, mkadt_py):
        if not req.is_file():
            raise InstallerError(f"Missing required repo build tool: {req}")

    if len(cmdline.encode("utf-8")) >= 608 - 16:
        raise InstallerError(f"Boot cmdline is too long ({len(cmdline)} bytes; max 591)")

    output_boot_img.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="ios27-boot-") as td:
        t = Path(td)
        adt_bin = t / "redfin.adt"

        # 1. Build base ADT with tools/mkadt.py
        adt_cmd = [
            sys.executable,
            "-I",
            str(mkadt_py),
            str(adt_bin),
            "--highmem",
            "--flash",
            "--backlight",
            "--adt",
            str(d421ap_adt_path),
            "--pixel5-buttons",
            str(DEFAULT_ADT_CONFIG["buttons"]),
        ]
        if enable_touchid:
            adt_cmd.append("--mesa")
        log("  building Pixel 5 Apple DeviceTree (mkadt.py)...")
        _run(adt_cmd, log)

        # 2. Enforce canonical [adt] properties (osenvironment, Touch ID label, soc-gen, exclaves, mav17)
        if str(tools_dir) not in sys.path:
            sys.path.insert(0, str(tools_dir))
        adt_mod = importlib.import_module("adt")
        mkadt_mod = importlib.import_module("mkadt")
        adt_bytes = adt_bin.read_bytes()
        if enable_touchid:
            adt_mesa = importlib.import_module("adt-mesa")
            adt_bytes, _ = adt_mesa.edit(adt_bytes)
        root, _ = adt_mod.parse(adt_bytes)
        chosen = next((c for c in root.children if c.name == "chosen"), None)
        if chosen is not None:
            chosen.props = [p for p in chosen.props if p[0] != "osenvironment"] + [
                ("osenvironment", 0, bytes(int(DEFAULT_ADT_CONFIG["osenvironment"])))
            ]
        if enable_touchid:
            mkadt_mod.apply_touchid_label(root)
        adt_bin.write_bytes(adt_mod.serialize(root))

        # 3. Build SWEETXNU payload with GPU firmware embedded
        # Provide a no-op nm stub (same as tools/agent/mkimage.py on Linux)
        stub_bin = t / "bin"
        stub_bin.mkdir()
        nm_stub = stub_bin / "nm"
        nm_stub.write_text("#!/bin/sh\nexit 0\n", encoding="utf-8")
        os.chmod(nm_stub, 0o755)
        env = dict(os.environ, PATH=str(stub_bin) + os.pathsep + os.environ.get("PATH", ""))

        payload_bin = t / "sweet.payload"
        log("  packing XNU + ADT + Adreno 620 GPU firmware (mkpayload.py)...")
        mp_out = _run(
            [
                sys.executable,
                "-I",
                str(mkpayload_py),
                str(kernel_path),
                str(adt_bin),
                str(payload_bin),
                "--cmdline",
                cmdline,
                "--gpufw",
                str(gpufw_dir),
            ],
            log,
            env=env,
        )

        # 4. Wrap shim + payload in Android v3 boot image
        tmp_img = t / "boot.img"
        log("  assembling Android v3 boot image (mkbootimg.py)...")
        _run(
            [
                sys.executable,
                str(mkb_py),
                "--header_version",
                BOOT_HEADER_VERSION,
                "--kernel",
                str(shim_lz4_path),
                "--ramdisk",
                str(payload_bin),
                "--os_version",
                BOOT_OS_VERSION,
                "--os_patch_level",
                BOOT_OS_PATCH_LEVEL,
                "--cmdline",
                BOOT_HEADER_CMDLINE,
                "--output",
                str(tmp_img),
            ],
            log,
        )

        # 5. Add Pixel 5 AVB hash footer (96 MiB, algorithm NONE, deterministic salt)
        log("  signing AVB hash footer (96 MiB boot partition)...")
        _run(
            [
                sys.executable,
                str(avb_py),
                "add_hash_footer",
                "--image",
                str(tmp_img),
                "--partition_size",
                str(BOOT_PARTITION_SIZE),
                "--partition_name",
                "boot",
                "--salt",
                BOOT_AVB_SALT,
                "--hash_algorithm",
                "sha256",
            ],
            log,
        )

        part_out = output_boot_img.with_suffix(".img.part")
        shutil.copy2(tmp_img, part_out)
        os.replace(part_out, output_boot_img)

    bsha = sha256_file(output_boot_img)
    log(f"  boot.img ready: {output_boot_img.name} ({output_boot_img.stat().st_size // (1024 * 1024)} MiB, sha256 {bsha[:16]}...)")
    return {
        "path": str(output_boot_img),
        "size_bytes": output_boot_img.stat().st_size,
        "sha256": bsha,
        "cmdline": cmdline,
        "mkpayload_log": mp_out.strip(),
    }


def _seed_ios27_var_and_prefs(root: Path, manifest: Path, repo_root: Path, ssh_pubkey: Path | None, log: LogFn) -> None:
    """Seed required iOS 27.3 /private/var directories, keybags, prefs, and SSH authorized_keys."""
    # Container skeleton
    for sub, uid in (("Bundle", 33), ("Data/System", 0), ("Shared/SystemGroup", 0), ("Temp", 0)):
        _inst_dir(root, manifest, uid, uid, 0o755, f"private/var/containers/{sub}")

    # logd stores
    _inst_dir(root, manifest, 272, 272, 0o751, "private/var/db/diagnostics")
    _inst_dir(root, manifest, 272, 272, 0o755, "private/var/db/uuidtext", "private/var/db/diagnostics/timesync")
    for d in ("diagnostics", "uuidtext", "diagnostics/timesync"):
        _inst_file_bytes(root, manifest, 272, 272, 0o644, f"private/var/db/{d}/.migrated", b"")

    # /private/var skeleton + HakiosMetal cache dirs
    _inst_dir(
        root,
        manifest,
        501,
        501,
        0o755,
        "private/var/mobile/Library/CoreDuet",
        "private/var/mobile/Library/CoreDuet/Knowledge",
        "private/var/mobile/Library/Preferences",
        "private/var/mobile/Library/Preferences/ByHost",
    )
    _inst_dir(
        root,
        manifest,
        25,
        25,
        0o755,
        "private/var/wireless",
        "private/var/wireless/Library",
        "private/var/wireless/Library/Preferences",
    )
    _inst_dir(root, manifest, 501, 501, 0o700, "private/var/mobile/tmp")
    _inst_dir(
        root,
        manifest,
        0,
        0,
        0o755,
        "private/var/root/Library/Preferences/ByHost",
        "private/var/preferences/FeatureFlags/Domain",
        "private/var/preferences/SystemConfiguration",
        "private/var/db/timezone",
        "private/var/local",
        "private/var/local/bin",
        "private/var/local/lib",
        "private/var/local/etc/dropbear",
        "private/etc/dropbear",
        "private/var/local/hmetal",
        "private/var/local/hmetal/cache-seed",
        "private/var/local/fw/rw",
        "private/var/local/tz/gk",
        "private/var/local/fpc",
        "private/var/local/keystore",
    )
    _inst_dir(root, manifest, 0, 0, 0o1777, "private/var/db/hakios-metal-cache", "private/var/local/hmetal/cache")
    _inst_symlink(root, manifest, "/usr/share/zoneinfo.default", "private/var/db/timezone/zoneinfo")
    _inst_symlink(root, manifest, "zoneinfo/UTC", "private/var/db/timezone/localtime")

    # Keybags (systembag.kb + persona.kb)
    _inst_dir(root, manifest, 0, 0, 0o700, "private/var/keybags")
    sysbag = (
        '<?xml version="1.0" encoding="UTF-8"?>\n'
        '<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" '
        '"http://www.apple.com/DTDs/PropertyList-1.0.dtd">\n'
        "<plist version=\"1.0\"><dict><key>KeyBagKeys</key><data>U1dFRVQ=</data></dict></plist>\n"
    ).encode("utf-8")
    _inst_file_bytes(root, manifest, 0, 0, 0o600, "private/var/keybags/systembag.kb", sysbag)
    persona = plistlib.dumps(
        {"UsePersonaManifestVersion": 1, "UsePersonaGenerationID": 1, "UserPersonaDictionary": {}},
        fmt=plistlib.FMT_BINARY,
    )
    _inst_file_bytes(root, manifest, 0, 0, 0o600, "private/var/keybags/persona.kb", persona)

    # Stock repo preference templates (tools/ios27root/)
    tpl_dir = repo_root / "tools" / "ios27root"
    for fn in (
        "com.apple.purplebuddy.plist",
        "com.apple.purplebuddy.notbackedup.plist",
        "com.apple.backboardd.plist",
        ".GlobalPreferences.plist",
    ):
        src = tpl_dir / fn
        if src.is_file():
            _inst_file_bytes(root, manifest, 501, 501, 0o600, f"private/var/mobile/Library/Preferences/{fn}", src.read_bytes())
    sc_src = tpl_dir / "preferences.plist"
    if sc_src.is_file():
        _inst_file_bytes(
            root,
            manifest,
            0,
            0,
            0o644,
            "private/var/preferences/SystemConfiguration/preferences.plist",
            sc_src.read_bytes(),
        )

    # 24C69 build-stamped prefs (DataMigrator, Messages, MobileTimer, PurpleBuddy, Watchdog relaxation)
    build = IOS_BUILD
    sv_path = root / "System" / "Library" / "CoreServices" / "SystemVersion.plist"
    if sv_path.is_file():
        try:
            build = plistlib.loads(sv_path.read_bytes()).get("ProductBuildVersion", build)
        except Exception:
            pass

    def _merge_pref(rel: str, updates: dict[str, Any], uid: int, gid: int, mode: int, fmt=plistlib.FMT_BINARY) -> None:
        dst = root / rel
        cur: dict[str, Any] = {}
        if dst.is_file():
            try:
                cur = plistlib.loads(dst.read_bytes())
            except Exception:
                cur = {}
        cur.update(updates)
        _inst_file_bytes(root, manifest, uid, gid, mode, rel, plistlib.dumps(cur, fmt=fmt))

    _merge_pref(
        "private/var/mobile/Library/Preferences/com.apple.migration.plist",
        {"LastSystemVersion": build, "DMLastMigrationResults": {"success": True, "buildVersion": build}},
        501,
        501,
        0o600,
    )
    for rel in (
        "private/var/mobile/Library/Preferences/com.apple.imdsmsrecordstore.plist",
        "private/var/mobile/Library/Preferences/ByHost/com.apple.imdsmsrecordstore..plist",
    ):
        _merge_pref(rel, {"kIMDPersistenceLastBuild": build}, 501, 501, 0o600)

    _merge_pref(
        "private/var/preferences/FeatureFlags/Domain/MobileTimerFlags.plist",
        {"core_data": {"Enabled": True}},
        0,
        0,
        0o644,
        fmt=plistlib.FMT_XML,
    )
    _merge_pref(
        "private/var/mobile/Library/Preferences/com.apple.purplebuddy.plist",
        {"SetupState": "SetupUsingAssistant", "SetupLastExit": datetime.datetime(2026, 10, 1)},
        501,
        501,
        0o600,
    )
    _merge_pref(
        "private/var/mobile/Library/Preferences/com.apple.frontboard.plist",
        {"FBDisableWatchdog": True, "BKNoWatchdogs": True},
        501,
        501,
        0o644,
    )
    _merge_pref(
        "private/var/mobile/Library/Preferences/com.apple.backboardd.plist",
        {"BKNoWatchdogs": True, "FBDisableWatchdog": True},
        501,
        501,
        0o644,
    )
    # SYS-03 / audio L2: narrow built-in mic route to primary 'imic' sub-port for Codec_Aspen 2-ch limit
    _merge_pref(
        "private/var/mobile/Library/Preferences/com.apple.audio.virtualaudio.plist",
        {"BuiltInMicSelection": 1},
        501,
        501,
        0o600,
        fmt=plistlib.FMT_XML,
    )
    # TEL-03 / cellular L9: enable CommCenter DataConnection context assignment (clears ctxId=-2)
    _merge_pref(
        "private/var/wireless/Library/Preferences/com.apple.commcenter.device_specific_nobackup.plist",
        {"kPostponementTicket": {}},
        25,
        25,
        0o644,
    )

    # SSH authorized_keys if supplied
    if ssh_pubkey and ssh_pubkey.is_file():
        key_bytes = ssh_pubkey.read_bytes()
        for who, uid, gid in (("root", 0, 0), ("mobile", 501, 501)):
            _inst_dir(root, manifest, uid, gid, 0o755, f"private/var/{who}")
            _inst_dir(root, manifest, uid, gid, 0o700, f"private/var/{who}/.ssh")
            _inst_file_bytes(root, manifest, uid, gid, 0o600, f"private/var/{who}/.ssh/authorized_keys", key_bytes)
        log(f"  installed SSH authorized_keys from {ssh_pubkey.name}")


def run_build(
    cfg: BuildConfig,
    log: LogFn = print,
    on_stage: StageFn | None = None,
) -> dict[str, Any]:
    """Execute the complete end-to-end ios27-redfin build pipeline."""
    t0 = time.time()

    def stage(sid: str, pct: int, msg: str) -> None:
        log(f"[{pct:3d}%] {msg}")
        if on_stage:
            on_stage(sid, pct, msg)

    cfg.work_dir.mkdir(parents=True, exist_ok=True)
    cfg.output_dir.mkdir(parents=True, exist_ok=True)

    # ---- Stage 1: Validate inputs & resolve OSS pack ----
    stage("validate", 2, "Scanning supplied inputs and host tools...")
    report = scan_inputs(
        input_dir=cfg.input_dir,
        extra_paths=cfg.extra_input_paths,
        repo_root=cfg.repo_root,
        pf27_dir=cfg.pf27_dir,
        work_dir=cfg.work_dir,
    )
    if not report["can_build"]:
        raise InstallerError(
            "Missing required inputs: " + ", ".join(report["required_missing"]) + ". Run 'ios27-installer guide' for details."
        )
    slots = {s["id"]: s for s in report["slots"]}
    use_touchid = cfg.enable_touchid and slots["ipsw_touchid"]["status"] == "ready"
    if cfg.enable_touchid and not use_touchid:
        log("  note: Touch ID IPSW not provided -> building without Touch ID (passcode still works).")

    oss_root = resolve_oss_bundle(
        slots["oss_bundle"]["artifacts"],
        work_dir=cfg.work_dir,
        repo_root=cfg.repo_root,
        pf27_dir=cfg.pf27_dir,
        log=log,
    )
    pacstrip = ensure_pacstrip(cfg.work_dir, oss_root, cfg.repo_root, log)

    # ---- Stage 2: Extract Apple IPSWs ----
    stage("extract_ipsw", 10, "Unpacking iOS 27.3 (24C69) IPSW & DeviceTree...")
    ipsw_main = extract_ipsw_main(slots["ipsw_main"]["artifacts"], cfg.work_dir, log)
    touchid_sources = (
        extract_ipsw_touchid_sources(slots["ipsw_touchid"]["artifacts"], cfg.work_dir, log) if use_touchid else {}
    )

    # ---- Stage 3: Extract Pixel 5 firmware & calibration ----
    stage("extract_firmware", 24, "Extracting Pixel 5 hardware firmware & calibration...")
    fw_stage = extract_pixel_firmware(
        slots["pixel_factory"]["artifacts"],
        slots["pixel_device_unique"]["artifacts"],
        cfg.work_dir,
        log,
    )

    # ---- Stage 4: Stage rootfs, pacstrip, patch launchd, install OSS + firmware ----
    stage("stage_rootfs", 32, "Mounting Apple DMGs and staging iOS 27.3 rootfs (rootless)...")
    rootfs_stage = cfg.work_dir / "rootfs-stage"
    if rootfs_stage.exists():
        shutil.rmtree(rootfs_stage)
    rootfs_stage.mkdir(parents=True)
    manifest = cfg.work_dir / "rootfs.manifest"
    manifest.write_text("", encoding="utf-8")

    dsc_cache_dir = cfg.work_dir / "dsc-d421-stripped"
    rsync = find_executable(("rsync",))
    if not rsync:
        raise InstallerError("Missing 'rsync' required to stage the iOS rootfs.")

    with tempfile.TemporaryDirectory(prefix="ios27-mnt-") as mnt_base_s:
        mnt_base = Path(mnt_base_s)
        with (
            _ApfsMount(ipsw_main["os_dmg"], mnt_base / "os", mnt_base, "os") as os_src,
            _ApfsMount(ipsw_main["sysos_dmg"], mnt_base / "sys", mnt_base, "sys") as sys_src,
            _ApfsMount(ipsw_main["appos_dmg"], mnt_base / "app", mnt_base, "app") as app_src,
        ):
            log("  copying OS rootfs -> / ...")
            _record_tree_manifest(os_src, "", manifest)
            _run(
                [rsync, "-aH", "--no-owner", "--no-group", "--chmod=u+rwX", "--exclude", "/.fseventsd", f"{os_src}/", f"{rootfs_stage}/"],
                log,
            )

            stage("stage_rootfs", 42, "Copying SystemOS & AppOS Cryptexes + stripping arm64e DSC...")
            sys_dst = rootfs_stage / "private" / "preboot" / "Cryptexes" / "OS"
            sys_dst.mkdir(parents=True, exist_ok=True)
            _record_tree_manifest(sys_src, "private/preboot/Cryptexes/OS", manifest)

            if (dsc_cache_dir / "dyld_shared_cache_arm64e").is_file():
                log(f"  reusing cached stripped 81-subcache DSC from {dsc_cache_dir}")
                _run(
                    [
                        rsync,
                        "-aH",
                        "--no-owner",
                        "--no-group",
                        "--chmod=u+rwX",
                        "--exclude",
                        "/System/Library/Caches/com.apple.dyld/dyld_shared_cache_arm64e*",
                        f"{sys_src}/",
                        f"{sys_dst}/",
                    ],
                    log,
                )
            else:
                _run(
                    [rsync, "-aH", "--no-owner", "--no-group", "--chmod=u+rwX", f"{sys_src}/", f"{sys_dst}/"],
                    log,
                )
                dsc_in_dir = sys_dst / "System" / "Library" / "Caches" / "com.apple.dyld"
                subcaches = sorted(str(p) for p in dsc_in_dir.glob("dyld_shared_cache_arm64e*"))
                if not subcaches:
                    raise InstallerError("SystemOS Cryptex does not contain dyld_shared_cache_arm64e*")
                dsc_tmp = cfg.work_dir / ".dsc-strip.tmp"
                if dsc_tmp.exists():
                    shutil.rmtree(dsc_tmp)
                dsc_tmp.mkdir(parents=True)
                log(f"  running pacstrip cache on {len(subcaches)} DSC subcaches...")
                _run([str(pacstrip), "cache", str(dsc_tmp), *subcaches], log)
                if dsc_cache_dir.exists():
                    shutil.rmtree(dsc_cache_dir)
                os.replace(dsc_tmp, dsc_cache_dir)

            dsc_target_dir = sys_dst / "System" / "Library" / "Caches" / "com.apple.dyld"
            dsc_target_dir.mkdir(parents=True, exist_ok=True)
            for f in dsc_cache_dir.glob("dyld_shared_cache_arm64e*"):
                shutil.copy2(f, dsc_target_dir / f.name)

            app_dst = rootfs_stage / "private" / "preboot" / "Cryptexes" / "App"
            app_dst.mkdir(parents=True, exist_ok=True)
            _record_tree_manifest(app_src, "private/preboot/Cryptexes/App", manifest)
            _run([rsync, "-aH", "--no-owner", "--no-group", "--chmod=u+rwX", f"{app_src}/", f"{app_dst}/"], log)

    # Free ~15 GiB of decrypted DMGs now that apfs-fuse is unmounted and rootfs is staged
    if cfg.auto_clean:
        ipsw_work_dir = cfg.work_dir / "ipsw-main"
        if ipsw_work_dir.is_dir():
            for dmg_f in ipsw_work_dir.glob("*.dmg*"):
                dmg_f.unlink(missing_ok=True)
            log("  freed temporary decrypted Apple DMGs (~15 GiB reclaimed before APFS pack)")

    # Strip all standalone arm64e Mach-Os
    stage("pacstrip", 52, "Rewriting standalone arm64e Mach-O binaries (pacstrip macho)...")
    _pacstrip_all_machos(rootfs_stage, pacstrip, log)

    # Hard-link DSC & Cryptex-only files to root paths
    log("  hard-linking DSC and Cryptex files to root paths...")
    dsc_root = rootfs_stage / "System" / "Library" / "Caches" / "com.apple.dyld"
    dsc_root.mkdir(parents=True, exist_ok=True)
    dsc_cryptex = rootfs_stage / "private" / "preboot" / "Cryptexes" / "OS" / "System" / "Library" / "Caches" / "com.apple.dyld"
    for f in dsc_cryptex.iterdir():
        dst = dsc_root / f.name
        if dst.exists() or dst.is_symlink():
            dst.unlink()
        os.link(f, dst)

    for cname in ("OS", "App"):
        cbase = rootfs_stage / "private" / "preboot" / "Cryptexes" / cname
        for dp, _dns, fns in os.walk(cbase):
            for fn in fns:
                src = Path(dp) / fn
                rel = src.relative_to(cbase)
                if rel.as_posix().startswith("System/Library/Caches/com.apple.dyld/"):
                    continue
                dst = rootfs_stage / rel
                if not dst.exists() and not dst.is_symlink():
                    dst.parent.mkdir(parents=True, exist_ok=True)
                    if src.is_symlink():
                        os.symlink(os.readlink(src), dst)
                    else:
                        os.link(src, dst)

    # Move /private/var/staged_system_apps/*.app -> /Applications/
    staged_apps = rootfs_stage / "private" / "var" / "staged_system_apps"
    if staged_apps.is_dir():
        moved = 0
        (rootfs_stage / "Applications").mkdir(exist_ok=True)
        for app in sorted(staged_apps.glob("*.app")):
            dst = rootfs_stage / "Applications" / app.name
            if not dst.exists():
                shutil.move(str(app), str(dst))
                moved += 1
        if moved > 0:
            extra_lines = []
            with open(manifest, "r", encoding="utf-8", errors="surrogateescape") as mf:
                for line in mf:
                    parts = line.rstrip("\n").split("\t")
                    if len(parts) >= 4 and parts[3].startswith("private/var/staged_system_apps/"):
                        parts[3] = "Applications/" + parts[3][len("private/var/staged_system_apps/") :]
                        extra_lines.append("\t".join(parts) + "\n")
            with open(manifest, "a", encoding="utf-8", errors="surrogateescape") as mf:
                mf.writelines(extra_lines)
            log(f"  moved {moved} staged system apps into /Applications/")

    # Patch /sbin/launchd & /System/Library/xpc/launchd.plist
    stage("patch_system", 60, "Patching launchd, generating launchd.plist, and overlaying ios27-redfin drivers...")
    launchd_path = rootfs_stage / "sbin" / "launchd"
    launchd_tmp = cfg.work_dir / "launchd.patched"
    _run(
        [
            sys.executable,
            "-I",
            str(cfg.repo_root / "tools" / "launchd-fips-noverify.py"),
            str(launchd_path),
            str(launchd_tmp),
            "--no-reboot-task",
            "sysstatuscheck",
        ],
        log,
    )
    launchd_path.write_bytes(launchd_tmp.read_bytes())
    launchd_tmp.unlink(missing_ok=True)

    stock_lp = rootfs_stage / "System" / "Library" / "xpc" / "launchd.plist"
    patched_lp = cfg.work_dir / "launchd.plist.patched"
    _run(
        [
            sys.executable,
            "-I",
            str(cfg.repo_root / "tools" / "ios27root" / "gen-launchd-plist.py"),
            str(stock_lp),
            str(patched_lp),
        ],
        log,
    )
    stock_lp.write_bytes(patched_lp.read_bytes())

    # Optional Touch ID: relink libBKDM1.dylib + mesa launchd.plist into /private/var/local/dsc-alt/
    if use_touchid:
        log("  preparing Touch ID support (libBKDM1.dylib + biometrickitd.mesa)...")
        bkdm1, alt_lp = _prepare_touchid_files(
            touchid_sources,
            dsc_cache_dir,
            patched_lp,
            cfg.work_dir,
            pacstrip,
            cfg.repo_root,
            log,
        )
        _inst_dir(rootfs_stage, manifest, 0, 0, 0o755, "private/var/local/dsc-alt")
        _inst_file_bytes(rootfs_stage, manifest, 0, 0, 0o755, "private/var/local/dsc-alt/libBKDM1.dylib", bkdm1.read_bytes())
        _inst_file_bytes(rootfs_stage, manifest, 0, 0, 0o644, "private/var/local/dsc-alt/launchd.plist", alt_lp.read_bytes())

    # Seed /private/var skeleton, keybags, prefs, and SSH key
    ssh_art = next(iter(slots["ssh_pubkey"]["artifacts"]), None)
    ssh_pub = Path(ssh_art["path"]) if ssh_art else None
    _seed_ios27_var_and_prefs(rootfs_stage, manifest, cfg.repo_root, ssh_pub, log)

    # Overlay open-source ios27-redfin components (HakiosMetal, RedwoodAudio, shims, tools)
    oss_rootfs = oss_root / "rootfs"
    if oss_rootfs.is_dir():
        log("  overlaying open-source ios27-redfin drivers, shims, and tools...")
        shutil.copytree(oss_rootfs, rootfs_stage, dirs_exist_ok=True)
        for sub in (
            "System/Library/Extensions/NamiMetal.bundle",
            "System/Library/Extensions/HakiosMetal.bundle",
            "System/Library/Audio/Plug-Ins/HAL/RedwoodAudio.driver",
            "private/var/local/bin",
            "private/var/local/lib",
            "private/var/local/hmetal",
        ):
            p = rootfs_stage / sub
            if p.is_dir():
                _record_fixed_tree_manifest(p, rootfs_stage, manifest, uid=0, gid=0)

    # Dropbear, /bin/sh, and toybox-full symlinks
    if (rootfs_stage / "private" / "var" / "local" / "bin" / "dropbearmulti").is_file():
        for link_name in ("dropbear", "dropbearkey", "scp"):
            _inst_symlink(rootfs_stage, manifest, "dropbearmulti", f"private/var/local/bin/{link_name}")
    if (rootfs_stage / "private" / "var" / "local" / "bin" / "dash").is_file():
        _inst_symlink(rootfs_stage, manifest, "/var/local/bin/dash", "bin/sh")
    if (rootfs_stage / "private" / "var" / "local" / "bin" / "toybox-full").is_file():
        for applet in TOYBOX_LINKS:
            _inst_symlink(rootfs_stage, manifest, "/var/local/bin/toybox-full", f"private/var/local/bin/{applet}")

    # Install extracted Pixel 5 firmware, Hexagon sensor/audio trees, FPC TA, TZ persist
    log("  installing Pixel 5 firmware, Hexagon sensor/ACDB trees, and per-device files...")
    for src_sub, dst_rel in (
        ("fw", "private/var/local/fw"),
        ("hexagon", "private/var/local/hexagon"),
        ("fpc", "private/var/local/fpc"),
        ("tz", "private/var/local/tz"),
    ):
        src_d = fw_stage / src_sub
        if src_d.is_dir():
            dst_d = rootfs_stage / dst_rel
            shutil.copytree(src_d, dst_d, dirs_exist_ok=True)
            _record_fixed_tree_manifest(dst_d, rootfs_stage, manifest, uid=0, gid=0)

    # ---- Stage 5: Pack native APFS rootfs image ----
    stage("pack_apfs", 68, f"Packing {cfg.apfs_size_gb} GiB native APFS rootfs (tools/mkapfs.py)...")
    rootfs_img = cfg.output_dir / f"ios27-redfin-{IOS_BUILD}-{cfg.partition_name}.apfs.img"
    _run(
        [
            sys.executable,
            "-I",
            str(cfg.repo_root / "tools" / "mkapfs.py"),
            "--xattrs",
            "--hardlinks",
            "--cprotect-default",
            "--size-gb",
            str(cfg.apfs_size_gb),
            "-o",
            str(rootfs_img),
            f"iOSRoot27={rootfs_stage},manifest={manifest}",
        ],
        log,
    )
    if not cfg.keep_stage:
        shutil.rmtree(rootfs_stage, ignore_errors=True)

    # ---- Stage 6: Build AVB-signed v3 boot.img ----
    stage("build_boot", 80, "Building AVB-signed Pixel 5 v3 boot.img (shim + XNU + ADT + GPU fw)...")
    cmdline = build_cmdline(
        partition_name=cfg.partition_name,
        enable_touchid=use_touchid,
        extra_args=cfg.extra_bootargs,
    )
    boot_img = cfg.output_dir / f"ios27-redfin-{IOS_BUILD}-{cfg.partition_name}-boot.img"
    kernel_path = find_staged_kernel(oss_root)
    if kernel_path is None:
        raise InstallerError(f"Missing kernel binary under {oss_root / 'kernel'}")
    boot_info = build_boot_image(
        kernel_path=kernel_path,
        shim_lz4_path=oss_root / "shim" / "shim-Image.lz4",
        d421ap_adt_path=ipsw_main["d421ap_adt"],
        gpufw_dir=fw_stage / "gpufw",
        output_boot_img=boot_img,
        cmdline=cmdline,
        enable_touchid=use_touchid,
        repo_root=cfg.repo_root,
        log=log,
    )
    (cfg.output_dir / f"ios27-redfin-{IOS_BUILD}-{cfg.partition_name}.cmdline").write_text(cmdline + "\n", encoding="utf-8")

    # ---- Stage 7: Package TWRP ZIP & optional Android sparse image ----
    outputs: dict[str, Any] = {
        "boot_img": boot_info,
        "rootfs_img": {"path": str(rootfs_img), "size_bytes": rootfs_img.stat().st_size},
    }

    if cfg.make_twrp_zip:
        stage("package_twrp", 86, "Creating TWRP flashable ZIP archive...")
        twrp_zip = cfg.output_dir / f"ios27-redfin-{IOS_BUILD}-{cfg.partition_name}-twrp.zip"
        outputs["twrp_zip"] = build_twrp_zip(
            boot_img=boot_img,
            rootfs_img=rootfs_img,
            output_zip=twrp_zip,
            partition_name=cfg.partition_name,
            enable_touchid=use_touchid,
            cmdline=cmdline,
            gzip_level=cfg.gzip_level,
            log=log,
        )

    if cfg.make_sparse_img:
        stage("package_sparse", 95, "Encoding Android sparse rootfs image (.simg) for direct fastboot...")
        simg_path = cfg.output_dir / f"ios27-redfin-{IOS_BUILD}-{cfg.partition_name}.simg"
        stats = raw_to_sparse(rootfs_img, simg_path)
        outputs["sparse_img"] = {"path": str(simg_path), **stats}

    # Drop the huge 36+ GiB raw APFS image once packaged into TWRP ZIP (unless user opted to keep it)
    if cfg.make_twrp_zip and not cfg.keep_raw_apfs and rootfs_img.is_file():
        raw_gb = rootfs_img.stat().st_size / (1024**3)
        rootfs_img.unlink(missing_ok=True)
        outputs.pop("rootfs_img", None)
        log(f"  removed temporary raw APFS image ({raw_gb:.1f} GiB freed; TWRP ZIP supports both TWRP & direct USB flash)")

    if cfg.auto_clean:
        stage("cleanup", 98, "Cleaning up temporary work files...")
        clean_work_dir(cfg.work_dir, log=log)

    elapsed = round(time.time() - t0, 1)
    summary = {
        "installer_version": __version__,
        "ios_version": IOS_VERSION,
        "ios_build": IOS_BUILD,
        "partition": cfg.partition_name,
        "apfs_size_gb": cfg.apfs_size_gb,
        "touchid_enabled": use_touchid,
        "cmdline": cmdline,
        "elapsed_seconds": elapsed,
        "completed_at": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()),
        "outputs": outputs,
    }
    (cfg.output_dir / "build-summary.json").write_text(json.dumps(summary, indent=2) + "\n", encoding="utf-8")
    stage("done", 100, f"Build complete in {elapsed}s! Ready to flash via TWRP or USB.")
    return summary
