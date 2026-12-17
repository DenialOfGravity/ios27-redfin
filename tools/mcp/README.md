# redfin27-mcp

Linux-native OAuth 2.1 Streamable HTTP MCP server for `ios27-redfin` (Pixel 5 iOS 27.3 bring-up).

Intended for **remote agents** (e.g. Claude web, Gemini web, remote CLI harnesses) to work on `ios27-redfin`
through `pa27` (`~/bin/pa27`), `ctx27` (`~/bin/ctx27`), sandboxed repo/worktree/data file access, screenshots,
and restart-safe background jobs. Local agents running inside WSL should call `pa27`, `ctx27`, `git`, and repo
tools directly instead of going through MCP.

Completely isolated from `~/ios-redfin`'s `redfin-mcp` (port `8788` vs `8787`, `~/.config/redfin27-mcp`,
`REDFIN27_MCP_*` env vars, `~/ios27-redfin`, `~/ios27-redfin-data`, `~/wt27/*`).

## Quick Start (Linux / WSL)

### 1. Python venv
`start.sh` automatically uses `~/.venvs/redfin27-mcp/bin/python` if present, or reuses `~/.venvs/redfin-mcp/bin/python`.
To create a dedicated venv:
```bash
python3 -m venv ~/.venvs/redfin27-mcp
~/.venvs/redfin27-mcp/bin/pip install -r ~/ios27-redfin/tools/mcp/requirements.txt
```

### 2. Localhost only
```bash
~/ios27-redfin/tools/mcp/start.sh
```
Default MCP endpoint: `http://127.0.0.1:8788/mcp` (health check: `GET /health`).

### 3. Public HTTPS via Cloudflare Tunnel
Quick tunnel:
```bash
~/ios27-redfin/tools/mcp/start.sh --cloudflare
```
Named tunnel:
```bash
~/ios27-redfin/tools/mcp/start.sh --tunnel-name my-tunnel --public-url https://mcp27.example.com
```

### 4. Background systemd user service (WSL systemd)
```bash
mkdir -p ~/.config/systemd/user ~/.config/redfin27-mcp
cp ~/ios27-redfin/tools/mcp/redfin27-mcp.service ~/.config/systemd/user/
# Optional: put REDFIN27_MCP_ISSUER_URL / REDFIN27_MCP_ALLOWED_HOSTS in ~/.config/redfin27-mcp/env
systemctl --user daemon-reload
systemctl --user enable --now redfin27-mcp.service
journalctl --user -u redfin27-mcp -f
```

### 5. Exposing via Home Server (nginx + SSH reverse tunnel)
```bash
ssh -N -o ServerAliveInterval=30 -R 127.0.0.1:8788:127.0.0.1:8788 user@your-homeserver
```
Run `redfin27-mcp` with `--public-url https://mcp27.yourdomain.com --allowed-hosts mcp27.yourdomain.com` and
`proxy_pass http://127.0.0.1:8788` with `proxy_buffering off` and `proxy_read_timeout 300s`.

## OAuth & Security

- **Discovery:** `/.well-known/oauth-protected-resource/mcp` (RFC 9728) and `/.well-known/oauth-authorization-server` (RFC 8414).
- **Dynamic Client Registration:** `POST /register` (RFC 7591), plus static client fallback in `~/.config/redfin27-mcp/static_clients.json`.
- **Login Rate Limiting:** `/oauth/login` locks out an IP for 15 minutes (`429`) after 5 failed passphrase attempts.
- **Audit Log:** Every MCP tool call is logged as JSONL to `$PF/logs/mcp-audit.jsonl` (override with `REDFIN27_MCP_AUDIT_LOG`).

## Environment Variables

| Variable | Default | Purpose |
| --- | --- | --- |
| `REDFIN27_MCP_HOST` | `127.0.0.1` | Bind host |
| `REDFIN27_MCP_PORT` | `8788` | Bind port |
| `REDFIN27_MCP_ISSUER_URL` | `http://127.0.0.1:8788` | Public base URL advertised in OAuth metadata |
| `REDFIN27_MCP_AUTH_SECRET` | `~/.config/redfin27-mcp/secret.txt` | Passphrase required on `/oauth/login` |
| `REDFIN27_MCP_ALLOWED_HOSTS` | `127.0.0.1:*`, `localhost:*`, `[::1]:*`, issuer host | Comma-separated `Host` allowlist |
| `REDFIN27_MCP_EXTRA_ROOTS` | empty | Optional extra roots: `name1=/path1,name2=/path2` |
| `REDFIN27_MCP_STATIC_CLIENTS` | empty | JSON array of static OAuth client definitions |
| `REDFIN27_MCP_STATE_DIR` | `~/.config/redfin27-mcp` | Directory for `oauth_state.json`, `static_clients.json`, `secret.txt` |
| `REDFIN27_MCP_JOBS_DIR` | `$PF/logs/mcp-jobs` | Background job logs and persistent `jobs.json` |
| `REDFIN27_MCP_OUT_DIR` | `$PF/logs/mcp-out` | Full outputs saved when tool responses are truncated |
| `REDFIN27_MCP_AUDIT_LOG` | `$PF/logs/mcp-audit.jsonl` | Tool call audit trail |
| `REDFIN27_MCP_REPLY_CAP_S` | per client: 45 (Claude), 90 (others) | Longest inline wait before returning a `job_id` |

## Tools & Resources

- **Orientation & Docs:** `redfin_guide()`, `redfin_doc(doc, full=False)`, resource `redfin27://docs/{doc}`
- **Context (`ctx27`):** `ctx_run(args, root='', full=False)`
- **Phone & Builds (`pa27`):** `pa_run(args, timeout_s=0, full=False, task='', actor='')`, `pa_start_job(...)`, `pa_shot(...)`
- **Files (sandboxed to `pf`, `repo`, `scratch`, `redfin27-build` [ro], active git worktrees `~/wt27/*`, plus `REDFIN27_MCP_EXTRA_ROOTS`):** `fs_list`, `fs_read`, `fs_read_image`, `fs_write`, `fs_edit`, `fs_manage`, `fs_search`
- **Shell & Restart-Safe Jobs:** `run_shell(...)`, `job(action='status'|'list'|'kill', ...)`, `batch_read(calls)`, `batch(calls)`
- **Gemini skill:** [`gemini-skill.md`](gemini-skill.md) is the `redfin-mcp-workflow` skill to paste into Gemini. Update it
  when the server's tools, caps or AGENTS.md workflow change.

## Localhost E2E Test

```bash
~/.venvs/redfin-mcp/bin/python ~/ios27-redfin/tools/mcp/test_e2e.py
```
