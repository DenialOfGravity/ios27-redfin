# Learnings: state

Hints from working sessions, not verified documentation: each entry says what was seen, on which image, how (evidence) and how sure. Check before relying on one; add `confirmed` or `CONTRADICTED` under it (`pa learn state --confirm N` / `--contradict N WHY`) instead of editing it.

### L1 · 2026-12-15 23:49 · DOC/mcp · r27-55 (B371D859) · observed
Under sweetmtl=3, tools/agent/sweetstate.sh and state.py track /System/Library/Extensions/HakiosMetal.bundle directly (restart = "backboardd"), prune /var/local/hmetal/cache-seed, mark unported Phase 4 roots optional ('?'), and index builds/*/bench/SHA256SUMS for hmetal-mesa provenance. state/redfin.toml still has 14 bootstrap items with source="unknown" (launchd.plist, /var/local/bin/*, ios27-shims/*.dylib) plus scratch/pmem-dump awaiting reproducible PF/builds/ targets.
Evidence: GPU-03 9356e4d & GPU-04 320d79f; pa27 state summary / state diff (0 drift)
