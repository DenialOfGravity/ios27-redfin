#!/usr/bin/env python3
"""mkimage.py NAME KERNEL_DIR [BASE] [CMDLINE_FILE]: a bootable redfin image, made locally (WSL) by repacking BASE
(default r47a) with another kernel (u-lab; the phone agent's `mkimage` action runs this).

Kept from BASE (P/BASE/redfin-BASE.img, checked against its .sha256): the boot header (v3, os version/patch level,
header cmdline), the shim (boot "kernel", LZ4), the ADT inside the payload (with its /chosen gpufw,* GPU firmware and
sweet-poke script), the payload cmdline (or CMDLINE_FILE's first line), and the AVB footer's parameters (partition size,
name, algorithm, salt: the same kernel gives the same image, byte for byte).
MKIMAGE_SHIM=FILE (a build.sh shim shim-Image.lz4, checked against the SHA256SUMS next to it) replaces the shim; an image
made so passes its shim on when it is a BASE.
New: KERNEL_DIR/kernel.development.sweet(.gz) through the repo's tools/mkpayload.py (chained fixups resolved, segment
table), then mkbootimg (AOSP, LineageOS android_system_tools_mkbootimg) and avbtool add_hash_footer (android_external_avb).
mkpayload's ramlog VAs come from `nm`, which cannot read the Mach-O on Linux: they stay 0, as in every image so far
(r47a); an nm stub that prints nothing makes that independent of what nm the host has.

Refused: NAME exists (P/NAME), KERNEL_DIR without COMPILER.txt, with DO-NOT-BOOT.txt, or whose build.log lacks
"ISA check ok"; a kernel whose sha256 differs from KERNEL_DIR/SHA256SUMS; a BASE whose payload carries a ramdisk.
Output P/NAME/: redfin-NAME.img, redfin-NAME.sha256, NAME.cmdline, mkpayload.log, README.txt (base, kernel sha256,
KLOG_PA, compiler, tool versions). Written to P/.NAME.tmp first and renamed at the end (a failure leaves no NAME).

Tools: ~/redfin-build/tools/{mkbootimg,avb} (cloned there once, --depth 1), else tools/agent/vendor/{mkbootimg,avb}
(vendored copies, Apache-2.0). mkpayload.py + adt.py: $MKPAYLOAD_DIR, else $REPO/tools (REPO default ~/ios27-redfin).
"""
import gzip
import hashlib
import os
import re
import shlex
import shutil
import struct
import subprocess
import sys
import tempfile
import time

import os as _os, sys as _sys; _sys.path.insert(0, _os.path.dirname(_os.path.realpath(__file__)))
from pf_env import get_pf
P = get_pf()  # the workspace (the tools live in the repo since 2026-11-30)
TOOLS_HOME = os.path.expanduser('~/redfin-build/tools')
CLONES = {'mkbootimg': 'https://github.com/LineageOS/android_system_tools_mkbootimg',
          'avb': 'https://github.com/LineageOS/android_external_avb'}
NAME_RX = re.compile(r'^[a-z][0-9a-z]*(-[0-9a-z]+)*$')

RTC_SET_RX = re.compile(rb'SWEET RTC: time set to (\d+) \(RTC (\d+), offset (-?\d+)\)')


def rtc_offset():
    """(DSP-05) the PM8150 RTC -> Unix time offset (boot-arg sweetrtcoff) last seen in a klog, and where.
    The RTC is read-only and counts from its last reset, so without sweetrtcoff every boot starts in January 1970
    until timed sets the clock (~5-10 min later; SweetPlatformExpert::setGMTTimeOfDay logs the offset each time).
    That 56-year jump lands in the middle of launchd/dasd/locationd start-up. MKIMAGE_RTCOFF=0 turns it off,
    MKIMAGE_RTCOFF=N forces N."""
    env = os.environ.get('MKIMAGE_RTCOFF', '').strip()
    if env == '0':
        return None, 'MKIMAGE_RTCOFF=0'
    if env:
        return int(env), 'MKIMAGE_RTCOFF'
    logs = os.path.join(P, 'logs')
    cands = [os.path.join(logs, 'mon', f) for f in os.listdir(os.path.join(logs, 'mon'))
             if f.startswith('klog-')] if os.path.isdir(os.path.join(logs, 'mon')) else []
    cands += [os.path.join(logs, f) for f in os.listdir(logs) if f.endswith('-klog.txt') or f == 'klog.txt'] \
        if os.path.isdir(logs) else []
    for f in sorted(cands, key=os.path.getmtime, reverse=True)[:12]:
        try:
            with open(f, 'rb') as fh:
                fh.seek(max(0, os.path.getsize(f) - (64 << 20)))
                hits = RTC_SET_RX.findall(fh.read())
        except OSError:
            continue
        if hits:
            off = int(hits[-1][2])
            if off > 1_600_000_000:   # an offset that puts RTC 0 after 2020: a real network time, not a test value
                return off, os.path.relpath(f, P)
    return None, 'no SWEET RTC: time set to line in the newest klogs'

CMDLINE_OFF, BOOT_LINE_LENGTH = 0x48, 608
RAMLOG_OFF = CMDLINE_OFF + BOOT_LINE_LENGTH - 16


def die(msg):
    print('mkimage: REFUSED: ' + msg if not msg.startswith('!') else 'mkimage: FAILED: ' + msg[1:])
    sys.exit(1)


def sha256(path):
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        for b in iter(lambda: f.read(1 << 20), b''):
            h.update(b)
    return h.hexdigest()


def run(args, **kw):
    r = subprocess.run(args, capture_output=True, text=True, **kw)
    if r.returncode != 0:
        die(f'!{" ".join(shlex.quote(a) for a in args)}: exit {r.returncode}\n{r.stdout[-2000:]}{r.stderr[-2000:]}')
    return r.stdout


def tool_dir(name):
    d = os.path.join(TOOLS_HOME, name)
    if not os.path.isdir(d):
        os.makedirs(TOOLS_HOME, exist_ok=True)
        r = subprocess.run(['git', 'clone', '-q', '--depth', '1', CLONES[name], d], capture_output=True, text=True,
                           timeout=180)
        if r.returncode != 0:
            shutil.rmtree(d, ignore_errors=True)
    if os.path.isdir(d):
        rev = subprocess.run(['git', '-C', d, 'log', '-1', '--format=%H'], capture_output=True, text=True).stdout.strip()
        return d, f'{CLONES[name]} {rev or "?"}'
    v = os.path.join(os.path.dirname(os.path.realpath(__file__)), 'vendor', name)
    if os.path.isdir(v):
        ver = open(os.path.join(v, 'VERSION.txt')).read().strip() if os.path.exists(os.path.join(v, 'VERSION.txt')) else '?'
        return v, f'vendored {ver}'
    die(f'!no {name}: clone of {CLONES[name]} failed and no tools/agent/vendor/{name}')


def resolve_in_p(path):
    p = path if os.path.isabs(path) else os.path.join(P, path)
    p = os.path.realpath(p)
    if not (p + '/').startswith(os.path.realpath(P) + '/'):
        die(f'{path}: not inside the project folder')
    return p


def avb_info(avbtool, img):
    out = run([sys.executable, avbtool, 'info_image', '--image', img])
    info = {}
    for key in ('Image size', 'Algorithm', 'Rollback Index', 'Flags', 'Rollback Index Location', 'Hash Algorithm',
                'Partition Name', 'Salt', 'Digest', 'Image Size', 'Release String'):
        m = re.search(r'^\s*' + re.escape(key) + r':\s*(.*)$', out, re.M)
        info[key] = m.group(1).strip() if m else None
    info['props'] = re.findall(r'^\s*Prop: (.*)$', out, re.M)
    info['descriptors'] = len(re.findall(r'^\s+\w[\w ]* descriptor:', out, re.M))
    info['text'] = out
    return info


def _adt_off(val):
    return str(val).strip().lower() in ('', '0', 'off', 'none', 'false')


def _load_adt_manifest(repo_dir):
    """Read [adt] from REPO/state/redfin.toml (empty dict if absent or MKIMAGE_ADT_NO_MANIFEST=1)."""
    if os.environ.get('MKIMAGE_ADT_NO_MANIFEST') == '1':
        return {}, 'disabled'
    path = os.path.join(repo_dir, 'state', 'redfin.toml')
    if not os.path.isfile(path):
        return {}, None
    try:
        import tomllib
    except ImportError:
        return {}, None
    with open(path, 'rb') as f:
        data = tomllib.loads(f.read().decode())
    return dict(data.get('adt') or {}), path


def _set_adt_prop(node, key, val):
    """Set (key, 0, val) on node; return True if the property changed."""
    if node.prop(key) == val:
        return False
    node.props = [p for p in node.props if p[0] != key] + [(key, 0, val)]
    return True


def _next_phandle(root):
    mx = 0
    stack = [root]
    while stack:
        n = stack.pop()
        v = n.prop('AAPL,phandle')
        if v and len(v) >= 4:
            mx = max(mx, struct.unpack('<I', v[:4])[0])
        stack += n.children
    return struct.pack('<I', mx + 1)


def apply_adt_edits(adt_bytes, mp_dir, repo_dir):
    """Idempotently enforce [adt] from state/redfin.toml plus MKIMAGE_ADT_* env overrides.

    Returns (new_adt_bytes, note_line).
    """
    manifest, msrc = _load_adt_manifest(repo_dir)
    # Effective settings: explicit non-empty env var overrides [adt]; 0/off/none/false disables.
    def _eff(env_key, m_key):
        if env_key in os.environ and os.environ[env_key].strip() != '':
            v = os.environ[env_key].strip()
            mv = manifest.get(m_key, '')
            ms = '' if mv is None else str(mv).strip()
            return v, (v != ms)
        v = manifest.get(m_key, '')
        return ('' if v is None else str(v).strip()), False

    eff_mesa, ov_mesa = _eff('MKIMAGE_ADT_MESA', 'mesa')
    eff_soc, ov_soc = _eff('MKIMAGE_ADT_SOC_GEN', 'soc_generation')
    eff_excl, ov_excl = _eff('MKIMAGE_ADT_EXCLAVES', 'exclaves')
    eff_flash, ov_flash = _eff('MKIMAGE_ADT_FLASH', 'flash')
    eff_bb, ov_bb = _eff('MKIMAGE_ADT_BB', 'baseband')
    eff_btn, ov_btn = _eff('MKIMAGE_ADT_BUTTONS', 'buttons')
    eff_env, ov_env = _eff('MKIMAGE_ADT_OSENV', 'osenvironment')
    env_overrode = ov_mesa or ov_soc or ov_excl or ov_flash or ov_bb or ov_btn or ov_env

    edits = []
    if eff_mesa == '1':
        sys.path.insert(0, mp_dir)
        import importlib
        adt_mesa = importlib.import_module('adt-mesa')
        new_b, mn = adt_mesa.edit(adt_bytes)
        if new_b != adt_bytes:
            adt_bytes = new_b
            src_tag = 'MKIMAGE_ADT_MESA=1' if 'MKIMAGE_ADT_MESA' in os.environ else '[adt].mesa'
            edits.append(f'{mn} ({src_tag})')

    sys.path.insert(0, mp_dir)
    import adt as adtlib
    import mkadt

    root, _ = adtlib.parse(adt_bytes)
    changed = False

    if eff_soc and eff_soc.lower() not in ('off', 'none', 'false'):
        arm_io = next((c for c in root.children if c.name == 'arm-io'), None)
        if arm_io is None:
            die('adt soc_generation: the base ADT has no /arm-io')
        want = eff_soc.encode('ascii') + b'\0'
        if _set_adt_prop(arm_io, 'soc-generation', want):
            changed = True
            edits.append(f'/arm-io/soc-generation={eff_soc}')

    if eff_excl != '' and eff_excl.lower() not in ('off', 'none', 'false'):
        prod = next((c for c in root.children if c.name == 'product'), None)
        if prod is None:
            die('adt exclaves: the base ADT has no /product')
        val = struct.pack('<I', int(eff_excl))
        c1 = _set_adt_prop(prod, 'exclaves-enabled', val)
        c2 = _set_adt_prop(prod, 'has-exclaves', val)
        if c1 or c2:
            changed = True
            edits.append(f'/product/{{exclaves-enabled,has-exclaves}}={int(eff_excl)}')

    if eff_env and not _adt_off(eff_env):
        chosen = next((c for c in root.children if c.name == 'chosen'), None)
        if chosen is None:
            die('adt osenvironment: the base ADT has no /chosen')
        if _set_adt_prop(chosen, 'osenvironment', bytes(int(eff_env))):
            changed = True
            edits.append(f'/chosen/osenvironment={eff_env} NULs')

    if eff_flash == '1':
        prod = next((c for c in root.children if c.name == 'product'), None)
        if prod is None:
            die('adt flash: the base ADT has no /product')
        cam = next((c for c in prod.children if c.name == 'camera'), None)
        if cam is None:
            cam = adtlib.Node()
            cam.props = [('name', 0, b'camera\0'), ('AAPL,phandle', 0, _next_phandle(root))]
            prod.children.append(cam)
            changed = True
        if _set_adt_prop(cam, 'flash', struct.pack('<I', 1)):
            changed = True
            edits.append('/product/camera/flash=1')

    if eff_bb and not _adt_off(eff_bb):
        prod = next((c for c in root.children if c.name == 'product'), None)
        if prod is None:
            die('adt baseband: the base ADT has no /product')
        want = eff_bb.encode('ascii') + b'\0'
        if _set_adt_prop(prod, 'baseband-chipset', want):
            changed = True
            edits.append(f'/product/baseband-chipset={eff_bb}')

    if eff_btn and not _adt_off(eff_btn):
        prod = next((c for c in root.children if c.name == 'product'), None)
        if eff_mesa == '1' and prod is not None:
            # Repack of an image that already has the Touch ID label: the buttons go back to /product first, then
            # apply_touchid_label below makes /product/display0 again from them.
            prod.children = [c for c in prod.children if c.name != 'display0']
        btns = next((c for c in root.children if c.name == 'buttons'), None)
        if prod is None or btns is None:
            die('adt buttons: the base ADT needs /product and /buttons')
        before_props = (
            prod.prop('side-button-location'),
            prod.prop('volume-up-button-location'),
            prod.prop('volume-down-button-location'),
            btns.prop('opposed-power-vol-buttons'),
        )
        try:
            note = mkadt.apply_pixel5_buttons(root, eff_btn)
        except ValueError as e:
            die(f'adt buttons: {e}')
        after_props = (
            prod.prop('side-button-location'),
            prod.prop('volume-up-button-location'),
            prod.prop('volume-down-button-location'),
            btns.prop('opposed-power-vol-buttons'),
        )
        if after_props != before_props:
            changed = True
            edits.append(note)

    if eff_mesa == '1':
        try:
            note = mkadt.apply_touchid_label(root)
        except ValueError as e:
            die(f'adt touchid label: {e}')
        if note:
            changed = True
            edits.append(note)
        # MobileGestalt caches answers taken from this tree: MKIMAGE_MG_EPOCH=UNIXTIME hides an older cache once
        # (bsd/dev/sweet_dsc.c), so iOS rebuilds it.
        epoch = os.environ.get('MKIMAGE_MG_EPOCH', '').strip()
        chosen = next((c for c in root.children if c.name == 'chosen'), None)
        if epoch and chosen is not None and _set_adt_prop(chosen, 'sweet-mg-epoch', struct.pack('<I', int(epoch))):
            changed = True
            edits.append(f'/chosen/sweet-mg-epoch={epoch}')

    if changed:
        new_bytes = adtlib.serialize(root)
        if new_bytes == adt_bytes:
            edits = []
        adt_bytes = new_bytes

    if edits:
        tag = ' ([adt]/env)' if msrc and msrc != 'disabled' else ''
        return adt_bytes, 'ADT edit     ' + '; '.join(edits) + tag
    if msrc and msrc != 'disabled':
        if env_overrode:
            return adt_bytes, 'ADT ok       unchanged (MKIMAGE_ADT_* override active)'
        return adt_bytes, 'ADT ok       matches [adt] (state/redfin.toml)'
    return adt_bytes, ''


def default_base_from_manifest():
    """Pick the newest valid base image from state/redfin.toml ([flashed] vs [boot], preferring [flashed] on tie)."""
    repo = os.path.expanduser(os.environ.get('REPO', '~/ios27-redfin'))
    toml_p = os.path.join(repo, 'state', 'redfin.toml')
    if not os.path.isfile(toml_p):
        return 'r47a'
    try:
        import tomllib
        m = tomllib.loads(open(toml_p, 'rb').read().decode())
        cands = []
        for prio, sec in ((1, 'flashed'), (0, 'boot')):
            bimg = (m.get(sec) or {}).get('image', '')
            if not bimg:
                continue
            p = os.path.join(P, bimg, f'redfin-{bimg}.img')
            if os.path.isfile(p):
                cands.append((os.path.getmtime(p), prio, bimg))
        if cands:
            cands.sort(reverse=True)
            return cands[0][2]
    except Exception:
        pass
    return 'r47a'


def main():
    a = sys.argv[1:]
    if not 2 <= len(a) <= 4:
        print(__doc__)
        sys.exit(2)
    name, kdir = a[0], a[1]
    base = a[2] if len(a) > 2 and a[2] not in ('', '-') else default_base_from_manifest()
    clfile = a[3] if len(a) > 3 else None
    if not NAME_RX.match(name) or not NAME_RX.match(base):
        die('NAME/BASE: lower-case letters, digits and dashes')
    out_dir = os.path.join(P, name)
    if os.path.lexists(out_dir):
        die(f'{name} exists ({out_dir}): pick a new name')
    # --- kernel dir checks
    kdir = resolve_in_p(kdir)
    if not os.path.isdir(kdir):
        die(f'{kdir}: no such directory')
    if os.path.exists(os.path.join(kdir, 'DO-NOT-BOOT.txt')):
        die(f'{kdir} has DO-NOT-BOOT.txt:\n' + open(os.path.join(kdir, 'DO-NOT-BOOT.txt'), errors='replace').read()[:500])
    if not os.path.exists(os.path.join(kdir, 'COMPILER.txt')):
        die(f'{kdir} has no COMPILER.txt (not a checked kernel build)')
    blog = os.path.join(kdir, 'build.log')
    if not os.path.exists(blog) or 'ISA check ok' not in open(blog, errors='replace').read():
        die(f'{kdir}: build.log lacks "ISA check ok"')
    kname = None
    kraw = kgz = ''
    for cand in ('kernel.development.nami', 'kernel.release.nami', 'kernel.development.sweet', 'kernel.release.sweet'):
        if os.path.exists(os.path.join(kdir, cand)) or os.path.exists(os.path.join(kdir, cand + '.gz')):
            kname = cand
            kraw = os.path.join(kdir, cand)
            kgz = kraw + '.gz'
            break
    if not kname:
        die(f'{kdir}: no kernel.{{development,release}}.{{nami,sweet}}(.gz)')
    # --- base
    bdir = os.path.join(P, base)
    bimg = os.path.join(bdir, f'redfin-{base}.img')
    if not os.path.exists(bimg):
        die(f'no base image {bimg}')
    bsha = sha256(bimg)
    bshaf = os.path.join(bdir, f'redfin-{base}.sha256')
    if os.path.exists(bshaf) and open(bshaf).read().split()[0] != bsha:
        die(f'{bimg} does not match {bshaf}')
    mkb, mkb_ver = tool_dir('mkbootimg')
    avbd, avb_ver = tool_dir('avb')
    avbtool = os.path.join(avbd, 'avbtool.py')
    mp_dir = os.environ.get('MKPAYLOAD_DIR') or os.path.join(os.path.expanduser(os.environ.get('REPO', '~/ios27-redfin')), 'tools')
    mkpayload = os.path.join(mp_dir, 'mkpayload.py')
    if not os.path.exists(mkpayload) or not os.path.exists(os.path.join(mp_dir, 'adt.py')):
        die(f'!no mkpayload.py + adt.py in {mp_dir} (set MKPAYLOAD_DIR or REPO)')
    mp_ver = subprocess.run(['git', '-C', mp_dir, 'log', '-1', '--format=%h %cs', '--', 'mkpayload.py'], capture_output=True,
                            text=True).stdout.strip() or 'sha256 ' + sha256(mkpayload)[:12]

    tmp_out = os.path.join(P, f'.{name}.tmp')
    if os.path.lexists(tmp_out):
        shutil.rmtree(tmp_out)
    os.makedirs(tmp_out)
    with tempfile.TemporaryDirectory(prefix='mkimage-') as t:
        # --- the kernel (checked against SHA256SUMS when there is one)
        kern = os.path.join(t, kname)
        if os.path.exists(kraw):
            shutil.copy(kraw, kern)
        else:
            with gzip.open(kgz, 'rb') as f, open(kern, 'wb') as o:
                shutil.copyfileobj(f, o)
        ksha = sha256(kern)
        sums = os.path.join(kdir, 'SHA256SUMS')
        if os.path.exists(sums):
            want = [l.split()[0] for l in open(sums) if l.strip().endswith(kname)]
            if want and want[0] != ksha:
                die(f'kernel sha256 {ksha} != SHA256SUMS {want[0]}')
        # --- unpack BASE
        u = os.path.join(t, 'u')
        args_text = run([sys.executable, os.path.join(mkb, 'unpack_bootimg.py'), '--boot_img', bimg, '--out', u,
                         '--format=mkbootimg'])
        margs = shlex.split(args_text)
        if '--header_version' not in margs or margs[margs.index('--header_version') + 1] != '3':
            die(f'!{base}: not a boot image v3 ({args_text.strip()[:300]})')
        bpay = open(os.path.join(u, 'ramdisk'), 'rb').read()
        if bpay[:8] != b'SWEETXNU':
            die(f'!{base}: the ramdisk is not a SWEETXNU payload')
        adt_off, adt_size = struct.unpack_from('<2Q', bpay, 0x20)
        adt = bpay[adt_off:adt_off + adt_size]
        if b'RAMDisk' in adt:
            die(f'{base}: its payload carries a ramdisk (ADT memory-map RAMDisk): not supported')
        repo_dir = os.path.dirname(os.path.dirname(os.path.dirname(os.path.realpath(__file__))))
        adt, adt_note = apply_adt_edits(adt, mp_dir, repo_dir)
        adt_override = os.environ.get('MKIMAGE_ADT', '').strip()
        if adt_override:
            adt_p = os.path.expanduser(adt_override)
            if not os.path.isfile(adt_p):
                die(f'MKIMAGE_ADT not found: {adt_p}')
            adt = open(adt_p, 'rb').read()
            adt_note = f'ADT override {adt_p} ({len(adt)} bytes)'
        open(os.path.join(t, 'adt.bin'), 'wb').write(adt)
        bcl = bpay[CMDLINE_OFF:CMDLINE_OFF + BOOT_LINE_LENGTH - 16].split(b'\0', 1)[0].decode()
        ring_va, total_va = struct.unpack_from('<2Q', bpay, RAMLOG_OFF)
        if clfile:
            cl = open(resolve_in_p(clfile), encoding='utf-8').read().strip().splitlines()[0].strip()
        else:
            cl = bcl
        rtcoff, rtc_src = rtc_offset()
        if rtcoff is not None:
            cl = ' '.join([w for w in cl.split() if not w.startswith('sweetrtcoff=')] + [f'sweetrtcoff={rtcoff}'])
        rtc_note = f'sweetrtcoff    {rtcoff} (from {rtc_src})' if rtcoff is not None else f'sweetrtcoff    none ({rtc_src})'
        if len(cl.encode()) >= BOOT_LINE_LENGTH - 16:
            die(f'cmdline {len(cl.encode())} bytes: at most {BOOT_LINE_LENGTH - 17}')
        # --- payload (nm stub: ramlog VAs 0, as in r47a)
        stub = os.path.join(t, 'bin')
        os.makedirs(stub)
        with open(os.path.join(stub, 'nm'), 'w') as f:
            f.write('#!/bin/sh\nexit 0\n')
        os.chmod(os.path.join(stub, 'nm'), 0o755)
        env = dict(os.environ, PATH=stub + os.pathsep + os.environ.get('PATH', ''))
        pay = os.path.join(t, 'payload')
        log = run([sys.executable, mkpayload, kern, os.path.join(t, 'adt.bin'), pay, '--cmdline', cl], env=env)
        open(os.path.join(tmp_out, 'mkpayload.log'), 'w').write(log)
        npay = open(pay, 'rb').read()
        if npay[:8] != b'SWEETXNU':
            die('!mkpayload output is not a payload')
        if (ring_va, total_va) != (0, 0):
            print(f'mkimage: note: {base} had ramlog VAs {ring_va:#x} {total_va:#x}; this image has 0 (nm stub)')
        # --- boot image: BASE's header arguments, the new payload as the ramdisk
        rd = margs.index('--ramdisk')
        margs[rd + 1] = pay
        shim_img = os.path.join(u, 'kernel')
        shim_note = 'shim           from the base'
        if os.environ.get('MKIMAGE_SHIM', '').strip():
            src = resolve_in_p(os.environ['MKIMAGE_SHIM'].strip())
            ssum = os.path.join(os.path.dirname(src), 'SHA256SUMS')
            if not os.path.isfile(src) or open(src, 'rb').read(4) != b'\x04\x22\x4d\x18':
                die(f'MKIMAGE_SHIM {src}: not an LZ4 frame (want shim-Image.lz4)')
            want = [l.split()[0] for l in open(ssum) if l.split()[-1] == os.path.basename(src)] if os.path.exists(ssum) else []
            if want != [sha256(src)]:
                die(f'MKIMAGE_SHIM {src}: its sha256 is not in {ssum}')
            shim_img = os.path.join(t, 'shim.lz4')
            shutil.copy(src, shim_img)
            margs[margs.index('--kernel') + 1] = shim_img
            shim_note = f'shim           {src} sha256 {want[0]} (not the base\'s)'
        img = os.path.join(t, 'boot.img')
        run([sys.executable, os.path.join(mkb, 'mkbootimg.py')] + margs + ['--output', img])
        # --- AVB footer with BASE's parameters
        bi = avb_info(avbtool, bimg)
        if bi['props'] or bi['descriptors'] != 1 or bi['Algorithm'] != 'NONE':
            die(f'!{base}: AVB footer with properties/descriptors/signing not handled:\n{bi["text"][:800]}')
        part_size = re.match(r'(\d+)', bi['Image size'] or '')
        if not part_size or not bi['Salt'] or not bi['Partition Name']:
            die(f'!{base}: AVB info unreadable:\n{bi["text"][:800]}')
        cmd = [sys.executable, avbtool, 'add_hash_footer', '--image', img, '--partition_size', part_size.group(1),
               '--partition_name', bi['Partition Name'], '--salt', bi['Salt'],
               '--hash_algorithm', bi['Hash Algorithm'] or 'sha256']
        if bi['Rollback Index'] and bi['Rollback Index'] != '0':
            cmd += ['--rollback_index', bi['Rollback Index']]
        run(cmd)
        ni = avb_info(avbtool, img)
        for k in ('Image size', 'Algorithm', 'Hash Algorithm', 'Partition Name', 'Salt', 'Rollback Index', 'Flags'):
            if ni[k] != bi[k]:
                die(f'!AVB footer differs from {base} in {k}: {ni[k]} vs {bi[k]}')
        # --- the shim and header came through unchanged
        u2 = os.path.join(t, 'u2')
        args2 = shlex.split(run([sys.executable, os.path.join(mkb, 'unpack_bootimg.py'), '--boot_img', img, '--out', u2,
                                 '--format=mkbootimg']))
        if open(os.path.join(u2, 'kernel'), 'rb').read() != open(shim_img, 'rb').read():
            die('!the shim changed while repacking')
        norm = lambda xs: ['<file>' if x.startswith(t) else x for x in xs]   # noqa: E731
        if norm(args2) != norm(margs):
            die(f'!header arguments differ from {base}: {norm(args2)} vs {norm(margs)}')
        isha = sha256(img)
        shutil.move(img, os.path.join(tmp_out, f'redfin-{name}.img'))
    open(os.path.join(tmp_out, f'redfin-{name}.sha256'), 'w').write(f'{isha}  redfin-{name}.img\n')
    open(os.path.join(tmp_out, f'{name}.cmdline'), 'w').write(cl + '\n')
    klog = open(os.path.join(kdir, 'KLOG_PA.txt')).read().strip() if os.path.join(kdir, 'KLOG_PA.txt') and os.path.exists(os.path.join(kdir, 'KLOG_PA.txt')) \
        else 'unknown (no KLOG_PA.txt)'
    build = open(os.path.join(kdir, 'BUILD.txt')).read().strip() if os.path.exists(os.path.join(kdir, 'BUILD.txt')) else ''
    train_note = ''
    tm_path = os.path.join(kdir, 'TRAIN-MANIFEST.json')
    if os.path.isfile(tm_path):
        shutil.copyfile(tm_path, os.path.join(tmp_out, 'TRAIN-MANIFEST.json'))
        try:
            import json as _json
            tm = _json.load(open(tm_path))
            cs = ', '.join(f"{c['task']}({c.get('ref','')}@{c.get('sha','')[:10]})" for c in tm.get('constituents', []))
            train_note = f"train          {tm.get('train_id', name)} base main@{tm.get('base_main_sha', '')[:10]}: {cs}\n"
        except Exception:
            pass
    readme = f"""redfin-{name}.img  made {time.strftime('%Y-%m-%d %H:%M:%S %z')} by tools/agent/mkimage.py (local repack)
image sha256   {isha}
base           {base} (redfin-{base}.img sha256 {bsha}): boot header, shim, ADT (GPU firmware, poke script),
               {'payload cmdline' if not clfile else 'cmdline from ' + clfile}, AVB footer parameters (salt {bi['Salt']})
{shim_note}
kernel         {os.path.relpath(kdir, P)}/{kname}  sha256 {ksha}
{train_note}KLOG_PA        {klog}
{adt_note}
{rtc_note}
compiler       {open(os.path.join(kdir, 'COMPILER.txt')).read().strip()}
{('build          ' + build.replace(chr(10), chr(10) + '               ')) if build else ''}
cmdline        {name}.cmdline ({len(cl)} bytes){' (differs from the base)' if cl != bcl else ' (= base)'}
ramlog VAs     0 (mkpayload's nm cannot read the Mach-O on Linux; as r47a)
tools          mkpayload.py {mp_ver}; mkbootimg {mkb_ver}; avbtool {avb_ver}
boot           {('RAM only: phone agent `boot ' + name + '` (fastboot boot; checked against the .sha256)') if name.startswith('r') else 'test name (the agent boot action takes r* names only)'}
"""
    open(os.path.join(tmp_out, 'README.txt'), 'w').write(readme)
    os.rename(tmp_out, out_dir)
    print(readme)
    for line in log.splitlines()[:8]:
        print('  mkpayload: ' + line)
    print(f'mkimage: ok -> {name}/redfin-{name}.img')


if __name__ == '__main__':
    main()
