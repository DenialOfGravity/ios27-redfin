# Learnings: build

Hints from working sessions, not verified documentation: each entry says what was seen, on which image, how (evidence) and how sure. Check before relying on one; add `confirmed` or `CONTRADICTED` under it (`pa27 learn build --confirm N` / `--contradict N WHY`) instead of editing it.

### L1 · 2026-12-15 18:42 · AGT-01/antigravity · r27-55 (B371D859) · observed
xnu-12377 makedefs/MakeInc.rule unconditionally passes -MJ $(@:o=o.json), causing ccache to reject 99.96% of compiles as uncacheable unless xnu-clang-ccache strips -MJ <arg>. Also interactive shells source ~/.config/ios-redfin/env (exporting PF=/mnt/d/ClaudeProjects/iOS_Pixel5), so ios27-redfin tools must isolate PF27/~/ios27-redfin-data from inherited iOS 16 PF.
Evidence: ccache -sv ~/redfin27-build/ccache (0/17454 hits); /proc/13429/environ (2026-12-15)
- confirmed 2026-12-16 14:51 by AGT-02/claude on r27-73 (002308F4)
