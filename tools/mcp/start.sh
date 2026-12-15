#!/usr/bin/env bash
# Native Linux/WSL launcher for redfin27-mcp (for remote MCP clients).
# Usage:
#   ./start.sh [--host 127.0.0.1] [--port 8788] [--public-url https://mcp27.example.com]
#              [--allowed-hosts host1,host2] [--cloudflare] [--tunnel-name NAME]
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

# Pick venv: dedicated ~/.venvs/redfin27-mcp if present, else reuse ~/.venvs/redfin-mcp
VENV_PY="${REDFIN27_MCP_PYTHON:-}"
if [[ -z "${VENV_PY}" ]]; then
  if [[ -x "${HOME}/.venvs/redfin27-mcp/bin/python" ]]; then
    VENV_PY="${HOME}/.venvs/redfin27-mcp/bin/python"
  elif [[ -x "${HOME}/.venvs/redfin-mcp/bin/python" ]]; then
    VENV_PY="${HOME}/.venvs/redfin-mcp/bin/python"
  else
    echo "Missing Python venv. Create one with:" >&2
    echo "  python3 -m venv ~/.venvs/redfin27-mcp && ~/.venvs/redfin27-mcp/bin/pip install -r ${SCRIPT_DIR}/requirements.txt" >&2
    exit 1
  fi
fi

HOST="${REDFIN27_MCP_HOST:-127.0.0.1}"
PORT="${REDFIN27_MCP_PORT:-8788}"
PUBLIC_URL="${REDFIN27_MCP_ISSUER_URL:-}"
ALLOWED_HOSTS="${REDFIN27_MCP_ALLOWED_HOSTS:-}"
CLOUDFLARE=0
TUNNEL_NAME=""

while [[ $# -gt 0 ]]; do
  case "$1" in
    --host) HOST="$2"; shift 2;;
    --port) PORT="$2"; shift 2;;
    --public-url) PUBLIC_URL="$2"; shift 2;;
    --allowed-hosts) ALLOWED_HOSTS="$2"; shift 2;;
    --cloudflare) CLOUDFLARE=1; shift;;
    --tunnel-name) TUNNEL_NAME="$2"; CLOUDFLARE=1; shift 2;;
    -h|--help)
      sed -n '2,5p' "$0" | sed 's/^# \{0,1\}//'
      exit 0;;
    *) echo "Unknown arg: $1" >&2; exit 2;;
  esac
done

export PATH="${HOME}/bin:${PATH}"
export REDFIN27_MCP_HOST="${HOST}"
export REDFIN27_MCP_PORT="${PORT}"
[[ -n "${ALLOWED_HOSTS}" ]] && export REDFIN27_MCP_ALLOWED_HOSTS="${ALLOWED_HOSTS}"

CF_PID=""
CF_LOG=""
cleanup() {
  [[ -n "${CF_PID}" ]] && kill "${CF_PID}" 2>/dev/null || true
  [[ -n "${CF_LOG}" ]] && rm -f "${CF_LOG}" 2>/dev/null || true
}
trap cleanup EXIT INT TERM

if [[ "${CLOUDFLARE}" -eq 1 ]]; then
  CF_BIN="$(command -v cloudflared || command -v cloudflared.exe || true)"
  if [[ -z "${CF_BIN}" ]]; then
    echo "cloudflared not found in PATH (install cloudflared in Linux/WSL)." >&2
    exit 1
  fi
  if [[ -n "${TUNNEL_NAME}" ]]; then
    if [[ -z "${PUBLIC_URL}" ]]; then
      echo "--tunnel-name requires --public-url https://..." >&2
      exit 2
    fi
    "${CF_BIN}" tunnel run "${TUNNEL_NAME}" &
    CF_PID=$!
  else
    CF_LOG="$(mktemp /tmp/redfin27-cf.XXXXXX.log)"
    "${CF_BIN}" tunnel --no-autoupdate --url "http://127.0.0.1:${PORT}" >"${CF_LOG}" 2>&1 &
    CF_PID=$!
    for _ in $(seq 1 40); do
      PUBLIC_URL="$(grep -oE 'https://[a-z0-9-]+\.trycloudflare\.com' "${CF_LOG}" | head -1 || true)"
      [[ -n "${PUBLIC_URL}" ]] && break
      sleep 0.5
    done
    if [[ -z "${PUBLIC_URL}" ]]; then
      echo "Failed to obtain trycloudflare.com URL. Log:" >&2
      cat "${CF_LOG}" >&2
      exit 1
    fi
    echo "[redfin27-mcp] Cloudflare Quick Tunnel: ${PUBLIC_URL}/mcp"
  fi
fi

if [[ -n "${PUBLIC_URL}" ]]; then
  export REDFIN27_MCP_ISSUER_URL="${PUBLIC_URL%/}"
fi

exec "${VENV_PY}" "${SCRIPT_DIR}/server.py"
