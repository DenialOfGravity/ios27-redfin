# Learnings: state

Hints from working sessions, not verified documentation: each entry says what was seen, on which image, how (evidence) and how sure. Check before relying on one; add `confirmed` or `CONTRADICTED` under it (`pa27 learn state --confirm N` / `--contradict N WHY`) instead of editing it.

### L1 · 2026-12-15 23:49 · DOC/mcp · r27-55 (B371D859) · observed
Under sweetmtl=3, tools/agent/sweetstate.sh and state.py track /System/Library/Extensions/HakiosMetal.bundle directly (restart = "backboardd"), prune /var/local/hmetal/cache-seed, mark unported Phase 4 roots optional ('?'), and index builds/*/bench/SHA256SUMS for hmetal-mesa provenance. state/redfin.toml still has 14 bootstrap items with source="unknown" (launchd.plist, /var/local/bin/*, ios27-shims/*.dylib) plus scratch/pmem-dump awaiting reproducible PF/builds/ targets.
Evidence: GPU-03 9356e4d & GPU-04 320d79f; pa27 state summary / state diff (0 drift)

### L2 · 2026-12-16 03:59 · USR-05/claude · r27-68 (0295B52C) · observed
The deployed /System/Library/xpc/launchd.plist is reproducible byte-for-byte: plistlib binary dumps round-trip exactly, so tools/ios27root/gen-launchd-plist.py (stock 24C69 plist from apfs-fuse of 141-81209-101.dmg via a comma-free symlink) + build.sh ios27-userland give it builds/ provenance; ios27-shims rebuild bit-identically too.
Evidence: USR-05 50f65b6: sha 93b4b86cf438 generated == phone

### L3 · 2026-12-16 10:01 · SYS-03/claude · r27-70 (376FC232) · observed
Firmware trees (/var/local/fw, /var/local/hexagon) are tracked as [[bundle]] source=firmware-copy (per-file sha256 only, never written by state.py). Runtime-rewritten files inside them must be [managed].volatile: modem /var/local/fw/rw/* and the ADSP SEE registry's persist/sensors/registry/registry/sns_reg_config (rewritten every boot; the other 85 registry files stay byte-identical to the deployed hexagon.tgz). state.py bundle diff now skips volatile/ignore paths.
Evidence: task/SYS-03; state.py --manifest wt diff: no drift on r27-70

### L4 · 2026-12-16 12:48 · SYS-03/claude · r27-73 (002308F4) · observed
pa cycle (and exp, mon-start, reload, ...) is FORWARDed to the running phone-agent.sh, i.e. main's checkout and main's environment: a worktree's tools/agent/mkimage.py edits and env vars (MKIMAGE_ADT_*) are silently not used. For worktree image changes run the worktree's mkimage.py directly (P=PF=~/ios27-redfin-data REPO=$PWD python3 -I tools/agent/mkimage.py NAME KDIR BASE), then pa to-fastboot + pa boot NAME.
Evidence: r27-72 (cycle, no ADT edit) vs r27-73 (direct mkimage, README 'ADT edit /product/camera flash=1')
- confirmed 2026-12-17 01:17 by AGT-03/claude on r27-84 (FFA23322)

### L5 · 2026-12-17 12:59 · AGT-04/claude · r27-87 (AB4556AB) · observed
state/redfin.toml [boot] names the image that should be RAM-running (pa27 boot / cycle), not the image in the boot slot. The flashed fallback that a power press or crash boots is recorded only by pa27 flashed ($PF/state/flashed-boot.json, written by pa27 flash-boot or pa27 flashed NAME) and a [flashed] manifest section; on iOS 27 neither has ever been set, and the journal has no flash entries, so the boot-slot content is unknown. Reading [boot] as 'flashed' led a session to tell the owner the slot held r27-66, an image they never approved.
Evidence: pa27 flashed 2026-12-17: 'boot slot fallback: not recorded ... main's manifest has no [flashed] section yet'; journal.jsonl action counts (no flash/approve); transcript 8f8190b1 (r27-66 correction)
