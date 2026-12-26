#!/usr/bin/env python3
"""Read the running kernel's log ring (r9 kernel 30ba401b only) via SSH pmem-dump (fallback: legacy flame-files.py)."""
import os, struct, subprocess, sys
sys.path.insert(0, os.path.dirname(os.path.realpath(__file__)))
from pf_env import get_pf
OUT = os.path.join(get_pf(), 'logs', 'klog-r9.txt')
TOTAL_PA, RING_PA, SIZE = 0x101cee710, 0x101cee718, 4 << 20


def _read_ring(pa, n):
    key = os.path.expanduser(os.environ.get('PA_SSH_KEY', '~/.ssh/redfin-claude'))
    host = os.environ.get('PA_HOST', '192.168.7.2')
    cmd = [
        'ssh', '-i', key, '-o', 'StrictHostKeyChecking=no', '-o', 'UserKnownHostsFile=/dev/null',
        '-o', 'ConnectTimeout=10', '-o', 'LogLevel=ERROR', '-o', 'BatchMode=yes',
        f'root@{host}', f'/var/local/bin/pmem-dump {hex(pa)} {n}',
    ]
    r = subprocess.run(cmd, timeout=120, capture_output=True)
    if r.returncode == 0 and len(r.stdout) == n:
        return r.stdout
    if os.path.isfile('tools/flame-files.py'):
        subprocess.run(['python3', '-I', 'tools/flame-files.py', 'read', '/dev/pmem', hex(pa), str(n), '/tmp/klog.bin'], check=True)
        return open('/tmp/klog.bin', 'rb').read()
    raise SystemExit(f'klog-r9: pmem-dump 0x{pa:x}+{n} failed (rc={r.returncode}, got {len(r.stdout)} B)')


d = _read_ring(TOTAL_PA, 8 + SIZE)
total = struct.unpack_from('<Q', d, 0)[0]
ring = d[8:8 + SIZE]
if total <= SIZE:
    text = ring[:total]
else:
    p = total % SIZE
    text = ring[p:] + ring[:p]
open(OUT, 'wb').write(text)
print('log bytes written', total, '->', OUT)
