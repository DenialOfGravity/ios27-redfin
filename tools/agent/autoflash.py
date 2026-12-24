#!/usr/bin/env python3
"""autoflash.py: put a validated build into the boot slot without the owner typing an approval (AGT-10).

The owner agreed to this on 2026-12-24, with these conditions (check() below; every one is read from records or the phone,
none is an agent's word):
  build     merged to main and not older than the flashed kernel; the shim too; cmdline as in the flashed image
  tested    this very image (name + sha256): 3 clean starts of 5 min or more since its last failed one, 1 h of uptime
            together, each with USB, Wi-Fi and the display seen working; no crash of its kernel; no process crashing that
            did not crash before
  quiet     no session, lease or cycle on the phone; screen dark for 15 min, no hotspot, no call
  rate      one flash in 24 h
  undo      the flashed image is on this PC with a good checksum. After the flash the phone must start by itself and pass
            the same checks, or that image is flashed back. Either way a failure switches automatic flashing off.

  pa27 autoflash [status [NAME]]        mode, and what each candidate still lacks
  pa27 autoflash sample                 record the running image's health (reads only; skipped while someone has a lease)
  pa27 autoflash run [--dry-run] [--owner-watching]   flash the newest build that passes
  pa27 autoflash tick                   what the timer runs every 15 min: sample, then run when the mode is on
  pa27 autoflash off                    anyone, any time
  pa27 autoflash on | watched           the owner, in a terminal
Mode: watched (the default: only `run --owner-watching` flashes; a success switches to on), on, off.
State: PF/state/autoflash.json. Flashing goes through `pa27 flash-boot`, whose gate asks `autoflash.py permit NAME`.
"""
import argparse
import datetime
import fcntl
import glob
import hashlib
import os
import re
import subprocess
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.realpath(__file__)))
import palock  # noqa: E402
import phonelog as pl  # noqa: E402

STATE = os.path.join(pl.PF, 'state', 'autoflash.json')
LOCK = os.path.join(pl.PF, 'state', 'autoflash.lock')
LOGS = os.path.join(pl.PF, 'logs')
PA27 = os.path.join(pl.T, 'pa')
ME = 'AUTOFLASH/pa27'
STARTS, MIN_START_S, TOTAL_S, EVERY_S = 3, 300, 3600, 24 * 3600
QUIET_S = 14 * 60                           # the timer comes every 15 min
MIN_FRAMES = 300
CRASH_SIGNALS = (4, 5, 6, 7, 10, 11)
RE_EXIT = re.compile(r'EXIT ([^\[\s]+)\[\d+\] signal (\d+) ')
# The driver's own line: with the cable in, a web request from the phone may go out over USB and prove nothing.
RE_WIFI = re.compile(r'net: the link \(wcn3990\) is up')
RE_KCRASH = re.compile(r'SWEET LASTLOG: ufs crash #(\d+) \((\w+)\).*?uuid ([0-9A-Fa-f-]{36})')


# ---------------------------------------------------------------------------------------------- records
def state():
    s = pl.load(STATE) or {}
    s.setdefault('mode', 'watched')
    s.setdefault('images', {})
    return s


def sha256(path):
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        for b in iter(lambda: f.read(1 << 20), b''):
            h.update(b)
    return h.hexdigest()


def image_file(name):
    return os.path.join(pl.PF, name, f'redfin-{name}.img')


def readme(name):
    try:
        return open(os.path.join(pl.PF, name, 'README.txt'), errors='replace').read()
    except OSError:
        return ''


def cmdline(name):
    try:
        return open(os.path.join(pl.PF, name, f'{name}.cmdline')).readline().strip()
    except OSError:
        return None


def ancestor(a, b):
    return bool(a and b) and subprocess.run(['git', '-C', pl.REPO, 'merge-base', '--is-ancestor', a, b],
                                            capture_output=True).returncode == 0


def shim_commit(name):
    """The commit the image's shim was built from: its own, or that of the image it took the shim from."""
    for _ in range(40):
        rd = readme(name)
        m = re.search(r'^shim\s+\S*/builds/shim/\S*?-([0-9a-f]{10})/', rd, re.M)
        if m:
            return m.group(1)
        m = re.search(r'^base\s+(\S+)', rd, re.M)
        if not m or m.group(1) == name:
            return ''
        name = m.group(1)
    return ''


# ---------------------------------------------------------------------------------------------- what a build showed
def failed_starts(entries, name):
    """Times of starts of NAME that did not come up as NAME: no verified boot-seen before the next boot."""
    out, pending = [], None
    for e in entries:
        act = e.get('action')
        if act == 'boot':
            if pending:
                out.append(pending)
            pending = e['ts'] if e.get('args') == name and e.get('rc') in (0, None) else None
        elif act == 'boot-seen' and pending:
            if e.get('args') != name or 'verified' not in (e.get('detail') or ''):
                out.append(pending)
            pending = None
    return out, pending


def ts(s):
    return datetime.datetime.fromisoformat(s).timestamp()


def crashed_processes(text):
    return {m.group(1) for m in RE_EXIT.finditer(text) if int(m.group(2)) in CRASH_SIGNALS}


def known_crashers(before):
    """Processes that already crashed on kernels made before BEFORE (the image's own logs are all later)."""
    out = set()
    for f in glob.glob(os.path.join(LOGS, 'netlog-2*.txt')):
        m = re.search(r'netlog-(\d{8}-\d{6})', f)
        if m and time.mktime(time.strptime(m.group(1), '%Y%m%d-%H%M%S')) < before:
            out |= crashed_processes(open(f, errors='replace').read())
    return out


def clean(b):
    return b.get('uptime', 0) >= MIN_START_S and b.get('usb') and b.get('wifi') and b.get('frames', 0) >= MIN_FRAMES


def check_build(name, s, main='main'):
    """-> list of what NAME still lacks ([] = validated)."""
    lacks = []
    flashed = pl.load(pl.FLASHED)
    cur = flashed.get('image')
    img = image_file(name)
    if not cur:
        return ['nobody recorded what is flashed (pa27 flashed NAME)']
    if name == cur:
        return ['already flashed']
    if not os.path.isfile(img):
        return ['no such image']
    sha = pl.image_kernel_info(name)[2]
    if not ancestor(sha, main):
        lacks.append(f'its kernel ({sha or "commit unknown"}) is not merged to main')
    elif not ancestor(pl.image_kernel_info(cur)[2], sha):
        lacks.append(f'its kernel is older than the flashed one, or beside it ({cur})')
    shim = shim_commit(name)
    if not ancestor(shim, main):
        lacks.append(f'its shim ({shim or "commit unknown"}) is not merged to main')
    elif not ancestor(shim_commit(cur), shim):
        lacks.append('its shim is older than the flashed one')
    if cmdline(name) is None or cmdline(name) != cmdline(cur):
        lacks.append('its cmdline differs from the flashed image')
    if 'ADT ok' not in readme(name):
        lacks.append('its ADT was not checked against [adt]')
    ev = s['images'].get(name) or {}
    boots = {int(k): v for k, v in (ev.get('boots') or {}).items()}
    failed, _ = failed_starts(pl.entries(), name)
    if failed:
        boots = {k: v for k, v in boots.items() if k > ts(failed[-1])}
    good = [b for b in boots.values() if clean(b)]
    total = sum(b['uptime'] for b in good)
    if len(good) < STARTS:
        lacks.append(f'{len(good)} of {STARTS} clean starts' + (f' since the failed one at {failed[-1]}' if failed else ''))
    if total < TOTAL_S:
        lacks.append(f'{total // 60:.0f} of {TOTAL_S // 60} min running')
    if ev.get('kernel_crash'):
        lacks.append(f"its kernel crashed ({ev['kernel_crash']})")
    if ev.get('new_crashers'):
        lacks.append('new crashing processes: ' + ', '.join(ev['new_crashers']))
    if ev.get('sha256') and not lacks and sha256(img) != ev['sha256']:
        lacks.append('the image file changed since it was tested')
    return lacks


def check_undo():
    cur = pl.load(pl.FLASHED).get('image')
    try:
        want = open(os.path.join(pl.PF, cur, f'redfin-{cur}.sha256')).read().split()[0]
        return [] if sha256(image_file(cur)) == want else [f'the undo image {cur} fails its checksum']
    except (OSError, TypeError, IndexError):
        return [f'no undo image: {cur} is not on this PC']


def check_rate(s):
    t = s.get('last_flash') or 0
    return [f'last automatic flash {pl.ago(t)} ago (one in 24 h)'] if pl.now() - t < EVERY_S else []


# ---------------------------------------------------------------------------------------------- the phone
def pa27(*a, timeout=60, **env):
    """-> (rc, output); rc 124 = no answer in time."""
    try:
        r = subprocess.run([PA27, *a], capture_output=True, text=True, errors='replace', timeout=timeout,
                           stdin=subprocess.DEVNULL, env={**os.environ, 'PA_ACTOR': ME, **env})
        return r.returncode, r.stdout + r.stderr
    except subprocess.TimeoutExpired:
        return 124, ''


SCTL = '; '.join(f'/var/local/bin/sctl kern.{k}' for k in ('uuid', 'boottime', 'sweet_fb_frames', 'sweet_usb_state'))


def read_phone(link):
    rc, out = pa27('sh', SCTL, timeout=30, PA_LINK=link)
    d = dict(re.findall(r'^kern\.(\w+): (.*)$', out, re.M))
    if 'uuid' not in d or 'boottime' not in d:
        return None
    return {'uuid': d['uuid'].strip().upper(), 'boottime': int(pl.boottime(d['boottime'].strip()) or 0),
            'frames': int(d.get('sweet_fb_frames') or 0), 'usb': ' up=1 ' in d.get('sweet_usb_state', '')}


def busy():
    why = [f"session {k}" for k in pl.active_sessions() if k != ME.split('/')[0]]
    why += [f"lease {k}" for k in palock.active_leases() if k != ME.split('/')[0]]
    if 'active lock' in pa27('holder', timeout=15)[1]:
        why.append('an action or cycle in progress')
    return why


def in_use(s):
    """Is the owner using the phone? The panel drew nothing since the last tick (15 min), no hotspot, no call."""
    p, last = read_phone('usb'), s.get('seen') or {}
    if not p:
        return ['the phone does not answer over USB']
    out = pa27('sh', 'ifconfig ap1; /var/local/bin/sctl kern.sweet_voice', timeout=30)[1]
    why = []
    if 'kern.sweet_voice: 0' not in out:
        why.append('a call is on, or its state is unknown')
    if 'status: active' in out:
        why.append('the hotspot is on')
    if last.get('boottime') != p['boottime'] or last.get('frames') != p['frames'] or pl.now() - (last.get('at') or pl.now()) < QUIET_S:
        why.append(f'the screen was on in the last {QUIET_S // 60} min')
    return why


def sample(s, quiet=False):
    """Record the running image's health. -> the boot's record, or None (nothing to say)."""
    leases = [k for k in palock.active_leases() if k != ME.split('/')[0]]
    if leases:
        return None                             # somebody measures: do not disturb; uptime is counted next time
    p = read_phone('usb')
    if not p:
        return None                             # asleep, unplugged or in fastboot: no evidence either way
    b, _ = pl.settle(p['uuid'], p['boottime'], 'autoflash')    # which image this is
    name = b.get('image')
    if not name or b.get('uuid') != p['uuid'] or abs((b.get('boottime') or 0) - p['boottime']) > 5 \
            or b.get('state') not in ('verified', 'verified-rebooted', 'unexpected'):
        return None
    if not os.path.isfile(image_file(name)):
        return None
    ev = s['images'].setdefault(name, {'boots': {}})
    ev.setdefault('sha256', sha256(image_file(name)))
    key = next((k for k in ev['boots'] if abs(int(k) - p['boottime']) <= 5), str(p['boottime']))
    rec = ev['boots'].setdefault(key, {})
    out = os.path.join(LOGS, 'autoflash-klog.txt')
    if os.path.exists(out):
        os.unlink(out)
    subprocess.run([sys.executable, '-I', os.path.join(pl.T, 'klog.py'), b.get('klog_pa') or '0', '--out', out],
                   capture_output=True, timeout=60, env={**os.environ, 'PF': pl.PF, 'P': pl.PF})
    if not os.path.exists(out):
        return None                             # without the log this says nothing about crashes
    text = open(out, errors='replace').read()
    for f in glob.glob(os.path.join(LOGS, 'netlog-2*.txt')):
        if os.path.getmtime(f) > p['boottime'] and time.mktime(time.strptime(os.path.basename(f)[7:22], '%Y%m%d-%H%M%S')) >= p['boottime'] - 5:
            text += open(f, errors='replace').read()
    rec.update(uptime=int(pl.now() - p['boottime']), usb=bool(rec.get('usb') or p['usb']), frames=p['frames'],
               wifi=bool(rec.get('wifi') or RE_WIFI.search(text)))
    if 'known' not in ev:                       # once per image: it reads every older log
        ev['known'] = sorted(known_crashers(os.path.getmtime(image_file(name))))
    new = crashed_processes(text) - set(ev['known'])
    ev['new_crashers'] = sorted(set(ev.get('new_crashers') or []) | new)
    for n, kind, uuid in RE_KCRASH.findall(text):
        for other, oe in s['images'].items():
            if pl.image_uuid(other) == uuid.upper():
                oe['kernel_crash'] = f'#{n} {kind}'
    pl.save(STATE, s)
    if not quiet:
        print(f"{name}: up {rec['uptime'] // 60} min, usb {rec['usb']}, wifi {rec['wifi']}, {rec['frames']} frames"
              + (f", NEW CRASHES {ev['new_crashers']}" if ev['new_crashers'] else ''))
    return rec


# ---------------------------------------------------------------------------------------------- the flash
def candidates(s):
    names = [n for n in s['images'] if os.path.isfile(image_file(n))]
    return sorted(names, key=lambda n: os.path.getmtime(image_file(n)), reverse=True)


def say(msg, **kw):
    print(msg, flush=True)
    pl.journal('autoflash', by=ME, detail=msg, **kw)


def comes_up(name, since, s):
    """The phone started NAME by itself and passes the checks a start is held to."""
    uuid, end, seen = pl.image_uuid(name), time.time() + 180, None
    while time.time() < end and not seen:
        p = read_phone('usb') or read_phone('wifi')
        if p and p['boottime'] >= since - 30:
            if p['uuid'] != uuid:
                return f'the phone runs another kernel ({p["uuid"][:8]})'
            seen = p
        else:
            time.sleep(4)
    if not seen:
        return 'no answer over USB or Wi-Fi in 3 min'
    rec = None
    while time.time() < seen['boottime'] + MIN_START_S + 120:
        time.sleep(max(5, seen['boottime'] + MIN_START_S + 10 - time.time()))
        rec = sample(s, quiet=True)
        if rec and clean(rec):
            break
    ev = s['images'].get(name) or {}
    if not rec or not clean(rec):
        return f'started, but USB, Wi-Fi or the display is missing after 5 min ({rec})'
    if ev.get('new_crashers') or ev.get('kernel_crash'):
        return f"new crashes: {ev.get('kernel_crash') or ev['new_crashers']}"
    return ''


def record_in_git(name):
    r = subprocess.run([sys.executable, '-I', os.path.join(pl.T, 'track.py'), 'record-flashed', name], capture_output=True, text=True,
                       env={**os.environ, 'PA_ACTOR': ME})
    if r.returncode:
        say(f'the manifest was not updated: {(r.stderr or r.stdout).strip()[-200:]}')


def cmd_run(a):
    s = state()
    if s['mode'] == 'off' or (s['mode'] == 'watched' and not a.owner_watching and not a.dry_run):
        print(f"autoflash: mode {s['mode']}" + (f" ({s['why']})" if s.get('why') else '')
              + (': the first flash runs with the owner there (run --owner-watching)' if s['mode'] == 'watched' else ''))
        return 1
    name = next((n for n in candidates(s) if not check_build(n, s)), None)
    if not name:
        print('autoflash: no build passes (pa27 autoflash status)')
        return 0
    why = check_rate(s) + check_undo() + busy()
    why = why or ([] if a.owner_watching else in_use(s))
    if why:
        print(f'autoflash: {name} is ready, not now: ' + '; '.join(why))
        return 0
    if a.dry_run:
        print(f'autoflash: would flash {name}')
        return 0
    if pa27('lease', 'acquire', 'AUTOFLASH', '--class', 'exclusive', '--ttl', '600')[0]:
        print('autoflash: somebody took the phone first')
        return 0
    old = pl.load(pl.FLASHED)['image']
    # Written before the flash: if this process dies halfway, automatic flashing stays off.
    s.update(last_flash=pl.now(), mode='off', why=f'flash of {name} did not finish', permit=name, undo=old)
    pl.save(STATE, s)
    try:
        t = time.time()
        say(f'flashing {name} (undo: {old})')
        rc, out = pa27('flash-boot', name, timeout=400)
        print(out[-1500:])
        bad = f'flash-boot failed (rc {rc})' if rc else comes_up(name, t, s)
        if not bad:
            s.update(mode='on', why='', permit=None)
            pl.save(STATE, s)
            say(f'{name} flashed, started by itself and passed its checks', rc=0)
            record_in_git(name)
            return 0
        s.update(why=f'{name}: {bad}', permit=old)
        pl.save(STATE, s)
        say(f'{name} FAILED: {bad}; flashing {old} back', rc=1)
        pa27('lease', 'acquire', 'AUTOFLASH', '--class', 'exclusive', '--ttl', '600')
        t = time.time()
        rc, out = pa27('flash-boot', old, timeout=400)
        print(out[-1500:])
        bad = f'rc {rc}' if rc else comes_up(old, t, s)
        say(f'{old} is back and runs; automatic flashing is off until the owner switches it on' if not bad else
            f'OWNER ACTION: {old} could not be put back ({bad}). Hold Power + Volume Down for fastboot, then an agent '
            f'can start {old} from RAM', rc=1 if bad else 0)
        return 1
    finally:
        s['permit'] = None
        pl.save(STATE, s)
        pa27('lease', 'release', 'AUTOFLASH')


def cmd_permit(a):
    """The gate of `pa27 flash-boot` when the owner typed no approval: only the image a run is flashing right now."""
    s = state()
    if s.get('permit') != a.name or os.environ.get('PA_ACTOR') != ME or not run_in_progress():
        return 1
    if a.name != s.get('undo') and check_build(a.name, s):
        return 1
    print(f'{a.name}: allowed by the automatic flashing rules (pa27 autoflash)')
    return 0


# ---------------------------------------------------------------------------------------------- commands
_lock = None


def take_lock():
    global _lock
    _lock = open(LOCK, 'a')
    try:
        fcntl.flock(_lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        return True
    except OSError:
        return False


def run_in_progress():
    with open(LOCK, 'a') as f:
        try:
            fcntl.flock(f, fcntl.LOCK_EX | fcntl.LOCK_NB)
            return False
        except OSError:
            return True


def cmd_status(a):
    s = state()
    print(f"automatic flashing: {s['mode']}" + (f" ({s['why']})" if s.get('why') else '')
          + f"; flashed: {pl.load(pl.FLASHED).get('image') or 'not recorded'}")
    for w in check_rate(s):
        print('  ' + w)
    names = [a.name] if a.name else candidates(s)[:6]
    for n in names:
        lacks = check_build(n, s)
        print(f"  {n}: " + ('; '.join(lacks) if lacks else 'READY'))
    if not names:
        print('  no build sampled yet')
    return 0


def cmd_sample(a):
    if sample(state()) is None:
        print('autoflash: nothing sampled (phone asleep, away or in use, or an image pa27 does not know)')
    return 0


def cmd_tick(a):
    s = state()
    if s['mode'] == 'off':
        return 0
    sample(s)
    if s['mode'] != 'on':
        return 0
    a.owner_watching = a.dry_run = False
    rc = cmd_run(a)
    p = read_phone('usb') if not palock.active_leases() else None
    s = state()                                 # after the run: it wrote its own
    old = s.get('seen') or {}
    if p and (old.get('boottime'), old.get('frames')) != (p['boottime'], p['frames']):
        s['seen'] = {'boottime': p['boottime'], 'frames': p['frames'], 'at': pl.now()}
        pl.save(STATE, s)
    return rc


def cmd_mode(a):
    if a.cmd != 'off' and not sys.stdin.isatty():
        sys.exit(f'pa27 autoflash {a.cmd}: only the owner, typing in a terminal')
    s = state()
    s.update(mode=a.cmd, why='' if a.cmd != 'off' else f'switched off by {pl.actor()}')
    pl.save(STATE, s)
    say(f'mode {a.cmd}')
    return 0


def main():
    ap = argparse.ArgumentParser(prog='pa27 autoflash')
    sp = ap.add_subparsers(dest='cmd')
    p = sp.add_parser('status'); p.add_argument('name', nargs='?'); p.set_defaults(f=cmd_status)
    p = sp.add_parser('sample'); p.set_defaults(f=cmd_sample, lock=True)
    p = sp.add_parser('run'); p.add_argument('--dry-run', action='store_true'); p.add_argument('--owner-watching', action='store_true')
    p.set_defaults(f=cmd_run, lock=True)
    p = sp.add_parser('tick'); p.set_defaults(f=cmd_tick, lock=True)
    p = sp.add_parser('permit'); p.add_argument('name'); p.set_defaults(f=cmd_permit)
    for m in ('on', 'off', 'watched'):
        sp.add_parser(m).set_defaults(f=cmd_mode)
    a = ap.parse_args(sys.argv[1:] or ['status'])
    if getattr(a, 'lock', False) and not take_lock():
        print('autoflash: another run is in progress')
        return 0
    return a.f(a)


if __name__ == '__main__':
    sys.exit(main())
