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

ALL_CASES = ['home-flicks', 'home-today', 'home-1icon', 'home-full', 'settings-top', 'settings-bottom', 'switcher', 'cc', 'return-home']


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


def gen_sine_drag(x0, x1, y0, y1, period_s=2.0, dur_s=12.0, t_start=0, waveform='triangle', allow_stationary=False):
    """Generate a continuous 180 Hz back-and-forth finger-down drag.

    Default waveform='triangle' keeps constant speed through turnarounds so no
    consecutive stationary duplicate (x, y) samples stall touch delivery.
    Pass waveform='sine' (with allow_stationary=True) to reproduce peak dwell.
    """
    rows = []
    n = int(dur_s * 1e6 / STEP_US)
    xm, xa = (x0 + x1) / 2.0, (x1 - x0) / 2.0
    ym, ya = (y0 + y1) / 2.0, (y1 - y0) / 2.0
    prev_xy = None
    for i in range(n):
        t = t_start + i * STEP_US
        sec = i * STEP_US / 1e6
        if waveform == 'sine':
            ph = 2.0 * math.pi * sec / period_s
            c = -math.cos(ph)
            x = int(round(xm + xa * c))
            y = int(round(ym + ya * c))
        else:
            u = (sec % period_s) / period_s
            frac = (2.0 * u) if u <= 0.5 else (2.0 * (1.0 - u))
            x = int(round(x0 + (x1 - x0) * frac))
            y = int(round(y0 + (y1 - y0) * frac))
        if not allow_stationary and prev_xy is not None and (x, y) == prev_xy:
            # Skip duplicate stationary turnaround sample so touch stream stays moving
            continue
        rows.append((t, 0, 1, x, y))
        prev_xy = (x, y)
    last = rows[-1]
    rows.append((last[0] + STEP_US, 0, 0, last[3], last[4]))
    return rows


def gen_home_flicks(n_flicks=10, flick_ms=175, pause_ms=750):
    """Generate bursty human-style Home flicks with lift-off spring deceleration and idle pauses.

    Alternates Page 1 -> Page 2 and Page 2 -> Page 1 with an ease-out velocity curve and
    pause_ms between flicks so CPU/GPU DVFS actually scales down between gestures (BS4).
    """
    rows = []
    t = 0
    n_step = max(2, int(flick_ms * 1000 / STEP_US))
    for k in range(n_flicks):
        x0, x1 = (920, 140) if (k % 2 == 0) else (140, 920)
        y = 1200 + ((k % 3) - 1) * 40
        for i in range(n_step):
            u = i / (n_step - 1)
            # Natural human flick acceleration (slightly faster near lift-off)
            frac = 0.25 * u + 0.75 * (u * u)
            x = int(round(x0 + (x1 - x0) * frac))
            rows.append((t, 0, 1, x, y))
            t += STEP_US
        rows.append((t, 0, 0, x1, y))
        t += pause_ms * 1000
    return rows


def gen_switcher_drag(dur_s=12.0, waveform='triangle', allow_stationary=False):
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
    rows.extend(gen_sine_drag(200, 880, 1200, 1200, period_s=2.0, dur_s=dur_s, t_start=t,
                              waveform=waveform, allow_stationary=allow_stationary))
    return rows


def _line_ts(ln):
    m = re.search(r'\[\s*(\d+\.\d+)\]', ln)
    return float(m.group(1)) if m else None


def _active_window(lines):
    """Return (act_start, act_end, env_start, env_end, mode) from klog timestamps.

    For replay cases, picks the longest finger-down span (which skips switcher's
    initial swipe-up+hold and any pre/post-replay idle periods).
    """
    re_start = re.compile(r'SWEET REPLAY: start \d+ samples')
    re_done = re.compile(r'SWEET REPLAY: (?:done|stopped)')
    re_dn = re.compile(r'SWEET HID: touch 0 down')
    re_up = re.compile(r'SWEET HID: touch 0 up')

    replay_start = replay_end = None
    cur_dn = None
    spans = []
    first_ts = last_ts = None
    for ln in lines:
        ts = _line_ts(ln)
        if ts is None:
            continue
        if first_ts is None:
            first_ts = ts
        last_ts = ts
        if replay_start is None and re_start.search(ln):
            replay_start = ts
        if re_done.search(ln):
            replay_end = ts
        if re_dn.search(ln):
            cur_dn = ts
        elif re_up.search(ln) and cur_dn is not None:
            spans.append((cur_dn, ts))
            cur_dn = None
    if cur_dn is not None and last_ts is not None:
        spans.append((cur_dn, last_ts))

    if replay_start is not None and spans:
        # Multi-flick replay (e.g. home-flicks: >= 3 short discrete flicks): cover full flick sequence + decel tail
        if len(spans) >= 3 and max(s[1] - s[0] for s in spans) < 1.5:
            act_start = spans[0][0]
            act_end = spans[-1][1] + 0.8
            env_start = replay_start
            env_end = (replay_end if replay_end is not None else act_end) + 1.0
            return act_start, act_end, env_start, env_end, 'gestures'
        # Longest continuous finger-down span is the measured drag
        act_start, act_end = max(spans, key=lambda s: s[1] - s[0])
        env_start = replay_start
        env_end = (replay_end if replay_end is not None else act_end) + 1.0
        return act_start, act_end, env_start, env_end, 'replay'
    if spans:
        act_start = spans[0][0]
        act_end = spans[-1][1] + 1.5
        return act_start, act_end, act_start - 0.5, act_end + 1.0, 'gestures'
    return first_ts, last_ts, first_ts, last_ts, 'all'


def parse_klog(lines):
    re_fr = re.compile(
        r'SWEET SCANOUT: 5s frames: latches (\d+) \| vsyncs 1:(\d+) 2:(\d+) 3:(\d+) 4\+:(\d+) \| '
        r'p50 ([\d.]+) p95 ([\d.]+) max ([\d.]+) ms \| jitter (\d+) us \| repeats>=3 (\d+) \| pauses (\d+)'
    )
    re_fr_ext = re.compile(r'stalls>=100ms (\d+) max ([\d.]+) ms \| judder (\d+)')
    re_s2l = re.compile(r'SWEET SCANOUT: 5s: frames (\d+) .*fence (\d+) us swap->latch (\d+) us max (\d+) us')
    re_tt = re.compile(
        r'SWEET TOUCH: 5s stages n (\d+) abandoned (\d+) \| p50/p95 ms: irq->hid ([\d.]+)/([\d.]+) \| '
        r'hid->submit ([\d.]+)/([\d.]+) \| submit->swapend ([\d.]+)/([\d.]+) \| '
        r'swapend->latch ([\d.]+)/([\d.]+) \| total ([\d.]+)/([\d.]+)'
    )
    re_gpu = re.compile(r'SWEET GPU: 5s: (\d+) submits .*GPU busy (\d+) ms \((\d+)%\), longest (\d+) us, mean (\d+) us;(.*)')
    re_lo = re.compile(r'left out \((\d+) so far\)')
    re_therm_lvl = re.compile(r'SWEET THERMAL: level (\d+) -> (\d+) \(hot ([\d.]+) C\): silver (\d+) gold (\d+) prime (\d+)')
    re_therm_t = re.compile(r'SWEET THERMAL: silver ([\d.]+) gold ([\d.]+) prime ([\d.]+) cpuss ([\d.]+) gpu ([\d.]+)')
    re_cpufreq_busy = re.compile(r'SWEET CPUFREQ: busy .*?silver \d+=(\d+) MHz.*?gold \d+=(\d+) MHz.*?prime \d+=(\d+) MHz')
    re_cpufreq_set = re.compile(r'SWEET CPUFREQ: (silver|gold|prime) index \d+ \((\d+) MHz\)')
    re_crash = re.compile(r'Process\[\d+\] crashed:\s*(\S+)')
    re_spawn = re.compile(r'Allowing spawn of iOS binary (\S+)')

    act_start, act_end, env_start, env_end, win_mode = _active_window(lines)

    def bucket_strict_ok(ts):
        if ts is None or act_start is None or act_end is None or win_mode == 'all':
            return True
        if win_mode == 'replay':
            # A 5 s summary emitted at ts covers [ts - 5.0, ts].
            # Require >= 90% (>= 4.5 s) of the bucket to lie inside [act_start, act_end].
            return (ts - 5.0 >= act_start - 0.5) and (ts <= act_end + 0.5)
        # Non-replay multi-gesture cases (e.g. return-home): midpoint inside active span
        return act_start <= (ts - 2.5) <= act_end

    def bucket_fallback_ok(ts):
        if ts is None or act_start is None or act_end is None or win_mode == 'all':
            return True
        return act_start <= (ts - 2.5) <= act_end

    def in_env_win(ts):
        if ts is None or env_start is None or env_end is None:
            return True
        return (env_start - 1.0) <= ts <= env_end

    # Pre-check whether any SWEET SCANOUT 5s frame buckets satisfy strict filtering
    fr_ts_all = [_line_ts(ln) for ln in lines if re_fr.search(ln)]
    strict_fr = [t for t in fr_ts_all if bucket_strict_ok(t)]
    use_strict = bool(strict_fr) or win_mode != 'replay'
    bucket_ok = bucket_strict_ok if use_strict else bucket_fallback_ok

    v = [0, 0, 0, 0]
    latches = pauses = stalls100 = judder = 0
    max_ms = max_stall_ms = 0.0
    p95s, f_us, s2l_us, s2l_max = [], [], [], 0
    tt_n = 0
    tt_h2s50, tt_h2s95, tt_s2l50, tt_s2l95, tt_tot50, tt_tot95 = [], [], [], [], [], []
    gpu_sub = gpu_busy = gpu_long = gpu_win = 0
    gpu_procs = {}
    spec_cold = spec_cached = left_out_lines = 0
    spec_cold_ms = spec_max_ms = 0.0
    spec_sync_max_ms = 0.0
    lo_first = lo_last = None
    buckets_used = 0
    buckets_total = len(fr_ts_all)

    # Environment hygiene telemetry over the case window
    max_temp_c = 0.0
    max_therm_lvl = 0
    min_silver_mhz = 1804
    min_gold_mhz = 2208
    min_prime_mhz = 2400
    act_gold_mhz = []
    act_prime_mhz = []
    saw_cpufreq = False
    gov_boosts = 0
    gov_holds = 0
    re_gov = re.compile(r'SWEET GOV: 5s: boosts (\d+) capped (\d+) hold (\d+)')
    crashes = 0
    poster_crashes = 0
    poster_spawns = 0
    crash_procs = {}

    for ln in lines:
        ts = _line_ts(ln)

        # Environment telemetry (whole case window)
        if in_env_win(ts):
            mt = re_therm_lvl.search(ln)
            if mt:
                lvl = int(mt.group(2))
                max_therm_lvl = max(max_therm_lvl, lvl)
                max_temp_c = max(max_temp_c, float(mt.group(3)))
                gcap, pcap = int(mt.group(5)), int(mt.group(6))
                if gcap > 0:
                    min_gold_mhz = min(min_gold_mhz, gcap)
                if pcap > 0:
                    min_prime_mhz = min(min_prime_mhz, pcap)
            mt2 = re_therm_t.search(ln)
            if mt2:
                max_temp_c = max(max_temp_c, *(float(mt2.group(i)) for i in range(1, 6)))
            mc = re_cpufreq_busy.search(ln)
            if mc:
                saw_cpufreq = True
                gm, pm = int(mc.group(2)), int(mc.group(3))
                min_silver_mhz = min(min_silver_mhz, int(mc.group(1)))
                min_gold_mhz = min(min_gold_mhz, gm)
                min_prime_mhz = min(min_prime_mhz, pm)
                if bucket_ok(ts):
                    act_gold_mhz.append(gm)
                    act_prime_mhz.append(pm)
            mgov = re_gov.search(ln)
            if mgov and bucket_ok(ts):
                gov_boosts += int(mgov.group(1))
                gov_holds += int(mgov.group(3))
            mc2 = re_cpufreq_set.search(ln)
            if mc2:
                saw_cpufreq = True
                mhz = int(mc2.group(2))
                if mc2.group(1) == 'silver':
                    min_silver_mhz = min(min_silver_mhz, mhz)
                elif mc2.group(1) == 'gold':
                    min_gold_mhz = min(min_gold_mhz, mhz)
                elif mc2.group(1) == 'prime':
                    min_prime_mhz = min(min_prime_mhz, mhz)
            mcr = re_crash.search(ln)
            if mcr:
                proc = mcr.group(1).rstrip('.')
                crashes += 1
                crash_procs[proc] = crash_procs.get(proc, 0) + 1
                if 'Poster' in proc or 'Kaleidoscope' in proc or 'WeatherFace' in proc:
                    poster_crashes += 1
            msp = re_spawn.search(ln)
            if msp:
                sp = msp.group(1)
                if sp in ('WeatherPoster', 'KaleidoscopePoster', 'WeatherFace'):
                    poster_spawns += 1

        # Active-window-filtered 5 s buckets
        m = re_fr.search(ln)
        if m and int(m.group(1)) > 0:
            if bucket_ok(ts):
                buckets_used += 1
                latches += int(m.group(1))
                for i in range(4):
                    v[i] += int(m.group(2 + i))
                p95s.append(float(m.group(7)))
                max_ms = max(max_ms, float(m.group(8)))
                pauses += int(m.group(11))
                me = re_fr_ext.search(ln)
                if me:
                    stalls100 += int(me.group(1))
                    max_stall_ms = max(max_stall_ms, float(me.group(2)))
                    judder += int(me.group(3))
            continue
        m = re_s2l.search(ln)
        if m and int(m.group(1)) > 0:
            if bucket_ok(ts):
                f_us.append(int(m.group(2)))
                s2l_us.append(int(m.group(3)))
                s2l_max = max(s2l_max, int(m.group(4)))
            continue
        m = re_tt.search(ln)
        if m and int(m.group(1)) > 0:
            if bucket_ok(ts):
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
            if bucket_ok(ts):
                gpu_win += 1
                gpu_sub += int(m.group(1))
                gpu_busy += int(m.group(2))
                gpu_long = max(gpu_long, int(m.group(4)))
                for name, cnt, ms in re.findall(r'(\S+) (\d+)/(\d+)ms', m.group(6)):
                    p = gpu_procs.setdefault(name, [0, 0])
                    p[0] += int(cnt)
                    p[1] += int(ms)
            continue
        if 'HakiosMetal[backboardd' in ln and in_env_win(ts):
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

    # Only infer thermal throttling from actual thermal temps/events (not normal DVFS idle scaling!)
    if max_temp_c >= 85.0:
        max_therm_lvl = max(max_therm_lvl, 3)
    elif max_temp_c >= 80.0:
        max_therm_lvl = max(max_therm_lvl, 2)
    elif max_temp_c >= 75.0:
        max_therm_lvl = max(max_therm_lvl, 1)

    act_min_gold = min(act_gold_mhz) if act_gold_mhz else min_gold_mhz
    act_min_prime = min(act_prime_mhz) if act_prime_mhz else min_prime_mhz

    taint = []
    if max_therm_lvl >= 2:
        taint.append(f'THROTTLED_L{max_therm_lvl}')
    elif max_therm_lvl == 1:
        taint.append('THROTTLED_L1')
    if act_gold_mhz and latches >= 50 and (act_min_gold < 1400 or act_min_prime < 1400) and max_therm_lvl == 0:
        taint.append('DVFS_LOW')
    if poster_crashes >= 2 or poster_spawns >= 3 or crashes >= 3:
        taint.append('CRASH_STORM')
    elif crashes > 0:
        taint.append(f'CRASH({crashes})')
    if not use_strict and win_mode == 'replay':
        taint.append('SHORT_WIN')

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
        stalls100=stalls100, max_stall_ms=max_stall_ms,
        judder=judder, judder_pct=100.0 * judder / n,
        fence_ms=med(f_us) / 1000, s2l_ms=med(s2l_us) / 1000, s2l_max_ms=s2l_max / 1000,
        tt_n=tt_n, h2s50=med(tt_h2s50), h2s95=med(tt_h2s95),
        ts2l50=med(tt_s2l50), ts2l95=med(tt_s2l95),
        tot50=med(tt_tot50), tot95=med(tt_tot95),
        gpu_sub=gpu_sub, gpu_busy=gpu_busy, gpu_long_ms=gpu_long / 1000,
        gpu_pct=100.0 * gpu_busy / max(gpu_win * 5000, 1), procs=procs,
        spec_cold=spec_cold, spec_cold_ms=spec_cold_ms, spec_max_ms=spec_max_ms,
        spec_sync_max_ms=spec_sync_max_ms, spec_cached=spec_cached, left_out=left_out,
        buckets_used=buckets_used, buckets_total=buckets_total, strict_win=use_strict,
        max_temp_c=max_temp_c, max_therm_lvl=max_therm_lvl,
        min_gold_mhz=act_min_gold, min_prime_mhz=act_min_prime, saw_cpufreq=saw_cpufreq,
        gov_boosts=gov_boosts, gov_holds=gov_holds,
        crashes=crashes, poster_crashes=poster_crashes, poster_spawns=poster_spawns,
        taint=taint, env_status=('TAINTED(' + ','.join(taint) + ')') if taint else 'CLEAN',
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
    return (
        'com.apple.springboard' in ui
        and any(k in ui for k in ('Control Center', 'Connectivity', 'Screen Mirroring', 'Orientation Lock', 'Focus'))
    )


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


def is_switcher(ui):
    return 'com.apple.springboard' in ui and 'val="Active"' in ui and not is_cc(ui)


def open_switcher(out_dir=None):
    """Open 3 apps into recents and enter App Switcher via ease-out bottom-edge swipe+hold, asserting [SWITCHER]."""
    for bid in ('com.apple.mobilenotes', 'com.apple.mobiletimer', 'com.apple.Preferences'):
        pa('sh', f'/var/local/bin/openapp {bid}')
        time.sleep(1.2)

    # Ease-out bottom-edge swipe (540, 2335) -> (540, 1950) over 450 ms + 600 ms hold
    rows = []
    t = 0
    n_up = int(450000 / STEP_US)
    for i in range(n_up):
        u = i / max(n_up - 1, 1)
        u = 1.0 - (1.0 - u) ** 2
        y = int(round(2335 + (1950 - 2335) * u))
        rows.append((t, 0, 1, 540, y))
        t += STEP_US
    for _ in range(int(600000 / STEP_US)):
        rows.append((t, 0, 1, 540, 1950))
        t += STEP_US
    rows.append((t, 0, 0, 540, 1950))
    sw_tsv = os.path.join(out_dir or os.path.join(PF, 'scratch', 'GPU-23'), '_open-switcher.tsv')
    os.makedirs(os.path.dirname(sw_tsv), exist_ok=True)
    write_tsv(sw_tsv, rows)

    for attempt in range(3):
        ui = pa('ui')
        if is_switcher(ui):
            return ui
        if attempt > 0:
            pa('sh', '/var/local/bin/openapp com.apple.Preferences')
            time.sleep(1.2)
        kl = tr.Klog()
        tr.upload(sw_tsv, kl)
        tr.send('replay go 200')
        time.sleep(2.1)
        ui = pa('ui')
        if is_switcher(ui):
            return ui
    ui = pa('ui')
    if not is_switcher(ui):
        raise RuntimeError(f'open_switcher failed to reach App Switcher [SWITCHER]: {ui_summary(ui)}')
    return ui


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


def wait_clean_env(max_wait_s=90.0, max_temp_c=72.0, quiet_s=8.0):
    """Wait until SoC thermal level is 0 (<= max_temp_c) and no poster crash storm is active."""
    import json as _json
    now_path = os.path.join(PF, 'logs', 'mon', 'now.json')
    t0 = time.time()
    kl = tr.Klog()
    kl.lines()  # advance to current tail
    last_storm_t = 0.0
    re_crash = re.compile(r'Process\[\d+\] crashed:.*(WeatherPoster|Kaleidoscope|WeatherFace)')
    re_spawn = re.compile(r'Allowing spawn of iOS binary (WeatherPoster|KaleidoscopePoster|WeatherFace)')
    # Check recent tail once via klog file so an already-ongoing storm is detected immediately
    try:
        with open(kl.path, errors='replace') as f:
            f.seek(max(0, os.path.getsize(kl.path) - 32768))
            tail = f.read().splitlines()[-80:]
        recent_crashes = sum(1 for l in tail if re_crash.search(l) or re_spawn.search(l))
        if recent_crashes >= 3:
            last_storm_t = time.time()
    except Exception:
        pass

    while True:
        for l in kl.lines():
            if re_crash.search(l) or re_spawn.search(l):
                last_storm_t = time.time()
        temp_max = None
        therm_lvl = 0
        try:
            d = _json.load(open(now_path))
            if time.time() - d.get('t', 0) < 30:
                temp_max = d.get('temp', {}).get('max')
                th = d.get('thermal', 0)
                therm_lvl = th.get('level', 0) if isinstance(th, dict) else int(th)
        except Exception:
            pass
        storm_quiet = (time.time() - last_storm_t) >= quiet_s
        temp_ok = (temp_max is None or temp_max <= max_temp_c) and (therm_lvl == 0)
        if storm_quiet and temp_ok:
            return dict(ok=True, temp_max=temp_max, therm_lvl=therm_lvl, waited_s=time.time() - t0)
        if time.time() - t0 >= max_wait_s:
            return dict(ok=False, temp_max=temp_max, therm_lvl=therm_lvl, waited_s=time.time() - t0,
                        storm_active=not storm_quiet)
        time.sleep(2.0)


def fmt_row(label, case, s):
    win_tag = f"b={s['buckets_used']}/{s['buckets_total']}" + ("" if s['strict_win'] else "!")
    clk_tag = f"clk={s['min_gold_mhz']}/{s['min_prime_mhz']}" if s['saw_cpufreq'] else "clk=?"
    gov_tag = f"gov={s.get('gov_boosts', 0)}/{s.get('gov_holds', 0)}"
    env_tag = (
        f"env={s['env_status']} Tmax={s['max_temp_c']:.1f}C L{s['max_therm_lvl']} "
        f"{clk_tag} {gov_tag} crash={s['crashes']}(p={s['poster_crashes']},sp={s['poster_spawns']})"
    )
    stall_tag = f"stalls100={s.get('stalls100', 0)}({s.get('max_stall_ms', 0.0):.0f}ms)"
    jud_tag = f"judder={s.get('judder_pct', 0.0):.1f}%"
    return (
        f"{label}\t{case}\t{datetime.datetime.now():%m-%d %H:%M}\t"
        f"{win_tag}\tlatches {s['latches']}\t1v {s['v1_pct']:.1f}%\t2v {s['v2_pct']:.1f}%\tlate>=2v {s['late2_pct']:.1f}%\t"
        f"hitch3+ {s['h3_pct']:.1f}%\t4+v {s['v4']}\t{stall_tag}\t{jud_tag}\tmax {s['max_ms']:.1f}ms\tpauses {s['pauses']}\t"
        f"s2l {s['s2l_ms']:.1f}/{s['s2l_max_ms']:.1f}ms\t"
        f"touch(n={s['tt_n']}) h2s {s['h2s50']:.1f}/{s['h2s95']:.1f} "
        f"s2l {s['ts2l50']:.1f}/{s['ts2l95']:.1f} tot {s['tot50']:.1f}/{s['tot95']:.1f}ms\t"
        f"gpu {s['gpu_busy']}ms longIB {s['gpu_long_ms']:.1f}ms\t"
        f"spec cold {s['spec_cold']}({s['spec_cold_ms']:.0f}ms,max={s['spec_max_ms']:.0f}ms,syncMax={s['spec_sync_max_ms']:.0f}ms) "
        f"cached {s['spec_cached']} left_out {s['left_out']}\t"
        f"{env_tag}\t"
        f"{s['procs']}"
    )


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('label')
    ap.add_argument('--cases', default=','.join(ALL_CASES))
    ap.add_argument('--dur', type=float, default=12.0, help='active drag duration in seconds (default 12 so >=2 strict 5s buckets land inside)')
    ap.add_argument('--waveform', choices=['triangle', 'sine'], default='triangle')
    ap.add_argument('--allow-stationary', action='store_true', help='keep duplicate consecutive (x,y) samples at turnarounds')
    ap.add_argument('--no-wait-clean', action='store_true', help='do not wait for cool thermal/quiet poster state before each case')
    ap.add_argument('--strict', action='store_true', help='exit non-zero if any case is TAINTED (throttled or crash storm)')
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
        if a.strict and s['taint']:
            sys.exit(2)
        return

    cases = [c.strip() for c in a.cases.split(',') if c.strip()]
    out_dir = a.out_dir or os.path.join(PF, 'logs', 'realuse-bench', f"{a.label}-{datetime.datetime.now():%m%d-%H%M%S}")
    os.makedirs(out_dir, exist_ok=True)

    cold_dir = '/var/local/scratch/realuse-cold-cache'
    used_overlay = False
    any_tainted = False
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
        wf, allow_st = a.waveform, a.allow_stationary
        tsvs = {
            'home-flicks': write_tsv(os.path.join(out_dir, 'home-flicks.tsv'), gen_home_flicks()),
            'home-today': write_tsv(os.path.join(out_dir, 'home-today.tsv'), gen_sine_drag(430, 650, 1200, 1200, 2.0, a.dur, waveform=wf, allow_stationary=allow_st)),
            'home-1icon': write_tsv(os.path.join(out_dir, 'home-1icon.tsv'), gen_sine_drag(600, 380, 1200, 1200, 2.0, a.dur, waveform=wf, allow_stationary=allow_st)),
            'home-full': write_tsv(os.path.join(out_dir, 'home-full.tsv'), gen_sine_drag(950, 130, 1200, 1200, 2.0, a.dur, waveform=wf, allow_stationary=allow_st)),
            'settings-top': write_tsv(os.path.join(out_dir, 'settings-top.tsv'), gen_sine_drag(540, 540, 1500, 900, 1.6, a.dur, waveform=wf, allow_stationary=allow_st)),
            'settings-bottom': write_tsv(os.path.join(out_dir, 'settings-bottom.tsv'), gen_sine_drag(540, 540, 1500, 900, 1.6, a.dur, waveform=wf, allow_stationary=allow_st)),
            'switcher': write_tsv(os.path.join(out_dir, 'switcher.tsv'), gen_sine_drag(200, 880, 1200, 1200, 2.0, a.dur, waveform=wf, allow_stationary=allow_st)),
            'cc': write_tsv(os.path.join(out_dir, 'cc.tsv'), gen_sine_drag(540, 540, 1500, 900, 1.6, a.dur, waveform=wf, allow_stationary=allow_st)),
        }

        tsv_log = os.path.join(PF, 'logs', 'realuse-bench.tsv')
        in_settings = False
        print(f"# realuse-bench {a.label} (dur={a.dur}s, wf={wf}, allow_stat={allow_st}, cold={a.cold_cache}, spec_async={a.spec_async}) -> {out_dir}", flush=True)
        for c in cases:
            if not a.no_wait_clean:
                w = wait_clean_env()
                if not w['ok']:
                    print(f"WARNING: pre-case env still warm/noisy after {w['waited_s']:.0f}s (Tmax={w['temp_max']} L{w['therm_lvl']} storm={w.get('storm_active')})", file=sys.stderr)
                elif w['waited_s'] > 1.0:
                    print(f"# settled {c} after {w['waited_s']:.1f}s (Tmax={w['temp_max']}C L{w['therm_lvl']})", flush=True)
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
                    ui = open_switcher(out_dir)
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
            if s['taint']:
                any_tainted = True
                print(f"WARNING: {c} marked {s['env_status']} (Tmax={s['max_temp_c']:.1f}C L{s['max_therm_lvl']} clk={s['min_gold_mhz']}/{s['min_prime_mhz']} crashes={s['crashes']} poster_spawns={s['poster_spawns']})", file=sys.stderr)
            with open(tsv_log, 'a') as f:
                f.write(row + '\n')
    finally:
        if used_overlay:
            pa('overlay', 'drop', a.task)
            if a.cold_cache:
                pa('sh', f'rm -rf {cold_dir}')
            pa('sh', '/var/local/bin/psx -k backboardd')
            time.sleep(5.0)
    if a.strict and any_tainted:
        sys.exit(2)


if __name__ == '__main__':
    main()
