#!/usr/bin/env python3
"""tsample-sym.py (GPU-18) TS.txt [--hm PHONE_HakiosMetal] [--hmu UNSTRIPPED_HakiosMetal] [--top N]: symbolicated profile
of a phone/tools/tsample dump (pa27 sh '/var/local/bin/tsample PROC N US [THREAD]' > TS.txt; pa27 get it).
Shared-cache frames: dylibs extracted into $DSC_EXTRACT (default ~/redfin27-work/dsc27; ipsw dyld extract DSC NAME -o DIR)
give local symbols via llvm-nm; others go through `ipsw dyld a2s` ($DSC, cached in TS.txt.sym.json). HakiosMetal on
the phone is `strip -x`: --hmu takes an unstripped relink of the same commit (bench/build.sh without strip) and maps
addresses through the exported symbols both share. Env STACKS=pat1,pat2 prints the top stacks with PAT in the top 3 frames.
Samples whose leaf is a libsystem_kernel trap are 'blocked/kernel' and bucketed by the first non-libsystem caller."""
import sys, os, re, json, bisect, subprocess, collections, argparse
from concurrent.futures import ThreadPoolExecutor
ap=argparse.ArgumentParser(); ap.add_argument('ts'); ap.add_argument('--hm'); ap.add_argument('--hmu');ap.add_argument('--top',type=int,default=30)
a=ap.parse_args()
DSC=os.environ.get('DSC') or os.path.expanduser('~/redfin27-work/dsc/dyld_shared_cache_arm64e'); CACHE=os.path.expanduser('~/redfin27-work/dsc27.a2s')
imgs=[]; samples=[]; slide=0; cur=None
for l in open(a.ts):
    p=l.split()
    if not p: continue
    if p[0]=='I': imgs.append((int(p[1],16),' '.join(p[2:])))
    elif p[0]=='C': slide=int(p[1],16)
    elif p[0]=='S': samples.append([int(x,16) for x in p[2:]])
imgs.sort(); bases=[b for b,_ in imgs]
def img(pc):
    i=bisect.bisect_right(bases,pc)-1
    return imgs[i] if i>=0 else (0,'?')
hm=[]
if a.hm:
    nm=subprocess.run(['llvm-nm','-n','--defined-only','-C',a.hm],capture_output=True,text=True).stdout
    for l in nm.splitlines():
        q=l.split(None,2)
        if len(q)==3 and q[1] in 'tT': hm.append((int(q[0],16),q[2]))
hmb=[x for x,_ in hm]
anch=[]; 
if a.hmu:
    def _syms(f,full=False):
        r=[]
        for l in subprocess.run(['llvm-nm','-n','--defined-only','-C',f],capture_output=True,text=True).stdout.splitlines():
            q=l.split(None,2)
            if len(q)==3 and q[1] in ('tT' if full else 'T'): r.append((int(q[0],16),q[2]))
        return r
    pa={n:v for v,n in _syms(a.hm)}; ub=_syms(a.hmu,True); ug={n:v for v,n in _syms(a.hmu)}
    anch=sorted((v,ug[n]-v) for n,v in pa.items() if n in ug); anb=[x for x,_ in anch]
    hm=ub; hmb=[x for x,_ in hm]
symf=a.ts+'.sym.json'
sym=json.load(open(symf)) if os.path.exists(symf) else {}
def isdsc(path): return not ('HakiosMetal' in path or path.startswith('/var') or path.startswith('/usr/local') or path.startswith('/private'))
def key(pc):
    b,path=img(pc); n=os.path.basename(path)
    if 'HakiosMetal.bundle' in path:
        off=pc-b+0  # nm addresses are vmaddr (no __PAGEZERO for dylib/bundle)
        if anch:
            j=bisect.bisect_right(anb,off)-1
            off+=anch[j][1] if j>=0 else 0
        i=bisect.bisect_right(hmb,off)-1
        return f"HM:{hm[i][1][:90]}" if i>=0 else f"HM+0x{off:x}"
    return (n, pc-slide)
# pass 1: which dsc addresses need names
def is_trap(st):
    return img(st[0])[1].endswith('libsystem_kernel.dylib')
need=collections.Counter()
for st in samples:
    for pc in st[:12]:
        k=key(pc)
        if isinstance(k,tuple): need[k]+=1
todo=[k for k,c in need.most_common(400) if f"{k[1]:x}" not in sym]
def a2s(k):
    r=subprocess.run(['ipsw','dyld','a2s',DSC,hex(k[1]),'--cache',CACHE],capture_output=True,text=True)
    out=(r.stdout+r.stderr).strip().splitlines()
    m=[l for l in out if l.startswith('0x')]
    s=m[-1].split(': ',1)[1] if m else '?'
    s=re.sub(r' \+ \d+$','',s)
    return f"{k[1]:x}", f"{k[0]}:{s}"
if todo:
    print(f"resolving {len(todo)} addresses...",file=sys.stderr)
    with ThreadPoolExecutor(8) as ex:
        for h,s in ex.map(a2s,todo): sym[h]=s
    json.dump(sym,open(symf,'w'))
_ext={}
def ext(n):
    if n not in _ext:
        f=os.path.join(os.environ.get('DSC_EXTRACT') or os.path.expanduser('~/redfin27-work/dsc27'),n); t=[]
        if os.path.exists(f):
            for l in subprocess.run(['llvm-nm','-n','--defined-only',f],capture_output=True,text=True).stdout.splitlines():
                q=l.split(None,2)
                if len(q)==3 and q[1] in 'tT': t.append((int(q[0],16),q[2]))
        _ext[n]=(t,[x for x,_ in t])
    return _ext[n]
def name(pc):
    k=key(pc)
    if isinstance(k,str): return k
    t,tb=ext(k[0])
    if t:
        i=bisect.bisect_right(tb,k[1])-1
        if i>=0: return f"{k[0]}:{t[i][1]}"
    return sym.get(f"{k[1]:x}", f"{k[0]}+?")
n=len(samples)
WAIT=('mach_msg2_trap','semaphore_wait','__psynch_cvwait','__ulock_wait','__workq_kernreturn','kevent','__semwait','__psynch_mutexwait','__select','swtch_pri','thread_switch')
cls=collections.Counter(); oncpu=[]; blocked=collections.Counter()
for st in samples:
    if not st: continue
    leaf=name(st[0])
    if is_trap(st):
        # first caller outside libsystem_kernel
        names=[name(pc) for pc in st[:10]]
        caller=next((x for x in names[1:] if not x.startswith('libsystem_kernel')),'?')
        idle=any('__CFRunLoopServiceMachPort' in x for x in names)
        if idle: cls['idle (runloop wait)']+=1; continue
        blocked[f"{leaf.split(':',1)[-1]} <- {caller}"]+=1; cls['kernel/blocked']+=1
        oncpu.append(st)  # keep: may be kernel work (IOConnect)
        continue
    cls['user on-CPU']+=1; oncpu.append(st)
print(f"{a.ts}: {n} samples: "+', '.join(f"{k} {v} ({100*v/n:.1f}%)" for k,v in cls.most_common()))
busy=len(oncpu)
print(f"\n== non-idle samples: {busy}. kernel-trap leaves by caller (top {a.top}):")
for k,v in blocked.most_common(a.top): print(f"  {100*v/busy:5.1f}% {v:5d}  {k}")
leaf=collections.Counter(name(st[0]) for st in oncpu if not is_trap(st))
print(f"\n== user leaf functions (% of non-idle):")
for k,v in leaf.most_common(a.top): print(f"  {100*v/busy:5.1f}% {v:5d}  {k[:150]}")
inc=collections.Counter(); imginc=collections.Counter()
for st in oncpu:
    ns=[name(pc) for pc in st]
    for x in set(ns): inc[x]+=1
    # image layer of the leaf, with the top-most 'owner': HM if any HM frame
    li=name(st[0]).split(':')[0]
    imginc[('HakiosMetal(any frame)' if any(x.startswith('HM') for x in ns) else 'no HakiosMetal frame')]+=1
print(f"\n== by HakiosMetal involvement: "+', '.join(f"{k} {100*v/busy:.1f}%" for k,v in imginc.most_common()))
limg=collections.Counter()
for st in oncpu:
    x=name(st[0]); limg['kernel trap' if is_trap(st) else (x.split(':')[0] if ':' in x else x.split('+')[0])]+=1
print("== leaf image: "+', '.join(f"{k} {100*v/busy:.1f}%" for k,v in limg.most_common(12)))
print(f"\n== inclusive (% of non-idle, top {a.top*2}):")
for k,v in inc.most_common(a.top*2): print(f"  {100*v/busy:5.1f}% {v:5d}  {k[:150]}")
import os as _o
for pat in (_o.environ.get('STACKS') or '').split(','):
    if not pat: continue
    c=collections.Counter()
    for st in samples:
        ns=[name(pc) for pc in st]
        if any(pat in x for x in ns[:3]):
            c[' < '.join(re.sub(r'^(\w[\w.]*):_*','',x)[:60] for x in ns[:9])]+=1
    print(f"\n== stacks with '{pat}' in the top 3 frames ({sum(c.values())}):")
    for k,v in c.most_common(8): print(f"  {v:4d}  {k}")
