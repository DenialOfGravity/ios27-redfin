# Learnings: macho

Hints from working sessions, not verified documentation: each entry says what was seen, on which image, how (evidence) and how sure. Check before relying on one; add `confirmed` or `CONTRADICTED` under it (`pa27 learn macho --confirm N` / `--contradict N WHY`) instead of editing it.

### L1 · 2026-12-15 18:42 · AGT-01/antigravity · r27-55 (B371D859) · observed
PAC-stripped iOS 27.3 arm64e processes refuse to load plain arm64 binaries or binaries with unaligned LC_SYMTAB.stroff: all custom Mach-Os/dylibs/bundles must align LC_SYMTAB.stroff to 8 bytes, tag cpusubtype=0x80000002 (CPU_SUBTYPE_ARM64E | PTRAUTH_ABI), and ad-hoc sign with ldid -Cadhoc -S.
Evidence: GPU-01 a077d4e (HakiosMetal.bundle); USR-03 c8ab783 (phone/ios27-shims)
