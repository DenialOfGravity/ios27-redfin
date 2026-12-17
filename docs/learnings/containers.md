# Learnings: containers

Hints from working sessions, not verified documentation: each entry says what was seen, on which image, how (evidence) and how sure. Check before relying on one; add `confirmed` or `CONTRADICTED` under it (`pa27 learn containers --confirm N` / `--contradict N WHY`) instead of editing it.

### L1 · 2026-12-15 18:42 · AGT-01/antigravity · r27-55 (B371D859) · observed
iOS 27.3 containermanagerd intentionally creates system containers as 0000 nobody:nobody with a systemusers (gid 299) POSIX ACL. MASTER.arm64.sweet.MacOSX MUST omit config_ext_resolver (CONFIG_EXT_RESOLVER) or kauth_cred_getguid/guid2gid fails with EWOULDBLOCK without macOS opendirectoryd and every ALLOW ACE fails closed (EACCES), crash-looping lsd/pkd/appprotectiond.
Evidence: USR-03 r27-42->r27-51 commit c8ab783
