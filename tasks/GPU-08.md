# GPU-08: Rebuild format-8 cache-seed and provision /var/local/hmetal/cache in rootfs builder

| | |
|---|---|
| State | done |
| Owner | unassigned |
| Branch | `task/GPU-08` (worktree `~/wt27/GPU-08`) |
| Priority | tier 3 of 4 |
| Value / complexity | 3/5 (eliminates 600+ cold first-boot shader compiles on fresh rootfs images and fixes stale pre-format-8 `/var/local/hmetal/cache-seed`) / 2/5 |
| Phone use | light (harvest/verify format-8 stage seed against `r27-55` and confirm `from a seed` hits when `/var/local/hmetal/cache` is empty) |
| Owner needed | no |
| Depends on | GPU-03, GPU-04 |
| Related | GPU-03, GPU-04 |
| Learnings | `hmetal`, `state` |
| Visual check | no |
| Kernel changes | none (all edits in `phone/hmetal/`, `tools/mkios27root-wsl.sh`, and `state/redfin.toml`) |

## Problem

`GPU-03` bumped `HAKIOS_METAL_CACHE_FORMAT` to `8` and patched Mesa 25.0.7 A620 (`reg_size_vec4 = 64`, `fibers_per_sp = 4096`), and `GPU-04` wired two-tier persistent stage caching (`/var/local/hmetal/cache` + `/var/local/hmetal/cache-seed`) directly into `HakiosMetal.bundle`. Two image/seed gaps remain:

1. **Stale `/var/local/hmetal/cache-seed` (`0 from a seed`):**
   - The 50 `.stage` files currently in `/var/local/hmetal/cache-seed` on `r27-55` were built under an older cache format/Mesa key, so every process logs `0 from a seed (0 ms)` (`netlog-20261215-223245.txt` L388-401, L22914).
2. **`tools/mkios27root-wsl.sh` does not create `/var/local/hmetal/cache` (`01777`):**
   - `tools/mkios27root-wsl.sh:515` creates `/private/var/db/hakios-metal-cache` (`01777`), not `/private/var/local/hmetal/cache` (`01777`). Because `/var/local/hmetal` is `0755 root:wheel` and `backboardd` runs as `mobile` (`uid 501`), a freshly built `ios27` rootfs image would fail `mkdir("/var/local/hmetal/cache", 01777)` with `EACCES` unless provisioned by the rootfs builder.

## Goal

Rebuild `cache-seed` for `HAKIOS_METAL_CACHE_FORMAT = 8` (Adreno 620, Mesa 25.0.7 + `ir3-a620-devinfo.patch`) covering iOS 27.3 `QuartzCore` and `RenderBox` hot stages/masks, install it on `r27-55`, and update `tools/mkios27root-wsl.sh` so fresh rootfs builds pre-create `/var/local/hmetal/cache` (`01777`) and install the current `hm-env.default` and format-8 `cache-seed`.

## Steps

1. Update/run `phone/hmetal/bench/mkseed.sh` (`hm-seed` `--chip a620`) against the iOS 27.3 `QuartzCore` and `RenderBox` recipes / harvested stage manifests from `r27-55`'s `/var/local/hmetal/cache` (`800+` format-8 stages & `.mask` files).
2. Update `tools/mkios27root-wsl.sh` to create `/private/var/local/hmetal/cache` (`01777`), `/private/var/local/hmetal/cache-seed` (`0755`), and install `phone/hmetal/bench/hm-env.default` -> `/private/var/local/hmetal/env` (`0644`) so fresh images match `state/redfin.toml` out of the box.
3. Deploy the rebuilt format-8 `cache-seed` to `/var/local/hmetal/cache-seed` on `r27-55` (replacing the 50 dead files) and test with a non-root process or temporary empty cache dir to confirm `from a seed` stage and read-mask hits.
4. Verify `pa27 state diff` reports zero drift and `validate-repo.py` / `secret-scan.py` pass (never commit Apple shader bitcode or compiled `.stage` blobs into git).

## Done when

- `/var/local/hmetal/cache-seed` holds valid format-8 A620 stages/masks verified by live `from a seed` hits on `r27-55` (kept outside git in `$PF` / device).
- `tools/mkios27root-wsl.sh` provisions `/private/var/local/hmetal/cache` (`01777`) and `/private/var/local/hmetal/env` cleanly, and `pa27 state diff` reports zero drift.

## Stop and report if

- `hm-seed` requires new offline recipe extraction tooling for iOS 27.3 `RenderBox` constant-buffer specializations beyond `QuartzCore` pipeline variants.

## Result log
- 2026-12-16 00:51 GPU-08/antigravity [r27-56 (7D94AF52)]: read learnings (hmetal L1-L9, state L1); inspected mkseed.sh, hm-seed.cpp, compiler_cache.cpp, mkios27root-wsl.sh, and phone /var/local/hmetal/cache (1001 .stage, 6 .mask, 89 src, 46 bc) / pulling phone cache to PF scratch to inspect & rebuild format-8 seed
- 2026-12-16 00:57 GPU-08/antigravity [r27-56 (7D94AF52)]: merged: rebuilt format-8 A620 cache-seed (1001 stages + 6 read-masks, 1.1M tgz in $PF/hmetal-cache-seed.tgz), deployed to /var/local/hmetal/cache-seed on r27-56 (empty-cache restart: backboardd 138 from a seed in 172 ms + 67 read-masks, SpringBoard 39 from a seed in 18 ms, MercuryPosterExtension 2 from a seed in 1 ms, 0 compiled), updated mkios27root-wsl.sh & mkseed.sh, state diff zero drift
