#!/usr/bin/env python3
"""test_dsp05.py: mkimage.py rtc_offset() picks the newest real 'SWEET RTC: time set to' offset (DSP-05)."""
import importlib.util
import os
import sys
import tempfile
import time
import unittest

HERE = os.path.dirname(os.path.realpath(__file__))
sys.path.insert(0, HERE)
spec = importlib.util.spec_from_file_location('mkimage', os.path.join(HERE, 'mkimage.py'))
mk = importlib.util.module_from_spec(spec)
spec.loader.exec_module(mk)


def line(t, rtc, off):
    return f'[ 573.436] SWEET RTC: time set to {t} (RTC {rtc}, offset {off}); the RTC is read-only, not kept\n'


class RtcOffset(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.old_p, mk.P = mk.P, self.tmp.name
        os.makedirs(os.path.join(self.tmp.name, 'logs', 'mon'))
        os.environ.pop('MKIMAGE_RTCOFF', None)

    def tearDown(self):
        mk.P = self.old_p
        os.environ.pop('MKIMAGE_RTCOFF', None)
        self.tmp.cleanup()

    def put(self, rel, text, age):
        p = os.path.join(self.tmp.name, 'logs', rel)
        open(p, 'w').write(text)
        t = time.time() - age
        os.utime(p, (t, t))

    def test_none_without_logs(self):
        self.assertIsNone(mk.rtc_offset()[0])

    def test_newest_file_last_line_wins(self):
        self.put('mon/klog-1.txt', line(1797534587, 206759, 1797327800), 100)
        self.put('mon/klog-2.txt', 'x\n' + line(1797552501, 224673, 1797327828) + line(1797552600, 224772, 1797327829), 10)
        self.assertEqual(mk.rtc_offset(), (1797327829, 'logs/mon/klog-2.txt'))

    def test_skips_implausible_offset(self):
        self.put('cycle-r27-9-klog.txt', line(500, 400, 100), 5)
        self.put('mon/klog-1.txt', line(1797534587, 206759, 1797327828), 50)
        self.assertEqual(mk.rtc_offset()[0], 1797327828)

    def test_env_override(self):
        self.put('mon/klog-1.txt', line(1797534587, 206759, 1797327828), 5)
        os.environ['MKIMAGE_RTCOFF'] = '0'
        self.assertIsNone(mk.rtc_offset()[0])
        os.environ['MKIMAGE_RTCOFF'] = '1700000000'
        self.assertEqual(mk.rtc_offset()[0], 1700000000)


if __name__ == '__main__':
    unittest.main()
