#!/usr/bin/env python3
"""Host unit tests for AGT-07 (iOS 27.3 debt cleanup in state/redfin.toml and tools/agent/).

Runs 100% on host in temp sandboxes; never touches $PF or the phone.
"""
from __future__ import annotations

import importlib.util
import os
import tempfile
import unittest

HERE = os.path.dirname(os.path.realpath(__file__))
REPO = os.path.dirname(os.path.dirname(HERE))


def load_module(name: str, filename: str):
    path = os.path.join(HERE, filename)
    spec = importlib.util.spec_from_file_location(name, path)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


class StateManifestAndDaemonTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.state = load_module('state_agt07', 'state.py')
        cls.manifest = cls.state.load_manifest(os.path.join(REPO, 'state', 'redfin.toml'))

    def test_redfin_toml_daemons_and_restarts(self):
        procs = {p['name'] for p in self.manifest.get('process', [])}
        self.assertIn('audiomxd', procs)
        self.assertIn('PosterBoard', procs)
        self.assertNotIn('mediaserverd', procs)

        bundles = {b['path']: b for b in self.manifest.get('bundle', [])}
        self.assertEqual(
            bundles['/System/Library/Audio/Plug-Ins/HAL/RedwoodAudio.driver'].get('restart'),
            'audiomxd',
        )

    def test_state_py_restart_and_processes(self):
        self.assertEqual(
            self.state.restart_of('/System/Library/Audio/Plug-Ins/HAL/RedwoodAudio.driver'),
            ['audiomxd'],
        )
        self.assertEqual(self.state.restart_of('/var/local/hmetal/env'), ['backboardd'])
        self.assertEqual(self.state.restart_of('/var/local/lib/SweetHaptics.dylib'), ['SpringBoard'])
        self.assertEqual(self.state.restart_of('/var/local/lib/NamiHaptics.dylib'), ['SpringBoard'])
        self.assertEqual(self.state.restart_of('/System/Library/Extensions/NamiMetal.bundle'), ['backboardd'])
        self.assertIn('audiomxd', self.state.PROCESSES)
        self.assertIn('PosterBoard', self.state.PROCESSES)
        for retired in ('mediaserverd', 'wland', 'sensd', 'fastrpcd', 'btd-bridge'):
            self.assertNotIn(retired, self.state.PROCESSES)

    def test_sysctl_expect_populated_and_checked(self):
        exp = self.manifest.get('sysctl_expect', {})
        expected_keys = {
            'nami.net.bt_ready': 1,
            'nami.display.fb_hz': 90,
            'nami.audio.ioaudio2': 1,
            'nami.input.nfc_id': 4,
            'nami.display.ubwc_disp': 1,
            'nami.sched.clpc': 3,             # KRN-07: SweetCLPC placement on the AMP kernel
            'nami.sched.ui_bigcore': 0,       # KRN-07: the sweet_ui big-core rules are on ice under SweetCLPC
            'nami.sched.ui_rebal': 0,
            'nami.usb.autoreattach': 1,
            'nami.cam.venus_kernel': 1,
            'nami.cam.vmmu': 1,
        }
        for k, v in expected_keys.items():
            self.assertEqual(exp.get(k), v, f'missing/wrong [sysctl_expect] {k}')

        # Verify compute_diff flags a regressed [sysctl_expect] value without reading host $PF
        lines = [
            '#sweetstate 1',
            f"H\tkern.uuid\t{self.manifest['boot']['kernel_uuid']}",
            f"H\tkern.bootargs\t{self.manifest['boot']['bootargs']}",
        ]
        for k, v in exp.items():
            val = 0 if k == 'nami.sched.clpc' else v   # a regressed value: SweetCLPC off
            lines.append(f'S\t{k}\t{val}')
        for i, p in enumerate(self.manifest['process'], 1):
            lines.append(f"P\t{i}\t1\t0\t-\t{p['name']}")
        lines.append('H\tend\t1')
        d = self.state.Dump('\n'.join(lines) + '\n')
        old_temp = self.state.TEMP
        try:
            with tempfile.TemporaryDirectory(prefix='agt07-state-') as td:
                self.state.TEMP = os.path.join(td, 'temp-overrides.json')
                dr = self.state.compute_diff(self.manifest, d)
        finally:
            self.state.TEMP = old_temp
        sctl_drift = [x for x in dr.items if x['kind'] == 'sysctl']
        self.assertEqual(len(sctl_drift), 1)
        self.assertEqual(sctl_drift[0]['path'], 'nami.sched.clpc')
        proc_drift = [x for x in dr.items if x['kind'] == 'process']
        self.assertEqual(proc_drift, [])


class TimebaseTb24Tests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.replay = load_module('replay_bench_agt07', 'replay-bench.py')
        cls.prof = load_module('sweet_prof_agt07', 'sweet-prof.py')

    def test_replay_detect_klog_hz_and_fidelity_tb24(self):
        # Under tb24=1 (24 MHz), T0=2_400_000_000 ticks corresponds to 100.000 s
        klog_24 = (
            '[  100.000] SWEET REPLAY: start 10 samples T0 2400000000\n'
            '[  105.200] exec Preferences\n'
        )
        self.assertEqual(self.replay.detect_klog_hz(klog_24, 2_400_000_000, 100.0), 24.0e6)
        status, cut, seen = self.replay.fidelity({'launches': [(5.0, 'Preferences')]}, klog_24)
        self.assertEqual(status, 'ok')
        self.assertIsNone(cut)
        self.assertEqual(seen, ['Preferences@5.2'])

        # Under tb24=0 (19.2 MHz), T0=1_920_000_000 ticks corresponds to 100.000 s
        klog_192 = (
            '[  100.000] SWEET REPLAY: start 10 samples T0 1920000000\n'
            '[  105.200] exec Preferences\n'
        )
        self.assertEqual(self.replay.detect_klog_hz(klog_192, 1_920_000_000, 100.0), 19.2e6)
        status, cut, seen = self.replay.fidelity({'launches': [(5.0, 'Preferences')]}, klog_192)
        self.assertEqual(status, 'ok')
        self.assertIsNone(cut)

    def test_sweet_prof_timebase_and_cache_path(self):
        self.assertAlmostEqual(self.prof.tb_ns_per_tick({'tb_num': 125, 'tb_den': 3}), 1000.0 / 24.0, places=6)
        self.assertAlmostEqual(self.prof.tb_ns_per_tick({'tb_num': 0, 'tb_den': 0}), 1000.0 / 24.0, places=6)
        self.assertTrue(self.prof.CACHE.endswith(os.path.join('logs', 'prof-symcache.tsv')))
        self.assertNotIn(os.path.join('tools', 'logs'), self.prof.CACHE)


class DscAndPathHygieneTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.pstk = load_module('pstk_agt07', 'pstk.py')
        cls.spindump = load_module('spindump_sym_agt07', 'spindump-sym.py')

    def test_dsc_defaults_target_ios27_arm64e(self):
        with tempfile.TemporaryDirectory(prefix='agt07-home-') as home:
            p1 = self.pstk.default_dsc(env={}, home=home)
            p2 = self.spindump.default_dsc(env={}, home=home)
            self.assertEqual(p1, os.path.join(home, 'redfin27-work/dsc/dyld_shared_cache_arm64e'))
            self.assertEqual(p2, p1)
            self.assertNotIn('redfin-work/dsc/', p1)

            # Picks mounted cryptex DSC when present
            cryptex = os.path.join(home, 'redfin27-work/mnt-cryptex/root/System/Library/Caches/com.apple.dyld')
            os.makedirs(cryptex, exist_ok=True)
            cand = os.path.join(cryptex, 'dyld_shared_cache_arm64e')
            with open(cand, 'wb') as f:
                f.write(b'dyld')
            self.assertEqual(self.pstk.default_dsc(env={}, home=home), cand)
            self.assertEqual(self.spindump.default_dsc(env={}, home=home), cand)

            # Honors DSC env override
            self.assertEqual(self.spindump.default_dsc(env={'DSC': '/custom/dsc'}, home=home), '/custom/dsc')

    def test_spindump_default_macho_dirs_latest_hmetal_mesa(self):
        with tempfile.TemporaryDirectory(prefix='agt07-pf-') as pf:
            old = os.path.join(pf, 'builds/hmetal-mesa/task_GPU-04-old')
            new = os.path.join(pf, 'builds/hmetal-mesa/task_GPU-09-new')
            os.makedirs(old)
            os.makedirs(new)
            os.utime(old, (1000, 1000))
            os.utime(new, (2000, 2000))
            dirs = self.spindump.default_macho_dirs(pf=pf)
            self.assertEqual(dirs, [new])

    def test_shell_and_tool_files_free_of_ios16_carryover(self):
        def read(rel):
            with open(os.path.join(REPO, rel), encoding='utf-8') as f:
                return f.read()

        pa_sh = read('tools/agent/phone-agent.sh')
        self.assertNotIn('ios-redfin-tree', pa_sh)
        self.assertIn('[ ! -f "$REPO/tools/flame-files.py" ]', pa_sh)

        for rel in (
            'tools/agent/sweetstate.sh',
            'tools/agent/prof/smoke.sh',
            'tools/agent/session-analyse.py',
            'tools/agent/sweetmon/fakephone.py',
            'tools/agent/preflight.req.txt',
        ):
            self.assertNotIn('mediaserverd', read(rel), f'stale mediaserverd in {rel}')

        hmv7 = read('tools/agent/localbuild/hmv7-sweep.sh')
        self.assertNotIn('DenialOfGravity/ios-redfin.git', hmv7)
        self.assertIn('redfin27-build', hmv7)

        sym = read('tools/agent/sym-setup.sh')
        self.assertIn('dyld_shared_cache_arm64e', sym)
        self.assertIn('redfin27-work', sym)

        ll = read('tools/agent/lastlog.sh')
        self.assertIn('/var/local/bin/pmem-dump', ll)
        self.assertIn('ticks_per_ms=24000', ll)


if __name__ == '__main__':
    unittest.main(verbosity=2)
