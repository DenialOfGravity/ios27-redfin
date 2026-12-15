#!/usr/bin/env python3
"""Generate a portable USR-02 live-patch bundle (or apply directly) for an iOS 27.3 (24C69) rootfs.

Applies all vetted Darwin 27 userland/daemon fixes onto an already-installed Pixel 5 rootfs
without rebuilding the 30 GiB HFS+ image:
  - /System/Library/xpc/launchd.plist edits (CA_DISABLE_SECURE_INDICATOR=1, strip _Conclave /
    _LimitLoadToDeviceTree, remove com.apple.libEDR.Notification from backboardd, drop
    ScreenTimeAgent / syncdefaultsd / osanalytics*, keep bluetoothd, optional DYLD_INSERT_LIBRARIES
    for compiled arm64 shims).
  - 24C69 build-stamped & bring-up plists (com.apple.migration.plist,
    com.apple.imdsmsrecordstore.plist + ByHost, MobileTimerFlags.plist, com.apple.purplebuddy.plist
    SetupState/SetupLastExit, com.apple.frontboard.plist & com.apple.backboardd.plist watchdogs).
  - Missing /private/var skeleton directories & timezone symlinks.
  - Optional arm64 iOS ObjC runtime shims from phone/ios27-shims/out/ -> /var/local/lib/ios27-shims/.

Typical live workflow (via pa27, without touching the 30 GiB rootfs image):
  1. Pull /System/Library/xpc/launchd.plist from the phone to a local file.
  2. Run:
       python3 tools/ios27root/gen-usr02-patch.py \\
           --launchd-plist /tmp/launchd.plist \\
           --enable-shims \\
           --out /tmp/usr02-live-patch.tar.gz
  3. Push /tmp/usr02-live-patch.tar.gz to /tmp on the phone via pa27, extract, and run:
       sh /tmp/usr02-live-patch/apply-usr02.sh /
"""

import argparse
import datetime
import io
import os
import plistlib
import shutil
import stat
import sys
import tarfile
import tempfile

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
REPO_ROOT = os.path.abspath(os.path.join(SCRIPT_DIR, '..', '..'))
DEFAULT_SHIMS_DIR = os.path.join(REPO_ROOT, 'phone', 'ios27-shims', 'out')
SHIM_INSTALL_DIR = '/var/local/lib/ios27-shims'

SHIM_NAMES = (
    'sweet_backlight_shim.dylib',
    'sweet_poster_shim.dylib',
    'sweet_cb_barrier.dylib',
    'sweet_mad_shim.dylib',
)

DROP_LABELS = {
    'com.apple.fairplayd.H2',
    'com.apple.cameracaptured',
    'com.apple.PerfPowerServices',
    'com.apple.CommCenter',
    'com.apple.bluetoothd',  # temp until Phase 4 BT bring-up (prevents CoreBluetooth XPC hang in SpringBoard/chronod)
    'com.apple.wifip2pd',    # temp until Phase 4 Wi-Fi bring-up (crashes every 10s without Wi-Fi interface)
    'com.apple.watchdogd',   # no Apple hardware watchdog kext; exits in a 10s KeepAlive loop
    'com.apple.spaceattributiond',       # APFS space-attribution telemetry daemon; crashes every 10s
    'com.apple.SepUpdateTimer',          # no Apple SEP hardware on Pixel 5
    'com.apple.prngseedd',               # seputil reseed daemon; no Apple SEP hardware on Pixel 5
    'com.apple.securityresearchdeviceinit',  # Apple SRD-only daemon; exits in a 10s KeepAlive loop
    'com.apple.ScreenTimeAgent',
    'com.apple.syncdefaultsd',
}

DROP_PREFIXES = (
    'com.apple.osanalytics',
)


def append_dyld_insert(job, dylib_path):
    env = job.setdefault('EnvironmentVariables', {})
    cur = env.get('DYLD_INSERT_LIBRARIES', '')
    parts = [p for p in cur.split(':') if p]
    if dylib_path not in parts:
        parts.append(dylib_path)
    env['DYLD_INSERT_LIBRARIES'] = ':'.join(parts)


def patch_launchd_dict(doc, enable_shims=False, available_shims=None, cb_barrier_labels=None):
    """Apply USR-02 mutations to a parsed launchd.plist dictionary in-place."""
    if available_shims is None:
        available_shims = set(SHIM_NAMES)
    if cb_barrier_labels is None:
        cb_barrier_labels = {'com.apple.SpringBoard'}

    stats = {
        'panic_renamed': 0,
        'conclave_stripped': 0,
        'dt_stripped': 0,
        'edr_removed': 0,
        'jobs_dropped': 0,
        'shims_wired': [],
    }

    job_sections = []
    for section in ('LaunchDaemons', 'LaunchAgents', 'LaunchAngels'):
        sec = doc.get(section)
        if isinstance(sec, dict):
            job_sections.append((section, sec))

    if not job_sections:
        raise ValueError('launchd.plist has no LaunchDaemons/LaunchAgents/LaunchAngels dict')

    shim_map = {}
    if enable_shims:
        if 'sweet_backlight_shim.dylib' in available_shims:
            shim_map.setdefault('com.apple.SpringBoard', []).append(
                f'{SHIM_INSTALL_DIR}/sweet_backlight_shim.dylib'
            )
        if 'sweet_poster_shim.dylib' in available_shims:
            shim_map.setdefault('com.apple.PosterBoard', []).append(
                f'{SHIM_INSTALL_DIR}/sweet_poster_shim.dylib'
            )
        if 'sweet_mad_shim.dylib' in available_shims:
            shim_map.setdefault('com.apple.mobileactivationd', []).append(
                f'{SHIM_INSTALL_DIR}/sweet_mad_shim.dylib'
            )
        if 'sweet_cb_barrier.dylib' in available_shims:
            for lbl in sorted(cb_barrier_labels):
                shim_map.setdefault(lbl, []).append(
                    f'{SHIM_INSTALL_DIR}/sweet_cb_barrier.dylib'
                )

    for _sec_name, jobs in job_sections:
        to_drop = []
        for key, job in jobs.items():
            if not isinstance(job, dict):
                continue
            label = job.get('Label') or ''
            if label in DROP_LABELS or any(label.startswith(pfx) for pfx in DROP_PREFIXES):
                to_drop.append(key)
                continue

            if '_PanicOnCrash' in job:
                job['_PanicOnCrasX'] = job.pop('_PanicOnCrash')
                stats['panic_renamed'] += 1
            if '_Conclave' in job:
                del job['_Conclave']
                stats['conclave_stripped'] += 1
            if '_LimitLoadToDeviceTree' in job:
                del job['_LimitLoadToDeviceTree']
                stats['dt_stripped'] += 1

            if label == 'com.apple.backboardd':
                job.setdefault('EnvironmentVariables', {}).update(
                    MallocDeferredReclaim='1',
                    MallocLargeCache='1',
                    CA_DISABLE_SECURE_INDICATOR='1',
                )
                ms = job.get('MachServices')
                if isinstance(ms, dict) and 'com.apple.libEDR.Notification' in ms:
                    del ms['com.apple.libEDR.Notification']
                    stats['edr_removed'] += 1
                if 'com.apple.libEDR.Notification' in job:
                    del job['com.apple.libEDR.Notification']
                    stats['edr_removed'] += 1
            elif label == 'com.apple.SpringBoard':
                job.setdefault('EnvironmentVariables', {}).update(
                    CA_DISABLE_SECURE_INDICATOR='1',
                )

            if label in shim_map:
                for dylib_path in shim_map[label]:
                    append_dyld_insert(job, dylib_path)
                    stats['shims_wired'].append(f'{label} <- {os.path.basename(dylib_path)}')

        for key in to_drop:
            del jobs[key]
            stats['jobs_dropped'] += 1

    return stats


def build_plist_payloads(build_ver, purplebuddy_base=None, backboardd_base=None):
    """Return list of (rel_path, bytes, uid, gid, mode) for all 24C69 seeded plists."""
    pb_dict = {}
    if purplebuddy_base and os.path.isfile(purplebuddy_base):
        with open(purplebuddy_base, 'rb') as f:
            pb_dict = plistlib.load(f)
    pb_dict.update({
        'SetupDone': True,
        'SetupFinishedAllSteps': True,
        'SetupVersion': pb_dict.get('SetupVersion', 99),
        'ForceNoBuddy': True,
        'SetupState': 'SetupUsingAssistant',
        'SetupLastExit': datetime.datetime(2026, 10, 1),
    })

    bb_dict = {
        'CAEnableDeepFramebuffer': False,
        'CAEnableFramebufferCompression': False,
        'CAEnableIOSurfaceCompression': False,
    }
    if backboardd_base and os.path.isfile(backboardd_base):
        with open(backboardd_base, 'rb') as f:
            bb_dict.update(plistlib.load(f))
    bb_dict.update({
        'BKNoWatchdogs': True,
        'FBDisableWatchdog': True,
    })

    fb_dict = {
        'FBDisableWatchdog': True,
        'BKNoWatchdogs': True,
    }

    mig_dict = {
        'LastSystemVersion': build_ver,
        'DMLastMigrationResults': {
            'success': True,
            'buildVersion': build_ver,
        },
    }

    imd_dict = {
        'kIMDPersistenceLastBuild': build_ver,
    }

    mt_flags = {
        'core_data': {'Enabled': True},
    }

    return [
        (
            'private/var/mobile/Library/Preferences/com.apple.migration.plist',
            plistlib.dumps(mig_dict, fmt=plistlib.FMT_BINARY),
            501, 501, 0o600,
        ),
        (
            'private/var/mobile/Library/Preferences/com.apple.imdsmsrecordstore.plist',
            plistlib.dumps(imd_dict, fmt=plistlib.FMT_BINARY),
            501, 501, 0o600,
        ),
        (
            'private/var/mobile/Library/Preferences/ByHost/com.apple.imdsmsrecordstore..plist',
            plistlib.dumps(imd_dict, fmt=plistlib.FMT_BINARY),
            501, 501, 0o600,
        ),
        (
            'private/var/preferences/FeatureFlags/Domain/MobileTimerFlags.plist',
            plistlib.dumps(mt_flags, fmt=plistlib.FMT_XML),
            0, 0, 0o644,
        ),
        (
            'private/var/mobile/Library/Preferences/com.apple.purplebuddy.plist',
            plistlib.dumps(pb_dict, fmt=plistlib.FMT_BINARY),
            501, 501, 0o600,
        ),
        (
            'private/var/mobile/Library/Preferences/com.apple.frontboard.plist',
            plistlib.dumps(fb_dict, fmt=plistlib.FMT_BINARY),
            501, 501, 0o644,
        ),
        (
            'private/var/mobile/Library/Preferences/com.apple.backboardd.plist',
            plistlib.dumps(bb_dict, fmt=plistlib.FMT_BINARY),
            501, 501, 0o644,
        ),
    ]


SKELETON_DIRS = (
    ('private/var/mobile/Library/CoreDuet', 501, 501, 0o755),
    ('private/var/mobile/Library/CoreDuet/Knowledge', 501, 501, 0o755),
    ('private/var/mobile/Library/Preferences/ByHost', 501, 501, 0o755),
    ('private/var/root/Library/Preferences/ByHost', 0, 0, 0o755),
    ('private/var/mobile/tmp', 501, 501, 0o700),
    ('private/var/db/hakios-metal-cache', 0, 0, 0o1777),
    ('private/var/db/timezone', 0, 0, 0o755),
    ('private/var/preferences/FeatureFlags/Domain', 0, 0, 0o755),
)

SKELETON_SYMLINKS = (
    ('private/var/db/timezone/zoneinfo', '/usr/share/zoneinfo.default'),
    ('private/var/db/timezone/localtime', 'zoneinfo/UTC'),
)


def render_apply_script(has_launchd, plist_entries, shim_files):
    lines = [
        '#!/bin/sh',
        '# Apply USR-02 Darwin 27 (24C69) live rootfs patch bundle (POSIX sh; dash/toybox compatible).',
        '# Usage: sh apply-usr02.sh [ROOT_DIR]   (defaults to /)',
        'set -eu',
        '',
        'ROOT="${1:-/}"',
        'ROOT="${ROOT%/}"',
        'HERE="$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)"',
        'PAYLOAD="$HERE/payload"',
        'NO_CHOWN="${USR02_NO_CHOWN:-0}"',
        '',
        'do_chown() {',
        '    if [ "$NO_CHOWN" = "0" ] && [ "$(id -u)" -eq 0 ]; then',
        '        chown "$1" "$2"',
        '    fi',
        '}',
        '',
        'mkd() {',
        '    dir="$ROOT/$1"; uidgid="$2"; mode="$3"',
        '    mkdir -p "$dir"',
        '    do_chown "$uidgid" "$dir"',
        '    chmod "$mode" "$dir"',
        '}',
        '',
        'inst() {',
        '    rel="$1"; uidgid="$2"; mode="$3"',
        '    src="$PAYLOAD/$rel"',
        '    dst="$ROOT/$rel"',
        '    mkdir -p "$(dirname "$dst")"',
        '    cp "$src" "$dst.usr02.tmp"',
        '    do_chown "$uidgid" "$dst.usr02.tmp"',
        '    chmod "$mode" "$dst.usr02.tmp"',
        '    mv -f "$dst.usr02.tmp" "$dst"',
        '}',
        '',
        'echo "[usr02] Applying USR-02 live patch to ${ROOT:-/}"',
        '',
        '# 1. Seed missing /private/var skeleton directories & timezone symlinks',
    ]

    for rel, uid, gid, mode in SKELETON_DIRS:
        lines.append(f'mkd "{rel}" "{uid}:{gid}" "{mode:04o}"')
    for rel, target in SKELETON_SYMLINKS:
        lines.append(f'ln -sfn "{target}" "$ROOT/{rel}"')

    lines.append('')
    lines.append('# 2. Install 24C69 build-stamped & bring-up plists')
    for rel, _blob, uid, gid, mode in plist_entries:
        lines.append(f'inst "{rel}" "{uid}:{gid}" "{mode:04o}"')

    if shim_files:
        lines.append('')
        lines.append('# 3. Install compiled arm64 iOS 27 ObjC runtime shims')
        lines.append('mkd "private/var/local/lib/ios27-shims" "0:0" "0755"')
        for fn in shim_files:
            lines.append(f'inst "private/var/local/lib/ios27-shims/{fn}" "0:0" "0755"')

    if has_launchd:
        lines.extend([
            '',
            '# 4. Install patched /System/Library/xpc/launchd.plist (preserving one-time backup)',
            'LP="$ROOT/System/Library/xpc/launchd.plist"',
            'if [ -f "$LP" ] && [ ! -f "$LP.pre-usr02.bak" ]; then',
            '    cp "$LP" "$LP.pre-usr02.bak"',
            '    echo "[usr02] Backed up original launchd.plist -> $LP.pre-usr02.bak"',
            'fi',
            'inst "System/Library/xpc/launchd.plist" "0:0" "0644"',
        ])
    else:
        lines.extend([
            '',
            '# Note: no launchd.plist was bundled (re-run gen-usr02-patch.py with --launchd-plist to include it).',
        ])

    lines.extend([
        '',
        'sync 2>/dev/null || true',
        'echo "[usr02] Done. Reboot the phone for launchd.plist / daemon preference changes to take effect."',
    ])
    return '\n'.join(lines) + '\n'


def collect_shims(shims_dir, required):
    found = {}
    if not os.path.isdir(shims_dir):
        if required:
            raise FileNotFoundError(
                f'Shims directory not found: {shims_dir} (build first via: bash phone/ios27-shims/build.sh)'
            )
        return found
    for name in SHIM_NAMES:
        p = os.path.join(shims_dir, name)
        if os.path.isfile(p):
            found[name] = p
    if required and len(found) != len(SHIM_NAMES):
        missing = sorted(set(SHIM_NAMES) - set(found))
        raise FileNotFoundError(
            f'Missing compiled shim(s) in {shims_dir}: {", ".join(missing)} '
            '(build first via: bash phone/ios27-shims/build.sh)'
        )
    return found


def apply_directly(root_dir, args, plist_entries, shim_map, cb_barrier_labels):
    do_chown = (not args.no_chown) and (os.geteuid() == 0)

    def maybe_chown(path, uid, gid):
        if do_chown:
            os.chown(path, uid, gid)

    for rel, uid, gid, mode in SKELETON_DIRS:
        dst = os.path.join(root_dir, rel)
        os.makedirs(dst, exist_ok=True)
        maybe_chown(dst, uid, gid)
        os.chmod(dst, mode)

    for rel, target in SKELETON_SYMLINKS:
        dst = os.path.join(root_dir, rel)
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        if os.path.lexists(dst):
            os.unlink(dst)
        os.symlink(target, dst)

    for rel, blob, uid, gid, mode in plist_entries:
        dst = os.path.join(root_dir, rel)
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        with open(dst, 'wb') as f:
            f.write(blob)
        maybe_chown(dst, uid, gid)
        os.chmod(dst, mode)

    if shim_map:
        sdir = os.path.join(root_dir, 'private/var/local/lib/ios27-shims')
        os.makedirs(sdir, exist_ok=True)
        maybe_chown(sdir, 0, 0)
        os.chmod(sdir, 0o755)
        for name, src in sorted(shim_map.items()):
            dst = os.path.join(sdir, name)
            shutil.copy2(src, dst)
            maybe_chown(dst, 0, 0)
            os.chmod(dst, 0o755)

    lp_path = args.launchd_plist or os.path.join(root_dir, 'System/Library/xpc/launchd.plist')
    if os.path.isfile(lp_path):
        with open(lp_path, 'rb') as f:
            doc = plistlib.load(f)
        stats = patch_launchd_dict(
            doc,
            enable_shims=args.enable_shims,
            available_shims=set(shim_map.keys()) if shim_map else set(SHIM_NAMES),
            cb_barrier_labels=cb_barrier_labels,
        )
        dst_lp = os.path.join(root_dir, 'System/Library/xpc/launchd.plist')
        os.makedirs(os.path.dirname(dst_lp), exist_ok=True)
        bak_lp = dst_lp + '.pre-usr02.bak'
        if os.path.isfile(dst_lp) and not os.path.exists(bak_lp):
            shutil.copy2(dst_lp, bak_lp)
        with open(dst_lp, 'wb') as f:
            plistlib.dump(doc, f, fmt=plistlib.FMT_BINARY)
        maybe_chown(dst_lp, 0, 0)
        os.chmod(dst_lp, 0o644)
        print(f'Patched launchd.plist directly in {dst_lp}: {stats}')
    else:
        print(f'Warning: launchd.plist not found at {lp_path}; skipped launchd.plist patching', file=sys.stderr)


def build_tar_bundle(out_path, args, plist_entries, shim_map, cb_barrier_labels):
    patched_launchd_bytes = None
    launchd_stats = None
    if args.launchd_plist:
        with open(args.launchd_plist, 'rb') as f:
            doc = plistlib.load(f)
        launchd_stats = patch_launchd_dict(
            doc,
            enable_shims=args.enable_shims,
            available_shims=set(shim_map.keys()) if shim_map else set(SHIM_NAMES),
            cb_barrier_labels=cb_barrier_labels,
        )
        patched_launchd_bytes = plistlib.dumps(doc, fmt=plistlib.FMT_BINARY)

    apply_sh = render_apply_script(
        has_launchd=(patched_launchd_bytes is not None),
        plist_entries=plist_entries,
        shim_files=sorted(shim_map.keys()),
    ).encode('utf-8')

    prefix = 'usr02-live-patch'
    os.makedirs(os.path.dirname(os.path.abspath(out_path)), exist_ok=True)

    def add_bytes(tf, arcname, data, mode=0o644):
        ti = tarfile.TarInfo(name=f'{prefix}/{arcname}')
        ti.size = len(data)
        ti.mode = mode
        ti.uid = 0
        ti.gid = 0
        ti.uname = 'root'
        ti.gname = 'wheel'
        tf.addfile(ti, io.BytesIO(data))

    with tarfile.open(out_path, 'w:gz') as tf:
        add_bytes(tf, 'apply-usr02.sh', apply_sh, mode=0o755)
        for rel, blob, _uid, _gid, mode in plist_entries:
            add_bytes(tf, f'payload/{rel}', blob, mode=mode)
        for name, src in sorted(shim_map.items()):
            with open(src, 'rb') as f:
                add_bytes(tf, f'payload/private/var/local/lib/ios27-shims/{name}', f.read(), mode=0o755)
        if patched_launchd_bytes is not None:
            add_bytes(tf, 'payload/System/Library/xpc/launchd.plist', patched_launchd_bytes, mode=0o644)

    print(f'Wrote portable USR-02 live-patch bundle: {out_path}')
    print(f'  plists bundled: {len(plist_entries)} (build {args.build})')
    print(f'  shims bundled:  {len(shim_map)} ({", ".join(sorted(shim_map)) or "none"})')
    if launchd_stats is not None:
        print(f'  launchd.plist:  patched ({launchd_stats})')
    else:
        print('  launchd.plist:  not bundled (pass --launchd-plist <pulled-plist> to include)')


def main():
    ap = argparse.ArgumentParser(
        description='Generate a portable USR-02 live-patch bundle for an already-installed iOS 27.3 rootfs.'
    )
    ap.add_argument('--out', default='usr02-live-patch.tar.gz',
                    help='Output .tar.gz bundle path (ignored when --apply-dir is set)')
    ap.add_argument('--apply-dir',
                    help='Apply directly onto a mounted/staging rootfs directory instead of writing a tarball')
    ap.add_argument('--no-chown', action='store_true',
                    help='Skip chown when using --apply-dir as a non-root user')
    ap.add_argument('--launchd-plist',
                    help='Path to /System/Library/xpc/launchd.plist pulled from the device to patch & bundle')
    ap.add_argument('--build', default='24C69',
                    help='Target iOS ProductBuildVersion for migration/IMD stamps (default: 24C69)')
    ap.add_argument('--purplebuddy-base',
                    default=os.path.join(SCRIPT_DIR, 'com.apple.purplebuddy.plist'),
                    help='Base com.apple.purplebuddy.plist to merge SetupState/SetupLastExit into')
    ap.add_argument('--backboardd-base',
                    default=os.path.join(SCRIPT_DIR, 'com.apple.backboardd.plist'),
                    help='Base com.apple.backboardd.plist to merge BKNoWatchdogs into')
    ap.add_argument('--shims-dir', default=DEFAULT_SHIMS_DIR,
                    help='Directory containing compiled arm64 .dylib shims')
    ap.add_argument('--with-shims', action='store_true',
                    help='Bundle compiled shims into /var/local/lib/ios27-shims/ (without wiring DYLD_INSERT_LIBRARIES)')
    ap.add_argument('--enable-shims', action='store_true',
                    help='Bundle compiled shims AND wire DYLD_INSERT_LIBRARIES in launchd.plist')
    ap.add_argument('--cb-barrier-labels', default='com.apple.SpringBoard',
                    help='Comma-separated launchd labels to receive sweet_cb_barrier.dylib when --enable-shims is set')
    args = ap.parse_args()

    want_shims = args.with_shims or args.enable_shims
    shim_map = collect_shims(args.shims_dir, required=want_shims) if want_shims else {}
    cb_labels = {s.strip() for s in args.cb_barrier_labels.split(',') if s.strip()}

    plist_entries = build_plist_payloads(
        build_ver=args.build,
        purplebuddy_base=args.purplebuddy_base,
        backboardd_base=args.backboardd_base,
    )

    if args.apply_dir:
        apply_directly(args.apply_dir, args, plist_entries, shim_map, cb_labels)
    else:
        build_tar_bundle(args.out, args, plist_entries, shim_map, cb_labels)
    return 0


if __name__ == '__main__':
    sys.exit(main())
