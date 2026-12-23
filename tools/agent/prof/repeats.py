#!/usr/bin/env python3
"""Which render passes of a framecap draw the same pixels as in the frame before? (GPU-33)

  repeats.py CAPTURE_DIR|FILE.hmcap [--draws] [--min-us N]

Needs a capture whose draws carry framecap's '@I' inputs (render.cpp: capInputs). Every pass gets a content key: its
draws' pipelines, state, geometry bytes, constants, and textures, where a texture that an earlier pass of the capture
drew counts as that pass's key, any other as its address and write generation. A loaded target adds its old key.
A pass is a repeat when the previous frame had a pass with the same key; a draw is in the "prefix" while every draw
of its pass up to it repeats. A lead, not a proof: buffers of unknown read range are hashed for 1 KB."""
import argparse, collections, os, re, sys
sys.path.insert(0, os.path.dirname(os.path.realpath(__file__)))
import framecap as F


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('capture'); ap.add_argument('--draws', action='store_true'); ap.add_argument('--min-us', type=float, default=60)
    a = ap.parse_args()
    cap = F.parse_hmcap(os.path.join(a.capture, 'capture.hmcap') if os.path.isdir(a.capture) else a.capture)
    passes, cur = [], None
    for c in cap.calls:
        if c.kind == 10:
            cur = dict(frame=c.frame_idx, cb=c.cb_id, w=c.args[0], h=c.args[1], draws=[], rt=None, load=0); passes.append(cur)
        m = re.search(r'@I rt=(\w+):(\d) (st=\w+ g=\w+) b=(\S*) t=(\S*)', c.detail) if c.kind in (30, 31, 32) else None
        if not m or cur is None: continue
        cur['rt'], cur['load'] = m[1], int(m[2])
        pi = cap.pipelines.get(c.pipeline_id)
        cur['draws'].append(dict(pso=(pi.vs_hash, pi.fs_hash, pi.flags) if pi else 0, name=(pi.fs_name if pi else c.name), st=m[3], b=m[4], tex=[t.split('.') for t in m[5].split(',') if t],
                                 us=F.gpu_us(c.gpu_ticks, cap.gpu_hz) if c.gpu_ticks else 0.0))
    content, prev, frame = {}, {}, None
    seen = collections.defaultdict(set)   # frame -> keys after each draw
    tot = collections.Counter(); rep = collections.Counter(); pre = collections.Counter(); src = collections.Counter()
    for p in passes:
        if not p['draws']: continue
        f = p['frame']
        key = hash(('load', content.get(p['rt'], p['rt']) if p['load'] == 1 else 'new', p['w'], p['h']))
        full0 = key; ok, line = True, []
        # a loaded target whose first draw covers it all: the old contents may not matter; tried as a second key
        alt = hash(('any', p['w'], p['h'])); altok = True
        for d in p['draws']:
            tx = tuple(content[t[0]] if t[0] in content else (t[0], t[1]) for t in d['tex'])
            dk = (d['pso'], d['st'], d['b'], tx)
            key, alt = hash((key, dk)), hash((alt, dk))
            ok = ok and key in seen[f - 1]; altok = altok and alt in seen[f - 1]
            seen[f] |= {key, alt}
            pre[f] += d['us'] * (ok or altok)
            line.append((('=' if ok else '~' if altok else ' '), d))
        us = sum(d['us'] for d in p['draws']); tot[f] += us
        whole = ok or altok
        rep[f] += us * whole
        content[p['rt']] = key if ok or not altok else alt
        if us >= a.min_us or a.draws:
            print(f"f{f} {'REPEAT' if whole else '      '} {us:6.0f}us rt={p['rt'][-7:]} {p['w']}x{p['h']} load={p['load']} "
                  + ', '.join(f"{s}{d['name'][:26]}({d['us']:.0f})" for s, d in line if d['us'] >= a.min_us or a.draws))
            if a.draws:
                for s, d in line: print('        ', s, d['name'][:34], d['st'], 'b=' + d['b'], 't=', d['tex'])
    print('\nframe   total us  whole passes repeated  repeated draws (prefix of a pass)')
    for f in sorted(tot): print(f"{f:5d} {tot[f]:9.0f} {rep[f]:12.0f} ({100*rep[f]/max(tot[f],1):3.0f}%) {pre[f]:12.0f} ({100*pre[f]/max(tot[f],1):3.0f}%)")


if __name__ == '__main__': main()
