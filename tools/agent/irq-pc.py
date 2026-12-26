#!/usr/bin/env python3
"""irq-pc.py TRACE.swtr --kernel BUILD_DIR --slide 0xN [--tid N | --proc NAME] [--top N]

CPU-01: where a thread spends its CPU, from the interrupted PC that every DBG_MACH_EXCP_INTR start event carries
(arg2 = pc, arg3 = 1 for user mode). A free sampler for kernel threads, which 'p prof' cannot see (tooling L21): the
samples are the interrupts that hit the thread, so code that runs with interrupts masked shows up at the unmask point.
--slide: the first line of kern.sweet_wake_top. Kernel symbols come from BUILD_DIR/kernel.development.sweet.gz.
"""
import argparse, bisect, collections, gzip, importlib.util, os, subprocess, tempfile

here = os.path.dirname(os.path.abspath(__file__))
spec = importlib.util.spec_from_file_location('st', os.path.join(here, 'sweet-trace.py'))
st = importlib.util.module_from_spec(spec)
spec.loader.exec_module(st)


def symbols(kdir):
    kpath = next(
        (os.path.join(kdir, n) for n in (
            'kernel.development.nami.gz', 'kernel.release.nami.gz',
            'kernel.development.sweet.gz', 'kernel.release.sweet.gz',
        ) if os.path.exists(os.path.join(kdir, n))),
        os.path.join(kdir, 'kernel.development.nami.gz'),
    )
    with tempfile.NamedTemporaryFile() as f:
        f.write(gzip.open(kpath).read())
        f.flush()
        out = subprocess.run(['llvm-nm', '-n', '--defined-only', f.name], capture_output=True, text=True).stdout
    rows = [l.split() for l in out.splitlines()]
    rows = [(int(r[0], 16), r[2]) for r in rows if len(r) == 3 and r[1] in 'tTsS']
    return [r[0] for r in rows], [r[1] for r in rows]


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('trace')
    ap.add_argument('--kernel', required=True)
    ap.add_argument('--slide', type=lambda x: int(x, 0), default=0)
    ap.add_argument('--tid', type=int)
    ap.add_argument('--proc')
    ap.add_argument('--top', type=int, default=20)
    a = ap.parse_args()
    T = st.Trace(a.trace)
    addrs, names = symbols(a.kernel)
    idle = {e[5] for e in T.events if (e[6] & ~3) == st.MACH_IDLE}
    c, user, n = collections.Counter(), 0, 0
    for ts, a1, a2, a3, a4, tid, dbg, cpu, _ in T.events:
        if dbg != (st.INTR | 1) or tid in idle:
            continue
        if a.tid is not None and tid != a.tid:
            continue
        if a.proc and T.threads.get(tid, [0, ''])[1] != a.proc:
            continue
        n += 1
        if a3 == 1:
            user += 1
            continue
        i = bisect.bisect_right(addrs, a2 - a.slide) - 1
        c[names[i] if i >= 0 and a2 - a.slide - addrs[i] < 0x20000 else hex(a2)] += 1
    print(f'{n} samples, {user} in user mode')
    for nm, v in c.most_common(a.top):
        print(f'  {v:6d} {100 * v / max(n, 1):5.1f}%  {nm}')


if __name__ == '__main__':
    main()
