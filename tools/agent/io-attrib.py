#!/usr/bin/env python3
"""io-attrib.py TRACE.swtr [--top N] [--bucket-ms MS]: who does the disk I/O in a sweettrace (DSP-05).

Record with the disk and VFS classes:  sweettrace -t SECS -c 0x3/0x1,0x3/0x2 -o FILE
 - DKRW (class 3/2, one event per buffer sent to the device by spec_strategy, in the issuing thread):
   bytes and I/Os per thread / process, read vs write, META / PAGING / ASYNC flags, block ranges;
 - VFS_LOOKUP (0x3010090, path pieces in the args): the paths each of the top threads looked up;
 - a timeline of bytes per bucket so a burst can be lined up with other events.
"""
import argparse
import collections
import importlib.util
import os
import struct

HERE = os.path.dirname(os.path.abspath(__file__))
spec = importlib.util.spec_from_file_location('st', os.path.join(HERE, 'sweet-trace.py'))
st = importlib.util.module_from_spec(spec)
spec.loader.exec_module(st)

DKIO_DONE, DKIO_READ, DKIO_ASYNC, DKIO_META, DKIO_PAGING = 0x01, 0x02, 0x04, 0x08, 0x10   # sys/kdebug.h
VFS_LOOKUP = 0x03010090


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('trace')
    ap.add_argument('--top', type=int, default=12)
    ap.add_argument('--bucket-ms', type=float, default=5000)
    a = ap.parse_args()
    T = st.Trace(a.trace)
    ms = T.ms

    def tname(tid):
        t = T.threads.get(tid)
        return f'{t[1]}[{t[0]}]/{t[2] or tid}' if t else f'tid {tid}'

    by_thr = collections.defaultdict(lambda: [0, 0, 0, 0])      # tid -> [rd bytes, rd ios, wr bytes, wr ios]
    flags = collections.Counter()                               # (rw, meta/paging/plain) -> bytes
    regions = collections.Counter()                             # (rw, blkno >> 20) -> bytes
    timeline = collections.Counter()                            # bucket -> bytes
    sizes = collections.Counter()
    paths = collections.defaultdict(collections.Counter)        # tid -> path -> n
    cur = {}                                                    # tid -> bytes of the path being assembled
    n_dk = 0
    for e in T.events:
        abs_, a1, a2, a3, a4, tid, dbg = e[:7]
        cls, sub = dbg >> 24, (dbg >> 16) & 0xff
        if cls == 3 and sub == 2:
            code = (dbg >> 2) & 0x3fff
            if code & DKIO_DONE:
                continue
            n_dk += 1
            rd = bool(code & DKIO_READ)
            cnt = a4
            r = by_thr[tid]
            r[0 if rd else 2] += cnt
            r[1 if rd else 3] += 1
            kind = 'meta' if code & DKIO_META else 'paging' if code & DKIO_PAGING else 'data'
            flags[('R' if rd else 'W', kind, 'async' if code & DKIO_ASYNC else 'sync')] += cnt
            regions[('R' if rd else 'W', a3 >> 20)] += cnt
            timeline[int(ms(abs_) // a.bucket_ms)] += cnt
            sizes[cnt] += 1
        elif (dbg & ~3) == VFS_LOOKUP:
            if dbg & 1:                          # DBG_FUNC_START: a1 is the vnode, the path starts at a2
                cur[tid] = struct.pack('<3Q', a2, a3, a4)
            else:
                cur[tid] = cur.get(tid, b'') + struct.pack('<4Q', a1, a2, a3, a4)
            if dbg & 2:                          # DBG_FUNC_END
                p = cur.pop(tid, b'').split(b'\0', 1)[0].decode(errors='replace')
                if p:
                    paths[tid][p] += 1
    span = ms(T.end_abs) / 1000.0
    tot_r = sum(v[0] for v in by_thr.values())
    tot_w = sum(v[2] for v in by_thr.values())
    print(f'{a.trace}: {span:.0f} s, {n_dk} disk I/Os, read {tot_r / 1e6:.1f} MB ({tot_r / 1e6 / span:.2f} MB/s), '
          f'written {tot_w / 1e6:.1f} MB ({tot_w / 1e6 / span:.2f} MB/s)')
    print('\n== by issuing thread (MB read / I/Os, MB written / I/Os) ==')
    for tid, r in sorted(by_thr.items(), key=lambda kv: -(kv[1][0] + kv[1][2]))[:a.top]:
        print(f'  {r[0] / 1e6:8.2f} MB {r[1]:6d}   {r[2] / 1e6:8.2f} MB {r[3]:6d}   {tname(tid)}')
    print('\n== by kind (MB) ==')
    for k, v in flags.most_common():
        print(f'  {" ".join(k):20s} {v / 1e6:8.2f}')
    print('\n== by region (blkno >> 20, MB) ==')
    for k, v in regions.most_common(a.top):
        print(f'  {k[0]} {k[1]:#8x} {v / 1e6:8.2f}')
    print('\n== I/O sizes (bytes: count) ==')
    print('  ' + ', '.join(f'{s}: {n}' for s, n in sizes.most_common(10)))
    print(f'\n== timeline (MB per {a.bucket_ms / 1000:.0f} s) ==')
    print('  ' + ' '.join(f'{timeline.get(b, 0) / 1e6:.1f}' for b in range(int(span * 1000 // a.bucket_ms) + 1)))
    print('\n== paths looked up by the top I/O threads ==')
    for tid, _ in sorted(by_thr.items(), key=lambda kv: -(kv[1][0] + kv[1][2]))[:5]:
        if paths.get(tid):
            print(f'  {tname(tid)}: ' + ', '.join(f'{p} x{n}' for p, n in paths[tid].most_common(6)))


if __name__ == '__main__':
    main()
