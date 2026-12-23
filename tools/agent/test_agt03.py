#!/usr/bin/env python3
"""AGT-03 regression tests: reboot guard over another active session's temp overrides, and the PA_ACTOR line that
pa's queue() writes for forwarded actions. Runs only in /tmp sandboxes; never touches $PF, /tmp/pa-locks or the phone.

  python3 tools/agent/test_agt03.py
"""
import json
import os
import subprocess
import sys
import tempfile
import time
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
PALOCK = os.path.join(HERE, 'palock.py')


class RebootGuard(unittest.TestCase):
    def setUp(self):
        self.d = tempfile.mkdtemp(prefix='agt03-')
        os.makedirs(os.path.join(self.d, 'state'))
        self.write_temp({'/var/local/hmetal/env:HM_TRACE': {'value': '2', 'actor': 'GPU-09/claude', 'at': 'x'},
                         '/var/local/hmetal/env:HM_PERF': {'value': '0xf', 'by': 'pa-perf', 'at': 'x'}})
        self.write_sessions(time.time())

    def write_temp(self, t):
        json.dump(t, open(os.path.join(self.d, 'state', 'temp-overrides.json'), 'w'))

    def write_sessions(self, touched):
        s = {k: {'task': k, 'agent': a, 'since': touched, 'touched': touched}
             for k, a in (('GPU-09', 'claude'), ('TEL-01', 'antigravity'))}
        json.dump(s, open(os.path.join(self.d, 'state', 'sessions.json'), 'w'))

    def reboot(self, **env):
        e = {k: v for k, v in os.environ.items()
             if k not in ('PA_ACTOR', 'PA_TASK', 'PA_REBOOT_OVER_TEMP', 'PA_REBOOT_TASKS', 'PA_LOCK_HELD')}
        e.update(PF27=self.d, IOS27_PF=self.d, PF=self.d, P=self.d, PA_LOCK_DIR=os.path.join(self.d, 'locks'), **env)
        r = subprocess.run([sys.executable, '-I', PALOCK, 'exec', '--class', 'reboot', '--wait', '3', '--', 'true'],
                           env=e, capture_output=True, text=True, cwd=self.d)
        return r.returncode, r.stderr

    def test_other_session_refused(self):
        rc, err = self.reboot(PA_ACTOR='TEL-01/antigravity')
        self.assertEqual(rc, 2)
        self.assertIn('reboot refused: GPU-09/claude', err)

    def test_unattributed_refused(self):
        self.assertEqual(self.reboot()[0], 2)

    def test_own_temp_allowed(self):
        self.assertEqual(self.reboot(PA_ACTOR='GPU-09/claude')[0], 0)

    def test_override_and_owner_warn(self):
        rc, err = self.reboot(PA_ACTOR='TEL-01/antigravity', PA_REBOOT_OVER_TEMP='owner said so')
        self.assertEqual(rc, 0)
        self.assertIn('rebooting anyway', err)
        self.assertEqual(self.reboot(PA_ACTOR='owner')[0], 0)

    def test_train_tasks_own_it(self):
        self.assertEqual(self.reboot(PA_ACTOR='TEL-01/antigravity', PA_REBOOT_TASKS='TEL-01,GPU-09')[0], 0)

    def test_stale_owner_and_legacy_entries_ignored(self):
        self.write_sessions(time.time() - 3600)
        self.assertEqual(self.reboot(PA_ACTOR='TEL-01/antigravity')[0], 0)
        self.write_sessions(time.time())
        self.write_temp({'/var/local/hmetal/env:HM_PERF': {'value': '0xf', 'by': '', 'at': 'x'}})
        self.assertEqual(self.reboot(PA_ACTOR='TEL-01/antigravity')[0], 0)


class QueueActorLine(unittest.TestCase):
    """queue()'s request-writing lines, run as in pa: line 1 the action, line 2 '#actor' only when PA_ACTOR is set,
    and the request is delivered either way (an unset PA_ACTOR once left it stuck as .req.tmp)."""

    def write_req(self, actor):
        d = tempfile.mkdtemp(prefix='agt03q-')
        src = open(os.path.join(HERE, 'pa')).read()
        body = src[src.index('queue() {'):]
        body = body[body.index('local n='):body.index('return 70; }') + len('return 70; }')]
        script = 'set -uo pipefail\nf() {\n' + body.replace('local n=', 'local n=r i #', 1) + '\n}\nf cycle r27-1 src base\n'
        env = {k: v for k, v in os.environ.items() if k != 'PA_ACTOR'}
        env['IN'] = d
        if actor:
            env['PA_ACTOR'] = actor
        subprocess.run(['bash', '-c', script], env=env, check=True)
        return d, sorted(os.listdir(d))

    def test_with_actor(self):
        d, files = self.write_req('GPU-09/claude')
        self.assertEqual(files, ['r.req'])
        self.assertEqual(open(os.path.join(d, 'r.req')).read(), 'cycle r27-1 src base\n#actor GPU-09/claude\n')

    def test_without_actor(self):
        d, files = self.write_req('')
        self.assertEqual(files, ['r.req'])
        self.assertEqual(open(os.path.join(d, 'r.req')).read(), 'cycle r27-1 src base\n')


if __name__ == '__main__':
    unittest.main(verbosity=1)
