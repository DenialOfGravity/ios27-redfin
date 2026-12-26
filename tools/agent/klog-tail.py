#!/usr/bin/env python3
"""klog-tail.py TOTAL_PA [BYTES]: the last BYTES (default 65536) of the running kernel's log ring to stdout, with two
small /dev/pmem reads instead of klog.py's 4 MiB (uses SSH pmem-dump, falling back to legacy flame-files.py if present)."""
import os, struct, subprocess, sys, tempfile
PA = int(sys.argv[1], 0)
WANT = int(sys.argv[2], 0) if len(sys.argv) > 2 else 65536
SIZE = 4 << 20


def rd(off, n):
    key = os.path.expanduser(os.environ.get('PA_SSH_KEY', '~/.ssh/redfin-claude'))
    host = os.environ.get('PA_HOST', '192.168.7.2')
    cmd = [
        'ssh', '-i', key, '-o', 'StrictHostKeyChecking=no', '-o', 'UserKnownHostsFile=/dev/null',
        '-o', 'ConnectTimeout=10', '-o', 'LogLevel=ERROR', '-o', 'BatchMode=yes',
        f'root@{host}', f'/var/local/bin/pmem-dump {hex(off)} {n}',
    ]
    r = subprocess.run(cmd, timeout=30 + n // 50000, capture_output=True)
    if r.returncode == 0 and len(r.stdout) == n:
        return r.stdout
    if os.path.isfile('tools/flame-files.py'):
        with tempfile.NamedTemporaryFile(delete=False) as t:
            path = t.name
        try:
            subprocess.run(['python3', '-I', 'tools/flame-files.py', 'read', '/dev/pmem', hex(off), str(n), path], check=True,
                           stdout=subprocess.DEVNULL)
            return open(path, 'rb').read()
        finally:
            os.unlink(path)
    raise SystemExit(f'klog-tail: pmem-dump 0x{off:x}+{n} failed (rc={r.returncode}, got {len(r.stdout)} B)')


total = struct.unpack('<Q', rd(PA, 8))[0]
n = (min(WANT, total, SIZE) + 3) & ~3
if n > total:
    n = total & ~3
end = total % SIZE
start = (total - n) % SIZE
if start < end or end == 0:
    data = rd(PA + 8 + start, n)
else:
    data = rd(PA + 8 + start, SIZE - start) + rd(PA + 8, end)
sys.stdout.buffer.write(data)
