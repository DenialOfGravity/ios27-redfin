"""Comprehensive host test suite for the ios27-redfin installer (Web UI + CLI + codecs + safety guards).

All tests run 100% locally in temporary directories using synthetic fixtures or mocked subprocesses;
nothing here touches a physical Pixel 5 or commits any proprietary files.
"""

from __future__ import annotations

import gzip
import hashlib
import io
import json
import os
import plistlib
import struct
import subprocess
import sys
import tarfile
import tempfile
import threading
import urllib.error
import urllib.request
import zipfile
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parent.parent.parent
if str(REPO_ROOT) not in sys.path:
    sys.path.insert(0, str(REPO_ROOT))

from installer import InstallerError  # noqa: E402
from installer.builder import (  # noqa: E402
    _record_fixed_tree_manifest,
    _seed_ios27_var_and_prefs,
    build_boot_image,
)
from installer.catalog import (  # noqa: E402
    BOOT_PARTITION_SIZE,
    GPU_BOOT_FW_FILES,
    IOS_BUILD,
    build_cmdline,
)
from installer.cli import build_parser, main as cli_main  # noqa: E402
from installer.device import (  # noqa: E402
    _twrp_gzip_dd_cmd,
    _verify_twrp_chunk,
    flash_device,
    probe_device,
    pull_from_device,
    validate_write_partition,
)
from installer.oss_pack import (  # noqa: E402
    OSS_MANIFEST_NAME,
    assert_non_proprietary_path,
    resolve_oss_bundle,
    sha256_file,
)
from installer.scanner import scan_inputs  # noqa: E402
from installer.server import DEFAULT_PORT, create_server  # noqa: E402
from installer.sparse import (  # noqa: E402
    FBPK_ENTRY_FMT,
    FBPK_HEADER_FMT,
    FBPK_MAGIC,
    extract_fbpk_entry,
    is_fbpk,
    is_sparse,
    parse_fbpk,
    raw_to_sparse,
    sparse_to_raw,
)
from installer.twrp import build_twrp_zip  # noqa: E402


# ---- Helpers for synthetic test fixtures ----

def _make_fake_ipsw(path: Path, products: list[str], build: str = IOS_BUILD, dev_class: str = "d421ap") -> Path:
    bm = {
        "ProductVersion": "27.3",
        "ProductBuildVersion": build,
        "SupportedProductTypes": products,
        "BuildIdentities": [
            {
                "Info": {"DeviceClass": dev_class, "RestoreBehavior": "Erase"},
                "Manifest": {
                    "OS": {"Info": {"Path": "141-81209-101.dmg.aea"}},
                    "Cryptex1,SystemOS": {"Info": {"Path": "141-81129-109.dmg.aea"}},
                    "Cryptex1,AppOS": {"Info": {"Path": "141-82350-110.dmg"}},
                    "DeviceTree": {"Info": {"Path": f"Firmware/all_flash/DeviceTree.{dev_class}.im4p"}},
                },
            }
        ],
    }
    with zipfile.ZipFile(path, "w") as zf:
        zf.writestr("BuildManifest.plist", plistlib.dumps(bm, fmt=plistlib.FMT_XML))
    return path


def _make_fake_fbpk_radio(path: Path, payload: bytes) -> Path:
    hdr_sz = struct.calcsize(FBPK_HEADER_FMT)
    ent_sz = struct.calcsize(FBPK_ENTRY_FMT)
    assert hdr_sz == 84 and ent_sz == 56
    total_sz = hdr_sz + ent_sz + len(payload)
    hdr = struct.pack(FBPK_HEADER_FMT, FBPK_MAGIC, 1, b"SSD:g7250-test", 1, total_sz)
    ent = struct.pack(FBPK_ENTRY_FMT, 1, b"modem", len(payload), total_sz, 0x12345678)
    path.write_bytes(hdr + ent + payload)
    return path


def _make_fake_factory_zip(path: Path) -> Path:
    inner_buf = io.BytesIO()
    with zipfile.ZipFile(inner_buf, "w") as z2:
        z2.writestr("android-info.txt", "require board=redfin\n")
        # Minimal ext4 magic at 1024+56
        ext4 = bytearray(4096)
        ext4[1024 + 56 : 1024 + 58] = b"\x53\xef"
        z2.writestr("vendor.img", bytes(ext4))

    fat_boot = bytearray(512)
    fat_boot[0:3] = b"\xeb\x3c\x90"
    fat_boot[510:512] = b"\x55\xaa"
    hdr_sz = struct.calcsize(FBPK_HEADER_FMT)
    ent_sz = struct.calcsize(FBPK_ENTRY_FMT)
    radio_bytes = (
        struct.pack(FBPK_HEADER_FMT, FBPK_MAGIC, 1, b"SSD:g7250-test", 1, hdr_sz + ent_sz + len(fat_boot))
        + struct.pack(FBPK_ENTRY_FMT, 1, b"modem", len(fat_boot), hdr_sz + ent_sz + len(fat_boot), 0)
        + bytes(fat_boot)
    )
    with zipfile.ZipFile(path, "w") as zf:
        zf.writestr("redfin-up1a.test/radio-redfin-g7250-test.img", radio_bytes)
        zf.writestr("redfin-up1a.test/image-redfin-up1a.test.zip", inner_buf.getvalue())
    return path


def _make_fake_oss_tar(path: Path, tamper: bool = False) -> Path:
    with tempfile.TemporaryDirectory() as td:
        root = Path(td) / "ios27-redfin-oss"
        files_spec = {
            "kernel/kernel.development.sweet": b"FAKEKERN" * 64,
            "shim/shim-Image.lz4": b"\x04\x22\x4d\x18" + b"\x00" * 64,
            "rootfs/System/Library/Extensions/HakiosMetal.bundle/HakiosMetal": b"HM" * 32,
            "rootfs/System/Library/Audio/Plug-Ins/HAL/RedwoodAudio.driver/RedwoodAudio": b"RA" * 32,
            "rootfs/private/var/local/bin/dash": b"DASH" * 16,
        }
        manifest_files = {}
        for rel, content in files_spec.items():
            fp = root / rel
            fp.parent.mkdir(parents=True, exist_ok=True)
            fp.write_bytes(content)
            h = hashlib.sha256(content).hexdigest()
            if tamper and rel.startswith("kernel/"):
                h = "0" * 64
            manifest_files[rel] = {"sha256": h, "size": len(content), "mode": "0o755"}
        manifest = {
            "schema": 1,
            "name": "ios27-redfin-oss",
            "version": "0.1.0",
            "git_sha": "deadbeef01",
            "proprietary_files_included": False,
            "files": manifest_files,
        }
        (root / OSS_MANIFEST_NAME).write_text(json.dumps(manifest), encoding="utf-8")
        with tarfile.open(path, "w:gz") as tf:
            tf.add(root, arcname="ios27-redfin-oss")
    return path


def _make_minimal_macho_kernel(path: Path) -> Path:
    """Create a minimal valid 64-bit ARM64 Mach-O with __TEXT segment + LC_UNIXTHREAD for mkpayload.py."""
    # Single __TEXT segment covering file [0..0x4000] mapped at 0xfffffe0007004000 (fileoff=0)
    page = 0x4000
    vmaddr = 0xFFFFFE0008000000
    entry_pc = vmaddr + 0x1000

    # LC_SEGMENT_64 (72 bytes, 0 sections)
    seg_cmd = struct.pack(
        "<II16sQQQQIIII",
        0x19,  # LC_SEGMENT_64
        72,
        b"__TEXT".ljust(16, b"\x00"),
        vmaddr,
        page,
        0,
        page,
        5,
        5,
        0,
        0,
    )
    # LC_UNIXTHREAD: header (8) + flavor (4) + count (4) + arm_thread_state64 (34 * 8 = 272) = 288
    regs = [0] * 34
    regs[32] = entry_pc  # pc
    thread_cmd = struct.pack("<IIII", 0x5, 16 + 34 * 8, 6, 68) + struct.pack("<34Q", *regs)
    cmds = seg_cmd + thread_cmd
    mach_hdr = struct.pack("<8I", 0xFEEDFACF, 0x0100000C, 0, 2, 2, len(cmds), 0, 0)
    blob = bytearray(page)
    blob[: len(mach_hdr)] = mach_hdr
    blob[len(mach_hdr) : len(mach_hdr) + len(cmds)] = cmds
    path.write_bytes(bytes(blob))
    return path


def _make_minimal_d421ap_adt(path: Path) -> Path:
    """Create a tiny valid D421AP-shaped Apple DeviceTree for testing mkadt.py + build_boot_image."""
    tools_dir = REPO_ROOT / "tools"
    if str(tools_dir) not in sys.path:
        sys.path.insert(0, str(tools_dir))
    import adt  # noqa: E402

    def node(name: str, props: list[tuple[str, bytes]], children=None):
        n = adt.Node()
        n.props = [("name", 0, name.encode() + b"\x00")] + [(k, 0, v) for k, v in props]
        n.children = children or []
        return n

    haptics = node("haptics", [("AAPL,phandle", struct.pack("<I", 3)), ("actuator-type", b"closed-loop\x00")])
    product = node(
        "product",
        [
            ("AAPL,phandle", struct.pack("<I", 2)),
            ("product-name", b"iPhone 11 Pro\x00"),
            ("baseband-chipset", b"ice19\x00"),
        ],
        [haptics],
    )
    backlight = node(
        "backlight",
        [
            ("AAPL,phandle", struct.pack("<I", 4)),
            ("max-nit-value", struct.pack("<I", 800)),
            ("LmaxProduct", struct.pack("<I", 800 << 16)),
        ],
    )
    root = node("device-tree", [("AAPL,phandle", struct.pack("<I", 1))], [product, backlight])
    path.write_bytes(adt.serialize(root))
    return path


# ---- 1. Sparse image & FBPK tests ----

def test_sparse_roundtrip_and_zero_compression(tmp_path: Path):
    raw_in = tmp_path / "in.img"
    simg = tmp_path / "out.simg"
    raw_out = tmp_path / "roundtrip.img"

    blk = 4096
    # 64 blocks: mixed non-zero data + large zero gaps + non-zero tail
    buf = bytearray(64 * blk)
    buf[0 : 3 * blk] = os.urandom(3 * blk)
    buf[20 * blk : 22 * blk] = b"\xAB" * (2 * blk)
    buf[63 * blk : 64 * blk] = os.urandom(blk)
    raw_in.write_bytes(bytes(buf))

    assert not is_sparse(raw_in)
    stats = raw_to_sparse(raw_in, simg, block_size=blk)
    assert is_sparse(simg)
    assert stats["raw_blocks"] == 6
    assert stats["skipped_blocks"] == 58
    assert stats["sparse_bytes"] < len(buf) // 4

    out_len = sparse_to_raw(simg, raw_out)
    assert out_len == len(buf)
    assert raw_out.read_bytes() == bytes(buf)


def test_fbpk_parse_and_extract(tmp_path: Path):
    fat_payload = bytearray(2048)
    fat_payload[0:3] = b"\xeb\x3c\x90"
    fat_payload[510:512] = b"\x55\xaa"
    fat_payload[1024:1032] = b"MODEMIMG"

    radio = _make_fake_fbpk_radio(tmp_path / "radio-redfin-test.img", bytes(fat_payload))
    assert is_fbpk(radio)
    ver, entries = parse_fbpk(radio)
    assert ver == "SSD:g7250-test"
    assert len(entries) == 1 and entries[0].name == "modem"

    out_fat = tmp_path / "modem.fat"
    sz = extract_fbpk_entry(radio, out_fat, entry_name="modem")
    assert sz == len(fat_payload)
    assert out_fat.read_bytes() == bytes(fat_payload)

    # Also test raw FAT passthrough
    out_fat2 = tmp_path / "modem2.fat"
    sz2 = extract_fbpk_entry(out_fat, out_fat2, entry_name="modem")
    assert sz2 == len(fat_payload)
    assert out_fat2.read_bytes() == bytes(fat_payload)


# ---- 2. Catalog, cmdline & proprietary exclusion tests ----

def test_build_cmdline_variants():
    cl_default = build_cmdline(partition_name="userdata", enable_touchid=False)
    assert "rd=ufsroot0 ufsroot=userdata " in cl_default
    assert "sweettouchid=1" not in cl_default
    assert "sweetdsc=6" not in cl_default

    cl_tid = build_cmdline(partition_name="ios27", enable_touchid=True, extra_args=["sweetfb_hz=60"])
    assert "rd=ufsroot0 ufsroot=ios27 " in cl_tid
    assert "sweettouchid=1 sweetdsc=6" in cl_tid
    assert "sweetfb_hz=60" in cl_tid


def test_proprietary_denylist_blocks_apple_and_firmware():
    forbidden = [
        "rootfs/System/Library/xpc/launchd.plist",
        "rootfs/private/var/local/dsc-alt/libBKDM1.dylib",
        "hmetal-cache-seed.tgz",
        "fw/adsp.mdt",
        "fw/adsp.b00",
        "fw/modem/549_38_0.mbn",
        "fw/rmtfs/modemst1.img",
        "persist.img",
        "foo/bar/secret.key",
        "iPhone12,3.ipsw",
        "141-81209-101.dmg.aea",
    ]
    for p in forbidden:
        with pytest.raises(InstallerError):
            assert_non_proprietary_path(p)

    # Clean OSS paths pass
    for ok in (
        "kernel/kernel.development.sweet",
        "shim/shim-Image.lz4",
        "rootfs/System/Library/Extensions/HakiosMetal.bundle/HakiosMetal",
        "rootfs/private/var/local/bin/sweetctl",
        "host/pacstrip",
    ):
        assert_non_proprietary_path(ok)


# ---- 3. Smart input scanner & OSS pack verification ----

def test_scanner_classifies_all_slots(tmp_path: Path):
    inp = tmp_path / "inputs"
    inp.mkdir()

    _make_fake_ipsw(inp / "iPhone12,3,iPhone12,5_27.3_24C69_Restore.ipsw", ["iPhone12,3", "iPhone12,5"], IOS_BUILD, "d421ap")
    _make_fake_ipsw(inp / "iPhone14,6_27.3_24C69_Restore.ipsw", ["iPhone14,6"], IOS_BUILD, "d49ap")
    _make_fake_ipsw(inp / "iPhone16,1_27.3_24C69_Restore.ipsw", ["iPhone16,1"], IOS_BUILD, "d83ap")
    _make_fake_factory_zip(inp / "redfin-up1a.231105.001.b2-factory-deadbeef.zip")
    _make_fake_oss_tar(inp / "ios27-redfin-oss-test.tar.gz")
    (inp / "id_ed25519.pub").write_text("ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAAITest user@host\n", encoding="utf-8")
    (inp / "twrp-3.7.0_11-0-redfin.img").write_bytes(b"ANDROID!" + b"\x00" * 4096)

    # Per-device backup directory
    dev_dir = inp / "device-backup"
    (dev_dir / "rmtfs").mkdir(parents=True)
    for n in ("modemst1.img", "modemst2.img", "fsg.img", "fsc.img"):
        (dev_dir / "rmtfs" / n).write_bytes(b"\x01" * 4096)
    (dev_dir / "persist" / "sensors").mkdir(parents=True)
    (dev_dir / "persist" / "sensors" / "als.csv").write_text("1,2,3\n", encoding="utf-8")

    report = scan_inputs(input_dir=inp, pf27_dir=tmp_path / "no-pf27", work_dir=tmp_path)
    assert report["can_build"] is True
    assert report["touchid_available"] is True
    slots = {s["id"]: s for s in report["slots"]}
    for sid in ("ipsw_main", "pixel_factory", "oss_bundle", "pixel_device_unique", "ipsw_touchid", "ssh_pubkey", "twrp_img"):
        assert slots[sid]["status"] == "ready", f"Expected {sid} ready, got {slots[sid]}"
    assert len(report["unrecognized"]) == 1
    assert report["unrecognized"][0]["kind"] == "wrong_ipsw"


def test_oss_pack_sha_verification_and_tamper_detection(tmp_path: Path):
    good = _make_fake_oss_tar(tmp_path / "good.tar.gz", tamper=False)
    stage = resolve_oss_bundle([{"kind": "oss_tar", "path": str(good)}], work_dir=tmp_path / "w1", log=lambda _: None)
    assert (stage / "kernel" / "kernel.development.sweet").is_file()

    bad = _make_fake_oss_tar(tmp_path / "bad.tar.gz", tamper=True)
    with pytest.raises(InstallerError, match="SHA-256 mismatch"):
        resolve_oss_bundle([{"kind": "oss_tar", "path": str(bad)}], work_dir=tmp_path / "w2", log=lambda _: None)


# ---- 4. Real AVB boot.img build pipeline & TWRP ZIP packaging ----

def test_build_boot_image_and_twrp_zip_end_to_end(tmp_path: Path):
    kern = _make_minimal_macho_kernel(tmp_path / "kernel.development.sweet")
    shim = tmp_path / "shim-Image.lz4"
    shim.write_bytes(b"\x04\x22\x4d\x18" + b"\x40\x40\xc0\x00" + b"\x00" * 1024)
    d421_adt = _make_minimal_d421ap_adt(tmp_path / "d421ap.adt")
    gpufw = tmp_path / "gpufw"
    gpufw.mkdir()
    for fn in GPU_BOOT_FW_FILES:
        (gpufw / fn).write_bytes(b"FW" + fn.encode() + b"\x00" * 64)

    boot_out = tmp_path / "ios27-boot.img"
    cmdline = build_cmdline("userdata", enable_touchid=True)
    binfo = build_boot_image(
        kernel_path=kern,
        shim_lz4_path=shim,
        d421ap_adt_path=d421_adt,
        gpufw_dir=gpufw,
        output_boot_img=boot_out,
        cmdline=cmdline,
        enable_touchid=True,
        repo_root=REPO_ROOT,
        log=lambda _: None,
    )
    assert boot_out.is_file()
    assert boot_out.stat().st_size == BOOT_PARTITION_SIZE
    assert boot_out.read_bytes()[:8] == b"ANDROID!"

    # Verify AVB footer with avbtool info_image
    avbtool = REPO_ROOT / "tools" / "agent" / "vendor" / "avb" / "avbtool.py"
    info_r = subprocess.run([sys.executable, str(avbtool), "info_image", "--image", str(boot_out)], capture_output=True, text=True)
    assert info_r.returncode == 0, info_r.stderr
    assert "Partition Name:        boot" in info_r.stdout

    # Build a synthetic 6 MiB rootfs with chunk_mib=2 (chunk 0 non-zero, chunk 1 all-zero, chunk 2 non-zero)
    rootfs = tmp_path / "rootfs.apfs.img"
    c0 = b"NXSB" + os.urandom(2 * 1024 * 1024 - 4)
    c1 = b"\x00" * (2 * 1024 * 1024)
    c2 = b"TAIL" + os.urandom(2 * 1024 * 1024 - 4)
    rootfs.write_bytes(c0 + c1 + c2)

    twrp_zip = tmp_path / "ios27-twrp.zip"
    tinfo = build_twrp_zip(
        boot_img=boot_out,
        rootfs_img=rootfs,
        output_zip=twrp_zip,
        partition_name="userdata",
        enable_touchid=True,
        cmdline=cmdline,
        chunk_mib=2,
        gzip_level=1,
        log=lambda _: None,
    )
    assert tinfo["total_chunks"] == 3
    assert tinfo["non_zero_chunks"] == 2  # middle zero slice skipped!

    with zipfile.ZipFile(twrp_zip, "r") as zf:
        names = set(zf.namelist())
        assert "META-INF/com/google/android/update-binary" in names
        assert "META-INF/com/google/android/updater-script" in names
        assert "boot.img" in names
        assert "manifest.json" in names
        assert "rootfs/chunks.tsv" in names
        assert "rootfs/chunk-000.gz" in names
        assert "rootfs/chunk-001.gz" not in names  # zero-only slice omitted
        assert "rootfs/chunk-002.gz" in names

        # Verify update-binary has valid POSIX sh syntax!
        ub_script = tmp_path / "update-binary"
        ub_script.write_bytes(zf.read("META-INF/com/google/android/update-binary"))
        sh_chk = subprocess.run(["sh", "-n", str(ub_script)], capture_output=True, text=True)
        assert sh_chk.returncode == 0, f"update-binary syntax error: {sh_chk.stderr}"

        # Verify boot.img & chunk reconstruction
        assert hashlib.sha256(zf.read("boot.img")).hexdigest() == binfo["sha256"]
        assert gzip.decompress(zf.read("rootfs/chunk-000.gz")) == c0
        assert gzip.decompress(zf.read("rootfs/chunk-002.gz")) == c2


# ---- 5. Device safety guardrails & mocked USB operations ----

def test_device_partition_safety_guards():
    for ok in ("boot", "boot_a", "boot_b", "userdata", "ios27"):
        validate_write_partition(ok)
    for bad in ("abl_a", "xbl_a", "tz_a", "modem_a", "vendor_a", "persist", "modemst1", "fsg", "bootloader", "super", "system_a"):
        with pytest.raises(InstallerError, match="SAFETY REFUSAL"):
            validate_write_partition(bad)


def test_device_probe_and_dry_run_flash_mocked(tmp_path: Path):
    def fake_twrp_runner(cmd: list[str], timeout: int = 30) -> subprocess.CompletedProcess[bytes]:
        joined = " ".join(cmd)
        if "devices -l" in joined:
            return subprocess.CompletedProcess(cmd, 0, b"List of devices attached\nFAKE123 recovery product:redfin\n", b"")
        if "getprop ro.product.device" in joined:
            return subprocess.CompletedProcess(cmd, 0, b"redfin\nredfin\n_a\n", b"")
        if "blockdev --getsize64" in joined:
            return subprocess.CompletedProcess(cmd, 0, b"userdata 68719476736\nios27 48434806784\n", b"")
        return subprocess.CompletedProcess(cmd, 0, b"", b"")

    st = probe_device(runner=fake_twrp_runner)
    assert st.connected is True
    assert st.mode == "twrp"
    assert st.is_redfin is True
    assert st.slot == "_a"
    assert st.partitions["userdata"] == 68719476736
    assert st.partitions["ios27"] == 48434806784

    # Flash-full without confirmed=True MUST fail
    boot = tmp_path / "boot.img"
    rootfs = tmp_path / "rootfs.apfs.img"
    boot.write_bytes(b"ANDROID!" + b"\x00" * 4096)
    rootfs.write_bytes(b"\x01" * 4096)
    with pytest.raises(InstallerError, match="confirmation"):
        flash_device(mode="flash-full", boot_img=boot, rootfs_img=rootfs, partition_name="userdata", confirmed=False, runner=fake_twrp_runner)

    # Dry-run modes succeed cleanly without touching hardware
    r1 = flash_device(mode="ram-boot", boot_img=boot, dry_run=True, log=lambda _: None, runner=fake_twrp_runner)
    assert r1["dry_run"] is True
    r2 = flash_device(mode="flash-full", boot_img=boot, rootfs_img=rootfs, partition_name="userdata", dry_run=True, log=lambda _: None, runner=fake_twrp_runner)
    assert r2["dry_run"] is True
    # Dry-run flash-full works from twrp_zip alone (without keeping a 36 GiB raw rootfs.apfs.img)
    twrp_zip = tmp_path / "test-twrp.zip"
    build_twrp_zip(boot, rootfs, twrp_zip, partition_name="userdata", chunk_mib=1, log=lambda _: None)
    r2b = flash_device(
        mode="flash-full",
        boot_img=boot,
        twrp_zip=twrp_zip,
        partition_name="userdata",
        dry_run=True,
        log=lambda _: None,
        runner=fake_twrp_runner,
    )
    assert r2b["dry_run"] is True and r2b["method"] == "twrp-zip-stream"

    r3 = pull_from_device(tmp_path / "pulled", dry_run=True, log=lambda _: None, runner=fake_twrp_runner)
    assert r3["dry_run"] is True


# ---- 6. Local Web UI HTTP API, CSRF & streaming upload tests ----

def test_web_ui_server_api_security_and_upload(tmp_path: Path):
    httpd, state = create_server(
        host="127.0.0.1",
        port=0,
        inputs_dir=tmp_path / "inputs",
        output_dir=tmp_path / "out",
        work_dir=tmp_path / "work",
        repo_root=REPO_ROOT,
        pf27_dir=tmp_path / "no-pf27",
    )
    port = httpd.server_address[1]
    base = f"http://127.0.0.1:{port}"
    th = threading.Thread(target=httpd.serve_forever, daemon=True)
    th.start()
    try:
        # 1. GET / injects session token
        html = urllib.request.urlopen(f"{base}/").read().decode("utf-8")
        assert state.token in html
        assert "ios27-redfin Installer" in html

        # 2. Static assets serve cleanly
        js = urllib.request.urlopen(f"{base}/assets/app.js").read().decode("utf-8")
        assert "/api/upload" in js

        # 3. GET /api/status returns structured scan
        status = json.loads(urllib.request.urlopen(f"{base}/api/status").read().decode("utf-8"))
        assert "slots" in status and "tools" in status

        # 4. POST without CSRF token is rejected with 403
        req_unauth = urllib.request.Request(f"{base}/api/add-path", data=b"{}", method="POST")
        with pytest.raises(urllib.error.HTTPError) as exc:
            urllib.request.urlopen(req_unauth)
        assert exc.value.code == 403

        # 5. Path traversal upload is rejected with 400
        req_trav = urllib.request.Request(
            f"{base}/api/upload?filename=../escape.txt",
            data=b"bad",
            method="POST",
            headers={"X-Installer-Token": state.token},
        )
        with pytest.raises(urllib.error.HTTPError) as exc2:
            urllib.request.urlopen(req_trav)
        assert exc2.value.code == 400

        # 6. Streamed upload of SSH key succeeds and marks slot ready
        pub_bytes = b"ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAAIWebUITest user@pixel5\n"
        req_up = urllib.request.Request(
            f"{base}/api/upload?filename=mykey.pub",
            data=pub_bytes,
            method="POST",
            headers={"X-Installer-Token": state.token, "Content-Type": "application/octet-stream"},
        )
        res = json.loads(urllib.request.urlopen(req_up).read().decode("utf-8"))
        assert res["ok"] is True
        assert res["bytes"] == len(pub_bytes)
        ssh_slot = next(s for s in res["scan"]["slots"] if s["id"] == "ssh_pubkey")
        assert ssh_slot["status"] == "ready"

        # 7. POST /api/clean-work frees temporary files in work_dir
        junk = tmp_path / "work" / "junk.bin"
        junk.write_bytes(b"X" * (2 * 1024 * 1024))
        req_clean = urllib.request.Request(
            f"{base}/api/clean-work",
            data=b"{}",
            method="POST",
            headers={"X-Installer-Token": state.token, "Content-Type": "application/json"},
        )
        cres = json.loads(urllib.request.urlopen(req_clean).read().decode("utf-8"))
        assert cres["ok"] is True
        assert cres["freed_bytes"] >= 2 * 1024 * 1024
        assert not junk.exists()
    finally:
        httpd.shutdown()
        httpd.server_close()


# ---- 7. CLI smoke tests ----

def test_cli_guide_and_check_json(tmp_path: Path, capsys):
    assert cli_main(["guide"]) == 0
    out = capsys.readouterr().out
    assert "iPhone12,3" in out
    assert "redfin" in out

    rc = cli_main(["check", "--inputs", str(tmp_path / "empty"), "--pf27", str(tmp_path / "none"), "--json"])
    assert rc == 1  # required inputs missing
    data = json.loads(capsys.readouterr().out)
    assert data["can_build"] is False
    assert "ipsw_main" in data["required_missing"]


# ---- 8. INS-02 regression tests (fresh-install prefs, hmetal cache mode, chunk integrity, port) ----

def test_ins02_seed_prefs_and_hmetal_cache_sticky_mode(tmp_path: Path):
    root = tmp_path / "rootfs"
    root.mkdir()
    manifest = tmp_path / "manifest.tsv"
    manifest.write_text("", encoding="utf-8")

    _seed_ios27_var_and_prefs(root, manifest, REPO_ROOT, None, log=lambda _: None)

    va_plist = root / "private/var/mobile/Library/Preferences/com.apple.audio.virtualaudio.plist"
    assert va_plist.is_file()
    assert plistlib.loads(va_plist.read_bytes())["BuiltInMicSelection"] == 1

    cc_plist = root / "private/var/wireless/Library/Preferences/com.apple.commcenter.device_specific_nobackup.plist"
    assert cc_plist.is_file()
    assert plistlib.loads(cc_plist.read_bytes())["kPostponementTicket"] == {}

    # Re-scanning private/var/local/hmetal must NOT clobber cache's sticky 01777 mode back to 0755!
    hmetal_dir = root / "private/var/local/hmetal"
    (hmetal_dir / "env").write_text("HM_SCALAR_ALU=1\n", encoding="utf-8")
    _record_fixed_tree_manifest(hmetal_dir, root, manifest, uid=0, gid=0)

    cache_entries = [
        ln.split("\t")
        for ln in manifest.read_text(encoding="utf-8").splitlines()
        if ln.endswith("\tprivate/var/local/hmetal/cache")
    ]
    assert cache_entries, "expected manifest entry for private/var/local/hmetal/cache"
    # The final manifest entry (which wins in mkapfs.py) must retain 01777 (0o41777 = S_IFDIR | 0o1777).
    assert int(cache_entries[-1][0], 8) & 0o7777 == 0o1777


def test_ins02_chunk_sha_verification_and_posix_pipe_error_detection(tmp_path: Path):
    raw = b"APFS_CHUNK_PAYLOAD" * 4096
    gz = gzip.compress(raw)
    gz_sha = hashlib.sha256(gz).hexdigest()
    raw_sha = hashlib.sha256(raw).hexdigest()

    # Valid chunk passes
    _verify_twrp_chunk(gz, idx_str="000", expected_raw_bytes=len(raw), expected_gz_sha=gz_sha, expected_raw_sha=raw_sha)

    # Bad gz_sha fails
    with pytest.raises(InstallerError, match="compressed SHA-256 mismatch"):
        _verify_twrp_chunk(gz, idx_str="000", expected_raw_bytes=len(raw), expected_gz_sha="0" * 64, expected_raw_sha=raw_sha)

    # Bad raw_sha fails
    with pytest.raises(InstallerError, match="raw SHA-256 mismatch"):
        _verify_twrp_chunk(gz, idx_str="000", expected_raw_bytes=len(raw), expected_gz_sha=gz_sha, expected_raw_sha="f" * 64)

    # Corrupt gzip fails
    bad_gz = gz[: len(gz) // 2]
    with pytest.raises(InstallerError, match="gzip integrity"):
        _verify_twrp_chunk(bad_gz, idx_str="000", expected_raw_bytes=len(raw), expected_gz_sha="", expected_raw_sha=raw_sha)

    # POSIX /bin/sh pipeline catches gzip -dc failure without pipefail!
    out_file = tmp_path / "target.img"
    out_file.write_bytes(b"\x00" * (2 * 1024 * 1024))
    cmd = _twrp_gzip_dd_cmd(str(out_file), "0")

    ok_res = subprocess.run(["sh", "-c", cmd], input=gz, capture_output=True)
    assert ok_res.returncode == 0, ok_res.stderr
    assert out_file.read_bytes()[: len(raw)] == raw

    bad_res = subprocess.run(["sh", "-c", cmd], input=bad_gz, capture_output=True)
    assert bad_res.returncode != 0, "POSIX sh pipeline must fail when gzip -dc fails on truncated/corrupt input"


def test_ins02_twrp_update_binary_verifies_chunk_shas(tmp_path: Path):
    boot = tmp_path / "boot.img"
    rootfs = tmp_path / "rootfs.apfs.img"
    boot.write_bytes(b"ANDROID!" + b"\x00" * 4096)
    rootfs.write_bytes(b"NXSB" + b"\x11" * (1024 * 1024 - 4))
    zpath = tmp_path / "out.zip"
    build_twrp_zip(boot, rootfs, zpath, partition_name="userdata", chunk_mib=1, log=lambda _: None)

    with zipfile.ZipFile(zpath, "r") as zf:
        ub = zf.read("META-INF/com/google/android/update-binary").decode("utf-8")
    assert "GOT_GZ_SHA" in ub and "GOT_RAW_SHA" in ub and "GZ_RC" in ub
    ub_path = tmp_path / "update-binary"
    ub_path.write_text(ub, encoding="utf-8")
    assert subprocess.run(["sh", "-n", str(ub_path)], capture_output=True).returncode == 0


def test_ins02_default_port_avoids_sweetmon_8765():
    assert DEFAULT_PORT == 8766
    assert DEFAULT_PORT != 8765
    args = build_parser().parse_args(["ui"])
    assert args.port == 8766


# ---- 9. SYS-10 Phase 2 tests (declarative device.toml packs, minimal cmdline, gen-board sync) ----


def test_sys10_device_pack_and_minimal_cmdline(tmp_path: Path):
    from installer.catalog import ACTIVE_DEVICE, list_device_profiles, load_device_profile

    assert "redfin" in list_device_profiles()
    assert ACTIVE_DEVICE.codename == "redfin"
    assert ACTIVE_DEVICE.soc == "sm7250"
    assert ACTIVE_DEVICE.gpu_chip_id == 0x06020000
    assert len(ACTIVE_DEVICE.soc_addrs) >= 26

    # Minimal cmdline shrinks 42+ flags down to 6 flags (8 with Touch ID), relying on nami_board_gen.h defaults
    cl_min = build_cmdline(partition_name="ios27", enable_touchid=False, minimal=True)
    assert cl_min == "debug=12 serial=1 cpus=8 keepsyms=1 rd=ufsroot0 ufsroot=ios27"
    cl_min_tid = build_cmdline(partition_name="ios27", enable_touchid=True, minimal=True, extra_args=["sweetgpu=0"])
    assert cl_min_tid.split() == [
        "debug=12", "serial=1", "cpus=8", "keepsyms=1", "rd=ufsroot0", "ufsroot=ios27",
        "sweettouchid=1", "sweetdsc=6", "sweetgpu=0",
    ]

    # Synthetic second device pack proves installer is device-agnostic
    bramble_dir = tmp_path / "bramble"
    bramble_dir.mkdir()
    redfin_toml = (REPO_ROOT / "devices" / "redfin" / "device.toml").read_text(encoding="utf-8")
    bramble_toml = redfin_toml.replace('codename = "redfin"', 'codename = "bramble"').replace(
        'model = "Google Pixel 5"', 'model = "Google Pixel 4a (5G)"'
    )
    (bramble_dir / "device.toml").write_text(bramble_toml, encoding="utf-8")
    assert list_device_profiles(tmp_path) == ["bramble"]
    prof = load_device_profile("bramble", devices_dir=tmp_path)
    assert prof.codename == "bramble"
    assert prof.model == "Google Pixel 4a (5G)"
    assert "ufsroot=userdata" in build_cmdline(device=prof, minimal=True)


def test_sys10_gen_board_header_in_sync():
    res = subprocess.run(
        [sys.executable, str(REPO_ROOT / "tools" / "gen-board.py"), "redfin", "--check"],
        capture_output=True,
        text=True,
    )
    assert res.returncode == 0, res.stderr + res.stdout
    assert "gen-board: ok" in res.stdout
