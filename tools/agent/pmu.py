#!/usr/bin/env python3
"""pmu.py: CPU performance counters of the phone (kern.sweet_pmu, bsd/dev/sweet_pmu.c, GPU-32) as rates.

  pmu.py [--set 1..5] [--secs S] [--during CMD]   count for S seconds (CMD, a shell line on the PC, runs meanwhile,
                                                  e.g. 'pa27 swipe 900 1200 180 1200 150'), print the tables
  pmu.py --file SAVED                             the tables from a saved kern.sweet_pmu_stats
Sets: 1 stalls and misses, 2 TLB walks, 3 kernel share and exceptions, 4 caches, 5 bus. MPKI = per 1000 instructions.
Needs a kernel with kern.sweet_pmu; phone access goes through pa27 (PA_ACTOR as usual)."""
import argparse, os, subprocess, sys

HERE = os.path.dirname(os.path.abspath(__file__))
SETS = {
    1: ('INST FE_STALL BE_STALL BR_MISS L2_REFILL L3_REFILL', lambda c, e: [
        ('IPC', e[0] / c), ('FE%', 100 * e[1] / c), ('BE%', 100 * e[2] / c), ('brMPKI', 1e3 * e[3] / e[0]),
        ('L2MPKI', 1e3 * e[4] / e[0]), ('L3MPKI', 1e3 * e[5] / e[0])]),
    2: ('INST DTLB1 ITLB1 DWALK IWALK L2TLB', lambda c, e: [
        ('IPC', e[0] / c), ('dTLB1', 1e3 * e[1] / e[0]), ('iTLB1', 1e3 * e[2] / e[0]), ('dWALK', 1e3 * e[3] / e[0]),
        ('iWALK', 1e3 * e[4] / e[0]), ('L2TLB', 1e3 * e[5] / e[0])]),
    3: ('INST_EL1 CYC_EL1 EXC L1I_EL1 L1D_EL1 INST_EL0', lambda c, e: [
        ('kern%cyc', 100 * e[1] / c), ('kIPC', e[0] / max(e[1], 1)), ('uIPC', e[5] / max(c - e[1], 1)),
        ('kcyc/exc', e[1] / max(e[2], 1)), ('kL1iMPKI', 1e3 * e[3] / max(e[0], 1)),
        ('kL1dMPKI', 1e3 * e[4] / max(e[0], 1))]),
    4: ('INST L1I L1D L2D L2_REFILL MEM', lambda c, e: [
        ('IPC', e[0] / c), ('L1iMPKI', 1e3 * e[1] / e[0]), ('L1dMPKI', 1e3 * e[2] / e[0]),
        ('L2apki', 1e3 * e[3] / e[0]), ('L2MPKI', 1e3 * e[4] / e[0]), ('mem/ins', e[5] / e[0])]),
    5: ('INST L2_REFILL L3_REFILL BUS BUSCYC L2WB', lambda c, e: [
        ('IPC', e[0] / c), ('L2MPKI', 1e3 * e[1] / e[0]), ('L3MPKI', 1e3 * e[2] / e[0]),
        ('busPKI', 1e3 * e[3] / e[0]), ('buscyc%', 100 * e[4] / c), ('wbPKI', 1e3 * e[5] / e[0])]),
}


def show(text):
    text = text[text.index('set '):]
    lines = text.splitlines()
    h = lines[0].split()
    st, ms = int(h[1]), max(int(h[3]), 1)
    if st not in SETS:
        sys.exit('counters are off: ' + lines[0])
    calc = SETS[st][1]
    print('set %d (%s), %d ms' % (st, SETS[st][0], ms))
    head = None
    for l in lines[1:]:
        p = l.split()
        if not p or p[0] not in ('cpu', 'pid'):
            continue
        if p[0] == 'cpu':
            name, v, extra = 'cpu' + p[1], list(map(int, p[2:9])), ''
        else:
            name, v, extra = p[2] + '[' + p[1] + ']', list(map(int, p[4:11])), p[3]
        if v[0] < 1000 or v[1] == 0:
            continue
        cols = calc(v[0], v[1:])
        if head is None:
            head = '%-28s %-6s %9s ' % ('', 'cores', 'Mcyc/s') + ' '.join('%8s' % k for k, _ in cols)
            print(head)
        print('%-28s %-6s %9.1f ' % (name[:28], extra, v[0] / 1e3 / ms) + ' '.join('%8.2f' % x for _, x in cols))


def pa(cmd):
    return subprocess.run([os.path.join(HERE, 'pa'), 'sh', cmd], capture_output=True, text=True, timeout=90).stdout


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--set', type=int, default=1, choices=sorted(SETS))
    ap.add_argument('--secs', type=int, default=5)
    ap.add_argument('--during')
    ap.add_argument('--file')
    ap.add_argument('--save')
    a = ap.parse_args()
    if a.file:
        return show(open(a.file).read())
    bg = subprocess.Popen(a.during, shell=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL) if a.during else None
    s = '/var/local/bin/sctl kern.sweet_pmu'
    t = pa('%s %d; sleep %d; %s_stats; %s 0' % (s, a.set, a.secs, s, s))
    if bg:
        bg.wait()
    if a.save:
        open(a.save, 'w').write(t)
    if 'set ' not in t:
        sys.exit('no kern.sweet_pmu on this kernel? ' + t[:300])
    show(t)


if __name__ == '__main__':
    main()
