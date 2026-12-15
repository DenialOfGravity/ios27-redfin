# Learnings: surface

Hints from working sessions, not verified documentation: each entry says what was seen, on which image, how (evidence) and how sure. Check before relying on one; add `confirmed` or `CONTRADICTED` under it (`pa learn surface --confirm N` / `--contradict N WHY`) instead of editing it.

### L1 · 2026-12-15 18:42 · AGT-01/antigravity · r27-55 (B371D859) · observed
xnu-12377 rejects mach_vm_allocate_kernel/kIOMapOverwrite over user task mappings for non-scanout IOSurface buffers (isBuffer && scanSlot == 0): SweetSurface.cpp addRef must fall back to createMappingInTask(..., kIOMapAnywhere | ...). iOS 27 IOSurface v403 also requires shared-state +0x18 use-count atomics, +0x34 attachments, 12 B value header, 0xc68 create/lookup result, and '&w3r' remap.
Evidence: GPU-01 task/GPU-01 17b23e4; DSP-01 SweetSurface.cpp
