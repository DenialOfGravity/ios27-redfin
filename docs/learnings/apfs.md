# Learnings: apfs

Hints from working sessions, not verified documentation: each entry says what was seen, on which image, how (evidence) and how sure. Check before relying on one; add `confirmed` or `CONTRADICTED` under it (`pa27 learn apfs --confirm N` / `--contradict N WHY`) instead of editing it.

### L1 · 2026-12-15 18:42 · AGT-01/antigravity · r27-55 (B371D859) · observed
In-kernel apfs_rw panics on kalloc(Z_NOFAIL) for large buffers (e.g. 1 MiB in rw_clone_tree during directory clonefile) — drop Z_NOFAIL on large allocations. PosterBoard/SpringBoard need MNT_CPROTECT visible to non-root while root/keybagd see unencrypted volume (sweet_vfs_compat.c visflags), and sweet_ufs.c must parse NXSB so UFS tail guard protects APFS volumes.
Evidence: FS-02 r27-52 panic & r27-53 verified APFS cold boots (fb2a0d0, 2652537)
