#!/usr/bin/env python3
"""wake-lat.py TRACE.swtr [TRACE...] [--procs SpringBoard,backboardd] [--threads N]

CPU-01: what a wake-up costs. For each thread wake in a sweettrace (make runnable -> on a CPU), says whether the CPU
that ran it was idle, for how long it had been idle, and how long the thread waited. A core in PSCI power collapse
(kern.sweet_idle 1/2) needs hundreds of us to come back; one in WFI a few us. Several traces give one line each in the
summary (A/B of kern.sweet_idle, kern.sweet_idle_ui_us).
"""
import argparse, bisect, collections, importlib.util, os

here = os.path.dirname(os.path.abspath(__file__))
spec = importlib.util.spec_from_file_location('st', os.path.join(here, 'sweet-trace.py'))
st = importlib.util.module_from_spec(spec)
spec.loader.exec_module(st)
EDGES = [0.05, 0.2, 0.5, 1, 2, 5, 10, 30, 100, 1e9]


def pct(v, q):
    v = sorted(v)
    return v[min(len(v) - 1, int(q * len(v)))] if v else 0.0


def analyse(path, procs):
    T = st.Trace(path)
    k = T.numer / T.denom / 1e6
    # idle threads first: they announce themselves with MACH_IDLE only when they start to idle
    idle = {e[5] for e in T.events if (e[6] & ~3) == st.MACH_IDLE}
    cur, mk, rows, sleeps = {}, {}, [], collections.defaultdict(list)
    for ts, a1, a2, a3, a4, tid, dbg, cpu, _ in T.events:
        cid = dbg & ~3
        if cid == st.MACH_MAKERUNNABLE:
            mk[a1] = ts
        elif cid in (st.MACH_SCHED, st.MACH_STACK_HANDOFF):
            old, since = cur.get(cpu, (tid, None))
            if old == a2:
                continue
            was_idle = old in idle
            slept = (ts - since) * k if since is not None else None
            if was_idle and slept is not None:
                sleeps[cpu].append(slept)
            if a2 in mk:
                t0 = mk.pop(a2)
                x = T.threads.get(a2, [-1, '?', ''])
                # how long the CPU had been idle when the wake came (not when the thread got on)
                idle_ms = (t0 - since) * k if was_idle and since is not None and t0 >= since else None
                rows.append((x[1], a2, cpu, (ts - t0) * k, was_idle, idle_ms))
            cur[cpu] = (a2, ts)
    span = (T.end_abs - T.start_abs) * k
    ui = [r for r in rows if r[0] in procs]
    return T, span, rows, ui, sleeps


def table(rows, title):
    print(f'\n== {title}: wait (ms) by how long the CPU had been idle when the wake came ==')
    print('  %-10s %-12s %6s %7s %7s %7s %9s' % ('cluster', 'idle for', 'n', 'med', 'p90', 'max', 'sum ms'))
    for name, cpus in (('A55 0', {0}), ('A55 1-5', set(range(1, 6))), ('A76 6-7', {6, 7})):
        b = collections.defaultdict(list)
        for r in rows:
            if r[2] in cpus:
                b[-1 if not r[4] else 99 if r[5] is None else bisect.bisect(EDGES, r[5])].append(r[3])
        for i in sorted(b):
            lo = 0 if i <= 0 else EDGES[i - 1] if i < 99 else 0
            lab = 'busy' if i == -1 else 'going idle' if i == 99 else f'>= {lo:g} ms'
            v = b[i]
            print('  %-10s %-12s %6d %7.3f %7.3f %7.3f %9.1f' % (name, lab, len(v), pct(v, .5), pct(v, .9), max(v), sum(v)))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('traces', nargs='+')
    ap.add_argument('--procs', default='SpringBoard,backboardd')
    ap.add_argument('--threads', type=int, default=8)
    a = ap.parse_args()
    procs = set(a.procs.split(','))
    for p in a.traces:
        T, span, rows, ui, sleeps = analyse(p, procs)
        big = [r[3] for r in ui if r[2] >= 6]
        cold = [r[3] for r in ui if r[2] >= 6 and r[4]]
        label = os.path.basename(os.path.dirname(os.path.abspath(p))) or p
        print(f'{label}: {span:.0f} ms, UI wakes on A76 {len(big)} med {pct(big, .5):.3f} p90 {pct(big, .9):.3f} '
              f'sum {sum(big):.0f} ms ({sum(big) / span * 1000:.1f} ms/s); of them onto an idle core {len(cold)} '
              f'med {pct(cold, .5):.3f} p90 {pct(cold, .9):.3f}')
        if len(a.traces) > 1:
            continue
        table(ui, 'UI threads (' + a.procs + ')')
        table(rows, 'all threads')
        by = collections.defaultdict(list)
        for r in ui:
            by[(r[0], r[1])].append(r[3])
        print('\n== UI threads by total wait ==')
        for (pn, t), v in sorted(by.items(), key=lambda x: -sum(x[1]))[:a.threads]:
            nm = T.threads.get(t, [0, '', ''])[2]
            print(f'  {pn}/{nm or t}: n {len(v)} med {pct(v, .5):.3f} p90 {pct(v, .9):.3f} sum {sum(v):.1f} ms')
        print('\n== idle periods per CPU ==')
        for c in sorted(sleeps):
            v = sleeps[c]
            print(f'  cpu{c}: n {len(v)} ({len(v) / span * 1000:.0f}/s) med {pct(v, .5):.2f} p90 {pct(v, .9):.2f} ms, '
                  f'total {sum(v) / span * 100:.0f}%, shorter than 5.6 ms: {100 * sum(x < 5.555 for x in v) / len(v):.0f}%')


if __name__ == '__main__':
    main()
