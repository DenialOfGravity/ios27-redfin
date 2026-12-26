# Learnings: macho

Hints from working sessions, not verified documentation: each entry says what was seen, on which image, how (evidence) and how sure. Check before relying on one; add `confirmed` or `CONTRADICTED` under it (`pa27 learn macho --confirm N` / `--contradict N WHY`) instead of editing it.

### L1 · 2026-12-15 18:42 · AGT-01/antigravity · r27-55 (B371D859) · observed
PAC-stripped iOS 27.3 arm64e processes refuse to load plain arm64 binaries or binaries with unaligned LC_SYMTAB.stroff: all custom Mach-Os/dylibs/bundles must align LC_SYMTAB.stroff to 8 bytes, tag cpusubtype=0x80000002 (CPU_SUBTYPE_ARM64E | PTRAUTH_ABI), and ad-hoc sign with ldid -Cadhoc -S.
Evidence: GPU-01 a077d4e (HakiosMetal.bundle); USR-03 c8ab783 (phone/ios27-shims)

### L2 · 2026-12-24 18:47 · FS-07/claude · r27-usb02-1 (F2870873) · inferred
A dylib that 'ipsw dyld extract' takes out of an iOS 27.3 shared cache cannot be loaded from disk: it has no fixups, its calls go to stubs and GOT pages the whole cache shares, selector loads are folded into addresses, and method lists (flags 0xe000000f) count names AND types from the selector U+1F92F in libobjc's __OBJC_RO. To make it loadable keep the segments at their cache distances (internal references stay right), copy each shared GOT page with the same page offsets (only ADRPs change), point method names at __objc_selrefs (flags 0x8000000c), and clear the canonical bits 29-31 of protocols, imageinfo bit 3 and the method caches at class+0x18. tools/dsc-relink.py does it and compares the result with the cache.
Evidence: task/FS-07 973ad80; libBKDM1 from the iPhone14,6 24C69 cache: 8703 pointers, 16302 calls, 1864 loads read back equal; not yet loaded on the phone

### L3 · 2026-12-24 18:54 · FS-07/claude · r27-usb02-1 (F2870873) · observed
To load a dylib rebuilt from the iOS 27.3 shared cache from disk, dyld also needs flag SG_READ_ONLY (0x10) on every __*_CONST segment, or dlopen fails with '__DATA_CONST segment missing SG_READ_ONLY flag'. Swift classes additionally reach the shared GOT through 32-bit relative indirect references in __TEXT.__const (contexts, protocol descriptors): leave them unrewritten and ObjC classes work, but the first Swift class crashes in class realisation. __const exists in three segments, so look sections up by segment and name, never by name alone. dlopen success proves little: walk every class with objc_copyClassNamesForImage to touch these paths.
Evidence: task/FS-07 5a70eb1 tools/dsc-relink.py, phone/tools/dylibtest.m; libBKDM1 on r27-usb02-1: exit 139 at class 19 of 24 before, 24 classes and 0 bad after

### L4 · 2026-12-26 07:31 · STR-01/pi · r27-usr15-1 (0AF8F1BE) · observed
iOS 27.3 (24C69) XNU caches a vnode's code signature: overwriting an installed app's Mach-O in place (decrypting a FairPlay binary, patching a dylib) makes the NEXT exec of that file die with CS_INVALID SIGKILL, because launchd/AMFI still holds the old vnode's signature. Replace the file with a fresh vnode instead: write a temp file in the same directory (mkstemp), decrypt/copy into it, fsync, fchmod/fchown to the original's mode/owner, rename() over the target. The stock App Store code signature of a decrypted binary (cryptid flipped 1->0) stays valid — its cdhash covers the decrypted pages — so no re-signing is needed for App Store downloads (verified: ChatGPT.app runs as uid 501 with its original signature after fresh-vnode decryption).
Evidence: STR-01 2026-12-26: phone/store/sweetfp.c decrypt_one fresh-vnode path; /var/containers/Bundle/Application/A368110A.../ChatGPT.app launched as mobile (pid stable, no CS denial in klog) on r27-usr15-1
