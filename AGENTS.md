# Working on ios27-redfin (Pixel 5, iOS 27.3 on xnu-12377.121.6)

Standalone monorepo mirroring `~/ios-redfin`'s structure and guardrails for the iOS 27.3 (`24C69`,
`iPhone12,3` / `D421AP`) Pixel 5 bring-up. Keep `~/ios-redfin` (iOS 16.7.16) untouched and separate.

## Hard rules

- **Pushing to GitHub:** Do not push on your own — leave commits local and say they are ready. When the
  owner explicitly asks you to push (including remote/mobile agents), run `REDFIN_OWNER_PUSH=1 git push ...`
  so `tools/hooks/pre-push` still runs its privacy and secret checks. Never bypass hooks with `--no-verify`.
- **Keep out of git:** Apple files (IPSWs, DMGs, AEA, ADTs extracted from IPSWs, shared caches,
  kernelcaches, translated shaders), Google/Qualcomm images and firmware, device dumps/serials/IMEIs,
  Wi-Fi credentials, and Apple ID info. Run `python3 tools/agent/secret-scan.py --staged` before committing.
- **The phone only through `pa27`** (`~/bin/pa27` → `~/ios27-redfin/tools/agent/pa`) once live phone
  bring-up starts. Never invoke `~/bin/pa` (that targets `~/ios-redfin` / iOS 16), raw `ssh`/`scp` with
  the redfin key, `fastboot`, or `usbipd`. Never flash ABL, XBL, TZ, modem, or other firmware partitions;
  never relock the bootloader; never overwrite the boot-slot fallback without the owner's explicit yes.
- **Destructive steps** (deletes, flashes, partition changes, `--apply` clean-ups) require explicit owner
  approval for that step.
- **Kernel changes:** commit directly in `xnu/src/` on a `task/<ID>` worktree branch. Keep the
  `xnu-12377.121.6-base` tag intact so `git diff xnu-12377.121.6-base -- xnu/src/` stays clean.
- **Worktrees:** keep `~/ios27-redfin` on `main`; do task work in `git worktree add ~/wt27/<ID> -b task/<ID> main`.
- **External reference trees** live outside git in `~/ref/` (`relish-xnu-sm8150`, `ios-guacamole`,
  `hakios-xnu-kernel`, `hakios_device_google_sunfish`) and work files/IPSWs in `~/redfin27-work/`
  (or `~/redfin-work/ipsw-27.3/`). Never commit files from `~/ref/` without attribution in `CREDITS.md`.
- **Native WSL/Linux environment:** agents and repo tools run directly inside WSL/Linux — run `bash`,
  `git`, `python3`, `clang`, `pa27`, and `ctx27` directly (never wrap commands in `wsl ...`).
  Workspace data (`$PF` / `$P`) defaults to `~/ios27-redfin-data` (override via `~/.config/ios27-redfin/env`)
  and local builds use `~/redfin27-build` (reusing `~/redfin-build/toolchain` if present). Windows USB
  interop (`fastboot.exe`, `adb.exe`, `usbipd.exe`) is handled internally by `pa27` / `phone-agent.sh`.

## Docs & Tracking

- `docs/ios27-bringup.md` — iOS 27.3 vs 16.7 gap analysis and architecture notes
- `devices/redfin/device.conf` — subsystem status table
- `tasks/INDEX.md` — active bring-up roadmap and task list
- `xnu/README.md` — kernel source & base tag conventions
- `tools/mcp/README.md` — `redfin27-mcp` Linux-native OAuth 2.1 HTTP MCP server for **remote** agents (port `8788`, wraps `pa27`/`ctx27`); local WSL agents should call `pa27`, `ctx27`, and repo tools directly
