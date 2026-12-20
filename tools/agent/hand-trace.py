#!/usr/bin/env python3
"""hand-trace.py: interactive start/stop real hand-swipe kdebug + klog trace (GPU-24).

    hand-trace.py start [LABEL] [--max-secs 120] [--app SpringBoard] [--max-events 8388608]
    hand-trace.py stop [--procs backboardd,SpringBoard] [--perfetto]
    hand-trace.py status

Unlike `pa27 trace` (which fixes a short duration and injects synthetic swipes while holding
the screen lock), `hand-trace.py` starts `sweettrace` in the background with zero injected
touches and waits until `hand-trace.py stop` sends SIGTERM. On stop it:
  1. Flushes `sweettrace`, LZ4-compresses via `sweetmon -Z`, pulls and decompresses `.swtr`.
  2. Extracts the exact `[start, stop]` klog window from the active `netlog-*.txt`.
  3. Runs `sweet-trace.py --pace --chain --pace-frames 25 --pace-swipes --summary-json`,
     `sweet-cpu.py`, `prof/bb-frame.py`, and `realuse-bench.py --no-run --klog`, printing
     a unified report covering all five GPU-24 blind spots:
       - BS1: active gaps >= 100 ms (never dropped into pauses)
       - BS2: 2v (45 Hz), late>=2v, hitch3+, and 1v<->2v+ judder cadence flips
       - BS3: SpringBoard/app commit cadence vs backboardd latches + stale drag latches
       - BS4: CPU/GPU DVFS clocks (Gold/Prime MHz, SWEET GOV boosts/holds, GPU DCVS)
       - BS5: 16-slot SWEET TOUCH + kdebug touch->latch + bb SwapBegin phase TE wraps
"""
import argparse
import datetime
import glob
import json
import os
import re
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from pf_env import env_pf, get_pf

PF = env_pf('PF27', 'PF') or get_pf()
PA = os.path.join(HERE, 'pa')
STATE_PATH = os.path.join(PF, 'logs', 'hand-trace-active.json')


def run_pa(*args, timeout=90, check=False):
    r = subprocess.run([PA, *args], capture_output=True, text=True, timeout=timeout,
                       env=dict(os.environ, PA_CAP_SKIP='1'))
    if check and r.returncode != 0:
        raise RuntimeError(f'pa {" ".join(args)} failed ({r.returncode}): {r.stdout}{r.stderr}')
    return r


def newest_netlog():
    cands = sorted(glob.glob(os.path.join(PF, 'logs', 'netlog-*.txt')), key=os.path.getmtime)
    return cands[-1] if cands else None


def read_sysctls():
    names = [
        'kern.uuid', 'kern.sweet_clpc', 'kern.sweet_pmap_refmod_range',
        'kern.sweet_gpu_dcvs_floor', 'kern.sweet_gpu_preempt',
        'kern.sweet_bg_gpu_pace_ms', 'kern.sweet_idle', 'kern.sweet_frame_info',
    ]
    cmd = '; '.join(f'/var/local/bin/sctl {n} 2>/dev/null || echo "{n}: n/a"' for n in names)
    r = run_pa('sh', cmd, timeout=20)
    out = {}
    for ln in r.stdout.splitlines():
        if ':' in ln:
            k, v = ln.split(':', 1)
            out[k.strip()] = v.strip()
    return out


def cmd_start(a):
    if os.path.exists(STATE_PATH) and not a.force:
        st = json.load(open(STATE_PATH))
        el = time.time() - st.get('start_ts', 0)
        print(f"hand-trace already active: {st.get('label')} (pid {st.get('pid')}, elapsed {el:.1f}s). "
              "Run `hand-trace.py stop` first or pass --force.", file=sys.stderr)
        return 2

    label = a.label or 'hand'
    if not re.match(r'^[A-Za-z0-9._-]+$', label):
        print('LABEL must match [A-Za-z0-9._-]+', file=sys.stderr)
        return 2

    stamp = datetime.datetime.now().strftime('%m%d-%H%M%S')
    out_dir = os.path.join(PF, 'logs', 'traces', f'{label}-{stamp}')
    os.makedirs(out_dir, exist_ok=True)
    remote_base = f'/var/tmp/ht-{label}-{stamp}'
    remote_swtr = remote_base + '.swtr'
    remote_out = remote_base + '.out'

    nl = newest_netlog()
    nl_off = os.path.getsize(nl) if nl and os.path.exists(nl) else 0
    sysctls = read_sysctls()

    # Start sweettrace cleanly in background with no delay and no synthetic touches
    st_cmd = (
        f'rm -f {remote_swtr} {remote_swtr}.lz4 {remote_out}; '
        f'/var/local/bin/sweettrace -t {a.max_secs} -m {a.max_events} -d 0 -n '
        f'-c 0x21/0xa6,0x31 -o {remote_swtr} > {remote_out} 2>&1 </dev/null & '
        f'echo $!'
    )
    pid = None
    for attempt in range(2):
        r = run_pa('sh', st_cmd, timeout=20)
        m = re.search(r'(\d+)', r.stdout.strip().splitlines()[-1] if r.stdout.strip() else '')
        pid = int(m.group(1)) if m else None
        time.sleep(0.8)
        chk = run_pa('sh', f'cat {remote_out} 2>/dev/null; ps -p {pid} >/dev/null 2>&1 && echo ALIVE || echo DEAD', timeout=15)
        if 'ALIVE' in chk.stdout and 'EBUSY' not in chk.stdout and 'Resource busy' not in chk.stdout:
            break
        if attempt == 0 and ('busy' in chk.stdout.lower() or 'DEAD' in chk.stdout):
            run_pa('sh', '/var/local/bin/sweettrace -R 2>/dev/null || true', timeout=15)
            continue
        print(f'ERROR: sweettrace failed to start:\n{chk.stdout}{chk.stderr}', file=sys.stderr)
        return 1

    state = {
        'label': label,
        'stamp': stamp,
        'out_dir': out_dir,
        'remote_swtr': remote_swtr,
        'remote_out': remote_out,
        'pid': pid,
        'app': a.app,
        'max_secs': a.max_secs,
        'netlog_path': nl,
        'netlog_offset': nl_off,
        'start_ts': time.time(),
        'start_iso': datetime.datetime.now().isoformat(timespec='seconds'),
        'sysctls': sysctls,
    }
    os.makedirs(os.path.dirname(STATE_PATH), exist_ok=True)
    with open(STATE_PATH, 'w') as f:
        json.dump(state, f, indent=2)
    with open(os.path.join(out_dir, 'meta.json'), 'w') as f:
        json.dump(state, f, indent=2)

    print(f"READY: hand-trace '{label}' recording (pid {pid}, max {a.max_secs}s, app={a.app})")
    print(f"  out_dir: {out_dir}")
    print(f"  sysctls: clpc={sysctls.get('kern.sweet_clpc')} pmap_range={sysctls.get('kern.sweet_pmap_refmod_range')} "
          f"gpu_floor={sysctls.get('kern.sweet_gpu_dcvs_floor')} preempt={sysctls.get('kern.sweet_gpu_preempt')}")
    return 0


def summarize_klog_extra(klog_lines):
    out = []
    re_gov = re.compile(r'SWEET GOV: 5s:.*')
    re_cpu = re.compile(r'SWEET CPUFREQ: busy .*')
    re_gpu_dcvs = re.compile(r'SWEET GPU DCVS 5s:.*')
    re_clpc = re.compile(r'SWEET CLPC: 5s .*')
    re_fr = re.compile(r'SWEET SCANOUT: 5s frames:.*')
    re_tt = re.compile(r'SWEET TOUCH: 5s stages.*')
    re_hm = re.compile(r'HakiosMetal.*(left out|specialise:)')
    for title, pat in [
        ('SWEET SCANOUT 5s frames', re_fr),
        ('SWEET TOUCH 5s stages', re_tt),
        ('SWEET GOV 5s', re_gov),
        ('SWEET CPUFREQ', re_cpu),
        ('SWEET GPU DCVS 5s', re_gpu_dcvs),
        ('SWEET CLPC 5s', re_clpc),
        ('HakiosMetal compile/left_out', re_hm),
    ]:
        hits = [l.rstrip() for l in klog_lines if pat.search(l)]
        out.append(f'=== {title} ({len(hits)}) ===')
        out.extend(hits[:25])
    return '\n'.join(out) + '\n'


def cmd_stop(a):
    if not os.path.exists(STATE_PATH):
        print('No active hand-trace found.', file=sys.stderr)
        return 2
    st = json.load(open(STATE_PATH))
    out_dir = st['out_dir']
    pid = st['pid']
    remote_swtr = st['remote_swtr']
    remote_out = st['remote_out']
    app = st.get('app', 'SpringBoard')
    dur_s = time.time() - st.get('start_ts', time.time())

    # Send SIGTERM so sweettrace flushes events cleanly to disk
    run_pa('sh', f'kill -TERM {pid} 2>/dev/null || true', timeout=15)

    # Wait up to 45 s for sweettrace summary line ('^sweettrace: [0-9]* events')
    summary_line = ''
    for _ in range(45):
        r = run_pa('sh', f'cat {remote_out} 2>/dev/null', timeout=15)
        for ln in r.stdout.splitlines():
            if re.match(r'^sweettrace:\s+\d+\s+events', ln):
                summary_line = ln.strip()
        if summary_line:
            break
        time.sleep(1.0)

    with open(os.path.join(out_dir, 'sweettrace.out'), 'w') as f:
        f.write(summary_line + '\n')
    print(f"stopped hand-trace '{st['label']}' after {dur_s:.1f}s: {summary_line or '(no summary line)'}", flush=True)

    # Allow 1 s for trailing 5s klog lines, then capture klog slice
    time.sleep(1.0)
    klog_path = os.path.join(out_dir, 'klog.txt')
    klog_lines = []
    nl = st.get('netlog_path')
    if nl and os.path.exists(nl):
        with open(nl, 'rb') as f:
            f.seek(min(st.get('netlog_offset', 0), os.path.getsize(nl)))
            raw = f.read().decode('utf-8', errors='replace')
        klog_lines = raw.splitlines()
        with open(klog_path, 'w') as f:
            f.write(raw)

    # Compress with sweetmon -Z, pull, decompress, clean remote tmp
    local_lz4 = os.path.join(out_dir, 'trace.swtr.lz4')
    local_swtr = os.path.join(out_dir, 'trace.swtr')
    rc_z = run_pa('sh', f'/var/local/bin/sweetmon -Z {remote_swtr} {remote_swtr}.lz4 && rm -f {remote_swtr}', timeout=60)
    if rc_z.returncode == 0:
        run_pa('get', f'{remote_swtr}.lz4', local_lz4, timeout=180, check=True)
        run_pa('sh', f'rm -f {remote_swtr}.lz4 {remote_out}', timeout=15)
        if os.path.exists(local_lz4) and os.path.getsize(local_lz4) > 0:
            subprocess.run(['lz4', '-d', '-q', '-f', local_lz4, local_swtr], check=True)
            os.remove(local_lz4)
    else:
        run_pa('get', remote_swtr, local_swtr, timeout=180, check=True)
        run_pa('sh', f'rm -f {remote_swtr} {remote_out}', timeout=15)

    try:
        os.remove(STATE_PATH)
    except OSError:
        pass

    if not os.path.exists(local_swtr) or os.path.getsize(local_swtr) == 0:
        print('ERROR: trace.swtr is empty!', file=sys.stderr)
        return 1

    # Run all analyzers
    report_path = os.path.join(out_dir, 'report.txt')
    summary_json = os.path.join(out_dir, 'summary.json')
    st_args = [
        sys.executable, os.path.join(HERE, 'sweet-trace.py'), local_swtr,
        '--app', app, '--pace', '--chain', '--pace-frames', '25', '--pace-swipes',
        '--summary-json', summary_json,
    ]
    r_tr = subprocess.run(st_args, capture_output=True, text=True, timeout=180)
    with open(report_path, 'w') as f:
        f.write(r_tr.stdout)
        if r_tr.stderr:
            f.write('\n--- STDERR ---\n' + r_tr.stderr)

    perf_json = os.path.join(out_dir, 'perfetto.json')
    if a.perfetto:
        subprocess.run([
            sys.executable, os.path.join(HERE, 'sweet-trace.py'), local_swtr,
            '--perfetto', perf_json, '--procs', a.procs,
        ], capture_output=True, text=True, timeout=180)

    cpu_script = os.path.join(HERE, 'sweet-cpu.py')
    if os.path.exists(cpu_script):
        rcpu = subprocess.run([sys.executable, cpu_script, local_swtr], capture_output=True, text=True, timeout=120)
        with open(os.path.join(out_dir, 'cpu.txt'), 'w') as f:
            f.write(rcpu.stdout + rcpu.stderr)

    bb_script = os.path.join(HERE, 'prof', 'bb-frame.py')
    if os.path.exists(bb_script) and os.path.exists(perf_json):
        rbb = subprocess.run([sys.executable, bb_script, perf_json], capture_output=True, text=True, timeout=120)
        with open(os.path.join(out_dir, 'bb-frame.txt'), 'w') as f:
            f.write(rbb.stdout + rbb.stderr)

    klog_sum_path = os.path.join(out_dir, 'klog-summary.txt')
    rb_row = ''
    if klog_lines:
        rrb = subprocess.run([
            sys.executable, os.path.join(HERE, 'realuse-bench.py'),
            st['label'], '--no-run', '--klog', klog_path,
        ], capture_output=True, text=True, timeout=30)
        rb_row = rrb.stdout.strip()
        with open(klog_sum_path, 'w') as f:
            f.write(rb_row + '\n\n' + summarize_klog_extra(klog_lines))

    # Print high-signal executive summary
    print(f"\n=== HAND-TRACE SUMMARY: {st['label']} ({out_dir}) ===")
    if rb_row:
        print('klog:', rb_row)
    for ln in r_tr.stdout.splitlines():
        if any(k in ln for k in (
            'during the ', 'swipe smoothness (BS1/BS2):', 'active stalls >= 100 ms',
            'content vs latch (BS3):', 'touch->next-latch kdebug', 'bb SwapBegin phase',
            'fps per swipe', 'GPU per swipe frame:', 'late frames (2v or more):',
            'app_rate ', 'app_phase ', 'app_cpu ', 'bb_cpu ', 'bb_busy ', 'gpu_long ',
            'gpu_late ', 'content ', 'flip ', 'gate ', 'swapwait ', 'idle start:',
        )):
            print(ln)
    return 0


def cmd_status(_a):
    if not os.path.exists(STATE_PATH):
        print('hand-trace: idle (none active)')
        return 0
    st = json.load(open(STATE_PATH))
    el = time.time() - st.get('start_ts', 0)
    print(f"hand-trace: ACTIVE '{st.get('label')}' pid={st.get('pid')} elapsed={el:.1f}s/{st.get('max_secs')}s -> {st.get('out_dir')}")
    return 0


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest='cmd', required=True)
    p_s = sub.add_parser('start')
    p_s.add_argument('label', nargs='?', default='hand')
    p_s.add_argument('--max-secs', type=int, default=120)
    p_s.add_argument('--max-events', type=int, default=8388608)
    p_s.add_argument('--app', default='SpringBoard')
    p_s.add_argument('--force', action='store_true')
    p_s.set_defaults(fn=cmd_start)

    p_e = sub.add_parser('stop')
    p_e.add_argument('--procs', default='backboardd,SpringBoard')
    p_e.add_argument('--perfetto', action='store_true')
    p_e.set_defaults(fn=cmd_stop)

    p_st = sub.add_parser('status')
    p_st.set_defaults(fn=cmd_status)

    a = ap.parse_args()
    sys.exit(a.fn(a))


if __name__ == '__main__':
    main()
