#!/usr/bin/env python3
"""swtr-syscalls: system calls, failures and paths in a sweettrace file recorded with -S -c 3/1 (USR-13).

  swtr-syscalls.py FILE.swtr      counts, failed calls (errno, last path), then the file/identity calls in order
"""
import os,struct,sys,collections,re
b=open(sys.argv[1],'rb').read(); names={}
for l in open(''+os.path.dirname(os.path.realpath(__file__))+'/../../xnu/src/bsd/kern/syscalls.master'):
    m=re.match(r'^(\d+)\s+\S+\s+\S+\s+(?:\S+\s+)?\{\s*[\w ]+?[\s*]+(\w+)\(',l)
    if m: names[int(m[1])]=m[2]
ver,hs,nu,de,t0,t1,n=struct.unpack_from('<IIIIQQQ',b,8); wall=None
off=hs; nt=struct.unpack_from('<I',b,48)[0]
th={}
for i in range(nt):
    tid,pid,fl,comm=struct.unpack_from('<Qii32s',b,off+n*64+i*112); th[tid]=(pid,comm.split(b'\0')[0].decode(errors='replace'))
err=collections.Counter(); cnt=collections.Counter(); seq=[]; st={}; paths={}
for i in range(n):
    ts,a1,a2,a3,a4,tid,dbg,cpu,_=struct.unpack_from('<QQQQQQIIQ',b,off+i*64)
    c=dbg>>24; sc=(dbg>>16)&255; code=(dbg>>2)&0x3fff; fn=dbg&3; ms=(ts-t0)*nu/de/1e6
    if c==3 and sc==1 and code==36:
        if fn&1: paths[tid]=b''
        paths[tid]=paths.get(tid,b'')+struct.pack('<QQQ',*( (a2,a3,a4) if fn&1 else (a1,a2,a3)))+(b'' if fn&1 else struct.pack('<Q',a4))
    if c==4 and sc==0xc:
        nm=names.get(code,str(code))
        if fn&1: st[tid]=(nm,a1,a2,a3); paths.pop(tid,None)
        if fn&2:
            cnt[nm]+=1
            p=paths.get(tid,b'').split(b'\0')[0].decode(errors='replace') if tid in paths else ''
            if a1: err[(nm,a1,p[-90:])]+=1
            seq.append((ms,tid,nm,a1,a2,p))
print(n,'events, span',(t1-t0)*nu/de/1e9,'s'); print(cnt.most_common(45)); print('--errors')
for k,v in err.most_common(40): print(v,k)
print('--named'); 
for s in seq:
    if s[2] in('open','open_nocancel','open_dprotected_np','rename','unlink','mkdir','sysctlbyname','sysctl','fcntl','stat64','lstat64','csops','csops_audittoken','fpuid','proc_info','ptrace') : print('%.1f %x %s err=%d ret=%d %s'%(s[0],s[1],s[2],s[3],s[4],s[5][-80:]))
