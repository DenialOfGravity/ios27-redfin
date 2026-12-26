"""Local HTTP + SSE Web UI server for the ios27-redfin installer.

Zero external dependencies (pure Python stdlib http.server + ThreadingHTTPServer):
  - Binds strictly to 127.0.0.1 with per-session CSRF token protection.
  - Streams large drag-and-drop uploads (10 GiB+ IPSWs) directly to disk in 4 MiB chunks.
  - Supports zero-copy local file/folder linking so existing downloads don't need copying.
  - Runs build / pull-device / flash / pack-oss jobs asynchronously with real-time SSE logs.
"""

from __future__ import annotations

import json
import mimetypes
import os
import queue
import secrets
import shutil
import threading
import time
import urllib.parse
import webbrowser
from http import HTTPStatus
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from typing import Any

from . import INSTALLER_DIR, InstallerError, REPO_ROOT, __version__
from .builder import BuildConfig, clean_work_dir, dir_size_bytes, run_build
from .device import boot_twrp_ram, flash_device, probe_device, pull_from_device
from .oss_pack import pack_oss_bundle
from .scanner import scan_inputs

WEB_DIR = INSTALLER_DIR / "web"


def _sanitize_relpath(raw: str) -> Path:
    """Sanitize a browser-provided relative upload path, preventing path traversal."""
    clean = raw.replace("\\", "/").strip().lstrip("/")
    parts = [p for p in clean.split("/") if p not in ("", ".")]
    if not parts or any(p == ".." or "\x00" in p for p in parts):
        raise InstallerError(f"Invalid upload filename: {raw!r}")
    return Path(*parts)


class JobManager:
    """Single-flight async job coordinator with SSE event broadcasting."""

    def __init__(self) -> None:
        self._lock = threading.Lock()
        self.running: bool = False
        self.job_kind: str = ""
        self.stage: str = "idle"
        self.percent: int = 0
        self.message: str = ""
        self.error: str = ""
        self.result: dict[str, Any] | None = None
        self.logs: list[str] = []
        self._subscribers: list[queue.Queue[dict[str, Any]]] = []

    def snapshot(self) -> dict[str, Any]:
        with self._lock:
            return {
                "running": self.running,
                "job_kind": self.job_kind,
                "stage": self.stage,
                "percent": self.percent,
                "message": self.message,
                "error": self.error,
                "result": self.result,
                "logs": list(self.logs[-400:]),
            }

    def subscribe(self) -> queue.Queue[dict[str, Any]]:
        q: queue.Queue[dict[str, Any]] = queue.Queue(maxsize=500)
        with self._lock:
            self._subscribers.append(q)
        return q

    def unsubscribe(self, q: queue.Queue[dict[str, Any]]) -> None:
        with self._lock:
            if q in self._subscribers:
                self._subscribers.remove(q)

    def _emit(self, ev: dict[str, Any]) -> None:
        with self._lock:
            subs = list(self._subscribers)
        for q in subs:
            try:
                q.put_nowait(ev)
            except queue.Full:
                pass

    def append_log(self, line: str) -> None:
        ts = time.strftime("%H:%M:%S")
        entry = f"[{ts}] {line}"
        with self._lock:
            self.logs.append(entry)
            if len(self.logs) > 2000:
                self.logs = self.logs[-1500:]
        self._emit({"type": "log", "line": entry})

    def set_stage(self, stage: str, percent: int, message: str) -> None:
        with self._lock:
            self.stage = stage
            self.percent = percent
            self.message = message
        self._emit({"type": "stage", "stage": stage, "percent": percent, "message": message})

    def start(self, kind: str, target_fn) -> None:
        with self._lock:
            if self.running:
                raise InstallerError(f"Another job ({self.job_kind}) is already running.")
            self.running = True
            self.job_kind = kind
            self.stage = "starting"
            self.percent = 0
            self.message = f"Starting {kind}..."
            self.error = ""
            self.result = None
            self.logs = []

        self._emit({"type": "start", "job_kind": kind})

        def _worker() -> None:
            try:
                res = target_fn(self.append_log, self.set_stage)
                with self._lock:
                    self.running = False
                    self.stage = "done"
                    self.percent = 100
                    self.result = res
                    self.message = f"{kind} finished successfully."
                self._emit({"type": "done", "job_kind": kind, "result": res})
            except Exception as e:
                err_msg = str(e)
                self.append_log(f"ERROR: {err_msg}")
                with self._lock:
                    self.running = False
                    self.stage = "error"
                    self.error = err_msg
                    self.message = f"{kind} failed."
                self._emit({"type": "error", "job_kind": kind, "error": err_msg})

        t = threading.Thread(target=_worker, name=f"ios27-job-{kind}", daemon=True)
        t.start()


class InstallerAppState:
    def __init__(
        self,
        inputs_dir: Path,
        output_dir: Path,
        work_dir: Path,
        repo_root: Path = REPO_ROOT,
        pf27_dir: Path | None = None,
    ) -> None:
        self.inputs_dir = inputs_dir
        self.output_dir = output_dir
        self.work_dir = work_dir
        self.repo_root = repo_root
        self.pf27_dir = pf27_dir
        self.extra_paths: list[Path] = []
        self.token: str = secrets.token_urlsafe(24)
        self.jobs = JobManager()
        self.inputs_dir.mkdir(parents=True, exist_ok=True)
        self.output_dir.mkdir(parents=True, exist_ok=True)
        self.work_dir.mkdir(parents=True, exist_ok=True)
        self._load_links()

    @property
    def _links_file(self) -> Path:
        return self.inputs_dir / ".installer-links.json"

    def _load_links(self) -> None:
        if self._links_file.is_file():
            try:
                raw = json.loads(self._links_file.read_text(encoding="utf-8"))
                self.extra_paths = [Path(p) for p in raw if isinstance(p, str) and Path(p).exists()]
            except Exception:
                self.extra_paths = []

    def _save_links(self) -> None:
        try:
            self._links_file.write_text(
                json.dumps([str(p) for p in self.extra_paths], indent=2) + "\n",
                encoding="utf-8",
            )
        except OSError:
            pass

    def current_scan(self) -> dict[str, Any]:
        report = scan_inputs(
            input_dir=self.inputs_dir,
            extra_paths=self.extra_paths,
            repo_root=self.repo_root,
            pf27_dir=self.pf27_dir,
            work_dir=self.work_dir,
        )
        report["paths"] = {
            "inputs_dir": str(self.inputs_dir),
            "output_dir": str(self.output_dir),
            "work_dir": str(self.work_dir),
            "extra_paths": [str(p) for p in self.extra_paths],
        }
        report["work_cache_bytes"] = dir_size_bytes(self.work_dir)
        # Include latest build summary if present in output_dir
        summary_file = self.output_dir / "build-summary.json"
        if summary_file.is_file():
            try:
                report["last_build"] = json.loads(summary_file.read_text(encoding="utf-8"))
            except Exception:
                report["last_build"] = None
        else:
            report["last_build"] = None
        report["installer_version"] = __version__
        return report


def make_handler(state: InstallerAppState):
    class Handler(BaseHTTPRequestHandler):
        protocol_version = "HTTP/1.1"

        def log_message(self, fmt: str, *args: object) -> None:
            # Keep terminal tidy; errors still surface via JSON / SSE
            pass

        def _send_json(self, payload: Any, status: int = HTTPStatus.OK) -> None:
            raw = json.dumps(payload).encode("utf-8")
            self.send_response(status)
            self.send_header("Content-Type", "application/json; charset=utf-8")
            self.send_header("Content-Length", str(len(raw)))
            self.send_header("Cache-Control", "no-store")
            self.end_headers()
            self.wfile.write(raw)

        def _send_bytes(self, data: bytes, ctype: str, status: int = HTTPStatus.OK) -> None:
            self.send_response(status)
            self.send_header("Content-Type", ctype)
            self.send_header("Content-Length", str(len(data)))
            self.send_header("Cache-Control", "no-store")
            self.end_headers()
            self.wfile.write(data)

        def _require_token(self) -> bool:
            got = self.headers.get("X-Installer-Token", "")
            if not secrets.compare_digest(got, state.token):
                self._send_json({"error": "Invalid or missing X-Installer-Token"}, HTTPStatus.FORBIDDEN)
                return False
            return True

        def _read_json_body(self) -> dict[str, Any]:
            length = int(self.headers.get("Content-Length", "0"))
            if length > 2 * 1024 * 1024:
                raise InstallerError("JSON payload too large")
            raw = self.rfile.read(length) if length > 0 else b"{}"
            return json.loads(raw.decode("utf-8"))

        def do_GET(self) -> None:
            parsed = urllib.parse.urlsplit(self.path)
            path = parsed.path

            if path == "/" or path == "/index.html":
                html = (WEB_DIR / "index.html").read_text(encoding="utf-8")
                html = html.replace("__INSTALLER_TOKEN__", state.token).replace("__INSTALLER_VERSION__", __version__)
                self._send_bytes(html.encode("utf-8"), "text/html; charset=utf-8")
                return

            if path.startswith("/assets/"):
                rel = path[len("/assets/") :]
                if "/" in rel or "\\" in rel or ".." in rel:
                    self._send_json({"error": "Not found"}, HTTPStatus.NOT_FOUND)
                    return
                fp = WEB_DIR / rel
                if not fp.is_file():
                    self._send_json({"error": "Not found"}, HTTPStatus.NOT_FOUND)
                    return
                ctype = mimetypes.guess_type(fp.name)[0] or "application/octet-stream"
                self._send_bytes(fp.read_bytes(), ctype)
                return

            if path == "/api/status":
                self._send_json(state.current_scan())
                return

            if path == "/api/device":
                self._send_json(probe_device().to_dict())
                return

            if path == "/api/job":
                self._send_json(state.jobs.snapshot())
                return

            if path == "/api/events":
                self.send_response(HTTPStatus.OK)
                self.send_header("Content-Type", "text/event-stream; charset=utf-8")
                self.send_header("Cache-Control", "no-cache")
                self.send_header("Connection", "keep-alive")
                self.end_headers()
                q = state.jobs.subscribe()
                try:
                    # Send initial snapshot
                    init_msg = f"data: {json.dumps({'type': 'snapshot', 'job': state.jobs.snapshot()})}\n\n"
                    self.wfile.write(init_msg.encode("utf-8"))
                    self.wfile.flush()
                    while True:
                        try:
                            ev = q.get(timeout=15.0)
                            chunk = f"data: {json.dumps(ev)}\n\n".encode("utf-8")
                            self.wfile.write(chunk)
                            self.wfile.flush()
                        except queue.Empty:
                            self.wfile.write(b": keepalive\n\n")
                            self.wfile.flush()
                except (BrokenPipeError, ConnectionResetError, OSError):
                    pass
                finally:
                    state.jobs.unsubscribe(q)
                return

            self._send_json({"error": "Not found"}, HTTPStatus.NOT_FOUND)

        def do_POST(self) -> None:
            if not self._require_token():
                return
            parsed = urllib.parse.urlsplit(self.path)
            path = parsed.path

            try:
                if path == "/api/upload":
                    qs = urllib.parse.parse_qs(parsed.query)
                    raw_name = (qs.get("filename") or [""])[0]
                    rel = _sanitize_relpath(raw_name)
                    dst = (state.inputs_dir / rel).resolve()
                    if not str(dst).startswith(str(state.inputs_dir.resolve()) + os.sep):
                        raise InstallerError("Upload path escapes inputs directory.")
                    dst.parent.mkdir(parents=True, exist_ok=True)
                    length = int(self.headers.get("Content-Length", "0"))
                    tmp = dst.with_name(dst.name + ".uploading")
                    received = 0
                    try:
                        with open(tmp, "wb") as out:
                            rem = length
                            while rem > 0:
                                buf = self.rfile.read(min(4 * 1024 * 1024, rem))
                                if not buf:
                                    break
                                out.write(buf)
                                received += len(buf)
                                rem -= len(buf)
                        os.replace(tmp, dst)
                    except Exception:
                        tmp.unlink(missing_ok=True)
                        raise
                    self._send_json(
                        {
                            "ok": True,
                            "saved_to": str(dst),
                            "bytes": received,
                            "scan": state.current_scan(),
                        }
                    )
                    return

                body = self._read_json_body()

                if path == "/api/add-path":
                    raw_p = str(body.get("path", "")).strip()
                    if not raw_p:
                        raise InstallerError("Path is empty.")
                    p = Path(raw_p).expanduser().resolve()
                    if not p.exists():
                        raise InstallerError(f"Path does not exist: {p}")
                    if p not in state.extra_paths:
                        state.extra_paths.append(p)
                        state._save_links()
                    self._send_json({"ok": True, "scan": state.current_scan()})
                    return

                if path == "/api/remove-path":
                    raw_p = str(body.get("path", "")).strip()
                    p = Path(raw_p).expanduser().resolve()
                    state.extra_paths = [x for x in state.extra_paths if x.resolve() != p]
                    state._save_links()
                    # If file lives inside inputs_dir and caller requested delete, remove safely
                    if body.get("delete_in_inputs") and str(p).startswith(str(state.inputs_dir.resolve()) + os.sep):
                        if p.is_dir():
                            shutil.rmtree(p)
                        elif p.is_file() or p.is_symlink():
                            p.unlink()
                    self._send_json({"ok": True, "scan": state.current_scan()})
                    return

                if path == "/api/set-dirs":
                    if body.get("inputs_dir"):
                        d = Path(str(body["inputs_dir"])).expanduser().resolve()
                        d.mkdir(parents=True, exist_ok=True)
                        state.inputs_dir = d
                    if body.get("output_dir"):
                        d = Path(str(body["output_dir"])).expanduser().resolve()
                        d.mkdir(parents=True, exist_ok=True)
                        state.output_dir = d
                    if body.get("work_dir"):
                        d = Path(str(body["work_dir"])).expanduser().resolve()
                        d.mkdir(parents=True, exist_ok=True)
                        state.work_dir = d
                    self._send_json({"ok": True, "scan": state.current_scan()})
                    return

                if path == "/api/save-ssh-key":
                    key_txt = str(body.get("key", "")).strip()
                    if not key_txt:
                        raise InstallerError("SSH public key is empty.")
                    dst = state.inputs_dir / "user-ssh-key.pub"
                    dst.write_text(key_txt + "\n", encoding="utf-8")
                    self._send_json({"ok": True, "scan": state.current_scan()})
                    return

                if path == "/api/clean-work":
                    if state.jobs.snapshot()["running"]:
                        raise InstallerError("Cannot clean work cache while a job is running.")
                    freed = clean_work_dir(state.work_dir)
                    self._send_json({"ok": True, "freed_bytes": freed, "scan": state.current_scan()})
                    return

                if path == "/api/build":
                    partition = str(body.get("partition", "userdata"))
                    if partition not in ("userdata", "ios27"):
                        raise InstallerError("Partition must be 'userdata' or 'ios27'.")
                    size_gb = int(body.get("apfs_size_gb", 36))
                    if not 20 <= size_gb <= 108:
                        raise InstallerError("APFS size must be between 20 and 108 GiB.")
                    extra_args_raw = str(body.get("extra_bootargs", "")).strip()
                    extra_args = extra_args_raw.split() if extra_args_raw else []
                    cfg = BuildConfig(
                        input_dir=state.inputs_dir,
                        output_dir=state.output_dir,
                        work_dir=state.work_dir,
                        partition_name=partition,
                        apfs_size_gb=size_gb,
                        enable_touchid=bool(body.get("enable_touchid", True)),
                        make_twrp_zip=bool(body.get("make_twrp_zip", True)),
                        make_sparse_img=bool(body.get("make_sparse_img", False)),
                        keep_raw_apfs=bool(body.get("keep_raw_apfs", False)),
                        auto_clean=bool(body.get("auto_clean", True)),
                        gzip_level=int(body.get("gzip_level", 1)),
                        extra_bootargs=extra_args,
                        extra_input_paths=list(state.extra_paths),
                        repo_root=state.repo_root,
                        pf27_dir=state.pf27_dir,
                    )
                    state.jobs.start("build", lambda log, on_stage: run_build(cfg, log=log, on_stage=on_stage))
                    self._send_json({"ok": True, "started": "build"})
                    return

                if path == "/api/pull-device":
                    dest = state.inputs_dir / "pixel5-pulled"
                    dry_run = bool(body.get("dry_run", False))
                    state.jobs.start(
                        "pull-device",
                        lambda log, on_stage: (
                            on_stage("pull", 20, "Pulling firmware & calibration from Pixel 5..."),
                            pull_from_device(dest, log=log, dry_run=dry_run),
                        )[1],
                    )
                    self._send_json({"ok": True, "started": "pull-device"})
                    return

                if path == "/api/boot-twrp":
                    scan = state.current_scan()
                    twrp_slot = next((s for s in scan["slots"] if s["id"] == "twrp_img"), None)
                    twrp_art = twrp_slot["artifacts"][0] if (twrp_slot and twrp_slot["artifacts"]) else None
                    if not twrp_art:
                        raise InstallerError("Drop a Pixel 5 twrp-*-redfin.img file first to RAM-boot TWRP.")
                    dry_run = bool(body.get("dry_run", False))
                    state.jobs.start(
                        "boot-twrp",
                        lambda log, on_stage: (
                            on_stage("boot-twrp", 50, "RAM-booting TWRP via fastboot..."),
                            boot_twrp_ram(Path(twrp_art["path"]), log=log, dry_run=dry_run),
                            {"twrp_img": twrp_art["path"], "dry_run": dry_run},
                        )[2],
                    )
                    self._send_json({"ok": True, "started": "boot-twrp"})
                    return

                if path == "/api/flash":
                    mode = str(body.get("mode", "ram-boot"))
                    dry_run = bool(body.get("dry_run", False))
                    confirmed = bool(body.get("confirmed", False))
                    summary_file = state.output_dir / "build-summary.json"
                    if not summary_file.is_file():
                        raise InstallerError("No completed build found in output directory yet. Run Build first.")
                    s = json.loads(summary_file.read_text(encoding="utf-8"))
                    outs = s.get("outputs", {})
                    part = str(body.get("partition") or s.get("partition", "userdata"))
                    boot_img = Path(outs["boot_img"]["path"]) if "boot_img" in outs else None
                    rootfs_img = Path(outs["rootfs_img"]["path"]) if "rootfs_img" in outs else None
                    twrp_zip = Path(outs["twrp_zip"]["path"]) if "twrp_zip" in outs else None
                    sparse_img = Path(outs["sparse_img"]["path"]) if "sparse_img" in outs else None

                    state.jobs.start(
                        f"flash:{mode}",
                        lambda log, on_stage: (
                            on_stage("flash", 30, f"Running flash mode '{mode}'..."),
                            flash_device(
                                mode=mode,
                                boot_img=boot_img,
                                rootfs_img=rootfs_img,
                                twrp_zip=twrp_zip,
                                sparse_img=sparse_img,
                                partition_name=part,
                                confirmed=confirmed,
                                dry_run=dry_run,
                                log=log,
                            ),
                        )[1],
                    )
                    self._send_json({"ok": True, "started": f"flash:{mode}"})
                    return

                if path == "/api/pack-oss":
                    out_name = str(body.get("filename") or f"ios27-redfin-oss-{time.strftime('%Y%m%d')}.tar.gz")
                    out_path = state.output_dir / Path(out_name).name
                    state.jobs.start(
                        "pack-oss",
                        lambda log, on_stage: (
                            on_stage("pack-oss", 25, "Packaging clean open-source release bundle..."),
                            pack_oss_bundle(out_path, repo_root=state.repo_root, pf27_dir=state.pf27_dir, log=log),
                        )[1],
                    )
                    self._send_json({"ok": True, "started": "pack-oss"})
                    return

                self._send_json({"error": "Unknown API endpoint"}, HTTPStatus.NOT_FOUND)
            except InstallerError as e:
                self._send_json({"error": str(e)}, HTTPStatus.BAD_REQUEST)
            except Exception as e:
                self._send_json({"error": f"Server error: {e}"}, HTTPStatus.INTERNAL_SERVER_ERROR)

    return Handler


class _ReusableHTTPServer(ThreadingHTTPServer):
    allow_reuse_address = True


def create_server(
    host: str,
    port: int,
    inputs_dir: Path,
    output_dir: Path,
    work_dir: Path,
    repo_root: Path = REPO_ROOT,
    pf27_dir: Path | None = None,
) -> tuple[ThreadingHTTPServer, InstallerAppState]:
    state = InstallerAppState(
        inputs_dir=inputs_dir,
        output_dir=output_dir,
        work_dir=work_dir,
        repo_root=repo_root,
        pf27_dir=pf27_dir,
    )
    httpd = _ReusableHTTPServer((host, port), make_handler(state))
    httpd.daemon_threads = True
    return httpd, state


DEFAULT_PORT = 8766  # 8765 is used by sweetmon collector on localhost


def serve_ui(
    host: str = "127.0.0.1",
    port: int = DEFAULT_PORT,
    inputs_dir: Path | None = None,
    output_dir: Path | None = None,
    work_dir: Path | None = None,
    open_browser: bool = True,
    pf27_dir: Path | None = None,
) -> None:
    from . import default_data_dir

    base = default_data_dir()
    httpd, _state = create_server(
        host=host,
        port=port,
        inputs_dir=inputs_dir or (base / "inputs"),
        output_dir=output_dir or (base / "out"),
        work_dir=work_dir or (base / "work"),
        pf27_dir=pf27_dir,
    )
    actual_host, actual_port = httpd.server_address[:2]
    url = f"http://{actual_host}:{actual_port}/"
    print(f"ios27-redfin Installer Web UI running at {url}")
    print("Press Ctrl+C to stop.")
    if open_browser:
        threading.Timer(0.4, lambda: webbrowser.open(url)).start()
    try:
        httpd.serve_forever()
    except KeyboardInterrupt:
        print("\nShutting down installer server...")
    finally:
        httpd.server_close()
