#!/usr/bin/env python3
"""fix-ios27-macho.py: Align LC_SYMTAB.stroff to 8 bytes (required by Darwin 25/iOS 27 dyld),
optionally tag cpusubtype = 0x80000002 (CPU_SUBTYPE_ARM64E | PTRAUTH_ABI) for pacstripped
arm64e system processes, and optionally ad-hoc sign via ldid -Cadhoc -S.

Usage:
  python3 tools/fix-ios27-macho.py [--arm64e] [--sign] FILE [FILE...]
"""
import argparse
import shutil
import struct
import subprocess
import sys


def fix_macho(path: str, set_arm64e: bool = False) -> bool:
    d = bytearray(open(path, 'rb').read())
    if len(d) < 32 or struct.unpack_from('<I', d, 0)[0] != 0xfeedfacf:
        return False
    ncmds = struct.unpack_from('<I', d, 16)[0]
    off = 32
    sym_off = None
    cs_off = None
    le_off = None
    for _ in range(ncmds):
        cmd, cmdsz = struct.unpack_from('<II', d, off)
        if cmd == 0x2:
            sym_off = off
        elif cmd == 0x1d:
            cs_off = off
        elif cmd == 0x19 and bytes(d[off + 8:off + 24]).split(b'\x00')[0] == b'__LINKEDIT':
            le_off = off
        off += cmdsz

    changed = False
    if sym_off is not None:
        symo, nsyms, stro, strsz = struct.unpack_from('<4I', d, sym_off + 8)
        if stro % 8 != 0:
            pad = 8 - (stro % 8)
            strbytes = bytes(d[stro:stro + strsz])
            if cs_off is not None:
                cso = struct.unpack_from('<I', d, cs_off + 8)[0]
                if stro + strsz + pad <= cso:
                    d[stro:stro + pad] = b'\x00' * pad
                    d[stro + pad:stro + pad + strsz] = strbytes
                else:
                    d[stro:stro] = b'\x00' * pad
                    struct.pack_into('<I', d, cs_off + 8, cso + pad)
                    if le_off is not None:
                        vmsz, foff, fsz = struct.unpack_from('<3Q', d, le_off + 32)
                        new_fsz = fsz + pad
                        new_vmsz = max(vmsz, (new_fsz + 0x3fff) & ~0x3fff)
                        struct.pack_into('<Q', d, le_off + 32, new_vmsz)
                        struct.pack_into('<Q', d, le_off + 48, new_fsz)
            else:
                d[stro:stro] = b'\x00' * pad
                if le_off is not None:
                    vmsz, foff, fsz = struct.unpack_from('<3Q', d, le_off + 32)
                    new_fsz = fsz + pad
                    new_vmsz = max(vmsz, (new_fsz + 0x3fff) & ~0x3fff)
                    struct.pack_into('<Q', d, le_off + 32, new_vmsz)
                    struct.pack_into('<Q', d, le_off + 48, new_fsz)
            struct.pack_into('<I', d, sym_off + 16, stro + pad)
            changed = True

    if set_arm64e and struct.unpack_from('<I', d, 8)[0] != 0x80000002:
        struct.pack_into('<I', d, 8, 0x80000002)
        changed = True

    if changed:
        open(path, 'wb').write(d)
    return changed


def main() -> int:
    ap = argparse.ArgumentParser(description='Fix Mach-O LC_SYMTAB.stroff alignment and optional arm64e subtype for iOS 27.')
    ap.add_argument('--arm64e', action='store_true', help='Set cpusubtype to 0x80000002 (CPU_SUBTYPE_ARM64E | PTRAUTH_ABI)')
    ap.add_argument('--sign', action='store_true', help='Ad-hoc sign with ldid -Cadhoc -S after patching')
    ap.add_argument('files', nargs='+', help='Mach-O binaries or dylibs to patch in place')
    a = ap.parse_args()

    ldid = shutil.which('ldid') if a.sign else None
    if a.sign and not ldid:
        print('fix-ios27-macho: ldid not found on PATH', file=sys.stderr)
        return 1

    for path in a.files:
        fix_macho(path, set_arm64e=a.arm64e)
        if a.sign:
            subprocess.run([ldid, '-Cadhoc', '-S', path], check=True)
    return 0


if __name__ == '__main__':
    sys.exit(main())
