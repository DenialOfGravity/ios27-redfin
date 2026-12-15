# iOS 27.3 (`24C69`, `iPhone12,3`) Bring-Up Notes for Pixel 5 (`SM7250`)

## Target IPSW & Hardware Match

- **Device profile:** iPhone 11 Pro (`iPhone12,3` / `D421AP`, Apple A13 `t8030`, `Apple6` GPU)
- **IPSW:** `iPhone12,3,iPhone12,5_27.3_24C69_Restore.ipsw` (user-supplied, kept outside git)
  - OS rootfs: `141-81209-101.dmg.aea` (8.32 GB AEA → 9.0 GB APFS, 8.6 GB used)
  - SystemOS Cryptex: `141-81129-109.dmg.aea` (2.48 GB AEA → 6.0 GB APFS, 5.8 GB used)
  - AppOS Cryptex: `141-82350-110.dmg` (18 MB unencrypted)
  - Kernelcache: `Darwin Kernel Version 27.3.0 ... xnu-13432.62.1~10/RELEASE_ARM64_T8030`
  - DeviceTree: `DeviceTree.d421ap.im4p` (LZFSE `bvx2` → 232 KB ADT)
- **Why `iPhone12,3`:** Identical `1125x2436` (`375x812 @3x`) OLED notch geometry to our iOS 16 `iPhone10,3`
  spoof, 60 Hz (no ProMotion), no Dynamic Island, no Apple Intelligence, and oldest supported ISA (`ARMv8.4-A`)
  and Metal GPU family (`Apple6`) on iOS 27.3.

## Key Technical Requirements

1. **Non-PAC `arm64e` on SM7250 (Cortex-A76/A55, ARMv8.2-A):**
   - All iOS 27.3 binaries and the 81-subcache `dyld_shared_cache_arm64e` (7.55 GB / 6.30 GB without `.symbols`,
     4,815 images, VA `0x180000000..0x311850000`) are thin `arm64e` (`cpusubtype=0x80000002`).
   - Offline 1:1 rewriter (`tools/pacstrip/pacstrip.c`) rewrites trapping PAC instructions (`RETAA/RETAB`,
     `BRAA*/BRAB*`, `BLRAA*/BLRAB*`, register `PAC*/AUT*/XPAC*`, `PACGA`, `LDRAA/LDRAB`) plus `LDAPUR`/`LDAPR`
     (Cortex-A76 lacks `FEAT_LRCPC`, so rewrite to ARMv8.0 `LDAR*`) across Mach-Os, DSC images, flag-8
     `TEXT_STUBS`, and flag-less `__TEXT,text_env` sections, then recomputes CodeDirectory SHA-256 page hashes.
   - `tools/pacstrip/fips26.py` updates `corecrypto`'s stored FIPS POST HMAC in the rewritten DSC (or `launchd`
     `Boot.fips -N`) so `/usr/libexec/cc_fips_test` passes.
   - `osfmk/arm64/sleh.c` retains a small EL0 trap-and-emulate handler for runtime JSC JIT PAC instructions and
     unrewritten LRCPC2 offsets.

2. **`xnu-12377.121.6` → iOS 27.3 Kernel Bridge:**
   - `SHARED_REGION_SIZE_ARM64 = 0x200000000ULL` (8 GiB) + `max_slide` clamping.
   - Non-signing `arm64e` fixup application in `vm_shared_region.c` (Slide Info v5) and dyld pager.
   - 256-byte `_posix_spawnattr` tail remap (`kern_exec.c`) so `throttle_timeout` does not alias `kqworkloop_hard_limit`.
   - 24 MHz timebase virtualization over Qualcomm's 19.2 MHz generic timer (`5/4` counter read, `4/5` timer write,
     `USER_TIMEBASE_NONE`, EL0 `CNTVCT`/`CNTFRQ` trap emulation) for iOS 27 CoreAudio.
   - Extra syscalls/VFS/Mach: `dup3`, `aio_readv`/`aio_writev` (`ENOTSUP`), `security.mac.lockdown_mode_state_public`,
     `ATTR_CMN_FULLPATH` valid on all volumes, `libxpc` sandbox filter "nothing to check", `exclaves-enabled=0`.

3. **Graphics (`HakiosMetal` + Liquid Glass):**
   - `QuartzCore.framework/default.metallib` is an 8.71 MB Mach-O FAT (`0xcafebabe`) containing an AIR 2.9 slice
     (`CPU 0x01000017`). Unwrap the FAT slice, keep `HakiosMetal` on Mesa 25.0.7 with synced MIT AIR 2.9 frontend
     (matching HakiOS production `graphics/arcturus`; Mesa 26.2.5 was an abandoned Gallium prototype), and do not
     advertise `MTLGPUFamilyApple4+` tile shading so CoreAnimation uses render-pass blurs instead of `air.imageblock`.

4. **IOKit & Daemon Updates:**
   - `SweetFramebuffer`: `SwapEnd` struct `0x830` (`+0x88` shift on iOS 27.3 `24C69`, vs `+0x48` on Darwin 26 `0x6e0`).
   - `SweetSurface`: state page `+0x18` use-count atomics (`u32[2]`).
   - `SweetACM` / `SweetKeyStore`: AES-256-GCM / HKDF-SHA256 unwrap for `ACMEncryptDataEx` mode 2.
   - `redwood_apple80211`: 5528 B scan / 656 B assoc (`u32` auth pair) / 540 B `ASSOC_DONE`.
   - `mediaserverd` is split into `audiomxd`, `cameracaptured`, `mediaplaybackd`, `applecamerad`.
   - On HFS+ root, move `/private/var/staged_system_apps/*.app` into `/Applications` (or use in-kernel APFS for `/private/var`).
