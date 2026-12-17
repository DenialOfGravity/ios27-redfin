#!/usr/bin/env python3
"""pstk.py OUT NAME... : pstack every phone process whose path contains NAME, symbolicate with ipsw + the
iOS 27.3 (24C69) shared cache in ~/redfin27-work/dsc (or $DSC), write OUT. Run in WSL."""
import os
import re
import shutil
import subprocess
import sys

HOME = os.path.expanduser('~')


def default_ipsw(env=None, home=HOME):
    env = os.environ if env is None else env
    if env.get('IPSW'):
        return os.path.expanduser(env['IPSW'])
    found = shutil.which('ipsw')
    if found:
        return found
    for cand in (
        os.path.join(home, 'redfin27-build/toolchain/bin/ipsw'),
        os.path.join(home, 'redfin-build/toolchain/bin/ipsw'),
    ):
        if os.path.exists(cand):
            return cand
    return os.path.join(home, 'redfin-build/toolchain/bin/ipsw')


def default_dsc(env=None, home=HOME):
    env = os.environ if env is None else env
    if env.get('DSC'):
        return os.path.expanduser(env['DSC'])
    cands = (
        os.path.join(home, 'redfin27-work/dsc/dyld_shared_cache_arm64e'),
        os.path.join(home, 'redfin27-work/dsc27/dyld_shared_cache_arm64e'),
        os.path.join(home, 'redfin27-work/mnt-cryptex/root/System/Library/Caches/com.apple.dyld/dyld_shared_cache_arm64e'),
        os.path.join(home, 'redfin27-work/mnt-cryptex/System/Library/Caches/com.apple.dyld/dyld_shared_cache_arm64e'),
    )
    for cand in cands:
        if os.path.exists(cand):
            return cand
    return cands[0]


IPSW = default_ipsw()
DSC = default_dsc()
SSH = ['ssh', '-i', HOME + '/.ssh/redfin-claude', '-o', 'StrictHostKeyChecking=no', '-o', 'UserKnownHostsFile=/dev/null',
       '-o', 'ConnectTimeout=10', '-o', 'LogLevel=ERROR', 'root@192.168.7.2']


def main(argv=None):
    argv = sys.argv[1:] if argv is None else argv
    if len(argv) < 2:
        sys.exit('usage: pstk.py OUT NAME...')
    ipsw = default_ipsw()
    dsc = default_dsc()
    out = open(argv[0], 'w')

    def ph(cmd):
        return subprocess.run(SSH + [cmd], capture_output=True, text=True, timeout=60).stdout

    ps = ph('/bin/ps -Ao pid,comm')
    memo = {}

    def sym(a, slide):
        if a < 0x180000000 + slide:
            return '(main binary)'
        if a not in memo:
            r = subprocess.run([ipsw, 'dyld', 'a2s', dsc, hex(a), '-s', hex(slide)],
                               capture_output=True, text=True, timeout=120)
            o = (r.stdout.strip() or r.stderr.strip()).split('\n')[-1]
            o = re.sub(r'^0x[0-9a-f]+: ', '', o)
            o = re.sub(r'\x1b\[[0-9;]*m', '', o)
            memo[a] = o
        return memo[a]

    for name in argv[1:]:
        for line in ps.splitlines()[1:]:
            pid, comm = line.split(None, 1)
            if name.lower() not in comm.lower():
                continue
            st = ph('/var/local/bin/pstack ' + pid)
            m = re.search(r'slide 0x([0-9a-f]+)', st)
            print('==== %s %s' % (pid, comm), file=out, flush=True)
            if not m:
                print(st, file=out)
                continue
            slide = int(m.group(1), 16)
            for l in st.splitlines():
                t = re.match(r'thread (\d+): pc (0x[0-9a-f]+) lr (0x[0-9a-f]+)', l)
                if t:
                    print('  thread %s  pc %s' % (t.group(1), sym(int(t.group(2), 16), slide)), file=out)
                    continue
                if l.strip().startswith('bt'):
                    for x in l.split()[1:]:
                        print('      %s' % sym(int(x, 16), slide), file=out)
            out.flush()
    print('DONE', file=out)
    out.close()


if __name__ == '__main__':
    main()
