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

## Plan

1. Done, see above. The owner's attempt comes after provisioning works; `oslogshow` reads the log back afterwards.
2. Fix only what fails, kernel first. Mescal belongs to the store: plain iCloud sign-in may not need it.
3. If store signing is needed: rebuild `sapd` and a shim with only the signing hooks, load it into `accountsd`.
4. Owner's test: sign in, still signed in after a restart, sign out.
