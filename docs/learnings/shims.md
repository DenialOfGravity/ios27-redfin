# Learnings: shims

Hints from working sessions, not verified documentation: each entry says what was seen, on which image, how (evidence) and how sure. Check before relying on one; add `confirmed` or `CONTRADICTED` under it (`pa27 learn shims --confirm N` / `--contradict N WHY`) instead of editing it.

### L1 · 2026-12-15 18:20 · USR-04/gemini · r27-55 (B371D859) · observed
iOS 27 launchd strips DYLD_* from launchd.plist EnvironmentVariables (ps eww shows CA_DISABLE_SECURE_INDICATOR=1 survives while DYLD_INSERT_LIBRARIES is stripped). Inject bring-up shims via kern.sweet_exec_inject (xnu/src/bsd/dev/sweet_exec_inject.c) at exec_extract_strings(), and write init status lines to /dev/console (stderr goes to /dev/null under launchd).
Evidence: r27-55 cold boot netlog-20261215-180415.txt: all 4 shims logged hook confirmation on /dev/console
