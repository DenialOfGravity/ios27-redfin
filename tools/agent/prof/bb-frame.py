#!/usr/bin/env python3
"""bb-frame.py (GPU-18) logs/traces/NAME/perfetto.json [vsync_ms] (from pa27 trace): per displayed backboardd frame: start (CA 0x003 on the display thread) ->
deferred submit -> GPU done (end of the fence wait that started after the submit) -> SwapEnd, the display thread's
and the submitter's on-CPU time, and the interval to the previous SwapEnd. For frames that took >= 3 vsyncs: which
stage was longest."""
import json, sys, collections, bisect
p=sys.argv[1]; V=float(sys.argv[2]) if len(sys.argv)>2 else 11.14
j=json.load(open(p)); ev=j['traceEvents'] if isinstance(j,dict) else j
names={e['tid']:e['args']['name'] for e in ev if e.get('ph')=='M' and e.get('name')=='thread_name'}
bb={t for t,n in names.items() if n.startswith('backboardd')}
X=sorted((e for e in ev if e.get('ph')=='X' and e.get('tid') in bb), key=lambda e:e['ts'])
se=[e for e in X if e['name']=='IOMFB SwapEnd']
disp=collections.Counter(e['tid'] for e in se).most_common(1)[0][0]
starts=[e['ts'] for e in X if e['tid']==disp and e['name']=='CA 0x003']
subs=[(e['ts'],e['tid']) for e in X if e['name']=='GPU_SUBMIT']; subt=[s[0] for s in subs]
waits=[(e['ts'],e['ts']+e['dur']) for e in X if e['name']=='Accel WaitFence']; wt=[w[0] for w in waits]
run=collections.defaultdict(list)
for e in X:
    if e['name']=='running': run[e['tid']].append((e['ts'],e['ts']+e['dur']))
def on(tid,a,b): return sum(max(0,min(b,y)-max(a,x)) for x,y in run[tid] if y>a and x<b)/1e3
rows=[]; prev=None
for e in se:
    t=e['ts']; i=bisect.bisect_right(starts,t)-1
    if i<0: prev=t; continue
    st=starts[i]
    k=bisect.bisect_left(subt,st); sb=subs[k] if k<len(subs) and subs[k][0]<=t+50e3 else None
    r=dict(t=(t-ev[0].get('ts',0))/1e3, iv=(t-prev)/1e3 if prev else None, cpu_wall=None)
    if sb:
        r['start_sub']=(sb[0]-st)/1e3; r['disp_on']=on(disp,st,sb[0]); r['def_on']=on(sb[1],st,sb[0])
        m=bisect.bisect_left(wt,sb[0]); 
        if m<len(waits) and waits[m][0]-sb[0]<2e3: r['gpu']=(waits[m][1]-sb[0])/1e3
    r['start_se']=(t-st)/1e3; r['tick_gap']=(st-prev)/1e3 if prev else None
    rows.append(r); prev=t
def q(v,p): v=sorted(x for x in v if x is not None); return v[min(len(v)-1,int(p*len(v)))] if v else float('nan')
busy=[r for r in rows if r['iv'] and r['iv']<60]
print(f"{p}: {len(rows)} frames, {len(busy)} in motion (interval < 60 ms)")
for k in ('iv','start_sub','disp_on','def_on','gpu','start_se'):
    v=[r.get(k) for r in busy]; print(f"  {k:10} median {q(v,.5):6.2f} p90 {q(v,.9):6.2f} p99 {q(v,.99):6.2f}")
late=[r for r in busy if r['iv']>=2.5*V]
print(f"frames >= 3 vsyncs apart: {len(late)} ({100*len(late)/max(1,len(busy)):.1f}%)")
for k in ('start_sub','disp_on','def_on','gpu'):
    v=[r.get(k) for r in late]; print(f"  late {k:10} median {q(v,.5):6.2f} p90 {q(v,.9):6.2f}")
c=collections.Counter()
for r in late:
    parts={'CA+HM CPU (start->submit)':r.get('start_sub') or 0,'GPU (submit->done)':r.get('gpu') or 0}
    parts['idle before frame start (tick/commit)']=r['iv']-(r.get('start_se') or 0)
    c[max(parts,key=parts.get)]+=1
print('  longest part of a late frame interval:',dict(c))
# gap anatomy: for late frames, what happened between the previous SwapEnd and this frame's start
T0=ev[0].get('ts',0)
dX=[e for e in X if e['tid']==disp]
print('\nlate-frame gaps (ms from previous SwapEnd): prev GPU done, display-thread events in the gap')
shown=0; prevse=None; gapc=collections.Counter()
seT=[e['ts'] for e in se]
for idx,e in enumerate(se):
    t=e['ts']
    if idx==0: continue
    p0=seT[idx-1]; iv=(t-p0)/1e3
    if not (2.5*V<=iv<60): continue
    i=bisect.bisect_right(starts,t)-1; st=starts[i]
    # previous frame's GPU done
    k=bisect.bisect_left(subt,p0-30e3); pgd=None
    sb=[s for s in subs if p0-30e3<=s[0]<=p0+30e3]
    evs=[x for x in dX if p0<x['ts']<st and x['name'] not in ('running',)]
    runms=on(disp,p0,st)
    names_=collections.Counter(x['name'] for x in evs)
    sw=sum(x['dur'] for x in evs if x['name']=='IOMFB SwapWait')/1e3
    gapc['CA 0x003 starts in gap']+=sum(1 for x in evs if x['name']=='CA 0x003')
    if shown<14:
        print(f"  iv {iv:5.1f} start at +{(st-p0)/1e3:5.1f} disp on-CPU in gap {runms:5.2f} SwapWait {sw:5.2f} events {dict(names_.most_common(6))}")
        shown+=1
touch=sorted(e['ts'] for e in ev if e.get('ph')=='i' and e.get('name')=='TOUCH')
def neartouch(t, after=700e3):
    k=bisect.bisect_right(touch,t)-1
    return k>=0 and t-touch[k]<after
tb=[]; 
for idx,e in enumerate(se[1:],1):
    t=e['ts']; iv=(t-seT[idx-1])/1e3
    if iv<60 and neartouch(t): tb.append((t,iv))
late=[x for x in tb if x[1]>=2.5*V]
print(f"\ntouch-active (<=700 ms after a touch): {len(tb)} frames, >=3 vsync intervals {len(late)} ({100*len(late)/max(1,len(tb)):.1f}%)")
c=collections.Counter()
for t,iv in late:
    i=bisect.bisect_right(starts,t)-1; st=starts[i]; p0=t-iv*1e3
    k=bisect.bisect_left(subt,st); sbt=subs[k][0] if k<len(subs) and subs[k][0]<=t+50e3 else None
    gpu=None
    if sbt:
        m=bisect.bisect_left(wt,sbt)
        if m<len(waits) and waits[m][0]-sbt<2e3: gpu=(waits[m][1]-sbt)/1e3
    cpu=(sbt-st)/1e3 if sbt else 0
    idle=(st-p0)/1e3
    # previous frame's GPU end relative to p0
    print(f"  iv {iv:5.1f}: idle-before-start {idle:5.1f}  start->submit {cpu:5.1f}  gpu {gpu if gpu is None else round(gpu,1)}")
# serialization: does a frame start only after the previous frame's GPU done / latch?
lat=sorted(e['ts'] for e in ev if e.get('ph')=='i' and e.get('name')=='SCAN_LATCH')
vs=sorted(e['ts'] for e in ev if e.get('ph')=='i' and e.get('name')=='VSYNC')
print('\nheavy touch-active frames: this start relative to the previous frame (ms): prev start, prev submit, prev GPU done, prev SwapEnd, prev latch')
n=0; rel=collections.Counter()
for idx,e in enumerate(se[1:],1):
    t=e['ts']; iv=(t-seT[idx-1])/1e3
    if not (iv<60 and neartouch(t)): continue
    i=bisect.bisect_right(starts,t)-1; st=starts[i]
    pse=seT[idx-1]; pi=bisect.bisect_right(starts,pse)-1; pst=starts[pi]
    k=bisect.bisect_left(subt,pst); psub=subs[k][0] if k<len(subs) else None
    m=bisect.bisect_left(wt,psub) if psub else None
    pgd=waits[m][1] if m is not None and m<len(waits) and waits[m][0]-psub<2e3 else None
    l=bisect.bisect_left(lat,pse); plat=lat[l] if l<len(lat) else None
    if pgd is None or (pgd-psub)/1e3<8: continue
    d=lambda x: None if x is None else round((x-st)/1e3,1)
    w=(st-pgd)/1e3
    rel['start within 1.5 ms after prev GPU done' if 0<=w<1.5 else ('start before prev GPU done' if w<0 else 'start later than prev GPU done +1.5')]+=1
    if n<16: print(f"  iv {iv:5.1f}: prev start {d(pst)} submit {d(psub)} gpu-done {d(pgd)} SwapEnd {d(pse)} latch {d(plat)}"); n+=1
print(' ',dict(rel))
print('\ntouch-active frames: CPU (start->submit) vs GPU (submit->done) against one vsync')
cc=collections.Counter(); cpus=[]; gpus=[]
for r in rows:
    pass
for idx,e in enumerate(se[1:],1):
    t=e['ts']; iv=(t-seT[idx-1])/1e3
    if not (iv<60 and neartouch(t)): continue
    i=bisect.bisect_right(starts,t)-1; st=starts[i]
    k=bisect.bisect_left(subt,st)
    if not (k<len(subs) and subs[k][0]<=t+50e3): continue
    sbt=subs[k][0]; m=bisect.bisect_left(wt,sbt)
    if not (m<len(waits) and waits[m][0]-sbt<2e3): continue
    c=(sbt-st)/1e3; g=(waits[m][1]-sbt)/1e3; cpus.append(c); gpus.append(g)
    cc[('CPU>V' if c>V else 'CPU<=V')+' & '+('GPU>V' if g>V else 'GPU<=V')]+=1
print(' ',dict(cc), f"n={len(cpus)}")
print(f"  CPU median {q(cpus,.5):.2f} p90 {q(cpus,.9):.2f}; GPU median {q(gpus,.5):.2f} p90 {q(gpus,.9):.2f}")
