"""Open-source ios27-redfin build pack resolver and packager (`pack-oss`).

Strictly packages ONLY open-source artifacts compiled from this repository
(XNU kernel, boot shim, HakiosMetal, RedwoodAudio, SweetHaptics, SweetFPS,
ios27-shims, bluetool, dash/dropbear/toybox/debug tools, and pacstrip).

Mechanically refuses to include ANY proprietary Apple, Google, or Qualcomm file
(launchd.plist, libBKDM1.dylib, shader cache seeds, firmware, keys, etc.).
"""

from __future__ import annotations

import gzip
import hashlib
import json
import os
import re
import shutil
import subprocess
import tarfile
import time
import zipfile
from pathlib import Path
from typing import Any, Callable

try:
    import tomllib
except ImportError:  # pragma: no cover
    tomllib = None  # type: ignore

from . import InstallerError, REPO_ROOT, __version__, default_pf27_dir
from .catalog import find_executable

LogFn = Callable[[str], None]

OSS_MANIFEST_NAME = "ios27-oss-manifest.json"

# Strict denylist so pack-oss can never include proprietary or device-private files
PROPRIETARY_DENY_RE = re.compile(
    r"(?:^|/)(?:launchd\.plist|libBKDM\d*\.dylib|.*MobileGestalt.*|hmetal-cache-seed.*|fairplay.*)"
    r"|\.(?:ipsw|dmg|aea|im4p|adt|mbn|mdt|b\d\d|wmfw|tlv|acdb|key|ipa|sinf|supf|p12|pem|cal)$"
    r"|(?:^|/)(?:modemst[12]|fsg|fsc|persist|efs\w*)\.img$"
    r"|(?:^|/)(?:fw|hexagon|rmtfs|fpc/ta|dsc-alt)/",
    re.I,
)

KERNEL_FILENAMES = (
    "kernel.development.nami",
    "kernel.release.nami",
    "kernel.development.sweet",
    "kernel.release.sweet",
)

METAL_BUNDLES = (
    ("NamiMetal.bundle", "NamiMetal"),
    ("HakiosMetal.bundle", "HakiosMetal"),
)

# Open-source userland files installed into rootfs (relative to rootfs /); kernel & Metal checked via helpers
OSS_REQUIRED_COMPONENTS = (
    "shim/shim-Image.lz4",
    "rootfs/System/Library/Audio/Plug-Ins/HAL/RedwoodAudio.driver/RedwoodAudio",
)


def find_staged_kernel(oss_root: Path) -> Path | None:
    kdir = oss_root / "kernel"
    for name in KERNEL_FILENAMES:
        p = kdir / name
        if p.is_file():
            return p
    return None


def find_staged_metal(oss_root: Path) -> Path | None:
    ext = oss_root / "rootfs" / "System" / "Library" / "Extensions"
    for bname, exe in METAL_BUNDLES:
        p = ext / bname / exe
        if p.is_file():
            return p
    return None

# Standard toybox-full applet symlinks in /private/var/local/bin/ (matching state/redfin.toml)
TOYBOX_LINKS = (
    "xargs",
    "strings",
    "dd",
    "df",
    "du",
    "printf",
    "echo",
    "hexdump",
    "killall",
    "which",
    "seq",
    "timeout",
    "expr",
    "md5sum",
    "sha1sum",
    "xxd",
    "od",
    "file",
    "watch",
    "time",
    "nohup",
    "printenv",
    "cmp",
    "comm",
    "paste",
    "split",
    "tac",
    "rev",
    "yes",
    "iconv",
    "readelf",
    "uuidgen",
    "hostname",
    "w",
    "who",
    "flock",
)

# Open-source userland files we allow copying from state/redfin.toml or builds/ios27-userland
OSS_BIN_ALLOWLIST = {
    "dash",
    "dropbearmulti",
    "toybox",
    "toybox-full",
    "bluetool",
    "namictl",
    "namifpcd",
    "sweetctl",
    "sweetmon",
    "sweettrace",
    "sweetstate",
    "sctl",
    "oslog",
    "oslogshow",
    "psx",
    "pstack",
    "prefs",
    "lsreg",
    "pmem",
    "pmemsnap",
    "pmem-dump",
    "pvm",
    "openapp",
    "nettest",
    "netsvc",
    "autolock",
    "avplay",
    "mic_test",
    "vtdecode",
    "tsample",
    "tprobe",
    "uiprobe",
    "a2s",
    "imgdump",
    "membw",
    "memwarn",
    "mgask",
    "pimg",
    "surfinuse",
    "xtrafetch",
    "hakios-metal-probe",
    "hmbench",
    "hmbench.metallib",
}

OSS_LIB_ALLOWLIST = {
    "NamiHaptics.dylib",
    "NamiFPS.dylib",
    "SweetHaptics.dylib",
    "SweetFPS.dylib",
    "ios27-shims/sweet_backlight_shim.dylib",
    "ios27-shims/sweet_cb_barrier.dylib",
    "ios27-shims/sweet_mad_shim.dylib",
    "ios27-shims/sweet_poster_shim.dylib",
}


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def assert_non_proprietary_path(rel_path: str) -> None:
    norm = rel_path.replace("\\", "/").lstrip("./")
    if PROPRIETARY_DENY_RE.search(norm):
        raise InstallerError(f"Refusing to pack potentially proprietary/private file into OSS bundle: {norm}")


def _newest_match(base: Path, pattern: str) -> Path | None:
    if not base.is_dir():
        return None
    matches = [p for p in base.glob(pattern) if p.exists()]
    if not matches:
        return None
    matches.sort(key=lambda p: p.stat().st_mtime, reverse=True)
    return matches[0]


def _find_kernel_in_dir(kdir: Path) -> Path | None:
    for base in KERNEL_FILENAMES:
        for name in (base, base + ".gz"):
            p = kdir / name
            if p.is_file():
                return p
    return None


def _extract_shim_from_boot_img(boot_img: Path, out_lz4: Path) -> bool:
    """Extract the open-source shim LZ4 kernel slot from a local redfin-*.img if shim-Image.lz4 isn't standalone."""
    mkb = REPO_ROOT / "tools" / "agent" / "vendor" / "mkbootimg" / "unpack_bootimg.py"
    if not mkb.is_file() or not boot_img.is_file():
        return False
    import sys
    import tempfile

    with tempfile.TemporaryDirectory(prefix="ios27-shim-") as td:
        r = subprocess.run(
            [sys.executable, str(mkb), "--boot_img", str(boot_img), "--out", td],
            capture_output=True,
            text=True,
        )
        kern = Path(td) / "kernel"
        if r.returncode == 0 and kern.is_file() and kern.read_bytes()[:4] == b"\x04\x22\x4d\x18":
            out_lz4.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(kern, out_lz4)
            return True
    return False


def discover_local_oss_sources(
    repo_root: Path = REPO_ROOT,
    pf27_dir: Path | None = None,
) -> dict[str, Any]:
    """Locate locally built open-source ios27-redfin artifacts (kernel, shim, Metal, audio, shims, tools)."""
    pf = pf27_dir or default_pf27_dir()
    manifest_toml = repo_root / "state" / "redfin.toml"
    state_data: dict[str, Any] = {}
    if manifest_toml.is_file() and tomllib is not None:
        try:
            state_data = tomllib.loads(manifest_toml.read_text(encoding="utf-8"))
        except Exception:
            state_data = {}

    # 1. Kernel
    kernel_path: Path | None = None
    for section in ("flashed", "boot"):
        kd = state_data.get(section, {}).get("kernel_dir")
        if kd:
            hit = _find_kernel_in_dir(pf / kd)
            if hit:
                kernel_path = hit
                break
    if kernel_path is None:
        for pat in ("*/kernel.*.nami*", "*/kernel.*.sweet*"):
            cand = _newest_match(pf / "builds" / "xnu", pat)
            if cand:
                kernel_path = cand
                break

    # 2. Boot shim LZ4 (standalone build or extractable from flashed/boot image)
    shim_path: Path | None = _newest_match(pf / "builds" / "shim", "*/shim-Image.lz4")
    if shim_path is None and (repo_root / "shim" / "out" / "Image.lz4").is_file():
        shim_path = repo_root / "shim" / "out" / "Image.lz4"
    shim_fallback_img: Path | None = None
    if shim_path is None:
        for section in ("flashed", "boot"):
            img_name = state_data.get(section, {}).get("image")
            if img_name:
                cand = pf / img_name / f"redfin-{img_name}.img"
                if cand.is_file():
                    shim_fallback_img = cand
                    break

    # 3. NamiMetal.bundle (or legacy HakiosMetal.bundle) & RedwoodAudio.driver
    hmetal_dir: Path | None = None
    audio_dir: Path | None = None
    for b in state_data.get("bundle", []):
        p = b.get("path", "")
        src = b.get("source", "")
        if p == "/System/Library/Extensions/NamiMetal.bundle" and src and (pf / src).is_dir():
            hmetal_dir = pf / src
        elif p == "/System/Library/Extensions/HakiosMetal.bundle" and src and (pf / src).is_dir() and hmetal_dir is None:
            hmetal_dir = pf / src
        elif p == "/System/Library/Audio/Plug-Ins/HAL/RedwoodAudio.driver" and src and (pf / src).is_dir():
            audio_dir = pf / src
    if hmetal_dir is None:
        hmetal_dir = _newest_match(pf / "builds" / "hmetal-mesa", "*/bench/NamiMetal.bundle")
    if hmetal_dir is None:
        hmetal_dir = _newest_match(pf / "builds" / "hmetal-mesa", "*/bench/HakiosMetal.bundle")
    if audio_dir is None:
        audio_dir = _newest_match(
            pf / "builds" / "ios27-userland",
            "*/System/Library/Audio/Plug-Ins/HAL/RedwoodAudio.driver",
        )

    # 4. Individual open-source userland files (strictly allowlisted, never launchd.plist / libBKDM1)
    userland_files: dict[str, Path] = {}
    for entry in state_data.get("file", []):
        phone_path = entry.get("path", "")
        src_rel = entry.get("source", "")
        if not src_rel or src_rel in ("stock", "unknown"):
            continue
        src_p = pf / src_rel
        if not src_p.is_file():
            continue
        if phone_path.startswith("/var/local/bin/"):
            name = phone_path[len("/var/local/bin/") :]
            if name in OSS_BIN_ALLOWLIST:
                userland_files[f"private/var/local/bin/{name}"] = src_p
        elif phone_path.startswith("/var/local/lib/"):
            name = phone_path[len("/var/local/lib/") :]
            if name in OSS_LIB_ALLOWLIST:
                userland_files[f"private/var/local/lib/{name}"] = src_p

    # Fallback scan of newest builds/ios27-userland if state/redfin.toml paths weren't present
    newest_ul = _newest_match(pf / "builds" / "ios27-userland", "*")
    if newest_ul and newest_ul.is_dir():
        for name in OSS_BIN_ALLOWLIST:
            rel = f"private/var/local/bin/{name}"
            cand = newest_ul / "var" / "local" / "bin" / name
            if rel not in userland_files and cand.is_file():
                userland_files[rel] = cand
        for name in OSS_LIB_ALLOWLIST:
            rel = f"private/var/local/lib/{name}"
            cand = newest_ul / "var" / "local" / "lib" / name
            if rel not in userland_files and cand.is_file():
                userland_files[rel] = cand

    # 5. pacstrip host binary (optional; can be compiled from tools/pacstrip/pacstrip.c)
    pacstrip_bin: Path | None = None
    for cand in (
        Path.home() / "redfin27-build" / "tools" / "pacstrip",
        repo_root / "tools" / "pacstrip" / "pacstrip",
    ):
        if cand.is_file() and os.access(cand, os.X_OK):
            pacstrip_bin = cand
            break

    # 6. hm-env.default from repo
    hm_env = repo_root / "metal" / "bench" / "hm-env.default"
    if not hm_env.is_file():
        hm_env = repo_root / "phone" / "hmetal" / "bench" / "hm-env.default"

    missing = []
    if kernel_path is None:
        missing.append("kernel.development.nami")
    if shim_path is None and shim_fallback_img is None:
        missing.append("shim-Image.lz4")
    if hmetal_dir is None:
        missing.append("HakiosMetal.bundle")
    if audio_dir is None:
        missing.append("RedwoodAudio.driver")

    return {
        "ready": len(missing) == 0,
        "missing": missing,
        "kernel": str(kernel_path) if kernel_path else None,
        "shim": str(shim_path) if shim_path else None,
        "shim_fallback_img": str(shim_fallback_img) if shim_fallback_img else None,
        "hakios_metal": str(hmetal_dir) if hmetal_dir else None,
        "redwood_audio": str(audio_dir) if audio_dir else None,
        "hm_env": str(hm_env) if hm_env.is_file() else None,
        "pacstrip": str(pacstrip_bin) if pacstrip_bin else None,
        "userland_file_count": len(userland_files),
        "userland_files": {k: str(v) for k, v in sorted(userland_files.items())},
    }


def ensure_pacstrip(work_dir: Path, oss_dir: Path | None, repo_root: Path, log: LogFn) -> Path:
    """Return an executable host pacstrip binary, compiling tools/pacstrip/pacstrip.c if needed."""
    candidates: list[Path] = []
    if oss_dir:
        candidates.append(oss_dir / "host" / "pacstrip")
    candidates.extend(
        [
            work_dir / "host-tools" / "pacstrip",
            Path.home() / "redfin27-build" / "tools" / "pacstrip",
            repo_root / "tools" / "pacstrip" / "pacstrip",
        ]
    )
    for c in candidates:
        if c.is_file() and os.access(c, os.X_OK):
            return c

    src = repo_root / "tools" / "pacstrip" / "pacstrip.c"
    if not src.is_file():
        raise InstallerError(f"pacstrip binary not found and source {src} is missing.")
    cc = find_executable(("gcc", "clang"))
    if not cc:
        raise InstallerError("Missing gcc/clang to compile tools/pacstrip/pacstrip.c (install gcc + libssl-dev).")
    out = work_dir / "host-tools" / "pacstrip"
    out.parent.mkdir(parents=True, exist_ok=True)
    log(f"Compiling host pacstrip from {src.name} with {Path(cc).name}...")
    proc = subprocess.run(
        [cc, "-O2", "-Wall", "-Wextra", str(src), "-o", str(out), "-lcrypto"],
        capture_output=True,
        text=True,
    )
    if proc.returncode != 0:
        raise InstallerError(f"Failed to compile pacstrip (ensure libssl-dev is installed):\n{proc.stderr}")
    return out


def pack_oss_bundle(
    output_path: Path,
    repo_root: Path = REPO_ROOT,
    pf27_dir: Path | None = None,
    include_host_pacstrip: bool = True,
    log: LogFn = print,
) -> dict[str, Any]:
    """Create a clean, redistributable open-source ios27-redfin release tarball (.tar.gz).

    Contains ZERO proprietary Apple, Google, or Qualcomm files.
    """
    info = discover_local_oss_sources(repo_root=repo_root, pf27_dir=pf27_dir)
    if not info["ready"]:
        raise InstallerError(f"Cannot create open-source bundle; missing local builds: {', '.join(info['missing'])}")

    git_sha = "unknown"
    try:
        r = subprocess.run(["git", "-C", str(repo_root), "rev-parse", "--short=10", "HEAD"], capture_output=True, text=True)
        if r.returncode == 0:
            git_sha = r.stdout.strip()
    except OSError:
        pass

    output_path = Path(output_path)
    output_path.parent.mkdir(parents=True, exist_ok=True)

    import tempfile

    with tempfile.TemporaryDirectory(prefix="ios27-packoss-") as td:
        stage = Path(td) / "ios27-redfin-oss"
        stage.mkdir()

        # 1. Kernel (decompress .gz if stored compressed so bundle always holds raw Mach-O)
        ksrc = Path(info["kernel"])
        kname = ksrc.name[:-3] if ksrc.name.endswith(".gz") else ksrc.name
        kdst = stage / "kernel" / kname
        kdst.parent.mkdir(parents=True, exist_ok=True)
        if ksrc.suffix == ".gz":
            with gzip.open(ksrc, "rb") as fin, open(kdst, "wb") as fout:
                shutil.copyfileobj(fin, fout)
        else:
            shutil.copy2(ksrc, kdst)
        log(f"  + kernel/{kname} ({kdst.stat().st_size // (1024 * 1024)} MiB)")

        # 2. Boot shim LZ4
        sdst = stage / "shim" / "shim-Image.lz4"
        sdst.parent.mkdir(parents=True, exist_ok=True)
        if info["shim"]:
            shutil.copy2(Path(info["shim"]), sdst)
        elif info["shim_fallback_img"]:
            ok = _extract_shim_from_boot_img(Path(info["shim_fallback_img"]), sdst)
            if not ok:
                raise InstallerError("Failed to extract shim-Image.lz4 from local boot image.")
        log(f"  + shim/shim-Image.lz4 ({sdst.stat().st_size // 1024} KiB)")

        # 3. NamiMetal.bundle (or legacy HakiosMetal.bundle) & RedwoodAudio.driver
        hm_src = Path(info["hakios_metal"])
        hm_bname = hm_src.name if hm_src.name.endswith(".bundle") else "NamiMetal.bundle"
        hm_dst = stage / "rootfs" / "System" / "Library" / "Extensions" / hm_bname
        shutil.copytree(hm_src, hm_dst)
        log(f"  + rootfs/System/Library/Extensions/{hm_bname}")

        au_dst = stage / "rootfs" / "System" / "Library" / "Audio" / "Plug-Ins" / "HAL" / "RedwoodAudio.driver"
        shutil.copytree(Path(info["redwood_audio"]), au_dst)
        log("  + rootfs/System/Library/Audio/Plug-Ins/HAL/RedwoodAudio.driver")

        # 4. hm-env.default -> /private/var/local/hmetal/env
        if info["hm_env"]:
            env_dst = stage / "rootfs" / "private" / "var" / "local" / "hmetal" / "env"
            env_dst.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(Path(info["hm_env"]), env_dst)

        # 5. Open-source userland binaries & shims
        for rel, src_str in info["userland_files"].items():
            assert_non_proprietary_path(rel)
            dst = stage / "rootfs" / rel
            dst.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(Path(src_str), dst)
        log(f"  + {len(info['userland_files'])} open-source userland binaries & shims")

        # 6. Host pacstrip (optional)
        if include_host_pacstrip and info["pacstrip"]:
            pdst = stage / "host" / "pacstrip"
            pdst.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(Path(info["pacstrip"]), pdst)
            os.chmod(pdst, 0o755)
            log("  + host/pacstrip")

        # 7. Final strict proprietary audit + manifest generation
        file_hashes: dict[str, dict[str, Any]] = {}
        for p in sorted(stage.rglob("*")):
            if not p.is_file():
                continue
            rel = p.relative_to(stage).as_posix()
            assert_non_proprietary_path(rel)
            st = p.stat()
            file_hashes[rel] = {
                "sha256": sha256_file(p),
                "size": st.st_size,
                "mode": oct(st.st_mode & 0o7777),
            }

        manifest = {
            "schema": 1,
            "name": "ios27-redfin-oss",
            "version": __version__,
            "git_sha": git_sha,
            "created_at": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()),
            "proprietary_files_included": False,
            "license_note": "MIT (original port/drivers/tools/Mesa) and APSL-2.0 (XNU kernel). Zero Apple/Google/Qualcomm proprietary files.",
            "files": file_hashes,
        }
        (stage / OSS_MANIFEST_NAME).write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")

        tmp_out = output_path.with_suffix(output_path.suffix + ".part")
        try:
            with tarfile.open(tmp_out, "w:gz") as tf:
                tf.add(stage, arcname="ios27-redfin-oss")
            os.replace(tmp_out, output_path)
        except Exception:
            tmp_out.unlink(missing_ok=True)
            raise

    out_sha = sha256_file(output_path)
    out_size = output_path.stat().st_size
    log(f"Created clean OSS bundle: {output_path} ({out_size // (1024 * 1024)} MiB, sha256 {out_sha[:16]}...)")
    return {
        "path": str(output_path),
        "size_bytes": out_size,
        "sha256": out_sha,
        "git_sha": git_sha,
        "file_count": len(file_hashes),
    }


def resolve_oss_bundle(
    oss_artifacts: list[dict],
    work_dir: Path,
    repo_root: Path = REPO_ROOT,
    pf27_dir: Path | None = None,
    log: LogFn = print,
) -> Path:
    """Resolve and verify open-source artifacts into work_dir/oss-stage/."""
    stage = work_dir / "oss-stage"

    # Prefer explicit dropped pack (tar/zip/dir) over auto-detected local checkout
    pack_art = next((a for a in oss_artifacts if a["kind"] in ("oss_tar", "oss_zip", "oss_dir")), None)
    if pack_art:
        src = Path(pack_art["path"])
        kind = pack_art["kind"]
        if stage.exists():
            shutil.rmtree(stage)
        stage.mkdir(parents=True, exist_ok=True)

        if kind == "oss_dir":
            log(f"Using open-source pack directory: {src}")
            shutil.copytree(src, stage, dirs_exist_ok=True)
        elif kind == "oss_tar":
            log(f"Unpacking open-source release pack: {src.name}")
            with tarfile.open(src, "r:*") as tf:
                safe = [m for m in tf.getmembers() if not m.name.startswith("/") and ".." not in Path(m.name).parts]
                tf.extractall(stage, members=safe)
        elif kind == "oss_zip":
            log(f"Unpacking open-source release zip: {src.name}")
            with zipfile.ZipFile(src, "r") as zf:
                for m in zf.infolist():
                    if m.filename.startswith("/") or ".." in Path(m.filename).parts:
                        continue
                    zf.extract(m, stage)

        # Locate manifest root (may be nested in ios27-redfin-oss/)
        mf_path = stage / OSS_MANIFEST_NAME
        if not mf_path.is_file():
            nested = list(stage.glob(f"*/{OSS_MANIFEST_NAME}"))
            if nested:
                root = nested[0].parent
            else:
                raise InstallerError(f"Open-source bundle {src} is missing {OSS_MANIFEST_NAME}")
        else:
            root = stage

        manifest = json.loads((root / OSS_MANIFEST_NAME).read_text(encoding="utf-8"))
        for rel, meta in manifest.get("files", {}).items():
            assert_non_proprietary_path(rel)
            fp = root / rel
            if not fp.is_file():
                raise InstallerError(f"Open-source bundle missing declared file: {rel}")
            got = sha256_file(fp)
            if meta.get("sha256") and got != meta["sha256"]:
                raise InstallerError(f"Open-source bundle SHA-256 mismatch for {rel}: {got} != {meta['sha256']}")
        if find_staged_kernel(root) is None:
            raise InstallerError("Open-source bundle missing required component: kernel/kernel.{development,release}.{nami,sweet}")
        if find_staged_metal(root) is None:
            raise InstallerError("Open-source bundle missing required component: rootfs/System/Library/Extensions/{NamiMetal,HakiosMetal}.bundle")
        for req in OSS_REQUIRED_COMPONENTS:
            if not (root / req).is_file():
                raise InstallerError(f"Open-source bundle missing required component: {req}")
        log(f"Verified open-source pack ({len(manifest.get('files', {}))} files, git {manifest.get('git_sha', '?')})")
        return root

    # Local repo / PF27 build fallback
    local_art = next((a for a in oss_artifacts if a["kind"] == "oss_local"), None)
    pf = Path(local_art["path"]) if local_art else (pf27_dir or default_pf27_dir())
    info = discover_local_oss_sources(repo_root=repo_root, pf27_dir=pf)
    if not info["ready"]:
        raise InstallerError(
            "No open-source ios27-redfin build pack found and local builds are incomplete "
            f"(missing: {', '.join(info['missing'])}). Drop an ios27-redfin-oss-*.tar.gz release pack "
            "or build the local repo targets first."
        )

    log(f"Staging open-source artifacts from local ios27-redfin builds ({pf})...")
    if stage.exists():
        shutil.rmtree(stage)
    stage.mkdir(parents=True, exist_ok=True)

    ksrc = Path(info["kernel"])
    kname = ksrc.name[:-3] if ksrc.name.endswith(".gz") else ksrc.name
    kdst = stage / "kernel" / kname
    kdst.parent.mkdir(parents=True, exist_ok=True)
    if ksrc.suffix == ".gz":
        with gzip.open(ksrc, "rb") as fin, open(kdst, "wb") as fout:
            shutil.copyfileobj(fin, fout)
    else:
        shutil.copy2(ksrc, kdst)

    sdst = stage / "shim" / "shim-Image.lz4"
    sdst.parent.mkdir(parents=True, exist_ok=True)
    if info["shim"]:
        shutil.copy2(Path(info["shim"]), sdst)
    elif info["shim_fallback_img"]:
        if not _extract_shim_from_boot_img(Path(info["shim_fallback_img"]), sdst):
            raise InstallerError("Failed to extract shim-Image.lz4 from local boot image.")

    hm_src = Path(info["hakios_metal"])
    hm_bname = hm_src.name if hm_src.name.endswith(".bundle") else "NamiMetal.bundle"
    shutil.copytree(hm_src, stage / "rootfs" / "System" / "Library" / "Extensions" / hm_bname)
    shutil.copytree(
        Path(info["redwood_audio"]),
        stage / "rootfs" / "System" / "Library" / "Audio" / "Plug-Ins" / "HAL" / "RedwoodAudio.driver",
    )
    if info["hm_env"]:
        edst = stage / "rootfs" / "private" / "var" / "local" / "hmetal" / "env"
        edst.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(Path(info["hm_env"]), edst)
    for rel, src_str in info["userland_files"].items():
        assert_non_proprietary_path(rel)
        dst = stage / "rootfs" / rel
        dst.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(Path(src_str), dst)
    if info["pacstrip"]:
        pdst = stage / "host" / "pacstrip"
        pdst.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(Path(info["pacstrip"]), pdst)
        os.chmod(pdst, 0o755)
    return stage
