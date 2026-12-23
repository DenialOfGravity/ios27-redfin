#!/usr/bin/env python3
"""leg-ab.py SYSCTL --values 2,0 [--legs 4] [--secs 12]

CPU-01: interleaved A/B of one runtime sysctl while paging the Home screen, in one boot, about 15 s a leg (ABBA order).
Each leg counts only the kernel's 'SWEET SCANOUT: 5s frames' lines whose whole 5 s window lies inside the leg, plus
the CPU and temperature lines. The value is set with 'pa27 state set --temp' and reverted at the end. Take the lease
first. It unlocks with a home swipe before the first leg: a page swipe on the Lock Screen opens Camera, and the run
then measures Camera (this happened: tasks/CPU-01.md).
"""
import argparse
import datetime
import os
import re
import subprocess
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from pf_env import env_pf, get_pf
PF = env_pf('PF27', 'PF') or get_pf()
PA27 = os.path.expanduser('~/bin/pa27')
RE_T = re.compile(r'^(\d{4}-\d\d-\d\d \d\d:\d\d:\d\d\.\d+) ')
RE_F = re.compile(r'SCANOUT: 5s frames: latches (\d+) \| vsyncs 1:(\d+) 2:(\d+) 3:(\d+) 4\+:(\d+)')
RE_L = re.compile(r'touch->latch n (\d+) p50 ([\d.]+) p95 ([\d.]+) ms')
RE_C = re.compile(r'CPUFREQ: busy ([\d ]+)\| (\d+) \| (\d+) %')
RE_H = re.compile(r'THERMAL: silver [\d.]+ gold ([\d.]+) prime ([\d.]+)')


def pa27(*a):
    r = subprocess.run([PA27, *a], capture_output=True, text=True, timeout=60, env=dict(os.environ, PA_CAP_SKIP='1'))
    return r.stdout + r.stderr


def swipe(*a):
    # the kernel command server directly: 'pa27 swipe' also starts ssh + dash + sctl on the phone for every gesture
    subprocess.run([PA27, 'poke', 'swipe ' + ' '.join(map(str, a))], capture_output=True, timeout=60,
                   env=dict(os.environ, PA_CAP_SKIP='1', PA_POKE_WAIT='0'))


def pace(t0, n, step=0.95):
    """Gesture N starts at t0 + N * step whatever the PC is busy with."""
    time.sleep(max(0.0, t0 + n * step - time.time()))


def netlog(t0, t1):
    """The kernel's 5 s lines whose window started after t0 and ended before t1."""
    d = os.path.join(PF, 'logs')
    f = max((os.path.join(d, x) for x in os.listdir(d) if x.startswith('netlog-') and x.endswith('.txt')),
            key=os.path.getmtime)
    with open(f, errors='replace') as fh:
        for l in fh:
            m = RE_T.match(l)
            if m:
                t = datetime.datetime.strptime(m[1], '%Y-%m-%d %H:%M:%S.%f').timestamp()
                if t0 + 5.1 <= t <= t1 + 0.3:
                    yield l


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('sysctl')
    ap.add_argument('--values', required=True)
    ap.add_argument('--legs', type=int, default=4)
    ap.add_argument('--secs', type=float, default=12)
    a = ap.parse_args()
    vals = a.values.split(',')
    order = (vals + vals[::-1]) * (a.legs // (2 * len(vals)) + 1)
    print((pa27('wake').strip().splitlines() or ['?'])[-1])
    time.sleep(1.0)
    swipe(540, 2330, 540, 1100, 220)
    time.sleep(1.5)
    tot = {v: dict(f=[0] * 5, busy=[], gold=[], lat=[]) for v in vals}
    try:
        for i, v in enumerate(order[:a.legs]):
            pa27('state', 'set', a.sysctl, v, '--temp')
            t0 = time.time()
            n = 0
            while time.time() < t0 + a.secs:
                swipe(*((900, 1200, 180, 1200, 250) if n % 2 == 0 else (180, 1200, 900, 1200, 250)))
                n += 1
                pace(t0, n)
            t1, gest = time.time(), n
            time.sleep(0.4)
            r, leg = tot[v], [0] * 5
            for l in netlog(t0, t1):
                m = RE_F.search(l)
                if m:
                    leg = [x + int(y) for x, y in zip(leg, m.groups())]
                m = RE_L.search(l)
                if m and int(m[1]):
                    r['lat'].append((int(m[1]), float(m[2]), float(m[3])))
                m = RE_C.search(l)
                if m:
                    r['busy'].append(int(m[2]) + int(m[3]))
                m = RE_H.search(l)
                if m:
                    r['gold'].append(float(m[1]))
            r['f'] = [x + y for x, y in zip(r['f'], leg)]
            n = max(sum(leg[1:]), 1)
            print(f'leg {i} {a.sysctl}={v}: {leg[0]} latches, 2v {100 * leg[2] / n:.1f}%  '
                  f'3+v {100 * (leg[3] + leg[4]) / n:.1f}%, ' + f'{gest} gestures', flush=True)
    finally:
        print('reverted:', (pa27('revert', a.sysctl).strip().splitlines() or ['?'])[-1])
    for v, r in tot.items():
        f, n = r['f'], max(sum(r['f'][1:]), 1)
        k = max(sum(x[0] for x in r['lat']), 1)
        print(f'  touch->latch {a.sysctl}={v}: n {k}, mean of the 5 s medians {sum(x[0] * x[1] for x in r["lat"]) / k:.1f} ms, '
              f'of the p95s {sum(x[0] * x[2] for x in r["lat"]) / k:.1f} ms; medians {[x[1] for x in r["lat"]]}')
        print(f'TOTAL {a.sysctl}={v}: {f[0]} latches, 2v {100 * f[2] / n:.1f}%  3+v {100 * (f[3] + f[4]) / n:.1f}%  '
              f'big cores busy {sum(r["busy"]) / max(len(r["busy"]), 1):.0f}% (both added)  '
              f'gold {sum(r["gold"]) / max(len(r["gold"]), 1):.1f} C')


if __name__ == '__main__':
    main()
