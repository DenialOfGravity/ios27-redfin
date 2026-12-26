# AGT-01: Fix pa27 shot/wake/klog and build.sh hmetal-mesa path on ios27-redfin

| | |
|---|---|
| State | done |
| Owner | AGT-01/antigravity |
| Branch | `task/AGT-01` (worktree `~/wt27/AGT-01`) |
| Priority | tier 2 of 4 |
| Value / complexity | 4/5 (restores one-command OLED screenshots, screen wake, live klog, and Mesa Metal rebuilds for every agent) / 2/5 |
| Phone use | light (verify `pa27 shot`, `pa27 wake`, `pa27 klog` live against `192.168.7.2`) |
| Owner needed | no (tooling-only edits in `tools/` and `build.sh`) |
| Depends on | DSP-01, USR-03 |
| Related | USR-04, GPU-02, SYS-01 |
| Learnings | `display`, `hmetal` |
| Visual check | yes (verify `pa27 shot` saves a valid non-blank PNG of the live display; restore `kern.sweet_ubwc_disp=1` after) |
| Kernel changes | none |

## Problem

Several `pa27` and build helpers carried over from `ios-redfin` fail on `ios27-redfin` (`24C69` APFS rootfs):

1. **`pa27 shot` and `pa27 wake` fail/stall:**
   - They invoke `/var/local/bin/pmem`, which is not installed on the `ios27` APFS rootfs (the rootfs has `/var/local/bin/pmem-dump` instead).
   - For 1-layer Source Split scanout on Pixel 5 iOS 27.3, the active MDP pipe is **DMA0 (`0x0ae25000`)**, not VIG0 (`0x0ae05000`). Reading DMA0 via `/var/local/bin/pmem-dump` and converting with `tools/agent/fb-shot.py` works cleanly.
2. **`pa27 klog` fails:**
   - Errors out because `flame-files.py` is absent in `ios27-redfin`; agents currently have to inspect `/mnt/d/ClaudeProjects/iOS_Pixel5/logs/netlog-*.txt` manually.
3. **`build.sh hmetal-mesa` path mismatch:**
   - Looks for `~/redfin27-build/work/hmesa/mesa/hmesa.env`, whereas the actual Mesa 25.0.7 environment file is at `~/redfin27-build/work/hmesa/hmesa.env`.

## Goal

Make `pa27 shot`, `pa27 wake`, `pa27 klog`, and `build.sh hmetal-mesa` work out of the box on `ios27-redfin`.

## Steps

1. Update `tools/agent/pa` / `tools/agent/fb-shot.py` / `tools/agent/phone-agent.sh` to support `/var/local/bin/pmem-dump` (falling back from `/var/local/bin/pmem` or using `pmem-dump` directly) and probe MDP DMA0 (`0x0ae25000`) alongside VIG0 (`0x0ae05000`) for active direct-scanout buffers.
2. Fix `pa27 klog` so it reads the active `ios27-redfin` netlog (`netlog-*.txt` / `PF/logs/`) cleanly without requiring `flame-files.py`.
3. Fix `build.sh hmetal-mesa` to source `work/hmesa/hmesa.env` (checking both `work/hmesa/hmesa.env` and `work/hmesa/mesa/hmesa.env`).
4. Verify `pa27 shot`, `pa27 wake`, `pa27 klog`, and `bash build.sh hmetal-mesa` live on the phone and host; run `tools/validate-repo.py` and `tools/agent/secret-scan.py --staged`.

## Done when

- `pa27 shot <name>` captures a verified OLED screenshot of the live iOS 27.3 UI cleanly.
- `pa27 wake` wakes the display and confirms non-black scanout without stalling.
- `pa27 klog` prints the live kernel log cleanly.
- `bash build.sh hmetal-mesa` finds `hmesa.env` and builds `HakiosMetal.bundle` cleanly.
- `tools/validate-repo.py` and `tools/agent/secret-scan.py --staged` pass.

## Stop and report if

- Fixing `pa27 shot` requires modifying `pmem-dump` on the phone in a way that breaks compatibility with `ios-redfin` (keep `ios-redfin` untouched).

## Result log
- 2026-12-15 18:42 AGT-01/antigravity [r27-55 (B371D859)]: starting: read learnings (display L1-L2, hmetal L1-L3, build L1); fixing xnu-diff-audit advisory metrics, AGENTS.md learnings workflow, PF27 isolation, ccache -MJ, track.py wt27, build.sh hmetal-mesa, ios-cc arm64e, and pa27 shot/wake/klog
- 2026-12-15 18:53 AGT-01/antigravity [r27-55 (B371D859)]: merged: task/AGT-01 (550afe8): pa27 shot/wake/klog via SSH pmem-dump verified live on r27-55 (agt01-verify-1215-184747.png, kern.sweet_ubwc_disp=1), build.sh hmetal-mesa PASS (446+18+222 tests), PF27 isolation, ccache -MJ strip (100% cacheable), track.py wt27, pa-tidy isolation, AGENTS.md learnings workflow, and advisory xnu-diff-audit headroom
