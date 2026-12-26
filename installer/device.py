"""Safe USB device operations for Google Pixel 5 (redfin): probe, read-only pull, and flash.

Hard safety guardrails:
  - Strictly verifies target device is Pixel 5 ('redfin') before any write or pull.
  - NEVER touches firmware partitions (abl, xbl, tz, modem, vendor, persist, bootloader, etc.).
  - NEVER locks the bootloader.
  - Writable partition allowlist: ONLY boot, boot_a, boot_b, userdata, ios27.
  - Supports dry_run=True and injectable CommandRunner for deterministic host testing.
"""

from __future__ import annotations

import gzip
import hashlib
import io
import json
import os
import re
import shutil
import subprocess
import tarfile
import time
import zipfile
import zlib
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any, Callable

from . import InstallerError
from .catalog import PIXEL_CODENAME, find_executable

LogFn = Callable[[str], None]
RunnerFn = Callable[[list[str], int], subprocess.CompletedProcess[bytes]]

ALLOWED_WRITE_PARTITIONS = frozenset({"boot", "boot_a", "boot_b", "userdata", "ios27"})
FORBIDDEN_PARTITION_RE = re.compile(
    r"^(?:abl|xbl|tz|hyp|aop|devcfg|keymaster|modem|bluetooth|dsp|vendor|system|product|"
    r"dtbo|vbmeta|bootloader|radio|persist|modemst[12]|fsg|fsc|frp|misc|metadata|super)(?:_[ab])?$",
    re.I,
)


def _default_runner(cmd: list[str], timeout: int = 30) -> subprocess.CompletedProcess[bytes]:
    return subprocess.run(cmd, capture_output=True, timeout=timeout)


def _winpath_if_exe(exe: str, path: Path) -> str:
    """Convert WSL Linux paths to Windows paths when calling Windows adb.exe / fastboot.exe."""
    if exe.lower().endswith(".exe") and shutil.which("wslpath"):
        r = subprocess.run(["wslpath", "-w", str(path)], capture_output=True, text=True)
        if r.returncode == 0 and r.stdout.strip():
            return r.stdout.strip()
    return str(path)


def validate_write_partition(partition: str) -> None:
    if partition not in ALLOWED_WRITE_PARTITIONS or FORBIDDEN_PARTITION_RE.match(partition):
        raise InstallerError(
            f"SAFETY REFUSAL: writing to partition '{partition}' is forbidden. "
            f"Allowed partitions: {sorted(ALLOWED_WRITE_PARTITIONS)}."
        )


@dataclass
class DeviceStatus:
    connected: bool = False
    mode: str = "none"  # "none" | "android" | "twrp" | "fastboot"
    serial: str = ""
    product: str = ""
    is_redfin: bool = False
    unlocked: bool | None = None
    slot: str = ""
    partitions: dict[str, int] = field(default_factory=dict)  # partition_name -> size_bytes
    adb_path: str | None = None
    fastboot_path: str | None = None
    note: str = ""

    def to_dict(self) -> dict[str, Any]:
        return {
            "connected": self.connected,
            "mode": self.mode,
            "serial": self.serial,
            "product": self.product,
            "is_redfin": self.is_redfin,
            "unlocked": self.unlocked,
            "slot": self.slot,
            "partitions": self.partitions,
            "adb_available": self.adb_path is not None,
            "fastboot_available": self.fastboot_path is not None,
            "note": self.note,
        }


def probe_device(runner: RunnerFn = _default_runner) -> DeviceStatus:
    """Inspect connected USB devices over adb and fastboot (strictly read-only)."""
    adb = find_executable(("adb", "adb.exe"))
    fb = find_executable(("fastboot", "fastboot.exe"))
    st = DeviceStatus(adb_path=adb, fastboot_path=fb)

    # 1. Check ADB (Android or TWRP recovery)
    if adb:
        try:
            r = runner([adb, "devices", "-l"], 10)
            if r.returncode == 0:
                text = r.stdout.decode("utf-8", errors="replace")
                for line in text.splitlines()[1:]:
                    parts = line.strip().split()
                    if len(parts) < 2:
                        continue
                    serial, state = parts[0], parts[1]
                    if state not in ("device", "recovery"):
                        continue
                    st.connected = True
                    st.serial = serial
                    st.mode = "twrp" if state == "recovery" else "android"
                    # Read device codename & slot
                    pr = runner(
                        [
                            adb,
                            "-s",
                            serial,
                            "shell",
                            "getprop ro.product.device; getprop ro.build.product; getprop ro.boot.slot_suffix",
                        ],
                        10,
                    )
                    lines = [ln.strip() for ln in pr.stdout.decode(errors="replace").splitlines()]
                    dev = next((x for x in lines[:2] if x), "")
                    st.product = dev
                    st.is_redfin = dev == PIXEL_CODENAME
                    if len(lines) >= 3 and lines[2] in ("_a", "_b"):
                        st.slot = lines[2]

                    # In TWRP, query available userdata & ios27 partition sizes (read-only)
                    if st.mode == "twrp":
                        sz_r = runner(
                            [
                                adb,
                                "-s",
                                serial,
                                "shell",
                                "for p in userdata ios27; do d=/dev/block/by-name/$p; "
                                "[ -e $d ] && echo $p $(blockdev --getsize64 $(readlink -f $d)); done",
                            ],
                            10,
                        )
                        for ln in sz_r.stdout.decode(errors="replace").splitlines():
                            ps = ln.strip().split()
                            if len(ps) == 2 and ps[1].isdigit():
                                st.partitions[ps[0]] = int(ps[1])
                    st.note = (
                        f"Pixel 5 connected in {'TWRP recovery' if st.mode == 'twrp' else 'Android ADB'}"
                        if st.is_redfin
                        else f"Connected device '{st.product or 'unknown'}' is NOT a Pixel 5 (redfin)"
                    )
                    return st
        except Exception as e:
            st.note = f"adb probe error: {e}"

    # 2. Check Fastboot
    if fb:
        try:
            r = runner([fb, "devices"], 10)
            if r.returncode == 0:
                for line in r.stdout.decode("utf-8", errors="replace").splitlines():
                    parts = line.strip().split()
                    if len(parts) >= 2 and parts[1] == "fastboot":
                        st.connected = True
                        st.mode = "fastboot"
                        st.serial = parts[0]
                        for var in ("product", "unlocked", "current-slot"):
                            vr = runner([fb, "-s", st.serial, "getvar", var], 10)
                            out = (vr.stderr + vr.stdout).decode("utf-8", errors="replace")
                            m = re.search(rf"^{re.escape(var)}:\s*(.+)$", out, re.M)
                            if not m:
                                continue
                            val = m.group(1).strip()
                            if var == "product":
                                st.product = val
                                st.is_redfin = val == PIXEL_CODENAME
                            elif var == "unlocked":
                                st.unlocked = val.lower() == "yes"
                            elif var == "current-slot":
                                st.slot = f"_{val.lstrip('_')}" if val else ""
                        st.note = (
                            f"Pixel 5 in Fastboot (slot {st.slot or '?'}, unlocked={'yes' if st.unlocked else 'NO'})"
                            if st.is_redfin
                            else f"Fastboot device '{st.product or 'unknown'}' is NOT a Pixel 5 (redfin)"
                        )
                        return st
        except Exception as e:
            st.note = f"fastboot probe error: {e}"

    if not st.note:
        st.note = "No Pixel 5 detected over USB (connect in Android USB Debugging, TWRP, or Fastboot)."
    return st


def boot_twrp_ram(
    twrp_img: Path,
    log: LogFn = print,
    dry_run: bool = False,
    runner: RunnerFn = _default_runner,
) -> None:
    """RAM-boot TWRP over fastboot (never writes flash). Requires Pixel 5 in Fastboot."""
    if not twrp_img.is_file():
        raise InstallerError(f"TWRP image not found: {twrp_img}")
    if twrp_img.read_bytes()[:8] != b"ANDROID!":
        raise InstallerError(f"{twrp_img} is not a valid Android boot image (missing ANDROID! magic)")

    fb = find_executable(("fastboot", "fastboot.exe"))
    if not fb:
        raise InstallerError("Missing 'fastboot' binary on PATH.")

    if not dry_run:
        st = probe_device(runner=runner)
        if not st.connected or st.mode != "fastboot":
            raise InstallerError(f"Phone must be in Fastboot mode to RAM-boot TWRP (current mode: {st.mode}).")
        if not st.is_redfin:
            raise InstallerError(f"Refusing to boot TWRP on non-Pixel-5 device: '{st.product}'.")
        if st.unlocked is False:
            raise InstallerError("Pixel 5 bootloader is LOCKED. Unlock the bootloader before booting TWRP.")

    cmd = [fb, "boot", _winpath_if_exe(fb, twrp_img)]
    log(f"RAM-booting TWRP: {' '.join(cmd)}")
    if dry_run:
        return
    r = runner(cmd, 120)
    if r.returncode != 0:
        err = (r.stderr + r.stdout).decode("utf-8", errors="replace").strip()
        raise InstallerError(f"fastboot boot TWRP failed: {err}")
    log("TWRP RAM-boot sent! Waiting for TWRP ADB to come online...")


def pull_from_device(
    dest_dir: Path,
    log: LogFn = print,
    dry_run: bool = False,
    runner: RunnerFn = _default_runner,
) -> dict[str, Any]:
    """Read-only pull of Pixel 5 firmware + per-device calibration/EFS over ADB (Android or TWRP).

    Populates dest_dir with:
      fw/ (ADSP, GPU, BT, ICP, CS35L41, modem/, ipa/, venus/, mbn/, rmtfs/)
      gpufw/ (Adreno 620 boot ADT firmware)
      fpc/ta/ (fpctzappfingerprint.*)
      hexagon/ (vendor/etc/sensors, vendor/etc/acdbdata, usr/lib/qcom/adsp, persist/sensors, sys/devices/soc0)
      tz/persist/data/ (QSEE persist data)
    """
    adb = find_executable(("adb", "adb.exe"))
    if not adb:
        raise InstallerError("Missing 'adb' binary on PATH.")

    st = probe_device(runner=runner)
    if not dry_run:
        if not st.connected or st.mode not in ("android", "twrp"):
            raise InstallerError(
                f"Pixel 5 must be connected in Android (ADB) or TWRP recovery to pull files (current: {st.mode})."
            )
        if not st.is_redfin:
            raise InstallerError(f"Refusing to pull from non-Pixel-5 device '{st.product}'.")

    dest_dir = Path(dest_dir)
    if dry_run:
        log(f"[dry-run] Would pull Pixel 5 firmware + calibration (mode={st.mode or 'twrp'}) into {dest_dir}")
        return {"dest_dir": str(dest_dir), "mode": st.mode or "dry-run", "dry_run": True, "pulled_groups": []}

    dest_dir.mkdir(parents=True, exist_ok=True)
    serial_args = ["-s", st.serial] if st.serial else []
    slot = st.slot or "_a"

    def ash(cmd_str: str, timeout: int = 60) -> str:
        r = runner([adb, *serial_args, "shell", cmd_str], timeout)
        return r.stdout.decode("utf-8", errors="replace").replace("\r", "")

    def pull_tar(remote_cmd: str, target_dir: Path, label: str, timeout: int = 240) -> int:
        log(f"  pulling {label}...")
        r = runner([adb, *serial_args, "exec-out", remote_cmd], timeout)
        if r.returncode != 0 or not r.stdout:
            log(f"    (skipped/unavailable: {label})")
            return 0
        target_dir.mkdir(parents=True, exist_ok=True)
        import io

        count = 0
        try:
            with tarfile.open(fileobj=io.BytesIO(r.stdout), mode="r:*") as tf:
                members = [
                    m for m in tf.getmembers() if not m.name.startswith("/") and ".." not in Path(m.name).parts
                ]
                tf.extractall(target_dir, members=members)
                count = sum(1 for m in members if m.isfile())
        except tarfile.TarError:
            log(f"    (warning: unreadable tar stream for {label})")
            return 0
        log(f"    got {count} file(s)")
        return count

    pulled_groups: list[str] = []
    mounted_tmp = False
    try:
        if st.mode == "twrp":
            log(f"Mounting Pixel 5 vendor, modem ({slot}), and persist strictly READ-ONLY in TWRP...")
            ash(
                f"mkdir -p /tmp/i27_v /tmp/i27_m /tmp/i27_p; "
                f"mount -o ro /dev/block/mapper/vendor{slot} /tmp/i27_v 2>/dev/null || mount -o ro /vendor 2>/dev/null || true; "
                f"mount -t vfat -o ro /dev/block/by-name/modem{slot} /tmp/i27_m 2>/dev/null || true; "
                f"mount -o ro /dev/block/by-name/persist /tmp/i27_p 2>/dev/null || true"
            )
            mounted_tmp = True
            vroot = "/tmp/i27_v" if ash("ls /tmp/i27_v/firmware 2>/dev/null | head -1").strip() else "/vendor"
            mroot = "/tmp/i27_m/image"
            proot = "/tmp/i27_p"
        else:
            vroot = "/vendor"
            mroot = "/vendor/firmware_mnt/image"
            proot = "/mnt/vendor/persist"

        # 1. Core vendor firmware (GPU, ADSP, BT, CS35L41, Camera ICP)
        n = pull_tar(
            f"cd {vroot}/firmware && ls a650_gmu.bin a650_sqe.fw a620_zap.* adsp.mdt adsp.b[0-9][0-9] "
            "adspr.jsn adsps.jsn adspua.jsn crbtfw*.tlv crnv*.bin CAMERA_ICP.elf *cs35l41*.wmfw *cs35l41*.bin "
            "2>/dev/null | xargs tar cf -",
            dest_dir / "fw",
            "GPU / ADSP / BT / Speakers / Camera ICP firmware",
        )
        if n > 0:
            pulled_groups.append("vendor_core_fw")
            # Copy boot GPU files into gpufw/
            gpud = dest_dir / "gpufw"
            gpud.mkdir(parents=True, exist_ok=True)
            for fn in ("a650_gmu.bin", "a650_sqe.fw", "a620_zap.mdt", "a620_zap.b02"):
                if (dest_dir / "fw" / fn).is_file():
                    shutil.copy2(dest_dir / "fw" / fn, gpud / fn)

        # 2. IPA, Venus, FPC TA, WLAN, VoLTE MCFG
        if pull_tar(f"cd {vroot}/firmware && ls ipa_fws.* 2>/dev/null | xargs tar cf -", dest_dir / "fw" / "ipa", "IPA firmware") > 0:
            pulled_groups.append("ipa")
        if pull_tar(f"cd {vroot}/firmware && ls venus.mdt venus.b[0-9][0-9] 2>/dev/null | xargs tar cf -", dest_dir / "fw" / "venus", "Venus video firmware") > 0:
            pulled_groups.append("venus")
        if pull_tar(f"cd {vroot}/firmware && ls fpctzappfingerprint.* 2>/dev/null | xargs tar cf -", dest_dir / "fpc" / "ta", "Touch ID FPC TrustZone TA") > 0:
            pulled_groups.append("fpc_ta")
        if pull_tar(
            f"cd {vroot}/firmware && ls wlanmdsp.mbn modemuw.jsn bdwlan*redfin.bin 2>/dev/null | xargs tar cf -",
            dest_dir / "fw" / "modem",
            "WLAN firmware & board data",
        ) > 0:
            pulled_groups.append("wifi")
        if pull_tar(
            f"cd {vroot}/rfs/msm/mpss/readonly/vendor/mbn && tar cf - mcfg_sw 2>/dev/null",
            dest_dir / "fw" / "mbn",
            "VoLTE carrier MCFG profiles",
        ) > 0:
            pulled_groups.append("volte_mbn")

        # 3. Modem DSP + 59 RFC modules (from modem FAT partition)
        if pull_tar(
            f"cd {mroot} && ls modem.mdt modem.b[0-9][0-9] modemr.jsn 2>/dev/null | xargs tar cf -",
            dest_dir / "fw" / "modem",
            "Modem DSP firmware",
        ) > 0:
            pulled_groups.append("modem")
        if pull_tar(
            f"cd {mroot}/modem_pr/so && ls *.mbn 2>/dev/null | xargs tar cf -",
            dest_dir / "fw" / "modem",
            "Modem RFC modules (549_*.mbn)",
        ) > 0:
            pulled_groups.append("modem_rfc")

        # 4. Hexagon sensors, ACDB, ADSP shared libs, and sys/devices/soc0
        if pull_tar(f"cd {vroot}/etc && tar cf - sensors acdbdata 2>/dev/null", dest_dir / "hexagon" / "vendor" / "etc", "Hexagon sensors & ACDB") > 0:
            pulled_groups.append("hexagon_vendor")
        if pull_tar(f"cd {vroot}/dsp/adsp && tar cf - . 2>/dev/null", dest_dir / "hexagon" / "usr" / "lib" / "qcom" / "adsp", "Hexagon ADSP libs") > 0:
            pulled_groups.append("hexagon_dsp")

        # soc0 sysfs values
        soc0_out = ash("cd /sys/devices/soc0 2>/dev/null && for f in *; do [ -f \"$f\" ] && printf '%s\\t' \"$f\" && cat \"$f\" 2>/dev/null && echo ''; done")
        if soc0_out.strip():
            soc0_dir = dest_dir / "hexagon" / "sys" / "devices" / "soc0"
            soc0_dir.mkdir(parents=True, exist_ok=True)
            for line in soc0_out.splitlines():
                if "\t" in line:
                    k, v = line.split("\t", 1)
                    if k and "/" not in k:
                        (soc0_dir / k).write_text(v + "\n", encoding="utf-8")
            pulled_groups.append("soc0")

        # 5. Per-device unique files (TWRP root required): persist + modemst1/2/fsg/fsc
        if st.mode == "twrp":
            if pull_tar(f"cd {proot} && tar cf - sensors 2>/dev/null", dest_dir / "hexagon" / "persist", "Per-device /persist/sensors calibration") > 0:
                pulled_groups.append("persist_sensors")
            if pull_tar(f"cd {proot} && tar cf - data 2>/dev/null", dest_dir / "tz" / "persist", "Per-device /persist/data (QSEE)") > 0:
                pulled_groups.append("persist_data")

            rmtfs_dir = dest_dir / "fw" / "rmtfs"
            rmtfs_dir.mkdir(parents=True, exist_ok=True)
            rmtfs_ok = 0
            for part in ("modemst1", "modemst2", "fsg", "fsc"):
                log(f"  pulling per-device EFS partition {part} (read-only)...")
                r = runner([adb, *serial_args, "exec-out", f"cat /dev/block/by-name/{part}"], 120)
                if r.returncode == 0 and len(r.stdout) >= 4096:
                    (rmtfs_dir / f"{part}.img").write_bytes(r.stdout)
                    rmtfs_ok += 1
                else:
                    log(f"    (warning: could not read /dev/block/by-name/{part})")
            if rmtfs_ok == 4:
                pulled_groups.append("rmtfs_efs")
        else:
            log("  note: connected in Android ADB (non-root). Boot into TWRP and pull again to include /persist calibration and modem EFS (modemst1/2/fsg/fsc) for cellular & calibrated sensors.")
    finally:
        if mounted_tmp:
            ash("umount /tmp/i27_p /tmp/i27_m /tmp/i27_v 2>/dev/null || true")

    log(f"Device pull complete -> {dest_dir} (groups: {', '.join(pulled_groups) or 'none'})")
    return {
        "dest_dir": str(dest_dir),
        "mode": st.mode,
        "pulled_groups": pulled_groups,
        "dry_run": False,
    }


def _verify_twrp_chunk(
    gz_bytes: bytes,
    *,
    idx_str: str,
    expected_raw_bytes: int | None,
    expected_gz_sha: str,
    expected_raw_sha: str,
) -> None:
    """Verify compressed & decompressed chunk SHA-256 (and byte length) before streaming to device."""
    if expected_gz_sha:
        got_gz = hashlib.sha256(gz_bytes).hexdigest()
        if got_gz != expected_gz_sha:
            raise InstallerError(
                f"Chunk {idx_str} compressed SHA-256 mismatch ({got_gz} != {expected_gz_sha}); aborting flash."
            )
    if expected_raw_sha or expected_raw_bytes is not None:
        h = hashlib.sha256()
        total = 0
        try:
            with gzip.GzipFile(fileobj=io.BytesIO(gz_bytes), mode="rb") as gf:
                while True:
                    block = gf.read(1 << 20)
                    if not block:
                        break
                    h.update(block)
                    total += len(block)
        except (OSError, EOFError, zlib.error) as exc:
            raise InstallerError(f"Chunk {idx_str} failed gzip integrity check: {exc}") from exc
        if expected_raw_bytes is not None and total != expected_raw_bytes:
            raise InstallerError(
                f"Chunk {idx_str} decompressed size mismatch ({total} != {expected_raw_bytes}); aborting flash."
            )
        if expected_raw_sha and h.hexdigest() != expected_raw_sha:
            raise InstallerError(
                f"Chunk {idx_str} raw SHA-256 mismatch ({h.hexdigest()} != {expected_raw_sha}); aborting flash."
            )


def _twrp_gzip_dd_cmd(target_dev: str, off_mib_s: str) -> str:
    """POSIX /sbin/sh pipeline without `pipefail` that surfaces both gzip and dd failures."""
    return (
        'rcf="${TMPDIR:-/tmp}/ios27-gz.$$"; rm -f "$rcf"; '
        '(gzip -dc; echo $? > "$rcf") | '
        f'dd of={target_dev} bs=1048576 seek={off_mib_s} conv=notrunc 2>/dev/null; '
        'drc=$?; grc=$(cat "$rcf" 2>/dev/null || echo 1); rm -f "$rcf"; '
        '[ "$grc" = 0 ] && [ "$drc" = 0 ]'
    )


def flash_device(
    mode: str,
    boot_img: Path | None = None,
    rootfs_img: Path | None = None,
    twrp_zip: Path | None = None,
    sparse_img: Path | None = None,
    partition_name: str = "userdata",
    confirmed: bool = False,
    dry_run: bool = False,
    log: LogFn = print,
    runner: RunnerFn = _default_runner,
) -> dict[str, Any]:
    """Flash or test-boot ios27-redfin outputs onto a connected Pixel 5 (redfin).

    Modes:
      - 'ram-boot'      : Safe RAM-only test boot (`fastboot boot boot.img`). Writes NOTHING to flash.
      - 'push-twrp-zip' : Pushes the TWRP flashable ZIP to /sdcard/Download/ (or /tmp/) in TWRP.
      - 'flash-full'    : Direct USB install (streams rootfs to userdata/ios27 + flashes active boot slot).
                          Requires confirmed=True and verified unlocked redfin!
    """
    if mode not in ("ram-boot", "push-twrp-zip", "flash-full"):
        raise InstallerError(f"Unknown flash mode '{mode}' (expected ram-boot, push-twrp-zip, or flash-full).")
    validate_write_partition(partition_name)

    adb = find_executable(("adb", "adb.exe"))
    fb = find_executable(("fastboot", "fastboot.exe"))
    st = probe_device(runner=runner)

    if mode == "ram-boot":
        if not boot_img or not boot_img.is_file():
            raise InstallerError("Missing boot.img for RAM boot.")
        if not fb:
            raise InstallerError("Missing 'fastboot' binary on PATH.")
        if not dry_run:
            if not st.connected or st.mode != "fastboot":
                raise InstallerError(f"Connect Pixel 5 in Fastboot mode for RAM boot (current: {st.mode}).")
            if not st.is_redfin:
                raise InstallerError(f"Refusing to boot on non-Pixel-5 device '{st.product}'.")
            if st.unlocked is False:
                raise InstallerError("Pixel 5 bootloader is LOCKED.")
        cmd = [fb, "boot", _winpath_if_exe(fb, boot_img)]
        log(f"{'[dry-run] ' if dry_run else ''}RAM-booting (no flash writes): {' '.join(cmd)}")
        if not dry_run:
            r = runner(cmd, 120)
            if r.returncode != 0:
                raise InstallerError(f"fastboot boot failed: {(r.stderr + r.stdout).decode(errors='replace')}")
        return {"mode": mode, "dry_run": dry_run, "boot_img": str(boot_img), "commands": [cmd]}

    if mode == "push-twrp-zip":
        if not twrp_zip or not twrp_zip.is_file():
            raise InstallerError("Missing TWRP flashable ZIP to push.")
        if not adb:
            raise InstallerError("Missing 'adb' binary on PATH.")
        if not dry_run:
            if not st.connected or st.mode not in ("twrp", "android"):
                raise InstallerError(f"Connect Pixel 5 in TWRP or Android ADB to push ZIP (current: {st.mode}).")
            if not st.is_redfin:
                raise InstallerError(f"Refusing to push to non-Pixel-5 device '{st.product}'.")
        remote = f"/tmp/{twrp_zip.name}" if st.mode == "twrp" else f"/sdcard/Download/{twrp_zip.name}"
        cmd = [adb, "push", _winpath_if_exe(adb, twrp_zip), remote]
        log(f"{'[dry-run] ' if dry_run else ''}Pushing TWRP ZIP to {remote}...")
        if not dry_run:
            r = runner(cmd, 1800)
            if r.returncode != 0:
                raise InstallerError(f"adb push failed: {(r.stderr + r.stdout).decode(errors='replace')}")
        log(f"ZIP pushed to {remote}. In TWRP tap Install -> select {remote} -> Swipe to flash!")
        return {"mode": mode, "dry_run": dry_run, "remote_path": remote, "commands": [cmd]}

    # mode == "flash-full"
    if not confirmed and not dry_run:
        raise InstallerError(
            f"Refusing destructive flash to '{partition_name}' + boot slot without explicit confirmation (--yes / UI confirm)."
        )
    if not boot_img or not boot_img.is_file():
        raise InstallerError("Missing boot.img for full flash.")

    commands_executed: list[list[str]] = []

    # Path A: Fastboot full flash when sparse_img (.simg) is available and device is in fastboot
    if sparse_img and sparse_img.is_file() and (dry_run or st.mode == "fastboot"):
        if not fb:
            raise InstallerError("Missing 'fastboot' binary on PATH.")
        if not dry_run:
            if not st.connected or st.mode != "fastboot":
                raise InstallerError(f"Connect Pixel 5 in Fastboot mode (current: {st.mode}).")
            if not st.is_redfin:
                raise InstallerError(f"Refusing to flash non-Pixel-5 device '{st.product}'.")
            if st.unlocked is False:
                raise InstallerError("Pixel 5 bootloader is LOCKED.")
        validate_write_partition(partition_name)
        boot_part = f"boot{st.slot}" if st.slot in ("_a", "_b") else "boot"
        validate_write_partition(boot_part)

        c1 = [fb, "flash", partition_name, _winpath_if_exe(fb, sparse_img)]
        c2 = [fb, "flash", boot_part, _winpath_if_exe(fb, boot_img)]
        c3 = [fb, "reboot"]
        for c in (c1, c2, c3):
            commands_executed.append(c)
            log(f"{'[dry-run] ' if dry_run else ''}Running: {' '.join(c)}")
            if not dry_run:
                r = runner(c, 1800)
                if r.returncode != 0:
                    raise InstallerError(f"Command failed ({' '.join(c)}): {(r.stderr + r.stdout).decode(errors='replace')}")
        return {
            "mode": mode,
            "method": "fastboot-sparse",
            "partition": partition_name,
            "boot_partition": boot_part,
            "dry_run": dry_run,
            "commands": commands_executed,
        }

    # Path B: TWRP direct streaming flash (from TWRP ZIP gzip chunks OR raw APFS image)
    use_zip_stream = bool(twrp_zip and twrp_zip.is_file() and (not rootfs_img or not rootfs_img.is_file()))
    if not use_zip_stream and (not rootfs_img or not rootfs_img.is_file()):
        raise InstallerError(
            "Missing TWRP ZIP, raw APFS rootfs image, or sparse .simg for direct flash."
        )
    if not adb:
        raise InstallerError("Missing 'adb' binary on PATH.")
    want_sz = 0
    if use_zip_stream and twrp_zip:
        with zipfile.ZipFile(twrp_zip, "r") as zf:
            want_sz = int(json.loads(zf.read("manifest.json").decode("utf-8")).get("rootfs_bytes", 0))
    elif rootfs_img:
        want_sz = rootfs_img.stat().st_size

    if not dry_run:
        if not st.connected or st.mode != "twrp":
            raise InstallerError(
                f"Connect Pixel 5 in TWRP recovery for direct rootfs streaming (or in Fastboot with a .simg image). Current: {st.mode}."
            )
        if not st.is_redfin:
            raise InstallerError(f"Refusing to flash non-Pixel-5 device '{st.product}'.")
        part_sz = st.partitions.get(partition_name, 0)
        if part_sz and want_sz and part_sz < want_sz:
            raise InstallerError(
                f"Device partition '{partition_name}' ({part_sz // (1024**2)} MiB) is smaller than rootfs ({want_sz // (1024**2)} MiB)."
            )

    slot = st.slot if st.slot in ("_a", "_b") else "_a"
    boot_part = f"boot{slot}"
    validate_write_partition(boot_part)

    if dry_run:
        src_name = twrp_zip.name if (use_zip_stream and twrp_zip) else (rootfs_img.name if rootfs_img else "rootfs")
        log(f"[dry-run] Would stream non-zero slices of {src_name} -> /dev/block/by-name/{partition_name} in TWRP")
        log(f"[dry-run] Would verify & flash {boot_img.name} -> /dev/block/by-name/{boot_part} in TWRP")
        log("[dry-run] Would run: adb reboot")
        return {
            "mode": mode,
            "method": "twrp-zip-stream" if use_zip_stream else "twrp-stream",
            "partition": partition_name,
            "boot_partition": boot_part,
            "dry_run": True,
            "commands": [],
        }

    serial_args = ["-s", st.serial] if st.serial else []
    if partition_name == "userdata":
        log("Unmounting /data in TWRP before flashing userdata...")
        runner([adb, *serial_args, "shell", "umount /sdcard /data/media /data 2>/dev/null || true"], 30)

    written_slices = 0
    total_slices = 0
    if use_zip_stream and twrp_zip:
        with zipfile.ZipFile(twrp_zip, "r") as zf:
            rows = [
                ln.split("\t")
                for ln in zf.read("rootfs/chunks.tsv").decode("utf-8").splitlines()
                if ln.strip() and not ln.startswith("#")
            ]
            total_slices = len(rows)
            for idx_str, off_mib_s, raw_b_s, gz_sha, raw_sha, zero_only in rows:
                if zero_only == "1":
                    continue
                written_slices += 1
                gz_bytes = zf.read(f"rootfs/chunk-{idx_str}.gz")
                _verify_twrp_chunk(
                    gz_bytes,
                    idx_str=idx_str,
                    expected_raw_bytes=int(raw_b_s) if raw_b_s.isdigit() else None,
                    expected_gz_sha=gz_sha.strip(),
                    expected_raw_sha=raw_sha.strip(),
                )
                log(f"  streaming verified slice {idx_str}/{total_slices:03d} @ {off_mib_s} MiB ({len(gz_bytes) // (1024**2)} MiB gz)...")
                p = subprocess.run(
                    [
                        adb,
                        *serial_args,
                        "exec-in",
                        _twrp_gzip_dd_cmd(f"/dev/block/by-name/{partition_name}", off_mib_s),
                    ],
                    input=gz_bytes,
                    capture_output=True,
                    timeout=300,
                )
                if p.returncode != 0:
                    raise InstallerError(
                        f"Failed streaming compressed slice {idx_str} to {partition_name}: {p.stderr.decode(errors='replace')}"
                    )
    else:
        assert rootfs_img is not None
        # Stream raw APFS rootfs in 128 MiB slices, skipping all-zero trailing slices
        slice_mib = 128
        slice_bytes = slice_mib * 1024 * 1024
        rootfs_sz = rootfs_img.stat().st_size
        total_slices = (rootfs_sz + slice_bytes - 1) // slice_bytes

        with open(rootfs_img, "rb") as rf:
            for idx in range(total_slices):
                off_mib = idx * slice_mib
                buf = rf.read(slice_bytes)
                if not buf:
                    break
                if not any(buf):
                    continue
                written_slices += 1
                log(f"  streaming slice {idx + 1}/{total_slices} @ {off_mib} MiB ({len(buf) // (1024**2)} MiB)...")
                p = subprocess.run(
                    [
                        adb,
                        *serial_args,
                        "exec-in",
                        f"dd of=/dev/block/by-name/{partition_name} bs=1048576 seek={off_mib} conv=notrunc 2>/dev/null",
                    ],
                    input=buf,
                    capture_output=True,
                    timeout=300,
                )
                if p.returncode != 0:
                    raise InstallerError(f"Failed streaming slice {idx} to {partition_name}: {p.stderr.decode(errors='replace')}")

    # Push, verify SHA-256, and flash boot.img
    boot_sha = hashlib.sha256(boot_img.read_bytes()).hexdigest()
    log(f"Pushing and verifying {boot_img.name} -> /dev/block/by-name/{boot_part}...")
    r = runner([adb, *serial_args, "push", _winpath_if_exe(adb, boot_img), "/tmp/ios27-boot.img"], 120)
    if r.returncode != 0:
        raise InstallerError(f"Failed to push boot.img to TWRP: {r.stderr.decode(errors='replace')}")
    vr = runner([adb, *serial_args, "shell", "sha256sum /tmp/ios27-boot.img"], 30)
    got_sha = vr.stdout.decode(errors="replace").strip().split()[0] if vr.stdout else ""
    if got_sha != boot_sha:
        raise InstallerError(f"boot.img SHA-256 mismatch in TWRP ({got_sha} != {boot_sha}); aborting before flash!")
    fr = runner(
        [
            adb,
            *serial_args,
            "shell",
            f"dd if=/tmp/ios27-boot.img of=/dev/block/by-name/{boot_part} bs=1048576 conv=fsync && sync && rm -f /tmp/ios27-boot.img",
        ],
        120,
    )
    if fr.returncode != 0:
        raise InstallerError(f"Failed flashing boot.img to {boot_part}: {fr.stderr.decode(errors='replace')}")

    log("Flashing complete! Rebooting Pixel 5 into iOS 27.3...")
    runner([adb, *serial_args, "reboot"], 30)
    return {
        "mode": mode,
        "method": "twrp-stream",
        "partition": partition_name,
        "boot_partition": boot_part,
        "written_slices": written_slices,
        "total_slices": total_slices,
        "boot_sha256": boot_sha,
        "dry_run": False,
    }
