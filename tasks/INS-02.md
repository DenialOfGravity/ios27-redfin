# INS-02: Fix fresh-install installer prefs/perms, TWRP/ADB chunk integrity checks, and Web UI port collision

| | |
|---|---|
| State | done |
| Owner | unassigned |
| Branch | `task/INS-02` (worktree `~/wt27/INS-02`) |
| Priority | tier 2 of 4 |
| Value / complexity | 4/5 (ensures fresh-install rootfs builds have working built-in mic, cellular mobile data, and writable shared Metal shader cache; prevents silent corrupt rootfs flashes in TWRP/ADB; eliminates port 8765 collision with `sweetmon`) / 2/5 |
| Phone use | none for host fixes and unit tests (optional end-to-end TWRP flash test on device when doing a fresh install) |
| Owner needed | no (host-only; any live TWRP flash test would need owner approval) |
| Depends on | INS-01 (done) |
| Related | SYS-03, TEL-03, AGT-11 |
| Learnings | `audio`, `cellular`, `tooling` |
| Visual check | no |
| Kernel changes | none |

## Problem

Audit of `installer/` on `main` (`dfd12d0`) found four gaps that break fresh installs or silently allow corrupt rootfs flashes:

1. **Missing fresh-install preferences (`installer/builder.py`):** `_seed_ios27_var_and_prefs()` omits:
   - `private/var/mobile/Library/Preferences/com.apple.audio.virtualaudio.plist` (`BuiltInMicSelection = 1`, `audio L2`), causing built-in mic recording to fail with `AudioQueueStart -66628 / nort`.
   - `private/var/wireless/Library/Preferences/com.apple.commcenter.device_specific_nobackup.plist` (`kPostponementTicket = {}`, `cellular L9`), causing cellular data to fail with `DataConnection id=-2: context is not assigned`.
2. **Clobbered shader cache permissions (`installer/builder.py`):** `_record_fixed_tree_manifest()` runs on `private/var/local/hmetal` AFTER `_inst_dir(..., 0o1777)` and overwrites `private/var/local/hmetal/cache` in the APFS manifest from `01777` back to `0755 root:wheel`, blocking non-root processes from writing the shared HakiosMetal shader cache.
3. **Unchecked TWRP / ADB chunk integrity & POSIX pipe error masking (`installer/twrp.py`, `installer/device.py`):** TWRP `/sbin/sh` lacks `pipefail`, so `unzip -p ... | gzip -dc | dd ...` returns `dd`'s exit code (`0`) even when `unzip` or `gzip` fails on truncated/corrupt input, and the `gz_sha`/`raw_sha` checksums recorded in `rootfs/chunks.tsv` are never verified before proceeding to flash `boot.img`.
4. **Default Web UI port collision (`installer/server.py`, `installer/cli.py`, `installer/README.md`):** default port `8765` collides with the `sweetmon` collector on `localhost:8765`.

## Goal

Fix fresh-install rootfs seeding and cache permissions in `installer/builder.py`, enforce end-to-end chunk SHA-256 and POSIX pipeline failure detection in `installer/twrp.py` and `installer/device.py`, move the default Web UI port to `8766`, and cover all fixes with host unit tests.

## Steps

1. `installer/builder.py`:
   - Seed `private/var/mobile/Library/Preferences/com.apple.audio.virtualaudio.plist` (`BuiltInMicSelection=1`, 501:501 `0600` XML) and `private/var/wireless/Library/Preferences/com.apple.commcenter.device_specific_nobackup.plist` (`kPostponementTicket={}`, 25:25 `0644` binary) plus `private/var/wireless/Library/Preferences`.
   - Preserve sticky `01777` mode for `private/var/local/hmetal/cache` (and `private/var/db/hakios-metal-cache`) inside `_record_fixed_tree_manifest()`.
2. `installer/twrp.py`:
   - Extract each compressed chunk to `$TMPDIR/chunk.gz` checking `unzip`'s exit code, verify `gz_sha` before writing, and stream through `gzip -dc` (capturing its exit code via `$TMPDIR/gz.rc`) + `tee` into a POSIX FIFO for `sha256sum` (`raw_sha`) alongside `dd`, aborting before `boot.img` flash on any error or checksum mismatch.
3. `installer/device.py`:
   - Verify each chunk's `gz_sha`, `raw_sha`, and decompressed byte length on the host before sending over `adb exec-in`.
   - Capture both `gzip -dc` and `dd` exit codes in the remote POSIX shell command (no `pipefail` required).
4. `installer/server.py`, `installer/cli.py`, `installer/README.md`:
   - Change default Web UI port from `8765` to `8766` (`DEFAULT_PORT = 8766`).
5. `installer/tests/test_installer.py`:
   - Add regression tests for fresh-install prefs, sticky `01777` manifest preservation, chunk SHA-256/gzip verification, real `/bin/sh` truncated-gzip pipeline failure detection, generated `update-binary` syntax + SHA checks, and default port `8766`.

## Done when

- `pytest installer/tests/test_installer.py` passes (all existing + new `INS-02` regression tests).
- Generated TWRP `update-binary` passes `sh -n` and verifies both `gz_sha` and `raw_sha`.
- `python3 tools/validate-repo.py` and `python3 tools/agent/secret-scan.py` pass cleanly.

## Stop and report if

- BusyBox/Toybox in TWRP lacks `mkfifo` or `tee` in a future live TWRP test (would require falling back to checking `raw_sha` against a temp file or `dd` readback).

## Result log
- 2026-12-26 staged (host-only, no phone access): prepared isolated patch `INS-02.patch` against `main` (`dfd12d0`) in `~/redfin27-work/staged-2026-12-26/patches/`. Host-verified: `pytest -v installer/tests/test_installer.py` 15/15 passed (incl. real `/bin/sh` corrupt-gzip pipe test and `sh -n` check on generated `update-binary`), `git apply --check` OK, `secret-scan.py` 0 findings.
- 2026-12-26 12:27 INS-02/antigravity [r27-staged-1 (F6541C6D)]: merged: task/INS-02 (27aa76b) host-only: seeded virtualaudio + commcenter plists, preserved hmetal/cache 01777 in _record_fixed_tree_manifest, POSIX-safe TWRP/ADB pipe error checks + chunks.tsv SHA-256 verification, default Web UI port 8766 off sweetmon 8765. verified (host): pytest installer/tests/test_installer.py 15/15 passed.
