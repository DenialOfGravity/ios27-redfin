#!/bin/bash
# Cross-compile the iOS 27.3 bring-up ObjC runtime shims for arm64 iOS and ad-hoc sign with ldid.
# Output dylibs land in phone/ios27-shims/out/ (gitignored via phone/*/out/).
set -euo pipefail

DIR="$(cd "$(dirname "$0")" && pwd)"
REPO="$(cd "$DIR/../.." && pwd)"

# shellcheck source=../../tools/agent/localbuild/env.sh
. "$REPO/tools/agent/localbuild/env.sh"

IOS_CC="${IOS_CC:-$LBIN/ios-cc}"
LDID="${LDID:-$(command -v ldid || echo "$TC/bin/ldid")}"
OUT="${OUT:-$DIR/out}"
INSTALL_PREFIX="${INSTALL_PREFIX:-/var/local/lib/ios27-shims}"

[ -x "$IOS_CC" ] || die "ios-cc not found at $IOS_CC (run localbuild setup first)"
[ -x "$LDID" ] || die "ldid not found at $LDID"

mkdir -p "$OUT"

SHIMS=(
	sweet_backlight_shim
	sweet_poster_shim
	sweet_cb_barrier
	sweet_mad_shim
)

COMMON_CFLAGS=(
	-O2
	-Wall
	-Wextra
	-Werror
	-fPIC
	-fblocks
	-shared
	-framework CoreFoundation
	-lobjc
)

# iOS 27 (Darwin 25) dyld requires 8-byte aligned LC_SYMTAB.stroff; pacstripped arm64e system processes
# (SpringBoard, backboardd, PosterBoard, mobileactivationd) also require cpusubtype 0x80000002
# (CPU_SUBTYPE_ARM64E | PTRAUTH_ABI) to load DYLD_INSERT_LIBRARIES dylibs.
fix_ios27_macho() {
	python3 - "$1" "${2:-1}" <<'PYEOF'
import struct, sys
path, set_arm64e = sys.argv[1], int(sys.argv[2])
d = bytearray(open(path, 'rb').read())
if len(d) < 32 or struct.unpack_from('<I', d, 0)[0] != 0xfeedfacf:
    sys.exit(0)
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
    elif cmd == 0x19 and bytes(d[off+8:off+24]).split(b'\x00')[0] == b'__LINKEDIT':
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
if set_arm64e:
    if struct.unpack_from('<I', d, 8)[0] != 0x80000002:
        struct.pack_into('<I', d, 8, 0x80000002)
        changed = True
if changed:
    open(path, 'wb').write(d)
PYEOF
}

for name in "${SHIMS[@]}"; do
	src="$DIR/${name}.c"
	dst="$OUT/${name}.dylib"
	say "Building ${name}.dylib"
	"$IOS_CC" "${COMMON_CFLAGS[@]}" \
		-install_name "${INSTALL_PREFIX}/${name}.dylib" \
		-o "$dst" "$src"
	fix_ios27_macho "$dst" 1
	"$LDID" -Cadhoc -S "$dst"
done

say "Built ${#SHIMS[@]} arm64e-tagged iOS 27 shims in $OUT:"
ls -lh "$OUT"/*.dylib
