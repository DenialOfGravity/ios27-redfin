# GPU-04: Standalone HMPluginEnv loader, persistent APFS stage caches, CA prefs, and UBWC scanout in HakiosMetal.bundle

| | |
|---|---|
| State | done |
| Owner | GPU-04/mcp |
| Branch | `task/GPU-04` (worktree `~/wt27/GPU-04`) |
| Priority | tier 2 of 4 |
| Value / complexity | 5/5 (activates all `/var/local/hmetal/env` performance knobs under `sweetmtl=3` without depending on `SweetMetal2.bundle`: async specialization, RT BO cache, light barriers, UBWC display/RTs, persistent APFS stage caches, and CA deep-FB prefs) / 3/5 |
| Phone use | heavy (deploy `HakiosMetal.bundle`, verify cold/warm `backboardd` + app Metal startup, UBWC display scanout, RT cache hits, async specialization, and visual/screenshot integrity) |
| Owner needed | no (userland `HakiosMetal.bundle` + `/var/local/hmetal` updates via `pa27`) |
| Depends on | GPU-03 |
| Related | GPU-01, GPU-02, GPU-03, USR-04 |
| Learnings | `hmetal`, `display`, `springboard`, `macho` |
| Visual check | yes (verify Lock/Home/CC/NC/Settings/Maps/Safari rendering with all `hmetal/env` knobs active; toggle `kern.sweet_ubwc_disp=0` only during `pa27 shot` if linear readback is needed, and restore `kern.sweet_ubwc_disp=1`) |
| Kernel changes | none (all edits in `phone/hmetal/` and `state/redfin.toml` / `tools/agent/`) |

## Problem

On `ios27-redfin`, `r27-55` boots with `sweetmtl=3` (`IOAcceleratorES` loads `/System/Library/Extensions/HakiosMetal.bundle` directly, with no `SweetMetal2.bundle` / `m2shim.m` dispatcher). Because `m2shim.m` was previously the only component that parsed `/var/local/hmetal/env`, applied `CAEnableDeepFramebuffer` / `CAEnableFramebufferCompression` / `HM_XR10=0`, wired `luma-boost`, and configured two-tier APFS stage caches:

1. **`/var/local/hmetal/env` is completely ignored (`netlog-20261215-223245.txt` L1290-1297):**
   - `HM_SPEC_ASYNC` stays `0`, causing 353 synchronous `specialise (waited for, hmv7)` stalls (`200-985 ms` each) on `backboardd`'s render thread.
   - `HM_RT_CACHE` stays `0` (`BoCacheConfig::limitBytes = 0`), causing 1,151 GPU pool allocations in 90 s of touch swiping, 11,914 SMMU maps, and 823 MB of synchronous alloc-path zeroing.
   - `HM_FETCH_LIGHT`, `HM_BARRIER_LIGHT`, `HM_FETCH_ORDER=3`, `HM_CLEAR_DCE=2`, `HM_CULL=3`, `HM_DEFER=1`, and `HM_UBWC_DISPLAY=1` all remain off (`SWEET FB: present: ubwc 0`, `22-46 ms` GPU submits during Liquid Glass transitions).
2. **Stage caches fall back to volatile `/var/tmp/hakios-metal-cache`:**
   - `/var/local/hmetal` is `0755 root:wheel` and `/var/local/hmetal/cache` does not exist, so `backboardd` (uid `501`) fails `mkdir("/var/local/hmetal/cache", 01777)` and falls back to `/var/tmp/hakios-metal-cache`, losing all 600+ compiled stages on every reboot and preventing non-`backboardd` processes from seeding off `/var/local/hmetal/cache`.
3. **CA deep-framebuffer / XR10 defaults & `luma-boost` still depend on `m2shim.m`:**
   - Without `shim_ca_prefs()` and `HM_XR10=0`, CoreAnimation creates 64-bit `'b3a8'` / `RGBA16Float` intermediate targets instead of 32-bit `BGRA8` UBWC-eligible targets, and `luma-boost` relies on `m2shim`'s pointer-in-env `HM_LUMA_KNOB`.

## Goal

Extract a clean, standalone environment, cache, CA-preferences, and `luma-boost` loader (`HMPluginEnv`) directly inside `HakiosMetal.bundle` so `HakiosMetal` self-configures identically regardless of `sweetmtl` (`sweetmtl=3` direct or `m2shim`), back its parser and cache/precedence rules with host unit tests, deploy to `r27-55` with persistent `/var/local/hmetal/cache`, verify every knob and UBWC display scanout live on the phone, and merge with zero `pa27 state diff` drift.

## Steps

1. Design and implement `phone/hmetal/bench/plugin/hm_env_parse.h` (pure C, host-testable parser + cache/XR10/CA-pref helpers) and `phone/hmetal/bench/plugin/HMPluginEnv.m` (Objective-C `CFPreferences` / `NSArgumentDomain` CA prefs, `luma-boost` file + `CASetDebugOption(91)` watcher in `backboardd`, and two-tier APFS stage cache setup).
2. Call `hm_plugin_env_init(name)` once in `-[HakiosMetalDevice initWithAcceleratorPort:]` immediately after `hm_shown(name)` succeeds (before the first `hm_print()`), and wire direct `hm_plugin_luma_boost()` in `HMPluginEncoders.m` (retaining `HM_LUMA_KNOB` fallback compatibility).
3. Add comprehensive host unit tests (`phone/hmetal/bench/hm_env_test.c`, wired into `phone/hmetal/bench/build.sh`) covering process-scoped `env` rules (`KEY=V`, `*:KEY=V`, `NAME:KEY=V`), key allowlisting (`HM_*`, `HAKIOS_METAL_*`, `CA_*`), pre-existing CLI env precedence vs intra-file override ordering, `HM_XR10` / `HM_XR10_ALLOW`, and writable vs read-only seed stage-cache resolution.
4. Run all A620 `MESA=1` host test suites + `pa27 build hmetal-mesa`, create `/var/local/hmetal/cache` (`01777`) on the phone, deploy the new `HakiosMetal.bundle` + `hmbench`, restart `backboardd` / UI clients, and verify in `netlog` that `HM_UBWC_DISPLAY=1` (`SWEET MTL: ... compressed from now on`), `HM_RT_CACHE=32`, `HM_SPEC_ASYNC=1`, `HM_DEFER=1`, `HM_FETCH_LIGHT=1`, `HM_BARRIER_LIGHT=1`, CA prefs, and `/var/local/hmetal/cache` hits are all active with zero visual regressions or GPU faults.
5. Update `state/redfin.toml` (and `tools/agent/` if needed) to zero `pa27 state diff` drift, pass repo audits, merge `task/GPU-04` into `main`, record learnings, and close session `GPU-04`.

## Done when

- `HakiosMetal.bundle` loads `/var/local/hmetal/env`, configures persistent APFS stage caches (`/var/local/hmetal/cache` + per-user fallback + `HAKIOS_METAL_CACHE_SEED`), applies `HM_CA_*` / `HM_XR10` preferences, and watches `luma-boost` without `SweetMetal2.bundle` / `m2shim`.
- `hm_env_test`, `m2shim_test`, and all A620 `MESA=1` host tests (`upstream`, `transport`, `e2e`) pass with 0 failures.
- Live phone verification on `r27-55` (`sweetmtl=3`) confirms all `/var/local/hmetal/env` knobs take effect, UBWC display scanout activates (`kern.sweet_ubwc_disp=1`), `/var/local/hmetal/cache` populates and serves hits across restarts, UI renders cleanly, and 0 SMMU faults or GPU hangs occur.
- `pa27 state diff` reports no drift and all repo checks pass.

## Stop and report if

- Enabling one of the previously dormant `/var/local/hmetal/env` knobs (e.g., `HM_DEFER=1`, `HM_UBWC_DISPLAY=1`, `HM_FETCH_LIGHT=1`, or `HM_SPEC_ASYNC=1`) exposes an iOS 27-specific rendering artifact or GPU hang that needs a targeted fix or default adjustment.

## Result log
- 2026-12-15 23:22 GPU-04/mcp [r27-55 (B371D859)]: starting: read learnings hmetal L1-L7, display L1-L2, springboard L1, macho L1; created wt27/GPU-04; next: implement HMPluginEnv + hm_env_test and verify on r27-55
- 2026-12-15 23:44 GPU-04/mcp [r27-55 (B371D859)]: merged: task/GPU-04 (320d79f): standalone HMPluginEnv loader (/var/local/hmetal/env, /var/local/hmetal/cache 01777 + two-tier seed cache, CA prefs/HM_XR10, luma-boost) in HakiosMetal.bundle + hm_env_test; verified live on r27-55 (sweetmtl=3): all 3 scanout slots on RGBA UBWC (0 MDP UBWC errors), 0 sync render-thread specialisation stalls (HM_SPEC_ASYNC=1), 211/211 backboardd warm disk-cache hits in 164 ms, 0 GPU faults/resets; state diff: no drift (18 files, 1 bundles, 1 flags, 0 sysctls, 7 processes)
