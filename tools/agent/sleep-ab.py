#!/usr/bin/env python3
"""A/B windows of system sleep on the cable (tasks/PWR-24.md).
sleep-ab.py UUID8 KEY --out DIR --task ID [--secs 90] [--order 0110] [--mask 23]
Screen off and nobody using the phone; stops when the first two windows had no sleep at all.
Every window sleeps through kern.sweet_sleep_on_ac=SECS, which ends by itself. Only KEY and kern.sweet_syssleep_wake
are changed; both go back by name, with a read-back, on every exit."""
import argparse, json, os, re, signal, subprocess, sys, time
TOOL = os.environ.get('PA27', 'pa27')
DATA = os.path.expanduser(os.environ.get('PADATA', '~/ios27-redfin-data'))
SC = '/var/local/bin/sctl'
WAKE = 'kern.sweet_syssleep_wake'
AC = 'kern.sweet_sleep_on_ac'
KEYS = ('kern.sweet_qmi_psave', 'kern.sweet_wlan_scan_sleep', 'kern.sweet_pdp_keep_sleep', 'kern.sweet_wlan_sleep_filter')
SNAP = ('syssleep_stats', 'syssleep_log', 'modem_msgs', 'modem_wakes', 'qmi_psave_stats', 'ipa_stats', 'wlan_stats', 'wlan_wakes')


def pa27(*a, t=40):
    try:
        r = subprocess.run([TOOL, *a], capture_output=True, text=True, timeout=t)
    except subprocess.TimeoutExpired:
        return 1, 'timeout'
    return r.returncode, r.stdout + r.stderr


def get(k):
    for _ in range(8):
        rc, o = pa27('sh', f'{SC} {k}')
        m = re.search(re.escape(k) + r': ?(.*)', o, re.S)
        if rc == 0 and m:
            f = re.search(r'(logs/pa-out/[^\]\s]*txt)', o)      # long output: the full text is in this file
            if f:
                s = open(os.path.join(DATA, f[1]), errors='replace').read()
                m = re.search(re.escape(k) + r': ?(.*)', s, re.S)
            return m[1].strip()
        time.sleep(4)
    raise RuntimeError(f'{k}: no answer')


def num(k):
    return int(get(k).split()[0])


def setk(k, v):
    rc, o = pa27('state', 'set', '--temp', k, str(v))
    if rc or num(k) != v:
        raise RuntimeError(f'set {k}={v}: {o[-200:]}')


def back(k, orig):
    pa27('state', 'revert', k)
    if num(k) != orig:
        pa27('sh', f'{SC} {k} {orig}')
    now = num(k)
    print(f'{k}: now {now}, was {orig}' + ('' if now == orig else '  NOT RESTORED'))


def ac_off():
    if num(AC):
        pa27('sh', f'{SC} {AC} 0')


def grab(d):
    os.makedirs(d, exist_ok=True)
    r = {}
    for s in SNAP:
        r[s] = get('kern.sweet_' + s)
        with open(f'{d}/{s}.txt', 'w') as f:
            f.write(r[s] + '\n')
    return r


def stats(s):
    r = {k: int(v) for k, v in re.findall(r'\b(sleeps|total_ms|pwr|alm|ipcc|usb|wlan|oth|data)=(\d+)', s)}
    r['err'] = int(re.search(r'\berr=(\d+)', s)[1])
    return r


def msgs(s):
    return {(a, b, c): (int(n), int(w)) for a, b, c, n, w in
            re.findall(r'^([0-9a-f]{2}) ([0-9a-f]{4}) (\d) (\d+) (\d+)', s, re.M)}


PAT = {
    'psave enter/exit/dropped/off/on/err': ('qmi_psave_stats', r'enter (\d+) exit (\d+) \| not delivered (\d+) \| NAS switches off (\d+) on (\d+) err (\d+)'),
    'data after sleep all/rx/keep/tx': ('ipa_stats', r'after sleep (\d+): rx (\d+) keep (\d+) tx only (\d+)'),
    'keep-alive sent/replies': ('ipa_stats', r'sent (\d+) replies (\d+)'),
    'scan in flight/stop/timeout/again': ('wlan_stats', r'slp scan (\d+) stop (\d+) tmo (\d+) again (\d+)'),
    'Wi-Fi packets sent/received': ('wlan_stats', r'tx (\d+)/\d+ fail \d+ rx (\d+)'),
    'scan watchdog': ('wlan_stats', r'wd (\d+)/(\d+)/(\d+)'),
}


def uptime():
    rc, o = pa27('sh', f'{SC} kern.boottime; /var/local/bin/toybox date +%s')
    m = re.search(r'kern\.boottime: *([0-9a-fA-F]{16})[0-9a-fA-F]*\s+(\d{9,})', o)
    return int(m[2]) - int.from_bytes(bytes.fromhex(m[1]), 'little') if m else None


def settle(limit, step):
    """Wait until Wi-Fi is quiet (two samples in a row under 3 packets/s) or the phone has been up for LIMIT s."""
    pk = lambda: sum(map(int, re.search(r'tx (\d+)/\d+ fail \d+ rx (\d+)', get('kern.sweet_wlan_stats')).groups()))
    t0, last, calm = time.time(), pk(), 0
    while calm < 2:
        up = uptime()
        if (up if up is not None else time.time() - t0) >= limit:
            print(f'settle: up {up} s, Wi-Fi quiet in {calm} of the last 2 samples')
            return
        t = time.time()
        time.sleep(step)
        now = pk()
        rate = (now - last) / (time.time() - t)
        calm, last = (calm + 1 if rate < 3 else 0), now
        print(f'settle: up {up} s, {rate:.1f} packets/s')
        sys.stdout.flush()
    print('settle: Wi-Fi is quiet')


def total(rows, secs):
    print('\nper value, all windows (an empty window is left out):')
    for v in sorted({r[0] for r in rows}):
        rs = [r for r in rows if r[0] == v and r[1]['sleeps']]
        if not rs:
            print(f'  {v}: no sleep')
            continue
        t = len(rs) * secs
        w = [r[1]['wlan'] for r in rs]
        kinds = {}
        for r in rs:
            for k, n in r[2].items():
                kinds[k] = kinds.get(k, 0) + n
        print(f"  {v}: {len(rs)} windows, asleep {sum(r[1]['total_ms'] for r in rs) / 10 / t:.0f} %, Wi-Fi wakes/h "
              f"{sum(w) * 3600 / t:.0f} (per window {w}), packets {[r[3] for r in rs]} | "
              + '; '.join(f'{k} {n}' for k, n in sorted(kinds.items(), key=lambda x: -x[1])[:10]))


def report(a, b, val, secs):
    x, y = stats(a['syssleep_stats']), stats(b['syssleep_stats'])
    d = {k: y[k] - x[k] for k in y}
    n = d['sleeps']
    log = [int(ms) for i, ms in re.findall(r'#(\d+) .*? slept (\d+) ms', b['syssleep_log']) if int(i) > x['sleeps']]
    print(f"value {val}: {n} sleeps, asleep {d['total_ms'] / 1000:.1f} of {secs} s ({d['total_ms'] / 10 / secs:.0f} %), "
          f"mean {d['total_ms'] / max(n, 1) / 1000:.2f} s, longest {max(log, default=0) / 1000:.1f} s "
          f"(from the last {len(log)} of {n}), psci err {d['err']}")
    print('  wakes/h: ' + ' '.join(f'{k} {d[k] * 3600 / secs:.0f}' for k in ('ipcc', 'data', 'wlan', 'alm', 'usb', 'pwr', 'oth')))
    for name, (s, p) in PAT.items():
        u, v = re.search(p, a[s]), re.search(p, b[s])
        print(f'  {name}: ' + (' '.join(str(int(j) - int(i)) for i, j in zip(u.groups(), v.groups())) if u and v else 'not in the stats'))
    m0, m1 = msgs(a['modem_msgs']), msgs(b['modem_msgs'])
    top = sorted(((v[1] - m0.get(k, (0, 0))[1], v[0] - m0.get(k, (0, 0))[0], k) for k, v in m1.items()), reverse=True)[:5]
    print('  modem wakes by svc/msg/kind (wakes, seen): ' + '; '.join(f"{'/'.join(k)} {w},{c}" for w, c, k in top if w))
    kinds = lambda s: {k: int(n) for k, n in re.findall(r'^(\S/\S/\S+) (\d+)$', s, re.M)}
    k0, k1 = kinds(a['wlan_wakes']), kinds(b['wlan_wakes'])
    print('  Wi-Fi wakes by kind/cast/ethertype/proto/port: ' + '; '.join(
        f'{k} {n}' for n, k in sorted(((v - k0.get(k, 0), k) for k, v in k1.items()), reverse=True) if n))
    print('  ' + b['wlan_wakes'].split(' | ')[1])
    sys.stdout.flush()
    pk = [sum(map(int, re.search(r'tx (\d+)/\d+ fail \d+ rx (\d+)', s['wlan_stats']).groups())) for s in (a, b)]
    return val, d, {k: n - k0.get(k, 0) for k, n in k1.items() if n > k0.get(k, 0)}, pk[1] - pk[0]


def main():
    p = argparse.ArgumentParser()
    p.add_argument('uuid')
    p.add_argument('key', choices=KEYS)
    p.add_argument('--secs', type=int, default=90)
    p.add_argument('--order', default='0110')
    p.add_argument('--mask', type=int, default=23)
    p.add_argument('--out', required=True)
    p.add_argument('--task', required=True, help='the lease is taken in this name')
    p.add_argument('--settle', type=int, default=300, help='wait for quiet Wi-Fi, at most until this uptime in s')
    p.add_argument('--step', type=int, default=10)
    a = p.parse_args()
    least = 1 if TOOL != 'pa27' else 20
    if not least <= a.secs <= 180 or not re.fullmatch('[0-7]+', a.order):
        sys.exit('bad --secs or --order')
    signal.signal(signal.SIGTERM, lambda *_: sys.exit(143))
    signal.signal(signal.SIGHUP, lambda *_: sys.exit(129))
    if len(a.uuid) < 8 or not get('kern.uuid').upper().startswith(a.uuid.upper()):
        sys.exit('another kernel is running: stop')
    with open(DATA + '/state/temp-overrides.json') as f:
        tmp = json.load(f)
    if any(k in tmp for k in (a.key, WAKE, AC)):
        sys.exit('a key already has a temp override: stop')
    if num(AC):
        sys.exit('sleep_on_ac is in use: stop')
    settle(a.settle, a.step)
    ttl = str(a.secs + 300)
    rc, o = pa27('lease', 'acquire', a.task, '--class', 'exclusive', '--ttl', ttl)
    if rc:
        sys.exit('no lease: ' + o[-200:])
    orig, rows = {}, []
    try:
        for k, v in ((WAKE, a.mask), (a.key, int(a.order[0]))):
            orig[k] = num(k)
            setk(k, v)
        for i, c in enumerate(a.order):
            pa27('lease', 'renew', a.task, '--ttl', ttl)
            if num(a.key) != int(c):
                setk(a.key, int(c))
            time.sleep(3)
            x = grab(f'{a.out}/{i}-{c}-before')
            rc, o = pa27('sh', f'{SC} {AC} {a.secs}')
            if rc:
                raise RuntimeError('window did not start: ' + o[-200:])
            time.sleep(a.secs + 5)
            if num(AC):
                raise RuntimeError('window did not end')
            rows.append(report(x, grab(f'{a.out}/{i}-{c}-after'), c, a.secs))
            if len(rows) == 2 and not any(x[1]['sleeps'] for x in rows):
                raise RuntimeError('no sleep in two windows: screen on, phone in use, or something holds sleep off')
    finally:
        if rows:
            total(rows, a.secs)
        for f in [ac_off] + [lambda k=k, v=v: back(k, v) for k, v in reversed(orig.items())] + \
                 [lambda: pa27('lease', 'release', a.task)]:
            try:
                f()
            except Exception as e:
                print('CLEAN-UP FAILED:', e)


if __name__ == '__main__':
    main()
