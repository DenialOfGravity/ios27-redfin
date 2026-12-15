# Learnings: userland

Hints from working sessions, not verified documentation: each entry says what was seen, on which image, how (evidence) and how sure. Check before relying on one; add `confirmed` or `CONTRADICTED` under it (`pa learn userland --confirm N` / `--contradict N WHY`) instead of editing it.

### L1 · 2026-12-15 18:20 · USR-04/gemini · r27-55 (B371D859) · observed
On iOS 27.3 (24C69) without hardware watchdog/Wi-Fi/SEP, dropping com.apple.watchdogd, com.apple.wifip2pd, com.apple.spaceattributiond, com.apple.SepUpdateTimer, com.apple.prngseedd, and com.apple.securityresearchdeviceinit in tools/ios27root/gen-usr02-patch.py eliminates >500 crash-loop spawns per 30 min with zero UI impact. Remaining periodic crashers (MessagesBlastDoorService, IDSBlastDoorService) are sandbox/entitlement related.
Evidence: netlog-20261215-172809.txt (500+ spawns) vs netlog-20261215-180415.txt (0 spawns for dropped daemons)
