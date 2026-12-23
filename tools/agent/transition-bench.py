#!/usr/bin/env python3
"""transition-bench.py: Lock/Home/NC/CC transition benchmark from the kernel's 5 s telemetry (GPU-07).

    transition-bench.py LABEL [--rounds N] [--settle S] [--no-run --from T0 --to T1 [--netlog F]]

Drives a fixed gesture script through `pa27 swipe` / `pa27 key` (kernel command server: no SSH, no sysctl
writes, so it works where fpsbench v4 / pa trace do not on iOS 27.3), then reads the netlog lines the kernel
prints every 5 s inside the run's wall-clock window:
  SWEET GPU: 5s: N submits ..., GPU busy N ms (N%), longest N us, mean N us; PROC n/ms ...
  SWEET SCANOUT: 5s: ... swap->latch N us max N us ... chain A-B
  SWEET SCANOUT: 5s frames: latches N | vsyncs 1:a 2:b 3:c 4+:d | p50 .. p95 .. max .. ms | ... touch->latch ...
and prints one summary row (also appended to $PF/logs/transition-bench.tsv): latched frames, share of frames that
took 3+ vsyncs (hitches), worst frame interval, worst swap->latch, GPU busy %, longest single IB, and per-process
IB counts / GPU ms (MercuryPosterExtension vs backboardd vs SpringBoard). kern.sweet_surf_coh_stats and
kern.sweet_gpu_slumber_stats are read before and after (sctl over pa27 sh) for the IOSurfaceLock-wait and GMU
slumber deltas.

Gestures per round (panel px, 1080x2340 portrait): wake (power only when the display is off), Lock -> Home
(swipe up from the bottom edge), Home pages right/left x2, Notification Centre down + up, Control Centre down +
home-gesture close, then lock (power) so the next round starts from the Lock Screen again.
"""
import argparse, datetime, os, re, subprocess, sys, time

PA = os.path.expanduser('~/bin/pa27')
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from pf_env import env_pf, get_pf
PF = env_pf('PF27', 'PF') or get_pf()

ROUND = [
    ('home', 'swipe 540 2330 540 1100 220', 1.6),
    ('page', 'swipe 900 1200 180 1200 250', 1.0),
    ('page', 'swipe 180 1200 900 1200 250', 1.0),
    ('page', 'swipe 900 1200 180 1200 250', 1.0),
    ('page', 'swipe 180 1200 900 1200 250', 1.0),
    ('nc', 'swipe 300 8 300 1500 260', 1.4),
    ('nc', 'swipe 540 2330 540 1300 160', 1.4),
    ('cc', 'swipe 1000 8 1000 1250 260', 1.4),
    ('cc', 'swipe 540 2330 540 1500 140', 1.4),
]


def pa(*args, timeout=60):
    r = subprocess.run([PA, *args], capture_output=True, text=True, timeout=timeout,
                       env=dict(os.environ, PA_CAP_SKIP='1'))
    return r.stdout + r.stderr


def sctl(name):
    out = pa('sh', f'/var/local/bin/sctl {name}')
    return out.strip().split(': ', 1)[-1]


def latest_netlog():
    d = os.path.join(PF, 'logs')
    return max((os.path.join(d, f) for f in os.listdir(d) if f.startswith('netlog-') and f.endswith('.txt')),
               key=os.path.getmtime)


def display_on():
    """The panel's state by the kernel's last sleep-blank line (True when there is none: it is lit at boot)."""
    last = b''
    with open(latest_netlog(), 'rb') as f:
        for line in f:
            if b'SWEET FB sleep-blank o' in line:
                last = line
    return b'sleep-blank on' not in last


def set_display(on):
    """The power key only toggles: started with the panel dark, a run used to send every swipe to a dark screen."""
    for _ in range(3):
        if display_on() == on:
            return
        pa('key', '0', '100')
        time.sleep(1.5)
    if display_on() != on:
        sys.exit(f'the display did not go {"on" if on else "off"}: no benchmark')


def ts(line):
    try:
        return datetime.datetime.strptime(line[:23], '%Y-%m-%d %H:%M:%S.%f').timestamp()
    except ValueError:
        return None


def parse(path, t0, t1):
    gpu = dict(n=0, busy_ms=0, longest_us=0, submits=0, procs={})
    sc = dict(latched=0, v1=0, v2=0, v3=0, v4=0, max_ms=0.0, p95=[], s2l_max_us=0, s2l=[], chain_max=0,
              act=0, act_v2=0, act_v3=0, act_v4=0, act_p50=[])
    wake = dict(keys=[], on=[], gpu=[])           # key-down while off -> display on / GPU awake (ms)
    # GPU-09: on-CPU ms per class on gold (CPU6) / prime (CPU7) / little (CPU0-5), and kern.sweet_ui_rebal counters
    cpu = dict(display=[0, 0, 0], rs=[0, 0, 0], appmain=[0, 0, 0], rebal=[0] * 8)
    re_b2 = re.compile(r'SWEET UI: bigcore2 5s: ms gold/prime/little: display (\d+)/(\d+)/(\d+) '
                       r'render-server (\d+)/(\d+)/(\d+)')
    re_am = re.compile(r'SWEET UI: appmain 5s: ms gold/prime/little (\d+)/(\d+)/(\d+)')
    re_rb = re.compile(r'SWEET UI: rebal 5s: hold set (\d+) ran-on-target (\d+) ran-elsewhere (\d+) cleared-on-block '
                       r'(\d+) \| pull sent (\d+) landed-big (\d+) \| mode \d+ \| requeued (\d+) expired (\d+)')
    re_key = re.compile(r'SWEET HID: key 0x30 down')
    re_on = re.compile(r'SWEET FB: display (on|off)')
    re_wk = re.compile(r'SWEET GPU: wake: done in (\d+) ms')
    disp_off = False
    pend = None
    re_gpu = re.compile(r'SWEET GPU: 5s: (\d+) submits .*GPU busy (\d+) ms \((\d+)%\), longest (\d+) us, mean (\d+) us;(.*)')
    re_fr = re.compile(r'SWEET SCANOUT: 5s frames: latches (\d+) \| vsyncs 1:(\d+) 2:(\d+) 3:(\d+) 4\+:(\d+) \| '
                       r'p50 ([\d.]+) p95 ([\d.]+) max ([\d.]+) ms(?:.*touch->latch n (\d+))?')
    re_s2l = re.compile(r'SWEET SCANOUT: 5s: frames (\d+) .*swap->latch (\d+) us max (\d+) us.*chain (\d+)-(\d+)')
    with open(path, errors='replace') as f:
        for line in f:
            t = ts(line)
            if t is None or t < t0 or t > t1 + 6:      # the 5 s window that ends just after t1 still counts
                continue
            m = re_on.search(line)
            if m:
                disp_off = m.group(1) == 'off'
                if m.group(1) == 'on' and pend is not None:
                    wake['on'].append((t - pend[0]) * 1000)
                    pend[1] = True
                continue
            if re_key.search(line) and disp_off:
                if pend is not None and not pend[2]:
                    wake['gpu'].append(None)
                pend = [t, False, False]
                wake['keys'].append(t)
                continue
            m = re_wk.search(line)
            if m and pend is not None and not pend[2] and t - pend[0] < 2:
                wake['gpu'].append((t - pend[0]) * 1000)
                pend[2] = True
                continue
            m = re_b2.search(line)
            if m:
                v = [int(x) for x in m.groups()]
                for i in range(3):
                    cpu['display'][i] += v[i]
                    cpu['rs'][i] += v[3 + i]
                continue
            m = re_am.search(line)
            if m:
                for i in range(3):
                    cpu['appmain'][i] += int(m.group(1 + i))
                continue
            m = re_rb.search(line)
            if m:
                for i in range(8):
                    cpu['rebal'][i] += int(m.group(1 + i))
                continue
            m = re_gpu.search(line)
            if m:
                gpu['n'] += 1
                gpu['submits'] += int(m.group(1))
                gpu['busy_ms'] += int(m.group(2))
                gpu['longest_us'] = max(gpu['longest_us'], int(m.group(4)))
                for name, n, ms in re.findall(r'(\S+) (\d+)/(\d+)ms', m.group(6)):
                    p = gpu['procs'].setdefault(name, [0, 0])
                    p[0] += int(n)
                    p[1] += int(ms)
                continue
            m = re_fr.search(line)
            if m and int(m.group(1)):
                sc['latched'] += int(m.group(1))
                for i, k in enumerate(('v1', 'v2', 'v3', 'v4')):
                    sc[k] += int(m.group(2 + i))
                sc['p95'].append(float(m.group(7)))
                sc['max_ms'] = max(sc['max_ms'], float(m.group(8)))
                if int(m.group(1)) >= 40:              # an animating window, not an idle Lock Screen
                    sc['act'] += int(m.group(1))
                    sc['act_v2'] += int(m.group(3))
                    sc['act_v3'] += int(m.group(4))
                    sc['act_v4'] += int(m.group(5))
                    sc['act_p50'].append(float(m.group(6)))
                if m.group(9) is not None and int(m.group(9)) > 0:  # touch-active window (excludes idle 11.2 Hz Clock)
                    sc['ta'] = sc.get('ta', 0) + int(m.group(1))
                    sc['ta_v2'] = sc.get('ta_v2', 0) + int(m.group(3))
                    sc['ta_v3'] = sc.get('ta_v3', 0) + int(m.group(4))
                    sc['ta_v4'] = sc.get('ta_v4', 0) + int(m.group(5))
                continue
            m = re_s2l.search(line)
            if m and int(m.group(1)):
                sc['s2l'].append(int(m.group(2)))
                sc['s2l_max_us'] = max(sc['s2l_max_us'], int(m.group(3)))
                sc['chain_max'] = max(sc['chain_max'], int(m.group(5)))
    return gpu, sc, wake, cpu


def cpu_cols(cpu):
    def one(name, v):
        t = max(sum(v), 1)
        return f'{name} {v[0]}/{v[1]}/{v[2]}ms ({100 * v[2] / t:.0f}% little)'
    rb = cpu['rebal']
    out = (f"cpu g/p/l {one('display', cpu['display'])} {one('rs', cpu['rs'])} "
           f"{one('appmain', cpu['appmain'])}")
    if any(rb):
        out += (f"\trebal hold {rb[0]} on-target {rb[1]} elsewhere {rb[2]} | pull {rb[4]} landed {rb[5]} "
                f"requeued {rb[6]} expired {rb[7]}")
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('label')
    ap.add_argument('--rounds', type=int, default=3)
    ap.add_argument('--settle', type=float, default=6.0)
    ap.add_argument('--no-run', action='store_true')
    ap.add_argument('--from', dest='t0', type=float)
    ap.add_argument('--to', dest='t1', type=float)
    ap.add_argument('--netlog')
    a = ap.parse_args()
    before = {}
    if not a.no_run:
        before = {k: sctl(k) for k in ('kern.sweet_surf_coh_stats', 'kern.sweet_gpu_slumber_stats')}
        time.sleep(a.settle)                        # start on a 5 s boundary's worth of idle
        a.t0 = time.time()
        set_display(True)
        a.t0 = time.time()
        for r in range(a.rounds):
            set_display(True)
            pa('key', '0', '100')                     # display off (lock) ...
            time.sleep(3.5)                           # ... long enough for the GMU to slumber (1 s idle + margin)
            pa('key', '0', '100')                     # ... and on again: the wake being measured
            time.sleep(1.8)
            for _, cmd, wait in ROUND:
                pa(*cmd.split())
                time.sleep(wait)
        a.t1 = time.time()
        time.sleep(7)                               # let the last 5 s lines arrive
    gpu, sc, wake, cpu = parse(a.netlog or latest_netlog(), a.t0, a.t1)
    dur = max(a.t1 - a.t0, 1)
    n = max(sc['latched'], 1)
    hitch = sc['v3'] + sc['v4']
    procs = ' '.join(f'{k}={v[0]}/{v[1]}ms' for k, v in sorted(gpu['procs'].items(), key=lambda kv: -kv[1][1]))
    s2l_avg = sum(sc['s2l']) / len(sc['s2l']) / 1000 if sc['s2l'] else 0
    act = max(sc['act'], 1)
    p50s = sorted(sc['act_p50'])
    med = p50s[len(p50s) // 2] if p50s else 0
    avg = lambda xs: sum(xs) / len(xs) if xs else 0
    gw = [x for x in wake['gpu'] if x is not None]
    row = (f"{a.label}\t{datetime.datetime.now():%m-%d %H:%M}\t{dur:.0f}s\t"
           f"active frames {sc['act']}: 2v {100 * sc['act_v2'] / act:.1f}% 3v {100 * sc['act_v3'] / act:.1f}% "
           f"4+v {100 * sc['act_v4'] / act:.1f}% median-p50 {med:.1f}ms\t"
           f"wakes {len(wake['keys'])}: key->display on {avg(wake['on']):.0f}ms key->GPU {avg(gw):.0f}ms ({len(gw)} slumber wakes)\t"
           f"frames {sc['latched']}\t"
           f"hitch3+ {hitch} ({100 * hitch / n:.1f}%)\t4+ {sc['v4']}\tworst {sc['max_ms']:.1f}ms\t"
           f"p95max {max(sc['p95'] or [0]):.1f}ms\tswap->latch avg {s2l_avg:.1f} max {sc['s2l_max_us'] / 1000:.1f}ms\t"
           f"chain<= {sc['chain_max']}\tgpu busy {gpu['busy_ms']}ms ({100 * gpu['busy_ms'] / (dur * 1000):.0f}%)\t"
           f"longest IB {gpu['longest_us'] / 1000:.1f}ms\t{cpu_cols(cpu)}\t{procs}")
    print(row)
    if sc.get('ta', 0):
        ta = sc['ta']
        ta_h3 = sc['ta_v3'] + sc['ta_v4']
        print(f"  touch-active (touch->latch n>0): frames {ta} | 2v {100*sc['ta_v2']/ta:.1f}% "
              f"3v {100*sc['ta_v3']/ta:.1f}% 4+v {100*sc['ta_v4']/ta:.1f}% ({sc['ta_v4']}) | "
              f"hitch3+ {ta_h3} ({100*ta_h3/ta:.1f}%)")
    if before:
        for k, v in before.items():
            print(f'{k}\n  before: {v}\n  after:  {sctl(k)}')
    with open(os.path.join(PF, 'logs', 'transition-bench.tsv'), 'a') as f:
        f.write(row + '\n')


if __name__ == '__main__':
    main()
