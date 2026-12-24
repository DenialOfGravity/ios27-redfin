# USR-13: Apple sign-in on iOS 27.3 (port of the iOS 16 recipe)

| | |
|---|---|
| State | todo |
| Owner | unassigned |
| Branch | `task/USR-13` (worktree `~/wt27/USR-13`) |
| Priority | tier 1 of 4 |
| Value / complexity | 5/5 (iCloud, and the App Store afterwards) / 4/5 |
| Phone use | medium: daemon restarts, one or two boots |
| Owner needed | yes: types the Apple ID, password and code on the phone themselves |
| Depends on | FS-07 (space) |
| Related | FS-07, SYS-05 |
| Learnings | `userland`, `macho`, `launchd` |
| Visual check | no |
| Kernel changes | only if a daemon needs something the kernel should present |

## Scope and permission

- The owner allowed changes to iOS userland for Apple sign-in and the App Store (chat, 2026-12-24): "yes, you can exception the
  kernel only rule for the sign in and app store". Keep them few, list each in the checkpoint with its undo.
- The owner has a spare Apple ID for the tests. They type it on the phone; it never goes into chat, logs, tasks or git.
- Not in scope: decrypting store apps (FairPlay). The App Store itself is a later task.

## What iOS 16 did

`accountsd` and `appstored` started through small wrappers that insert `libmescal.dylib`. It replaces the store's request
signing (Mescal), which needs hardware we do not have, by a call to a local service, `sapd`, on 127.0.0.1:8099. It also
stores keychain items with a weaker accessibility class on a phone without a passcode. Source: `phone/store/` of the public
`ios-redfin` repository. The installed files are in `$P/ios16/signin`, copied with `pa27 twrp-hfs`; they contain Apple
code, never commit them.

## Known for iOS 27.3

- All 14 private methods the shim replaces in AppleMediaServices, StoreServices and AccountsDaemon exist in 24C69 with the same
  selectors (`ipsw class-dump` of the iPhone12,3 cache). Checked by name only: argument types and behaviour are not checked.
- `ACAccount ams_setStorefront:` and the two NSHTTPURLResponse hooks were not checked.
- `accountsd` is a thin launcher, the work is in AccountsDaemon (`userland` L22). `akd` does the Apple ID handshake and was
  idle without FairPlay lookups (`userland` L29); whether it can complete a sign-in here is unknown.
- The owner tried to sign in on iOS 27 before without success (chat, 2026-12-24); no log or error of an attempt was kept.
- KRN-13 looked at `akd`/`accountsd` only while idle and built kernel stand-ins (keystore assertions). Its `re/akd`,
  `re/accountsd` and `re/authkit` write-ups are no longer on the PC. Its limit applies here too: do not forge Apple server
  attestation or anisette data; the phone's own `akd` has to produce it. On iOS 16 it did: the installed wrappers only
  insert `libmescal.dylib` into `accountsd` and `appstored`, and the `akd` wrapper was withdrawn (`akd_wrap.st-reverted`).
- Each boot logs `accountsd` privilege 1002 and `identityservicesd` 12010/12011 denied by our sandbox stand-in. Whether that
  matters for sign-in is not known.
- iOS 27 processes do not load plain arm64 libraries: rebuild the shim, do not reuse the iOS 16 file (`macho` L1).

## First failure found (2026-12-24, r27-fs07-1, nothing changed, nobody signed in)

`akd` provisions anisette through `adid` by itself after each boot. The server answers both requests with 200, then
`ADIProvisioningEnd` returns -43004. No sign-in can work before this does. Log: `$P/usr13/baseline-1224-2017.txt`.

Ideas, cheapest first, none tested:
1. `adid` asks MobileGestalt for `UniqueDeviceID` and a second key (`nFRqKto/RuQAV1P+0/qkBA`); `akd` sends the device ID to the
   server. Do both processes get the same, well-formed value (chip ID and ECID come from our synthetic device tree)?
2. What else differs from iOS 16, which used the same kind of synthetic device tree: list the ADI files on the iOS 16
   partition to see whether it was provisioned there at all (names only, `pa27 twrp-hfs list`).
3. The end response itself: does the server send an error inside a 200 because the request had no BAA certificate?

## How iOS 16 did it (from its own files, 2026-12-24)

- `tools/mkadt.py` gave iOS 16 the same synthetic ECID as iOS 27 gets, so the chip ID alone does not explain -43004.
- The startup list had an extra job, `com.apple.redfin.appleidd` = `/var/local/appleid-construct` (88 KB). By the iOS 16 notes
  it writes the primary Apple account into the accounts database itself (`ios16/siri` L11). `accountsd_wrap` inserts
  `fix_cansave.dylib` (AAAccountNotificationPlugin canSaveAccount: -> yes) and `libmescal.dylib`. `ipatool` was on the phone.
  Corrected after reading the binary's strings (2026-12-24): it does nothing until a real sign-in has left an
  `com.apple.account.idms` account with an altDSID ("not signed in (no IDMS account) -> nothing to do"), then creates or
  re-wires the type-20 `com.apple.account.AppleAccount` as primary. So on iOS 16 the Apple ID handshake itself worked,
  anisette included; the helper only finished the account records. Copy in `$P/ios16/backup-method` (private, not in git).
- Wrappers for `akd` (stub push token) and `apsd` (client identity from the keychain) existed and were withdrawn.
- Its kernel had a private FairPlay add-on (`kern.sweet_fairplay`, `ios16/stability` L11), not in the public repository. `adid`
  on iOS 27 is entitled to open `com_apple_driver_FairPlayIOKitUserClient` and imports IOServiceOpen and
  IOConnectCallStructMethod. Whether it tries to, and whether that is what -43004 means, is not known.
- Still only on the iOS 16 partition: `/private/var/local/appleid-construct`, `apsd_wrap.st-reverted`, `apsd.log`; perhaps the
  iOS 16 kernel in the other boot slot. Next TWRP visit. Check for tokens and account data before opening or quoting them.

## Plan

1. Done, see above. The owner's attempt comes after provisioning works; `oslogshow` reads the log back afterwards.
2. Fix only what fails, kernel first. Mescal belongs to the store: plain iCloud sign-in may not need it.
3. If store signing is needed: rebuild `sapd` and a shim with only the signing hooks, load it into `accountsd`.
4. Owner's test: sign in, still signed in after a restart, sign out.

## Result log
- 2026-12-24 20:47 USR-13/claude [r27-usr13-1 (822D6C0B)]: Learnings read: userland L22 L29 L56, macho L1. RAM-booted r27-usr13-1 (822D6C0B, verified): kern.sweet_iotrace shows adid looking for com_apple_driver_FairPlayIOKit at start and getting nothing; no other kernel request of adid fails. Server answers 503 now (rate limit): no more forced retries tonight. No userland change. Also seen: SecKeyCreateRandomKey fails because SweetKeyStore answers 0xe00002c7 to SEP key creation (akd BAA, identityservicesd). next: on the PC, which selectors adid calls on that driver and what it does without it; TWRP: appleid-construct and the iOS 16 kernel
- 2026-12-24 21:09 USR-13/claude [r27-fs07-1 (6580E14A)]: TWRP visit (read-only, GPU-46 agreed): copied the iOS 16 appleid-construct, apsd_wrap and apsd.log to $P/ios16/backup-method. appleid-construct only finishes account records after a real sign-in, so on iOS 16 the anisette step worked. Phone back on r27-fs07-1. next: on the PC, what adid asks of the FairPlay driver; plan the kernel side with the owner
- 2026-12-24 22:22 USR-13/claude [r27-fs07-1 (6580E14A)]: PC-side static analysis of adid (no phone touched, GPU-46's r27-fs07-1 left running). Confirmed the ADI provisioning engine is purpose-obfuscated (control-flow flattening + encrypted constants, ~8k computed branches); -43004 is produced through the obfuscated dispatch. adid opens both FairPlay user clients but skips the connect calls when the service is absent (matches L57). Recorded userland L59. The normal sign-in path dead-ends at Apple device-attestation that this hardware cannot genuinely produce; iOS 16 crossed that with its private kernel FairPlay add-on. Next: owner decision on whether to pursue the FairPlay-ABI capture route (register a bare IOService stub to log adid's selectors) knowing it leads to attestation that I won't forge. Did not reboot/trigger akd (503 risk, no new info to gain).
- 2026-12-24 23:27 USR-13/claude [r27-fs07-1 (6580E14A)]: Built the observation stub out-of-git via a new private overlay ($P/private/usr13-fairplay/series/900-sweet-fairplay-stub.patch; secret-scan bars SweetFairPlay from git, so it never enters git). Built+RAM-booted r27-usr13-2/3 (lease held, GPU-46 agreed, recovered to r27-fs07-1 each time, no GPU-46 files touched). RESULT: a built-in class named com_apple_driver_FairPlayIOKit panics the kernel at very early boot (no capturable log); renamed SweetFPStub boots+registers fine (r27-usr13-3). Since adid matches FairPlay by IOProviderClass, the stub needs that exact (panicking) name to be observed - clean stub can't both boot and be observed. Recorded kernel learning. Phone back on r27-fs07-1 (6580E14A, verified), lease released, netlog stopped. Worktree task/USR-13 left dirty with my uncommitted stub edits (git restore blocked by guard; harmless, won't commit - overlay is the source of truth). Next: owner decision - the normal sign-in path still dead-ends at FairPlay attestation (forgery) regardless; whether to dig further into the panic mechanism is open.
