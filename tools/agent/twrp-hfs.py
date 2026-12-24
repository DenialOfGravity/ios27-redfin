#!/usr/bin/env python3
"""twrp-hfs: list or copy files of the iOS 16 root (HFS+ on userdata) while the phone is in TWRP. Read-only.

  pa27 twrp-hfs info                 volume summary
  pa27 twrp-hfs list PATH...         type mode uid:gid size flags path -> $P/ios16/list-TIME.txt
  pa27 twrp-hfs get PATH...          the paths as a tar -> $P/ios16/get-TIME.tar (compared by SHA-256)

tools/hfsx.c opens the partition O_RDONLY; nothing is mounted and nothing is written but files in TWRP's /tmp (RAM).
A path with spaces needs quotes inside quotes: pa27 twrp-hfs get "'/a b/c'". Results may hold personal data and Apple
files: they stay in $P/ios16 (mode 700), never in git. Needs env ADB and P (phone-agent.sh sets them).
"""
import glob, hashlib, os, shlex, shutil, subprocess, sys, time

ADB, P = os.environ['ADB'], os.environ['P']
SRC = os.path.join(os.path.dirname(os.path.realpath(__file__)), '..', 'hfsx.c')
DEV, SIZE = '/dev/block/sda19', 68719476736     # redfin userdata
PC_MARGIN = 5 << 30                             # leave this much free on the PC


def die(msg):
    sys.exit(f'twrp-hfs: {msg}')


def sh(cmd, timeout=300):
    r = subprocess.run([ADB, '-d', 'shell', cmd], stdin=subprocess.DEVNULL, capture_output=True, timeout=timeout)
    return r.stdout.decode(errors='replace').replace('\r', '')


def binary():
    key = hashlib.sha256(open(SRC, 'rb').read()).hexdigest()[:12]
    out = os.path.join(P, 'builds', 'hfsx', key, 'hfsx')
    if os.path.exists(out):
        return out
    cc = os.environ.get('HFSX_CC') or next(iter(sorted(glob.glob(os.path.expanduser(
        '~/ghostlock-build/android-ndk-*/toolchains/llvm/prebuilt/linux-x86_64/bin/aarch64-linux-android30-clang')))), None)
    if not cc:
        die('no Android NDK clang found: set HFSX_CC to an aarch64 compiler that can link statically')
    os.makedirs(os.path.dirname(out), exist_ok=True)
    subprocess.run([cc, '-static', '-O2', '-s', '-o', out + '.new', SRC], check=True)
    os.rename(out + '.new', out)
    return out


def win(path):
    if not ADB.endswith('.exe'):
        return path
    return subprocess.run(['wslpath', '-w', path], capture_output=True, text=True, check=True).stdout.strip()


def pull(remote, local, size, sha):
    free = min(shutil.disk_usage(d).free for d in (P, '/mnt/c') if os.path.isdir(d))
    if free - size < PC_MARGIN:
        die(f'{size >> 20} MB would leave the PC under {PC_MARGIN >> 30} GB free ({free >> 30} GB now): not copied')
    with open(os.open(local, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600), 'wb') as f:
        subprocess.run([ADB, '-d', 'exec-out', f'cat {remote}'], stdin=subprocess.DEVNULL, stdout=f, timeout=1200)
    if hashlib.file_digest(open(local, 'rb'), 'sha256').hexdigest() != sha:
        die(f'{local} differs from the copy on the phone: do not use it')


def main():
    args = shlex.split(' '.join(sys.argv[1:]))
    if not args or args[0] not in ('info', 'list', 'get') or (args[0] != 'info' and len(args) < 2):
        die('usage: info | list PATH... | get PATH...')
    state = subprocess.run([ADB, '-d', 'get-state'], capture_output=True, text=True).stdout.strip()
    if state != 'recovery':
        die(f'the phone is not in TWRP (adb: {state or "no device"}): pa27 to-fastboot, then pa27 boot-twrp')
    probe = sh('readlink -f /dev/block/by-name/userdata; blockdev --getsize64 /dev/block/by-name/userdata').split()
    if probe != [DEV, str(SIZE)]:
        die(f'userdata is {probe}, expected {DEV} of {SIZE} bytes: stop')
    if any(line.split()[0] in (DEV, '/dev/block/by-name/userdata') for line in sh('cat /proc/mounts').splitlines() if line.strip()):
        die('userdata is mounted in TWRP: stop (this only reads an unmounted volume)')
    subprocess.run([ADB, '-d', 'push', win(binary()), '/tmp/hfsx'], check=True, capture_output=True)
    verb = {'info': 'info', 'list': 'list', 'get': 'tar'}[args[0]]
    paths = ' '.join(shlex.quote(a) for a in args[1:])
    log = sh(f'chmod 755 /tmp/hfsx; /tmp/hfsx {DEV} {verb} {paths} >/tmp/hfsx.out 2>/tmp/hfsx.err; '
             'echo "rc $?"; cat /tmp/hfsx.err; echo "== $(stat -c %s /tmp/hfsx.out) $(sha256sum /tmp/hfsx.out)"', 1200)
    head, _, tail = log.rpartition('== ')
    print(head.strip())
    rc = int(head.split()[1]) if head.startswith('rc ') else 1
    if rc not in (0, 2) or args[0] == 'info':       # 2: some paths were not found, the rest is complete
        sys.exit(rc)
    size, sha = int(tail.split()[0]), tail.split()[1]
    out = os.path.join(P, 'ios16')
    os.makedirs(out, mode=0o700, exist_ok=True)
    local = os.path.join(out, f'{args[0]}-{time.strftime("%Y%m%d-%H%M%S")}.{"txt" if verb == "list" else "tar"}')
    pull('/tmp/hfsx.out', local, size, sha)
    sh('rm -f /tmp/hfsx.out')
    print(f'{local} ({size} bytes, SHA-256 equal to the phone\'s)')
    sys.exit(rc)


if __name__ == '__main__':
    main()
