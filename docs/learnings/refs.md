# Learnings: refs

Hints from working sessions, not verified documentation: each entry says what was seen, on which image, how (evidence) and how sure. Check before relying on one; add `confirmed` or `CONTRADICTED` under it (`pa27 learn refs --confirm N` / `--contradict N WHY`) instead of editing it.

### L1 · 2026-12-15 18:42 · AGT-01/antigravity · r27-55 (B371D859) · observed
Before porting Phase 4 subsystems from ios-redfin (which already kernelized sensd/wland/btd/fastrpcd/locd/venusd/fpcd/audio into XNU), pull iOS 27-adapted code first from ~/ref/relish-xnu-sm8150 (SweetACM GCM, SweetABP, redwood_apple80211, SweetBattery Pack/Bank) and ~/ref/hakios-xnu-kernel (inject_capture.c, bt_hci.h, audio_plugin.c, heic_vt.c, inject_locationd.c, sandbox_blastdoor.h). Watch D421AP (iPhone12,3) Intel ICE19 baseband vs Mav17, and audit 19200000ULL constants before enabling tb24=1.
Evidence: Audit of ~/ref/ and ~/ios-redfin (2026-12-15)
