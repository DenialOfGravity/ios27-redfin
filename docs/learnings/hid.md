# Learnings: hid

Hints from working sessions, not verified documentation: each entry says what was seen, on which image, how (evidence) and how sure. Check before relying on one; add `confirmed` or `CONTRADICTED` under it (`pa learn hid --confirm N` / `--contradict N WHY`) instead of editing it.

### L1 · 2026-12-15 18:42 · AGT-01/antigravity · r27-55 (B371D859) · observed
iOS 26/27 IOKit.framework/backboardd require hid-abi26 IOHIDEvent serialization (Digitizer 0xa0 B, Pointer 0x30 B, Translation 0x28 B with IEEE double coords and per-child IOHIDSystemQueueElement headers); iOS 16 float layout silently breaks touch input.
Evidence: USR-03 r27-51 commit 82481da (IOHIDEvent.cpp)
