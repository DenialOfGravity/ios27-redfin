#!/usr/bin/env python3
"""gen-launchd-plist.py: the Pixel 5 iOS 27.3 (24C69) /System/Library/xpc/launchd.plist, from the stock one.

    gen-launchd-plist.py STOCK_PLIST OUT [--expect SHA256]
    gen-launchd-plist.py --add-mesa DEPLOYED_PLIST MESA_JOB OUT

STOCK_PLIST is the IPSW's untouched /System/Library/xpc/launchd.plist (24C69 system volume, kept outside git,
e.g. apfs-fuse ~/redfin27-work/sys-os.dmg ~/redfin27-work/mnt-sys -> mnt-sys/root/System/Library/xpc/launchd.plist).
OUT gets every bring-up edit below, written as plistlib's binary plist (sorted keys), which is byte-identical to
what tools/mkios27root-wsl.sh step 11 and the later live edits produced (plistlib binary round trips exactly).
--expect: exit 1 unless OUT's sha256 is SHA256 (a regression check against the deployed file).

Edits, in the order they were made on the phone:
  1. mkios27root-wsl.sh step 11: _PanicOnCrash -> _PanicOnCrasX, _Conclave and _LimitLoadToDeviceTree stripped,
     fairplayd.H2 / cameracaptured / ScreenTimeAgent / syncdefaultsd / osanalytics* dropped,
     backboardd + SpringBoard environment, libEDR.Notification Mach service removed, com.sweet.dropbear added.
  2. USR-04 (docs/learnings/userland.md L1): watchdogd, wifip2pd, spaceattributiond, SepUpdateTimer, prngseedd,
     securityresearchdeviceinit dropped (no hardware watchdog / Wi-Fi P2P / SEP), CommCenter-noncellular dropped
     (the cellular CommCenter job is the one SYS-01 runs).
  3. USR-03/USR-04 shims (phone/ios27-shims) as DYLD_INSERT_LIBRARIES: SpringBoard (backlight + cb_barrier),
     mobileactivationd (mad), PosterBoard (poster). iOS 27 launchd strips DYLD_* (learnings shims L1): these entries
     are kept for parity only; kern.sweet_exec_inject is what loads the shims.
  4. SYS-01 Bluetooth: bluetoothd BT_HCI_TRANSPORT, BlueTool -> /var/local/bin/bluetool (phone/bt).
  5. PWR-02 idle heat: com.apple.lskdd (SEP-backed FairPlay LSKD, 36,868 pacstrip PAC insns -> SIGSEGV rc=139
     every 1.06 s with ThrottleInterval=0, 24k+ spawns/7.75 h) dropped.
  6. PWR-25: com.apple.PerfPowerServices (dropped by step 11 until then) and com.apple.powerlogHelperd (dropped by
     PWR-02 because it respawned without the other's database) are in again: Settings > Battery's usage card needs them.
  7. USR-13: com.apple.fairplayd.H2 kept (gated on PathState /private/var/local/fw/fairplay27.bin) and
     org.iosonpixel.sapd added (gated on PathState /var/local/sapd/sapd-ios.real) so unconfigured roots stay idle.
  8. STR-01: org.iosonpixel.sweetfpw added (phone/store/sweetfpcd auto-decrypts FairPlay App Store
     installs under /var/containers/Bundle/Application; exits 2 until /var/local/lib/sweetfp/cred.bin exists,
     KeepAlive retries). Deployed live to /var/local/dsc-alt/launchd.plist (the sweetdsc=6 root launchd reads).

--add-mesa (SYS-05, only for boot-arg sweetdsc=1, /var/local/dsc-alt/launchd.plist): the deployed plist plus the job
com.apple.biometrickitd.mesa of a Touch ID device's 24C69 (iPhone19,4 or iPhone14,6), _LimitLoadToDeviceTree stripped,
minus com.apple.biometrickitd.pearl: with libBKDM1 in the cache that second biometrickitd drives the sensor too.
"""
import hashlib
import plistlib
import sys

SHIMS = '/var/local/lib/ios27-shims'
STEP11_DROP_LABELS = {
    'com.apple.cameracaptured',
    'com.apple.ScreenTimeAgent', 'com.apple.syncdefaultsd',
}
STEP11_DROP_PREFIXES = ('com.apple.osanalytics',)
USR04_DROP_LABELS = {
    'com.apple.watchdogd', 'com.apple.wifip2pd', 'com.apple.spaceattributiond', 'com.apple.SepUpdateTimer',
    'com.apple.prngseedd', 'com.apple.securityresearchdeviceinit',
}
PWR02_DROP_LABELS = {
    'com.apple.lskdd',
}
USR04_DROP_KEYS = {'/System/Library/LaunchDaemons/com.apple.CommCenter-noncellular.plist'}
DROPBEAR_KEY = '/System/Library/LaunchDaemons/com.sweet.dropbear.plist'
SAPD_KEY = '/System/Library/LaunchDaemons/org.iosonpixel.sapd.plist'
SWEETFPW_KEY = '/System/Library/LaunchDaemons/org.iosonpixel.sweetfpw.plist'
PEARL_KEY = '/System/Library/LaunchDaemons/com.apple.biometrickitd.pearl.plist'
MESA_KEY = '/System/Library/LaunchDaemons/com.apple.biometrickitd.mesa.plist'
DROPBEAR_JOB = {
    'Label': 'com.sweet.dropbear',
    # '-F' twice is what the deployed job has (harmless: foreground); kept so the sha matches
    'ProgramArguments': ['/var/local/bin/dropbear', '-R', '-F', '-F', '-p', '22',
                         '-r', '/var/local/etc/dropbear/dropbear_ed25519_host_key'],
    'RunAtLoad': True,
    'KeepAlive': True,
    'POSIXSpawnType': 'Interactive',
    'StandardOutPath': '/var/local/dropbear.out',
    'StandardErrorPath': '/var/local/dropbear.out',
}
SAPD_JOB = {
    'Label': 'org.iosonpixel.sapd',
    'ProgramArguments': ['/var/local/sapd/sapd-ios', 'serve'],
    'EnvironmentVariables': {
        'SAPD_HOME': '/var/local/sapd/sapd-home',
        'SAP_HARDWARE_ID_HEX': '021122334455',
    },
    'RunAtLoad': True,
    'KeepAlive': {'SuccessfulExit': False},
    'ThrottleInterval': 10,
    'POSIXSpawnType': 'Adaptive',
    'UserName': 'root',
    'StandardOutPath': '/var/local/sapd/sapd.log',
    'StandardErrorPath': '/var/local/sapd/sapd.log',
}
# STR-01: auto-decrypt FairPlay App Store installs (phone/store/sweetfpcd).
# Exits 2 while /var/local/lib/sweetfp/cred.bin is absent, so KeepAlive retries
# until the owner's key is deployed; RunAtLoad + SuccessfulExit:false mirrors
# sapd (iOS 27.3 launchd ignores KeepAlive.PathState without RunAtLoad).
SWEETFPW_JOB = {
    'Label': 'org.iosonpixel.sweetfpw',
    'ProgramArguments': ['/var/local/bin/sweetfpcd'],
    'EnvironmentVariables': {
        'SFPD_CRED': '/var/local/lib/sweetfp/cred.bin',
        'SFPD_ROOT': '/var/containers/Bundle/Application',
        'SFPD_INTERVAL': '5',
    },
    'RunAtLoad': True,
    'KeepAlive': {'SuccessfulExit': False},
    'ThrottleInterval': 10,
    'POSIXSpawnType': 'Adaptive',
    'UserName': 'root',
    'StandardOutPath': '/var/local/sweetfpw.log',
    'StandardErrorPath': '/var/local/sweetfpw.log',
}
BT_HCI_TRANSPORT = 'H4BC:POSIX:com.apple.uart.bluetooth,3000000'


def jobs_of(d):
    return [d[s] for s in ('LaunchDaemons', 'LaunchAgents', 'LaunchAngels') if isinstance(d.get(s), dict)]


def generate(d):
    counts = {}
    secs = jobs_of(d)
    # 1. mkios27root-wsl.sh step 11
    for sec in secs:
        for j in sec.values():
            if not isinstance(j, dict):
                continue
            if '_PanicOnCrash' in j:
                j['_PanicOnCrasX'] = j.pop('_PanicOnCrash')
                counts['panic'] = counts.get('panic', 0) + 1
            for k in ('_Conclave', '_LimitLoadToDeviceTree'):
                if k in j:
                    del j[k]
                    counts[k] = counts.get(k, 0) + 1
    # 1 + 2 + 5: dropped jobs
    for sec in secs:
        gone = [k for k, j in sec.items() if isinstance(j, dict) and (
            j.get('Label') in STEP11_DROP_LABELS | USR04_DROP_LABELS | PWR02_DROP_LABELS or k in USR04_DROP_KEYS or
            any((j.get('Label') or '').startswith(p) for p in STEP11_DROP_PREFIXES))]
        for k in gone:
            del sec[k]
        counts['dropped'] = counts.get('dropped', 0) + len(gone)
    for sec in secs:
        for j in sec.values():
            if not isinstance(j, dict):
                continue
            label = j.get('Label')
            env = None
            if label == 'com.apple.backboardd':
                env = j.setdefault('EnvironmentVariables', {})
                env.update(MallocDeferredReclaim='1', MallocLargeCache='1', CA_DISABLE_SECURE_INDICATOR='1')
                ms = j.get('MachServices')
                if isinstance(ms, dict):
                    ms.pop('com.apple.libEDR.Notification', None)
            elif label == 'com.apple.SpringBoard':
                env = j.setdefault('EnvironmentVariables', {})
                env.update(CA_DISABLE_SECURE_INDICATOR='1',
                           DYLD_INSERT_LIBRARIES=f'{SHIMS}/sweet_backlight_shim.dylib:{SHIMS}/sweet_cb_barrier.dylib')
            elif label == 'com.apple.mobileactivationd':
                j.setdefault('EnvironmentVariables', {})['DYLD_INSERT_LIBRARIES'] = f'{SHIMS}/sweet_mad_shim.dylib'
            elif label == 'com.apple.PosterBoard':
                j.setdefault('EnvironmentVariables', {})['DYLD_INSERT_LIBRARIES'] = f'{SHIMS}/sweet_poster_shim.dylib'
            elif label == 'com.apple.bluetoothd':
                j.setdefault('EnvironmentVariables', {})['BT_HCI_TRANSPORT'] = BT_HCI_TRANSPORT
            elif label == 'com.apple.BlueTool':
                args = j.get('ProgramArguments') or []
                if args and args[0] == '/usr/sbin/BlueTool':
                    j['ProgramArguments'] = ['/var/local/bin/bluetool'] + args[1:]
            elif label == 'com.apple.fairplayd.H2':
                j['KeepAlive'] = {'PathState': {'/private/var/local/fw/fairplay27.bin': True}}
    d['LaunchDaemons'][DROPBEAR_KEY] = dict(DROPBEAR_JOB)
    d['LaunchDaemons'][SAPD_KEY] = dict(SAPD_JOB)
    d['LaunchDaemons'][SWEETFPW_KEY] = dict(SWEETFPW_JOB)
    return counts


def add_mesa(deployed, mesa, out):
    with open(deployed, 'rb') as f:
        d = plistlib.load(f)
    with open(mesa, 'rb') as f:
        job = plistlib.load(f)
    job.pop('_LimitLoadToDeviceTree', None)
    if job.get('Label') != 'com.apple.biometrickitd.mesa':
        sys.exit(f'gen-launchd-plist: {mesa} is not the com.apple.biometrickitd.mesa job')
    d['LaunchDaemons'][MESA_KEY] = job
    d['LaunchDaemons'].pop(PEARL_KEY, None)
    data = plistlib.dumps(d, fmt=plistlib.FMT_BINARY)
    with open(out, 'wb') as f:
        f.write(data)
    print(f'launchd.plist: + {MESA_KEY} -> {out} sha256 {hashlib.sha256(data).hexdigest()}')


def main():
    a = sys.argv[1:]
    if len(a) == 4 and a[0] == '--add-mesa':
        return add_mesa(*a[1:])
    expect = None
    if '--expect' in a:
        i = a.index('--expect')
        expect = a[i + 1]
        del a[i:i + 2]
    if len(a) != 2:
        sys.exit(__doc__)
    with open(a[0], 'rb') as f:
        d = plistlib.load(f)
    counts = generate(d)
    data = plistlib.dumps(d, fmt=plistlib.FMT_BINARY)
    with open(a[1], 'wb') as f:
        f.write(data)
    sha = hashlib.sha256(data).hexdigest()
    print(f'launchd.plist: {counts} -> {a[1]} sha256 {sha}')
    if expect and sha != expect:
        print(f'gen-launchd-plist: sha256 {sha} != expected {expect}', file=sys.stderr)
        sys.exit(1)


if __name__ == '__main__':
    main()
