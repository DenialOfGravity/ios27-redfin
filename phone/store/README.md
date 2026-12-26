# iOS 27.3 Apple Account & App Store Support (`USR-13`)

Zero Apple userland binaries are modified on disk. Everything runs through:

1. **`phone/store/sweet_mescal_shim.m`** (`sweet_mescal_shim.dylib`) — injected at `exec` time via
   `kern.sweet_exec_inject` into `AppStore`, `appstored`, `itunesstored`, `accountsd`, and `amsaccountsd`:
   - Mescal (`AMSMescal` / `SSVFairPlaySAPSession`) signing routed to `sapd` (`127.0.0.1:8099/sign`)
   - No-passcode `akpu`/`SecAccessControl` → `cku` keychain downgrade in `ACDKeychain*`
   - `AMSDevice.hardwarePlatform` (`t8030`), `AMSDevice.deviceGUID` (`021122334455`), `Configurator/2.21` UA,
     and `X-Set-Apple-Store-Front` / `X-Apple-Set-Storefront` (`,29`) normalization so `MZAuth` accepts `sapd`
     signatures and natively provisions Store Anisette (`adid` slot `-1` via `auth/v1/otp/1.5/finish`)
   - 24C69 `reversePushType = 2`, Private Access Token (PAT) 30s timeout bypass, gzipped `STDRDL` →
     `volumeStoreDownloadProduct` rewrite, and `STDQ` empty-`songList` follow-up
   - `AAAccountNotificationPlugin canSaveAccount:inStore:` override for `AppleAccount`, plus bidirectional
     `-[ACDServer accountStore:didSaveAccount:changeType:]` sync:
     - **Sign-in (`idms` Added/Modified):** promotes active authenticated `idms` → primary `AppleAccount`
       (`parentAccount = nil`) after a 3 s debounce
     - **Sign-out (`AppleAccount` or `idms` Deleted, `changeType == 3`):** triggers a 60 s anti-resurrection
       cooldown and removes the paired `idms`/`AppleAccount` + `AppleIDAuthentication` rows (plus any
       synthetic token-less `iTunesStore` stub)
2. **`sapd-ios` (`org.iosonpixel.sapd`)** — loopback Mescal (SAP v200) signing daemon on `127.0.0.1:8099`,
   launched via `sapd-wrap.c` (256 MB jetsam limit + `SAP_HARDWARE_ID_HEX=021122334455`).
3. **`appleid-construct`** — standalone fallback CLI for manual promote, `APPLEID_RESET=1` (cleans up
   `AppleAccount` + `idms` + `AppleIDAuthentication`), or `APPLEID_RESET_ALL=1` (also removes `iTunesStore`).

## Out-of-git staging (never commit Apple binaries or assets)

`sapd-ios.real` and its Apple CoreFP assets stay outside git (under `/var/local/sapd/` on the phone):

- `/var/local/sapd/sapd-ios` — built by `phone/store/build.sh` (`sapd-wrap.c`)
- `/var/local/sapd/sapd-ios.real` — re-tagged with `cpusubtype = 0x80000002` + `ldid -Cadhoc -S`
- `/var/local/sapd/sapd-home/Library/Caches/ipatool/sap/apple-assets-v2/` — CoreFP/CommerceKit assets
- `/var/local/lib/ios27-shims/sweet_mescal_shim.dylib` — built by `phone/store/build.sh`
- `/var/local/bin/appleid-construct` — built by `phone/store/build.sh`

## Runtime toggles (`/var/local/scratch/sapd/`)

All behaviors are independently disableable without rebuilding:

- `debug_log` — enable non-PII diagnostic logging to `/var/local/scratch/sapd/shim.log`
- `no_mescal`, `no_kc_downgrade`, `no_ua_fix`, `no_sf_fix`, `no_cansave`, `no_auto_promote`,
  `no_guid_override`, `no_revpush_fix`, `no_pat_fix`, `no_vol_rewrite`, `no_stdq_auto`
- `auth_ua`, `guid_override` — override User-Agent or 6-byte hex GUID
