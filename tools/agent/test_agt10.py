#!/usr/bin/env python3
"""AGT-10: the rules of automatic flashing and its way back, against a fake phone (no real phone, repo or PF touched)."""
import datetime
import hashlib
import io
import os
import subprocess
import sys
import tempfile
import types
import unittest
from contextlib import redirect_stdout

TMP = tempfile.mkdtemp(prefix='agt10-')
for d in ('state', 'logs', 'agent'):
    os.makedirs(os.path.join(TMP, 'pf', d))
# PF27 (env or ~/.config/ios27-redfin/env) wins over PF and P: with only those set, this test once ran on the real data.
os.environ.update({k: TMP + '/pf' for k in ('PF27', 'IOS27_PF', 'PF', 'P')}, REPO=TMP + '/repo', PA_ACTOR='T-1/test',
                  PA_LOCK_DIR=TMP + '/locks')
sys.path.insert(0, os.path.dirname(os.path.realpath(__file__)))
import autoflash as af  # noqa: E402
import palock  # noqa: E402

pl = af.pl
REAL_IN_USE = af.in_use
for path in (pl.PF, pl.JOURNAL, pl.FLASHED, pl.BOOTED, af.STATE, af.LOCK, pl.REPO):
    if not os.path.realpath(path).startswith(os.path.realpath(TMP) + os.sep):
        sys.exit(f'test_agt10: {path} is not in {TMP}: refusing to run on real data')
OLD, NEW = 'r27-old', 'r27-new'
T0 = 1_800_000_000


def git(*a):
    return subprocess.run(['git', '-C', TMP + '/repo', '-c', 'user.name=t', '-c', 'user.email=t@t', *a], check=True,
                          capture_output=True, text=True).stdout.strip()


def commit(msg):
    git('commit', '-q', '--allow-empty', '-m', msg)
    return git('rev-parse', 'HEAD')


class Phone:
    """What pa27 and the phone answer."""
    def __init__(self, fail=(), silent=()):
        self.runs, self.boot, self.fail, self.silent, self.flashed = OLD, T0, set(fail), set(silent), []
        self.busy, self.screen = [], []

    def pa27(self, *a, **k):
        if a[0] == 'flash-boot':
            env = {'PA_ACTOR': af.ME}
            old = os.environ.get('PA_ACTOR'); os.environ.update(env)
            try:
                with redirect_stdout(io.StringIO()):
                    if af.cmd_permit(types.SimpleNamespace(name=a[1])):
                        return 1, 'not permitted'
            finally:
                os.environ['PA_ACTOR'] = old
            self.flashed.append(a[1]); self.runs = a[1]
            pl.save(pl.FLASHED, {'image': a[1], 'uuid': UUID[a[1]], 'set': 0})
        return 0, ''

    def comes_up(self, name, since, s):
        return 'no USB' if name in self.fail else ''


UUID = {OLD: 'A' * 8, NEW: 'B' * 8}


class Rules(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        subprocess.run(['git', 'init', '-q', '-b', 'main', TMP + '/repo'], check=True)
        cls.shim = commit('shim'); cls.c_old = commit('old'); cls.c_new = commit('new')
        git('checkout', '-q', '-b', 'side'); cls.c_side = commit('unmerged'); git('checkout', '-q', 'main')

    def image(self, name, sha, cmd='a=1', shim=True, adt=True):
        d = os.path.join(pl.PF, name); os.makedirs(d, exist_ok=True)
        data = name.encode() * 100
        open(af.image_file(name), 'wb').write(data)
        open(f'{d}/redfin-{name}.sha256', 'w').write(hashlib.sha256(data).hexdigest() + '  x\n')
        open(f'{d}/{name}.cmdline', 'w').write(cmd + '\n')
        open(f'{d}/README.txt', 'w').write(
            f'base           {OLD if name != OLD else "r27-base"} (x): boot header\n'
            + (f'shim           /x/builds/shim/task_T-{self.shim[:10]}/shim-Image.lz4 sha256 1\n' if shim else 'shim           from the base\n')
            + f'kernel         builds/xnu/task_T-{sha[:10]}/kernel.development.sweet\n'
            + ('ADT ok       matches\n' if adt else '') + f'build          source {sha}\n               ref task/T\n')

    def setUp(self):
        for f in (pl.JOURNAL, af.STATE):
            if os.path.exists(f):
                os.unlink(f)
        self.image(OLD, self.c_old); self.image(NEW, self.c_new)
        pl.save(pl.FLASHED, {'image': OLD, 'uuid': UUID[OLD], 'set': 0})
        self.phone = Phone()
        boot = {'uptime': 1300, 'usb': True, 'wifi': True, 'frames': 5000}
        self.s = {'mode': 'on', 'images': {NEW: {'sha256': af.sha256(af.image_file(NEW)),
                                                 'boots': {str(T0 + i * 5000): dict(boot) for i in range(3)}}}}
        af.pa27, af.comes_up, af.record_in_git = self.phone.pa27, self.phone.comes_up, lambda n: None
        af.busy, af.in_use = lambda: self.phone.busy, lambda s: self.phone.screen
        pl.save(af.STATE, self.s)

    def lacks(self):
        return '; '.join(af.check_build(NEW, self.s))

    def run_it(self, watching=False):
        out = io.StringIO()
        self.assertTrue(af.take_lock())
        try:
            with redirect_stdout(out):
                af.cmd_run(types.SimpleNamespace(owner_watching=watching, dry_run=False))
        finally:
            af._lock.close()
        return out.getvalue()

    def journal(self, action, args, t, **k):
        import json
        with open(pl.JOURNAL, 'a') as f:
            f.write(json.dumps({'ts': datetime.datetime.fromtimestamp(t).isoformat(), 'action': action, 'args': args, **k}) + '\n')

    # --- the rules
    def test_passes(self):
        self.assertEqual(self.lacks(), '')

    def test_unmerged(self):
        self.image(NEW, self.c_side); self.assertIn('not merged', self.lacks())

    def test_older_than_flashed(self):
        self.image(NEW, self.shim); self.assertIn('older than the flashed', self.lacks())

    def test_cmdline(self):
        self.image(NEW, self.c_new, cmd='a=2'); self.assertIn('cmdline', self.lacks())

    def test_shim_inherited_and_unknown(self):
        self.image(NEW, self.c_new, shim=False); self.assertEqual(self.lacks(), '')
        self.image(OLD, self.c_old, shim=False); self.assertIn('shim', self.lacks())

    def test_adt(self):
        self.image(NEW, self.c_new, adt=False); self.assertIn('ADT', self.lacks())

    def test_starts_and_time(self):
        b = self.s['images'][NEW]['boots']
        b[str(T0)]['wifi'] = False
        self.assertIn('2 of 3 clean starts', self.lacks()); self.assertIn('43 of 60 min', self.lacks())
        b[str(T0)].update(wifi=True, uptime=299)
        self.assertIn('2 of 3 clean starts', self.lacks())
        b[str(T0)].update(uptime=1300, frames=0)
        self.assertIn('2 of 3 clean starts', self.lacks())

    def test_failed_start_resets_the_count(self):
        self.journal('boot', NEW, T0 + 6000, rc=0); self.journal('boot', OLD, T0 + 7000, rc=0)
        self.assertIn('1 of 3 clean starts since the failed one', self.lacks())

    def test_good_starts_in_the_journal(self):
        for i in range(3):
            self.journal('boot', NEW, T0 + i * 5000, rc=0); self.journal('boot-seen', NEW, T0 + i * 5000 + 30, detail='x verified (y)')
        self.assertEqual(self.lacks(), '')
        self.journal('boot', NEW, T0 + 20000, rc=0); self.journal('boot-seen', OLD, T0 + 20030, detail='MISMATCH')
        self.assertIn('0 of 3 clean starts', self.lacks())

    def test_crashes(self):
        self.s['images'][NEW]['new_crashers'] = ['SpringBoard']; self.assertIn('SpringBoard', self.lacks())
        self.s['images'][NEW].update(new_crashers=[], kernel_crash='#24 panic'); self.assertIn('#24', self.lacks())

    def test_changed_file(self):
        open(af.image_file(NEW), 'ab').write(b'x'); self.assertIn('changed', self.lacks())

    def test_log_patterns(self):
        t = ('EXIT chronod[1] signal 6 reason ns 1\nEXIT amsengagementd[2] signal 9 reason ns 1 code 0x7\n'
             '[ 21.5] SWEET LASTLOG: ufs crash #23 (panic), 65536 bytes, uptime 1521.463 s, uuid 95D1EDF7-9D5A-3442-9B25-2E6A89204076\n')
        self.assertEqual(af.crashed_processes(t), {'chronod'})
        self.assertEqual(af.RE_KCRASH.findall(t), [('23', 'panic', '95D1EDF7-9D5A-3442-9B25-2E6A89204076')])

    # --- the flash
    def test_flash(self):
        self.run_it()
        self.assertEqual(self.phone.flashed, [NEW]); self.assertEqual(af.state()['mode'], 'on')
        self.assertIsNone(af.state()['permit'])

    def test_watched(self):
        self.s['mode'] = 'watched'; pl.save(af.STATE, self.s)
        self.run_it(); self.assertEqual(self.phone.flashed, [])
        self.run_it(watching=True); self.assertEqual(self.phone.flashed, [NEW]); self.assertEqual(af.state()['mode'], 'on')

    def test_off(self):
        self.s['mode'] = 'off'; pl.save(af.STATE, self.s)
        self.run_it(watching=True); self.assertEqual(self.phone.flashed, [])

    def test_not_now(self):
        for k, v in (('busy', ['session X']), ('screen', ['the screen is on'])):
            setattr(self.phone, k, v); self.assertIn('not now', self.run_it()); setattr(self.phone, k, [])
        self.s['last_flash'] = pl.now() - 3600; pl.save(af.STATE, self.s)
        self.assertIn('one in 24 h', self.run_it()); self.assertEqual(self.phone.flashed, [])

    def test_in_use(self):
        real, now = REAL_IN_USE, pl.now()
        out = {'t': 'ap1: flags\n\tstatus: inactive\nkern.sweet_voice: 0\n'}
        keep, af.read_phone = af.read_phone, lambda link: {'uuid': 'A', 'boottime': T0, 'frames': 50, 'usb': True}
        af.pa27 = lambda *a, **k: (0, out['t'])
        try:
            seen = {'boottime': T0, 'frames': 50, 'at': now - 900}
            self.assertEqual(real({'seen': seen}), [])
            self.assertIn('screen', real({})[0])
            self.assertIn('screen', real({'seen': {**seen, 'frames': 49}})[0])
            self.assertIn('screen', real({'seen': {**seen, 'at': now - 60}})[0])
            out['t'] = '\tstatus: active\nkern.sweet_voice: 0\n'; self.assertEqual(real({'seen': seen}), ['the hotspot is on'])
            out['t'] = ''; self.assertIn('call', real({'seen': seen})[0])
        finally:
            af.read_phone = keep

    def test_wifi_line(self):
        self.assertTrue(af.RE_WIFI.search('[  35.256] net: the link (wcn3990) is up'))
        self.assertFalse(af.RE_WIFI.search('net: en0 attached on wcn3990 (a radio), link down'))

    def test_no_undo_image(self):
        open(af.image_file(OLD), 'ab').write(b'x')
        self.assertIn('checksum', self.run_it()); self.assertEqual(self.phone.flashed, [])

    def test_failure_goes_back_and_switches_off(self):
        self.phone.fail = {NEW}
        out = self.run_it()
        self.assertEqual(self.phone.flashed, [NEW, OLD]); self.assertEqual(af.state()['mode'], 'off')
        self.assertIn('is back', out)

    def test_cannot_go_back(self):
        self.phone.fail = {NEW, OLD}
        self.assertIn('OWNER ACTION', self.run_it()); self.assertEqual(af.state()['mode'], 'off')

    def test_permit_only_inside_a_run(self):
        self.s['permit'] = NEW; pl.save(af.STATE, self.s)
        os.environ['PA_ACTOR'] = af.ME
        try:
            self.assertEqual(af.cmd_permit(types.SimpleNamespace(name=NEW)), 1)
        finally:
            os.environ['PA_ACTOR'] = 'T-1/test'

    def test_on_needs_a_terminal(self):
        old, sys.stdin = sys.stdin, open(os.devnull)
        try:
            with self.assertRaises(SystemExit):
                af.cmd_mode(types.SimpleNamespace(cmd='on'))
        finally:
            sys.stdin = old


if __name__ == '__main__':
    unittest.main()
