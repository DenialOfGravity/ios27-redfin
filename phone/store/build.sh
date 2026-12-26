#!/bin/bash
# Cross-compile USR-13 store helpers (sapd-ios wrapper, appleid-construct, sweet_mescal_shim.dylib) for iOS 27.3 arm64e.
# Output binaries land in phone/store/out/ (gitignored via phone/*/out/).
set -euo pipefail

DIR="$(cd "$(dirname "$0")" && pwd)"
REPO="$(cd "$DIR/../.." && pwd)"

# shellcheck source=../../tools/agent/localbuild/env.sh
. "$REPO/tools/agent/localbuild/env.sh"

IOS_CC="${IOS_CC:-$LBIN/ios-cc}"
LDID="${LDID:-$(command -v ldid || echo "$TC/bin/ldid")}"
OUT="${OUT:-$DIR/out}"

[ -x "$IOS_CC" ] || die "ios-cc not found at $IOS_CC (run localbuild setup first)"
[ -x "$LDID" ] || die "ldid not found at $LDID"

mkdir -p "$OUT"

fix_ios27_macho() {
	python3 - "$1" "${2:-1}" <<'PYEOF'
import struct, sys
path, set_arm64e = sys.argv[1], int(sys.argv[2])
d = bytearray(open(path, 'rb').read())
if len(d) < 32 or struct.unpack_from('<I', d, 0)[0] != 0xfeedfacf:
    sys.exit(0)
ncmds = struct.unpack_from('<I', d, 16)[0]
off = 32
sym_off = cs_off = le_off = None
for _ in range(ncmds):
    cmd, cmdsz = struct.unpack_from('<II', d, off)
    if cmd == 0x2:
        sym_off = off
    elif cmd == 0x1d:
        cs_off = off
    elif cmd == 0x19 and bytes(d[off+8:off+24]).split(b'\x00')[0] == b'__LINKEDIT':
        le_off = off
    off += cmdsz
changed = False
if sym_off is not None:
    symo, nsyms, stro, strsz = struct.unpack_from('<4I', d, sym_off + 8)
    if stro % 8 != 0:
        pad = 8 - (stro % 8)
        sb = bytes(d[stro:stro + strsz])
        if cs_off is not None:
            cso = struct.unpack_from('<I', d, cs_off + 8)[0]
            if stro + strsz + pad <= cso:
                d[stro:stro + pad] = b'\x00' * pad
                d[stro + pad:stro + pad + strsz] = sb
            else:
                d[stro:stro] = b'\x00' * pad
                struct.pack_into('<I', d, cs_off + 8, cso + pad)
                if le_off is not None:
                    vmsz, foff, fsz = struct.unpack_from('<3Q', d, le_off + 32)
                    nfsz = fsz + pad
                    struct.pack_into('<Q', d, le_off + 32, max(vmsz, (nfsz + 0x3fff) & ~0x3fff))
                    struct.pack_into('<Q', d, le_off + 48, nfsz)
        else:
            d[stro:stro] = b'\x00' * pad
            if le_off is not None:
                vmsz, foff, fsz = struct.unpack_from('<3Q', d, le_off + 32)
                nfsz = fsz + pad
                struct.pack_into('<Q', d, le_off + 32, max(vmsz, (nfsz + 0x3fff) & ~0x3fff))
                struct.pack_into('<Q', d, le_off + 48, nfsz)
        struct.pack_into('<I', d, sym_off + 16, stro + pad)
        changed = True
if set_arm64e and struct.unpack_from('<I', d, 8)[0] != 0x80000002:
    struct.pack_into('<I', d, 8, 0x80000002)
    changed = True
if changed:
    open(path, 'wb').write(d)
PYEOF
}

say "Building sapd-ios wrapper"
"$IOS_CC" -O2 -Wall -Wextra -Werror -fPIC -o "$OUT/sapd-ios" "$DIR/sapd-wrap.c"
fix_ios27_macho "$OUT/sapd-ios" 1
"$LDID" -Cadhoc -S "$OUT/sapd-ios"

say "Building appleid-construct"
"$IOS_CC" -O2 -Wall -Wextra -Werror -fPIC -fobjc-arc \
	-framework Foundation -lobjc \
	-o "$OUT/appleid-construct" "$DIR/appleid-construct.m"
fix_ios27_macho "$OUT/appleid-construct" 1
"$LDID" -Cadhoc "-S$DIR/appleid-construct.ent" "$OUT/appleid-construct"

# STR-01: FairPlay App Store binary decryption. -Wno-format-truncation: the
# path buffers in sweetfp.c's process_scinfo are sized for walk()'s 4096-byte
# dirs, but gcc cannot bound the inlined `name` pointer across the static
# names[][] array.
say "Building sweetfpdecrypt (STR-01 FairPlay decryptor)"
"$IOS_CC" -O2 -Wall -Wextra -Werror -Wno-format-truncation -fPIC \
	-o "$OUT/sweetfpdecrypt" "$DIR/sweetfp.c"
fix_ios27_macho "$OUT/sweetfpdecrypt" 1
"$LDID" -Cadhoc -S "$OUT/sweetfpdecrypt"

say "Building sweetfpcd (STR-01 auto-decrypt daemon)"
"$IOS_CC" -O2 -Wall -Wextra -Werror -Wno-format-truncation -fPIC \
	-o "$OUT/sweetfpcd" "$DIR/sweetfpcd.c"
fix_ios27_macho "$OUT/sweetfpcd" 1
"$LDID" -Cadhoc -S "$OUT/sweetfpcd"

say "Building runmobile (STR-01 run-as-mobile launcher)"
"$IOS_CC" -O2 -Wall -Wextra -Werror -fPIC -o "$OUT/runmobile" "$DIR/runmobile.c"
fix_ios27_macho "$OUT/runmobile" 1
"$LDID" -Cadhoc -S "$OUT/runmobile"

say "Building sweet_mescal_shim.dylib"
"$IOS_CC" -dynamiclib -O2 -Wall -Wextra -Werror -fPIC -fobjc-arc \
	-install_name /var/local/lib/ios27-shims/sweet_mescal_shim.dylib \
	-framework Foundation -framework Security -lobjc -lz \
	-o "$OUT/sweet_mescal_shim.dylib" "$DIR/sweet_mescal_shim.m"
fix_ios27_macho "$OUT/sweet_mescal_shim.dylib" 1
"$LDID" -Cadhoc -S "$OUT/sweet_mescal_shim.dylib"

say "Built store helpers in $OUT:"
ls -lh "$OUT/sapd-ios" "$OUT/appleid-construct" "$OUT/sweet_mescal_shim.dylib" \
	"$OUT/sweetfpdecrypt" "$OUT/sweetfpcd" "$OUT/runmobile"
