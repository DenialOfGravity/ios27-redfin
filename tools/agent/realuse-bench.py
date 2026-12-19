#!/usr/bin/env python3
"""realuse-bench.py: 180 Hz owner-style continuous-gesture benchmark (GPU-23).

    realuse-bench.py LABEL [--cases LIST] [--dur S] [--cold-cache] [--spec-async 0|1] [--task TASK]
    realuse-bench.py LABEL --no-run --klog FILE

Drives continuous, finger-down 180 Hz drags through the kernel's priority-92 touch
replayer (bsd/dev/sweet_usb.c `replay begin/add/go` via touch-replay.py), covering
the real-use patterns that single-fling scripts (transition-bench.py, --swipe round)
miss:
  home-today      Home Page 1 drag pulling Today View (x 430<->650, 2 s period)
  home-1icon      Home Page 1<->2 slow 1-icon drag (x 600<->380, 2 s period)
  home-full       Home Page 1<->2 fast full-width drag (x 950<->130, 2 s period)
  settings-top    Settings scrolled to top (Apple Account + large title) vertical wiggle
  settings-bottom Settings scrolled to bottom (Sounds & Haptics) vertical wiggle
  switcher        App Switcher entry + continuous horizontal drag (x 200<->880)
  return-home     Repeatedly open Settings and swipe back to Home with widgets (x3)

--cold-cache isolates backboardd's writable shader cache to a fresh temp directory
(/var/local/scratch/realuse-cold-cache) via `pa27 overlay set` (leaving /var/local/hmetal/cache
untouched and keeping /var/local/hmetal/cache-seed as shipped), restarts backboardd,
runs the cases, and restores the overlay + cleans up the temp dir in a finally block.

Appends one TSV row per case to $PF27/logs/realuse-bench.tsv.
"""
import argparse, datetime, importlib.util, math, os, re, statistics, subprocess, sys, time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from pf_env import env_pf, get_pf

PF = env_pf('PF27', 'PF') or get_pf()
PA = os.path.expanduser('~/bin/pa27')
STEP_US = 5556  # 180 Hz native digitizer cadence

spec = importlib.util.spec_from_file_location('tr', os.path.join(HERE, 'touch-replay.py'))
tr = importlib.util.module_from_spec(spec)
spec.loader.exec_module(tr)

ALL_CASES = ['home-today', 'home-1icon', 'home-full', 'settings-top', 'settings-bottom', 'switcher', 'cc', 'return-home']


def pa(*args, timeout=90):
    r = subprocess.run([PA, *args], capture_output=True, text=True, timeout=timeout,
                       env=dict(os.environ, PA_CAP_SKIP='1'))
    return (r.stdout + r.stderr).strip()


def write_tsv(path, rows):
    span = rows[-1][0] if rows else 0
    with open(path, 'w') as f:
        f.write(f'# source realuse-bench-gpu23\n# span_us {span}\n')
        for t, finger, down, x, y in rows:
            f.write(f'{t} {finger} {down} {x} {y} synth\n')
    return path


def gen_sine_drag(x0, x1, y0, y1, period_s=2.0, dur_s=10.0, t_start=0):
    rows = []
    n = int(dur_s * 1e6 / STEP_US)
    xm, xa = (x0 + x1) / 2.0, (x1 - x0) / 2.0
    ym, ya = (y0 + y1) / 2.0, (y1 - y0) / 2.0
    for i in range(n):
        t = t_start + i * STEP_US
        ph = 2.0 * math.pi * (i * STEP_US / 1e6) / period_s
        c = -math.cos(ph)
        x = int(round(xm + xa * c))
        y = int(round(ym + ya * c))
        rows.append((t, 0, 1, x, y))
    last = rows[-1]
    rows.append((last[0] + STEP_US, 0, 0, last[3], last[4]))
    return rows


def gen_switcher_drag(dur_s=10.0):
    rows = []
    t = 0
    n_up = int(350000 / STEP_US)
    for i in range(n_up):
        y = int(round(2320 + (1300 - 2320) * (i / max(n_up - 1, 1))))
        rows.append((t, 0, 1, 540, y))
        t += STEP_US
    n_hold = int(450000 / STEP_US)
    for _ in range(n_hold):
        rows.append((t, 0, 1, 540, 1300))
        t += STEP_US
    rows.append((t, 0, 0, 540, 1300))
    t += 600000
    rows.extend(gen_sine_drag(200, 880, 1200, 1200, period_s=2.0, dur_s=dur_s, t_start=t))
    return rows


def parse_klog(lines):
    re_fr = re.compile(
        r'SWEET SCANOUT: 5s frames: latches (\d+) \| vsyncs 1:(\d+) 2:(\d+) 3:(\d+) 4\+:(\d+) \| '
        r'p50 ([\d.]+) p95 ([\d.]+) max ([\d.]+) ms \| jitter (\d+) us \| repeats>=3 (\d+) \| pauses (\d+)'
    )
    re_s2l = re.compile(r'SWEET SCANOUT: 5s: frames (\d+) .*fence (\d+) us swap->latch (\d+) us max (\d+) us')
    re_tt = re.compile(
        r'SWEET TOUCH: 5s stages n (\d+) abandoned (\d+) \| p50/p95 ms: irq->hid ([\d.]+)/([\d.]+) \| '
        r'hid->submit ([\d.]+)/([\d.]+) \| submit->swapend ([\d.]+)/([\d.]+) \| '
        r'swapend->latch ([\d.]+)/([\d.]+) \| total ([\d.]+)/([\d.]+)'
    )
    re_gpu = re.compile(r'SWEET GPU: 5s: (\d+) submits .*GPU busy (\d+) ms \((\d+)%\), longest (\d+) us, mean (\d+) us;(.*)')
    re_lo = re.compile(r'left out \((\d+) so far\)')

    v = [0, 0, 0, 0]
    latches = pauses = 0
    max_ms = 0.0
    p95s, f_us, s2l_us, s2l_max = [], [], [], 0
    tt_n = 0
    tt_h2s50, tt_h2s95, tt_s2l50, tt_s2l95, tt_tot50, tt_tot95 = [], [], [], [], [], []
    gpu_sub = gpu_busy = gpu_long = gpu_win = 0
    gpu_procs = {}
    spec_cold = spec_cached = left_out_lines = 0
    spec_cold_ms = spec_max_ms = 0.0
    spec_sync_max_ms = 0.0
    lo_first = lo_last = None

    for ln in lines:
        m = re_fr.search(ln)
        if m and int(m.group(1)) > 0:
            latches += int(m.group(1))
            for i in range(4):
                v[i] += int(m.group(2 + i))
            p95s.append(float(m.group(7)))
            max_ms = max(max_ms, float(m.group(8)))
            pauses += int(m.group(11))
            continue
        m = re_s2l.search(ln)
        if m and int(m.group(1)) > 0:
            f_us.append(int(m.group(2)))
            s2l_us.append(int(m.group(3)))
            s2l_max = max(s2l_max, int(m.group(4)))
            continue
        m = re_tt.search(ln)
        if m and int(m.group(1)) > 0:
            tt_n += int(m.group(1))
            tt_h2s50.append(float(m.group(5)))
            tt_h2s95.append(float(m.group(6)))
            tt_s2l50.append(float(m.group(9)))
            tt_s2l95.append(float(m.group(10)))
            tt_tot50.append(float(m.group(11)))
            tt_tot95.append(float(m.group(12)))
            continue
        m = re_gpu.search(ln)
        if m:
            gpu_win += 1
            gpu_sub += int(m.group(1))
            gpu_busy += int(m.group(2))
            gpu_long = max(gpu_long, int(m.group(4)))
            for name, cnt, ms in re.findall(r'(\S+) (\d+)/(\d+)ms', m.group(6)):
                p = gpu_procs.setdefault(name, [0, 0])
                p[0] += int(cnt)
                p[1] += int(ms)
            continue
        if 'HakiosMetal[backboardd' in ln:
            if 'specialise (cached' in ln:
                spec_cached += 1
            elif 'specialise:' in ln or 'specialise (waited' in ln:
                is_cache_hit = '(from the cache' in ln or '(from a seed' in ln or '(from the memo' in ln
                mm = re.search(r'in ([\d.]+) ms', ln)
                ms = float(mm.group(1)) if mm else 0.0
                if is_cache_hit:
                    spec_cached += 1
                else:
                    spec_cold += 1
                    spec_cold_ms += ms
                    spec_max_ms = max(spec_max_ms, ms)
                    if 'specialise (waited' in ln:
                        spec_sync_max_ms = max(spec_sync_max_ms, ms)
            elif 'left out' in ln:
                left_out_lines += 1
                mm = re_lo.search(ln)
                if mm:
                    val = int(mm.group(1))
                    if lo_first is None:
                        lo_first = val
                    lo_last = val

    left_out = (lo_last - lo_first + 1) if (lo_first is not None and lo_last >= lo_first) else left_out_lines
    med = lambda xs: statistics.median(xs) if xs else 0.0
    n = max(latches, 1)
    h3 = v[2] + v[3]
    late2 = v[1] + h3
    procs = ' '.join(f'{k}={val[0]}/{val[1]}ms' for k, val in sorted(gpu_procs.items(), key=lambda kv: -kv[1][1])[:4])
    return dict(
        latches=latches, v=v, v1_pct=100 * v[0] / n, v2_pct=100 * v[1] / n,
        late2_pct=100 * late2 / n, h3_pct=100 * h3 / n, v4=v[3],
        max_ms=max_ms, p95_med=med(p95s), pauses=pauses,
        fence_ms=med(f_us) / 1000, s2l_ms=med(s2l_us) / 1000, s2l_max_ms=s2l_max / 1000,
        tt_n=tt_n, h2s50=med(tt_h2s50), h2s95=med(tt_h2s95),
        ts2l50=med(tt_s2l50), ts2l95=med(tt_s2l95),
        tot50=med(tt_tot50), tot95=med(tt_tot95),
        gpu_sub=gpu_sub, gpu_busy=gpu_busy, gpu_long_ms=gpu_long / 1000,
        gpu_pct=100.0 * gpu_busy / max(gpu_win * 5000, 1), procs=procs,
        spec_cold=spec_cold, spec_cold_ms=spec_cold_ms, spec_max_ms=spec_max_ms,
        spec_sync_max_ms=spec_sync_max_ms, spec_cached=spec_cached, left_out=left_out
    )


def gen_cc_drag(dur_s=10.0):
    rows = []
    t = 0
    # Pull Control Center down from top-right (1000, 8) -> (1000, 1250) in 320 ms, release
    n_dn = int(320000 / STEP_US)
    for i in range(n_dn):
        y = int(round(8 + (1250 - 8) * (i / max(n_dn - 1, 1))))
        rows.append((t, 0, 1, 1000, y))
        t += STEP_US
    rows.append((t, 0, 0, 1000, 1250))
    t += 500000
    # Continuous vertical wiggle/drag inside Control Center (exercises CC Liquid Glass & backdrops)
    rows.extend(gen_sine_drag(540, 540, 1600, 900, period_s=1.8, dur_s=dur_s, t_start=t))
    return rows


def is_cc(ui):
    return any(k in ui for k in ('Control Center', 'Connectivity', 'Screen Mirroring', 'Orientation Lock', 'Focus'))


def ui_summary(ui):
    lines = [l.strip() for l in ui.splitlines() if l.strip()]
    head = lines[0] if lines else 'empty'
    flags = []
    if 'val="Active"' in ui:
        flags.append('SWITCHER')
    if is_cc(ui):
        flags.append('CC')
    elif 'Search" val="Page 1 of' in ui:
        flags.append('PAGE1')
    elif 'Search" val="Page 2 of' in ui:
        flags.append('PAGE2')
    if 'Apple Account' in ui:
        flags.append('SETTINGS_TOP')
    if 'Sounds & Haptics' in ui:
        flags.append('SETTINGS_BOT')
    return f"{head} [{' '.join(flags) or 'OTHER'}]"


def is_home_page1(ui):
    return (
        'com.apple.springboard' in ui
        and 'Search" val="Page 1 of' in ui
        and '"Settings"' in ui
        and 'val="Active"' not in ui
        and not is_cc(ui)
    )


def open_cc():
    go_home()
    for _ in range(3):
        pa('swipe', '1000', '8', '1000', '1250', '280')
        time.sleep(1.0)
        ui = pa('ui')
        if is_cc(ui):
            return ui
    ui = pa('ui')
    if not is_cc(ui):
        raise RuntimeError(f'open_cc failed to open Control Center: {ui_summary(ui)}')
    return ui


def go_home(strict=True):
    for attempt in range(6):
        ui = pa('ui')
        if is_home_page1(ui):
            return ui
        if is_cc(ui):
            pa('swipe', '540', '2330', '540', '1200', '160')
            time.sleep(1.0)
            continue
        if 'val="Active"' in ui:
            # App Switcher: swipe up from bottom edge to dismiss switcher to Home
            pa('swipe', '540', '2320', '540', '900', '200')
            time.sleep(1.2)
            continue
        if 'com.apple.springboard' in ui and 'Search" val="Page 2 of' in ui:
            pa('swipe', '180', '1200', '900', '1200', '220')
            time.sleep(1.0)
            continue
        if 'com.apple.springboard' in ui and 'Search" val="Page 1 of' not in ui:
            # Today View, Notification Center, or Spotlight
            pa('swipe', '900', '1200', '180', '1200', '220')
            time.sleep(0.9)
            ui2 = pa('ui')
            if not is_home_page1(ui2):
                pa('swipe', '540', '2320', '540', '900', '200')
                time.sleep(1.0)
            continue
        # Open app or lock screen -> Home swipe up
        pa('swipe', '540', '2320', '540', '900', '200')
        time.sleep(1.2)
    ui = pa('ui')
    if strict and not is_home_page1(ui):
        raise RuntimeError(f'go_home failed to reach Home Page 1: {ui_summary(ui)}')
    return ui


def open_settings_top():
    go_home()
    ui = pa('ui')
    m = re.search(r'\((\d+),(\d+)\).*?"Settings"', ui)
    if m:
        pa('tap', m.group(1), m.group(2))
    else:
        pa('tap', '413', '1669')
    time.sleep(2.0)
    for _ in range(5):
        ui = pa('ui')
        if 'Apple Account' in ui:
            return True
        pa('swipe', '540', '500', '540', '1900', '180')
        time.sleep(0.45)
    return 'Apple Account' in pa('ui')


def scroll_settings_bottom():
    for _ in range(5):
        pa('swipe', '540', '1800', '540', '400', '180')
        time.sleep(0.35)
    time.sleep(0.8)


def run_replay_case(name, tsv_path, out_dir):
    time.sleep(5.5)
    kl = tr.Klog()
    tr.upload(tsv_path, kl)
    kl.lines()

    all_lines = []
    tr.send('replay go 500')
    ln, _ = kl.wait(r'SWEET REPLAY: start (\d+) samples T0 (\d+)', 15)
    if ln:
        all_lines.append(ln)
    _, rows = tr.load(tsv_path)
    span = rows[-1][0] / 1e6 if rows else 0
    end_t = time.time() + span + 6.0
    got_done = False
    while time.time() < end_t:
        for l in kl.lines():
            all_lines.append(l)
            if 'SWEET REPLAY: done' in l or 'SWEET REPLAY: stopped' in l:
                got_done = True
                end_t = min(end_t, time.time() + 5.5)
        time.sleep(0.1)

    with open(os.path.join(out_dir, f'klog_{name}.txt'), 'w') as f:
        f.write('\n'.join(all_lines) + '\n')
    return parse_klog(all_lines), got_done


def run_return_home_case(out_dir):
    go_home()
    time.sleep(5.5)
    kl = tr.Klog()
    all_lines = []
    for _ in range(3):
        pa('tap', '413', '1669')  # Settings
        time.sleep(1.5)
        pa('swipe', '540', '2320', '540', '900', '200')  # return Home with widgets
        time.sleep(1.8)
        all_lines.extend(kl.lines())
    end_t = time.time() + 5.5
    while time.time() < end_t:
        all_lines.extend(kl.lines())
        time.sleep(0.2)
    with open(os.path.join(out_dir, 'klog_return-home.txt'), 'w') as f:
        f.write('\n'.join(all_lines) + '\n')
    return parse_klog(all_lines), True


def fmt_row(label, case, s):
    return (
        f"{label}\t{case}\t{datetime.datetime.now():%m-%d %H:%M}\t"
        f"latches {s['latches']}\t1v {s['v1_pct']:.1f}%\tlate>=2v {s['late2_pct']:.1f}%\t"
        f"hitch3+ {s['h3_pct']:.1f}%\t4+v {s['v4']}\tmax {s['max_ms']:.1f}ms\tpauses {s['pauses']}\t"
        f"s2l {s['s2l_ms']:.1f}/{s['s2l_max_ms']:.1f}ms\t"
        f"touch(n={s['tt_n']}) h2s {s['h2s50']:.1f}/{s['h2s95']:.1f} "
        f"s2l {s['ts2l50']:.1f}/{s['ts2l95']:.1f} tot {s['tot50']:.1f}/{s['tot95']:.1f}ms\t"
        f"gpu {s['gpu_busy']}ms longIB {s['gpu_long_ms']:.1f}ms\t"
        f"spec cold {s['spec_cold']}({s['spec_cold_ms']:.0f}ms,max={s['spec_max_ms']:.0f}ms,syncMax={s['spec_sync_max_ms']:.0f}ms) "
        f"cached {s['spec_cached']} left_out {s['left_out']}\t"
        f"{s['procs']}"
    )


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('label')
    ap.add_argument('--cases', default=','.join(ALL_CASES))
    ap.add_argument('--dur', type=float, default=10.0)
    ap.add_argument('--out-dir')
    ap.add_argument('--cold-cache', action='store_true')
    ap.add_argument('--spec-async', choices=['keep', '0', '1'], default='keep')
    ap.add_argument('--task', default='GPU-23')
    ap.add_argument('--no-run', action='store_true')
    ap.add_argument('--klog')
    a = ap.parse_args()

    if a.no_run:
        if not a.klog:
            ap.error('--no-run requires --klog FILE')
        with open(a.klog, errors='replace') as f:
            s = parse_klog(f.readlines())
        print(fmt_row(a.label, 'klog', s))
        return

    cases = [c.strip() for c in a.cases.split(',') if c.strip()]
    out_dir = a.out_dir or os.path.join(PF, 'logs', 'realuse-bench', f"{a.label}-{datetime.datetime.now():%m%d-%H%M%S}")
    os.makedirs(out_dir, exist_ok=True)

    cold_dir = '/var/local/scratch/realuse-cold-cache'
    used_overlay = False
    try:
        if a.cold_cache or a.spec_async != 'keep':
            used_overlay = True
            if a.cold_cache:
                pa('sh', f'rm -rf {cold_dir} && mkdir -p {cold_dir} && chmod 1777 {cold_dir}')
                pa('overlay', 'set', '--no-restart', a.task,
                   '/var/local/hmetal/env:backboardd:HAKIOS_METAL_CACHE', cold_dir)
            if a.spec_async != 'keep':
                pa('overlay', 'set', '--no-restart', a.task,
                   '/var/local/hmetal/env:backboardd:HM_SPEC_ASYNC', a.spec_async)
            pa('sh', '/var/local/bin/psx -k backboardd')
            time.sleep(8.0)  # allow backboardd + SpringBoard to respawn cleanly

        pa('wake')
        time.sleep(1.5)
        tsvs = {
            'home-today': write_tsv(os.path.join(out_dir, 'home-today.tsv'), gen_sine_drag(430, 650, 1200, 1200, 2.0, a.dur)),
            'home-1icon': write_tsv(os.path.join(out_dir, 'home-1icon.tsv'), gen_sine_drag(600, 380, 1200, 1200, 2.0, a.dur)),
            'home-full': write_tsv(os.path.join(out_dir, 'home-full.tsv'), gen_sine_drag(950, 130, 1200, 1200, 2.0, a.dur)),
            'settings-top': write_tsv(os.path.join(out_dir, 'settings-top.tsv'), gen_sine_drag(540, 540, 1500, 900, 1.6, a.dur)),
            'settings-bottom': write_tsv(os.path.join(out_dir, 'settings-bottom.tsv'), gen_sine_drag(540, 540, 1500, 900, 1.6, a.dur)),
            'switcher': write_tsv(os.path.join(out_dir, 'switcher.tsv'), gen_switcher_drag(a.dur)),
            'cc': write_tsv(os.path.join(out_dir, 'cc.tsv'), gen_sine_drag(540, 540, 1500, 900, 1.6, a.dur)),
        }

        tsv_log = os.path.join(PF, 'logs', 'realuse-bench.tsv')
        in_settings = False
        print(f"# realuse-bench {a.label} (cold={a.cold_cache}, spec_async={a.spec_async}) -> {out_dir}", flush=True)
        for c in cases:
            if c == 'return-home':
                ui = go_home()
                print(f"# start {c}: {ui_summary(ui)}", flush=True)
                s, done = run_return_home_case(out_dir)
                in_settings = False
            elif c in tsvs:
                if c.startswith('home-'):
                    ui = go_home()
                    in_settings = False
                elif c == 'settings-top':
                    ok = open_settings_top()
                    ui = pa('ui')
                    if not ok:
                        print(f"WARNING: Apple Account not visible at Settings top ({ui_summary(ui)})", file=sys.stderr)
                    in_settings = True
                elif c == 'settings-bottom':
                    if not in_settings:
                        open_settings_top()
                        in_settings = True
                    scroll_settings_bottom()
                    ui = pa('ui')
                elif c == 'switcher':
                    ui = go_home()
                    in_settings = False
                elif c == 'cc':
                    ui = open_cc()
                    in_settings = False
                print(f"# start {c}: {ui_summary(ui)}", flush=True)
                s, done = run_replay_case(c, tsvs[c], out_dir)
                if c in ('switcher', 'cc'):
                    go_home(strict=False)
            else:
                print(f"unknown case: {c}", file=sys.stderr)
                continue

            row = fmt_row(a.label, c, s)
            print(row, flush=True)
            with open(tsv_log, 'a') as f:
                f.write(row + '\n')
    finally:
        if used_overlay:
            pa('overlay', 'drop', a.task)
            if a.cold_cache:
                pa('sh', f'rm -rf {cold_dir}')
            pa('sh', '/var/local/bin/psx -k backboardd')
            time.sleep(5.0)


if __name__ == '__main__':
    main()
