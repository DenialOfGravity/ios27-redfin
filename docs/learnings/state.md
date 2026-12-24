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

### L6 · 2026-12-18 00:34 · GPU-12/rorya · r27-94 (3B92408D) · observed
tools/agent/state.py load_flag_with_temps() scans every line of a [[flag]] file without skipping '#' comment lines and replaces any space-separated token whose prefix before '=' matches var, setting hit=True. Because state/redfin.toml lists compiled defaults inside a '#' comment in /var/local/hmetal/env ('# ... HM_GMEM=auto, ...'), running 'pa27 state set /var/local/hmetal/env:HM_GMEM 24,64 --temp' silently edits the comment instead of appending an active HM_GMEM=24,64 line, leaving backboardd on HM_GMEM=unset (auto,8). Workaround until load_flag_with_temps() ignores comment lines: qualify with a process selector not present in comments (e.g. /var/local/hmetal/env:backboardd:HM_GMEM) and confirm the live HakiosMetal[backboardd] HM_GMEM= startup banner in netlog.
Evidence: tools/agent/state.py:1692-1708; state/redfin.toml:567; job-20261218-000104-627160 (HM_GMEM=unset in netlog despite state set HM_GMEM 24,64) vs job-20261218-001143-782857 (backboardd:HM_GMEM=24,64 active in netlog banner)

### L7 · 2026-12-24 18:47 · FS-07/claude · r27-usb02-1 (F2870873) · observed
With boot-arg sweetdsc bit 1 every open of a dyld cache folder is redirected to /private/var/local/dsc-alt/dyld, so ls, du and sha256sum of the stock paths show the Touch ID copy (same inodes three times). stat on a full file path is not redirected: use it to tell the copies apart. The stock cache itself is one set of files with two names (hard links), /System/Library/Caches/com.apple.dyld and /private/preboot/Cryptexes/OS/System/Library/Caches/com.apple.dyld.
Evidence: r27-usb02-1, toybox stat: inode 170822 links=2 against 2136790 links=1; xnu/src/bsd/dev/sweet_dsc.c hooks openat only
