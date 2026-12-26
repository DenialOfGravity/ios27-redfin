#!/bin/sh
# Build SweetFPS.dylib for iOS 27.3 (arm64e + 8-byte LC_SYMTAB.stroff + ad-hoc signed) into phone/fps/out.
set -e
cd "$(dirname "$0")"
ROOT=$(cd ../.. && pwd)
CC="${IOS_CC:-$ROOT/work/userland/bin/ios-cc}"
[ -x "$CC" ] || CC="$HOME/redfin-build/toolchain/lb-bin/ios-cc"
[ -x "$CC" ] || CC="$HOME/redfin27-build/toolchain/lb-bin/ios-cc"
LDID="${LDID:-$(command -v ldid || echo "$HOME/redfin-build/toolchain/bin/ldid")}"
[ -x "$LDID" ] || LDID="$HOME/redfin27-build/toolchain/bin/ldid"
mkdir -p out
"$CC" -O2 -Wall -Wextra -Werror -Wno-unused-parameter -Wno-deprecated-declarations -fobjc-arc -dynamiclib \
	-install_name /var/local/lib/SweetFPS.dylib \
	-framework Foundation -framework QuartzCore -framework CoreFoundation \
	-Wl,-weak_library,CMPhoto.tbd \
	-o out/SweetFPS.dylib SweetFPS.m heic_vt.c 2>&1 | grep -v "was built for newer 'iOS' version" || true
[ -f out/SweetFPS.dylib ]
python3 - out/SweetFPS.dylib <<'PYEOF'
import struct, sys
p = sys.argv[1]
d = bytearray(open(p, 'rb').read())
ncmds = struct.unpack_from('<I', d, 16)[0]
off = 32
sym_off = cs_off = le_off = None
for _ in range(ncmds):
    cmd, cmdsz = struct.unpack_from('<II', d, off)
    if cmd == 0x2: sym_off = off
    elif cmd == 0x1d: cs_off = off
    elif cmd == 0x19 and bytes(d[off+8:off+24]).split(b'\x00')[0] == b'__LINKEDIT': le_off = off
    off += cmdsz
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
                    struct.pack_into('<Q', d, le_off + 32, max(vmsz, (new_fsz + 0x3fff) & ~0x3fff))
                    struct.pack_into('<Q', d, le_off + 48, new_fsz)
        else:
            d[stro:stro] = b'\x00' * pad
            if le_off is not None:
                vmsz, foff, fsz = struct.unpack_from('<3Q', d, le_off + 32)
                new_fsz = fsz + pad
                struct.pack_into('<Q', d, le_off + 32, max(vmsz, (new_fsz + 0x3fff) & ~0x3fff))
                struct.pack_into('<Q', d, le_off + 48, new_fsz)
        struct.pack_into('<I', d, sym_off + 16, stro + pad)
struct.pack_into('<I', d, 8, 0x80000002)
open(p, 'wb').write(d)
PYEOF
if [ -x "$LDID" ]; then
	"$LDID" -Cadhoc -S out/SweetFPS.dylib
else
	codesign -f -s - out/SweetFPS.dylib
fi
ls -la out/SweetFPS.dylib
