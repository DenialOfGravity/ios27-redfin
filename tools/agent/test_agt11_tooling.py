#!/usr/bin/env python3
"""AGT-11: unit tests for tooling fixes (train bisect re-boot, state # comment skip, MCP guards, pa guards)."""
import importlib.util
import os
import re
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

HERE = os.path.dirname(os.path.realpath(__file__))
REPO = os.path.dirname(os.path.dirname(HERE))


def _load(rel_path, mod_name):
    spec = importlib.util.spec_from_file_location(mod_name, os.path.join(REPO, rel_path))
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


class TrainBisectRebootTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.repo = os.path.join(self.tmp.name, 'repo')
        self.work = os.path.join(self.tmp.name, 'work')
        self.pf = os.path.join(self.tmp.name, 'pf')
        os.makedirs(os.path.join(self.repo, 'xnu', 'src', 'bsd', 'dev'))
        os.makedirs(self.work)
        os.makedirs(os.path.join(self.pf, 'state'))
        self._git('init', '-q', '-b', 'main')
        self._git('config', 'user.name', 'test')
        self._git('config', 'user.email', 'test@local')
        self._git('config', 'core.hooksPath', '/dev/null')
        open(os.path.join(self.repo, 'xnu/src/bsd/dev/a.c'), 'w').write('int a = 0;\n')
        open(os.path.join(self.repo, 'xnu/src/bsd/dev/b.c'), 'w').write('int b = 0;\n')
        self._git('add', '-A')
        self._git('commit', '-qm', 'base')

        self.train = _load('tools/agent/train.py', 'train_agt11')
        self.train.PF = self.pf
        self.train.SEQ_PATH = os.path.join(self.pf, 'state', 'train-seq.json')

        self.cands = [
            self._make_cand('DSP-10', 'xnu/src/bsd/dev/a.c', 'int a = 1;\n', 'mdp'),
            self._make_cand('NET-10', 'xnu/src/bsd/dev/b.c', 'int b = 1;\n', 'bt'),
        ]

    def tearDown(self):
        self.tmp.cleanup()

    def _git(self, *args):
        subprocess.run(
            ['git', '-C', self.repo, '-c', 'user.name=t', '-c', 'user.email=t@t', '-c', 'core.hooksPath=/dev/null', *args],
            check=True, capture_output=True, text=True,
        )

    def _make_cand(self, task, rel, body, subsys):
        br = f'task/{task}'
        self._git('checkout', '-q', '-b', br, 'main')
        open(os.path.join(self.repo, rel), 'w').write(body)
        self._git('add', rel)
        self._git('commit', '-qm', f'{task}: change')
        sha = subprocess.check_output(['git', '-C', self.repo, 'rev-parse', 'HEAD'], text=True).strip()
        self._git('checkout', '-q', 'main')
        return {'task': task, 'ref': br, 'sha': sha, 'files': [rel], 'subsystems': [subsys]}

    def test_pairwise_conflict_reboots_first_half_before_ok(self):
        boots = []

        def runner(train_name, subset, manifest):
            tasks = [x['task'] for x in subset]
            boots.append(tasks)
            if len(tasks) == 2:
                return False, {'reason': 'panic', 'panic_text': 'panic(cpu 0): unknown', 'deterministic_panic': True}
            return True, {'image': train_name, 'manifest': manifest}

        res = self.train.run_train_with_bisect(self.repo, self.work, self.cands, boot_runner=runner, max_boots=4)
        self.assertTrue(res['ok'])
        self.assertEqual([x['task'] for x in res['booted']], ['DSP-10'])
        self.assertEqual([x[0]['task'] for x in res['evicted']], ['NET-10'])
        # Final boot MUST be the surviving set ['DSP-10'], not the evicted ['NET-10']!
        self.assertEqual(boots[-1], ['DSP-10'])
        self.assertEqual(res['boots_used'], 4)

    def test_second_half_crash_reboots_first_half_before_ok(self):
        boots = []

        def runner(train_name, subset, manifest):
            tasks = [x['task'] for x in subset]
            boots.append(tasks)
            if 'NET-10' in tasks:
                return False, {'reason': 'reset-to-fastboot', 'panic_text': 'panic(cpu 0): crash', 'deterministic_panic': True}
            return True, {'image': train_name, 'manifest': manifest}

        res = self.train.run_train_with_bisect(self.repo, self.work, self.cands, boot_runner=runner, max_boots=4)
        self.assertTrue(res['ok'])
        self.assertEqual([x['task'] for x in res['booted']], ['DSP-10'])
        self.assertEqual([x[0]['task'] for x in res['evicted']], ['NET-10'])
        # Phone crashed on NET-10, so DSP-10 MUST be re-booted before ok=True!
        self.assertEqual(boots[-1], ['DSP-10'])


class StateCommentSkipTest(unittest.TestCase):
    def test_load_flag_with_temps_skips_comments(self):
        st = _load('tools/agent/state.py', 'state_agt11')
        f = {
            'path': '/var/local/hmetal/env',
            'content': '# HM_SCALAR_ALU=0\n  # HM_TRACE=1\nFOO=1 # HM_SCALAR_ALU=0\nBAR=2\n',
        }
        out = st.load_flag_with_temps(f, {'/var/local/hmetal/env:HM_SCALAR_ALU': {'value': '1'}})
        lines = out.splitlines()
        self.assertEqual(lines[0], '# HM_SCALAR_ALU=0')
        self.assertEqual(lines[1], '  # HM_TRACE=1')
        self.assertEqual(lines[2], 'FOO=1 # HM_SCALAR_ALU=0')
        self.assertIn('HM_SCALAR_ALU=1', lines)

        # Updating an active variable still replaces it in place.
        out2 = st.load_flag_with_temps(f, {'/var/local/hmetal/env:BAR': {'value': '9'}})
        self.assertIn('BAR=9', out2.splitlines())
        self.assertNotIn('BAR=2', out2.splitlines())


class PaAndMcpAuditTest(unittest.TestCase):
    def test_pa_guards_oslog_framecap_and_usage(self):
        pa_text = Path(REPO, 'tools/agent/pa').read_text(encoding='utf-8')
        # Dual-boot OS guard includes awake, trace, session, fpsbench, handtrace
        m = re.search(r'pa_dispatch\(\).*?case \$act in\n\s+([^\n]+)\n\s+pa27_require_ios27', pa_text, re.S)
        self.assertIsNotNone(m)
        guarded = m.group(1)
        for cmd in ('awake', 'trace', 'session', 'fpsbench', 'handtrace'):
            self.assertIn(cmd, guarded)
        # pa_oslog quotes $proc
        self.assertIn('qproc=', pa_text)
        self.assertIn('/var/local/bin/oslog -t $secs $lv $qproc', pa_text)
        # pa_framecap traps EXIT, INT, TERM in addition to RETURN and preserves $? before cap_done
        self.assertIn('_framecap_on_exit() { local rc=$?; _framecap_cleanup; (exit "$rc"); cap_done; }', pa_text)
        self.assertIn('trap _framecap_on_exit EXIT', pa_text)
        self.assertIn("trap '_framecap_cleanup; exit 130' INT", pa_text)
        self.assertIn("trap '_framecap_cleanup; exit 143' TERM", pa_text)
        # Verify the exact _framecap_on_exit idiom preserves a non-zero exit code through EXIT trap
        r = subprocess.run(
            ['bash', '-c', (
                'cleaned=0; '
                'cap_done() { local rc=$?; exit "$rc"; }; '
                '_framecap_cleanup() { cleaned=1; return 0; }; '
                '_framecap_on_exit() { local rc=$?; _framecap_cleanup; (exit "$rc"); cap_done; }; '
                'trap _framecap_on_exit EXIT; '
                'exit 42'
            )],
            capture_output=True, text=True,
        )
        self.assertEqual(r.returncode, 42)
        # Key usage typo fixed
        self.assertIn('0 power, 1 vol+, 2 vol-, 3 home', pa_text)
        self.assertNotIn('1 vol+, 1 vol-', pa_text)

    def test_mcp_server_guards_and_doc_keys(self):
        srv_text = Path(REPO, 'tools/mcp/server.py').read_text(encoding='utf-8')
        self.assertIn('_bash_guard().check(command, str(cwd_path))', srv_text)
        self.assertIn('_check_safe_edit(target)', srv_text)
        self.assertIn('_check_safe_edit(file_path)', srv_text)
        self.assertIn('_check_safe_manage_dir(base, target', srv_text)
        # Stale doc keys removed from resource/tool descriptions
        doc_lines = [l for l in srv_text.splitlines() if 'Project documentation:' in l or 'Read core project docs' in l]
        self.assertEqual(len(doc_lines), 2, doc_lines)
        for line in doc_lines:
            for stale in ("'tools'", "'boot'", "'build'"):
                self.assertNotIn(stale, line)
        # Verify agent-bash-guard blocks relative rm -rf when cwd is passed
        guard = _load('tools/hooks/agent-bash-guard.py', 'guard_agt11')
        self.assertTrue(guard.check('rm -rf logs', guard.DATA))
        self.assertTrue(guard.check('rm -rf *', guard.HOME + '/wt27/GPU-47'))
        self.assertFalse(guard.check('rm -rf scratch-test/x', guard.DATA))
        self.assertTrue(guard._protected('logs', guard.State(guard.DATA)))
        self.assertTrue(guard._protected('.git', guard.State(guard.HOME + '/wt27/GPU-47')))
        self.assertFalse(guard._protected('build/out', guard.State(guard.HOME + '/wt27/GPU-47')))


if __name__ == '__main__':
    unittest.main()
