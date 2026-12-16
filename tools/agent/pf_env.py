#!/usr/bin/env python3
"""Load local workspace settings (PF, WIFI_HOST) from env or ~/.config/ios27-redfin/env."""
import os

_ENV_FILE = os.path.expanduser("~/.config/ios27-redfin/env")
_CACHE = None


def _load_file():
    global _CACHE
    if _CACHE is not None:
        return _CACHE
    _CACHE = {}
    if os.path.isfile(_ENV_FILE):
        try:
            with open(_ENV_FILE, encoding="utf-8", errors="ignore") as f:
                for line in f:
                    line = line.strip()
                    if not line or line.startswith("#") or "=" not in line:
                        continue
                    k, v = line.split("=", 1)
                    _CACHE[k.strip()] = v.strip().strip('"').strip("'")
        except OSError:
            pass
    return _CACHE


def get_env(key: str, default: str = "") -> str:
    val = os.environ.get(key)
    if val:
        return val
    return _load_file().get(key, default)


def _is_ios16_pf(path: str) -> bool:
    norm = path.replace("\\", "/")
    return "iOS_Pixel5" in norm or norm.rstrip("/").endswith("/ios-redfin-data")


def get_pf(default: str = "") -> str:
    for k in ("PF27", "IOS27_PF"):
        v = get_env(k)
        if v:
            return v
    file_cfg = _load_file()
    for k in ("PF27", "IOS27_PF", "PF", "P", "REDFIN_PF_ROOT"):
        v = file_cfg.get(k)
        if v:
            return v
    for k in ("PF", "P", "REDFIN_PF_ROOT"):
        v = os.environ.get(k, "")
        if v and not _is_ios16_pf(v):
            return v
    return default or os.path.expanduser("~/ios27-redfin-data")


def env_pf(*keys: str) -> str:
    """the first of KEYS (default PF27, PF, P) set in the environment that is not iOS 16's workspace ('' if none).
    ~/.bashrc / ~/.profile export ios-redfin's PF/P into every shell: never let a tool write there."""
    for k in keys or ("PF27", "PF", "P"):
        v = os.environ.get(k, "")
        if v and not _is_ios16_pf(v):
            return v
    return ""


def get_wifi_host(default: str = "") -> str:
    return get_env("WIFI_HOST", default)
