# Learnings: springboard

Hints from working sessions, not verified documentation: each entry says what was seen, on which image, how (evidence) and how sure. Check before relying on one; add `confirmed` or `CONTRADICTED` under it (`pa27 learn springboard --confirm N` / `--contradict N WHY`) instead of editing it.

### L1 · 2026-12-15 18:20 · USR-04/gemini · r27-55 (B371D859) · observed
iOS 27 SpringBoard calls BSD syscall #435 (pid_hibernate) on Notification Centre pull-down and app-switching; on XNU_TARGET_OS_OSX it compiled out to nosys() under #if CONFIG_EMBEDDED, causing SIGSYS (12). Fixed in 4bdb8db by enabling pid_hibernate on ARM64_BOARD_CONFIG_SWEET.
Evidence: netlog-20261215-172049.txt SWEET NOSYS SpringBoard[29] #435 -> r27-55 verified 0 crashes
