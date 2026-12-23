#!/bin/sh
# hmbench and what it runs, into phone/hmetal/out/bench (called by phone/hmetal/build.sh after the library):
#   hmbench               the benchmark (bench/hmbench.m), signed ad hoc  -> /var/local/bin/hmbench
#   hmbench.metallib      hakios-metal's own AIR kernels (tri_attr_vs, tri_tex_fs, tri_color_fs) in a container made
#                         by bench/mkmetallib.py (llvm-as of the .ll; no Apple tool, no Apple metallib) -> /var/local/hmetal/
#   HakiosMetal.bundle    hakios' render-capable plug-in (HakiosMetalCA.m, fetched at the pinned commit, never committed;
#                         bench/plugin.py's edits) over out/libhakios-metal.a -> /var/local/hmetal/HakiosMetal.bundle
# HMB_LIBS: Mesa's archives when the library is built with MESA=1 (phone/hmetal/build.sh passes its LIBS).
# Needs: $CC (ios-cc), llvm-as (LLVM 15+: opaque pointers), python3, curl (or HMB_CA_SRC=FILE).
set -e
cd "$(dirname "$0")"
ROOT=$(cd ../../.. && pwd)
CC="${IOS_CC:-$ROOT/work/userland/bin/ios-cc}"
[ -x "$CC" ] || CC="$HOME/redfin-build/toolchain/lb-bin/ios-cc"
[ -x "$CC" ] || CC="$HOME/redfin27-build/toolchain/lb-bin/ios-cc"
LDID="${LDID:-$(command -v ldid || echo "$HOME/redfin-build/toolchain/bin/ldid")}"
sign_adhoc() {
	if command -v codesign >/dev/null 2>&1; then codesign -f -s - "$1" 2>/dev/null && return 0; fi
	if [ -x "$LDID" ]; then "$LDID" -Cadhoc -S "$1" && return 0; fi
	return 1
}
# iOS 27 (Darwin 25) dyld requires 8-byte aligned LC_SYMTAB.stroff; pacstripped arm64e system processes
# (backboardd, SpringBoard) also require cpusubtype 0x80000002 (CPU_SUBTYPE_ARM64E | PTRAUTH_ABI) on bundles.
fix_ios27_macho() {
	python3 - "$1" "${2:-0}" <<'PYEOF'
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
UP=../upstream
O=../out/bench
mkdir -p "$O/obj"
HAKIOS_COMMIT=2631f5d7d4f9d7322aca60991b34ba465dec343b
CA_SHA=2f905fa6f74c956a20a93b629c09762efbbaa3797aa20e847029bbdfc8baf1aa
LLVM_AS=${LLVM_AS:-$(command -v llvm-as || ls /usr/bin/llvm-as-* 2>/dev/null | sort -V | tail -1)}

# 1. the metallib
for k in tri_attr_vs tri_tex_fs tri_color_fs tri_cflat_fs tri_texb_fs; do "$LLVM_AS" "$UP/tools/kernels/$k.ll" -o "$O/obj/$k.bc"; done
python3 mkmetallib.py "$O/hmbench.metallib" tri_attr_vs:vertex:"$O/obj/tri_attr_vs.bc" \
	tri_tex_fs:fragment:"$O/obj/tri_tex_fs.bc" tri_color_fs:fragment:"$O/obj/tri_color_fs.bc" tri_cflat_fs:fragment:"$O/obj/tri_cflat_fs.bc" tri_texb_fs:fragment:"$O/obj/tri_texb_fs.bc"

# 2. hmbench
"$CC" -x objective-c -fobjc-arc -O2 -g -Wall -Wno-deprecated-declarations -o "$O/hmbench" hmbench.m \
	-framework Foundation -framework Metal -framework IOSurface -framework IOKit -framework CoreFoundation 2>&1 |
	grep -v "was built for newer 'iOS' version" || true
[ -f "$O/hmbench" ]
strip -x "$O/hmbench" 2>/dev/null || true
fix_ios27_macho "$O/hmbench" 0
sign_adhoc "$O/hmbench" || true
#    blurbench (GPU-32): QuartzCore's narrow_blur_N passes off screen, from the phone's own metallib
"$CC" -x objective-c -fobjc-arc -O2 -Wall -Wno-deprecated-declarations -o "$O/blurbench" blurbench.m \
	-framework Foundation -framework Metal -framework IOKit -framework CoreFoundation 2>&1 |
	grep -v "was built for newer 'iOS' version" || true
[ -f "$O/blurbench" ]
strip -x "$O/blurbench" 2>/dev/null || true
fix_ios27_macho "$O/blurbench" 0
sign_adhoc "$O/blurbench" || true

# 3. the hakios plug-in (manual reference counting; modular compiler-checked .m/.h sources under plugin/, -Wall -Werror)
B=$O/HakiosMetal.bundle
rm -rf "$B" && mkdir -p "$B"
U=""; for s in open first_problem status formats variant_hook; do U="$U -Wl,-U,_native_bridge_metal_$s"; done
PLUGIN_OBJS=""
for f in plugin/HMPluginEnv.m plugin/HMPluginTelemetry.m plugin/HMPluginSpec.m plugin/HMPluginReflection.m plugin/HMPluginDevice.m plugin/HMPluginResources.m plugin/HMPluginCommandBuffer.m plugin/HMPluginEncoders.m; do
	o="$O/obj/$(basename "$f" .m).o"
	"$CC" -x objective-c -fno-objc-arc -O2 -g -Wall -Werror -Wno-deprecated-declarations -I$UP/include -Iplugin -c "$f" -o "$o" 2>&1 | grep -v "was built for newer 'iOS' version" || true
	[ -f "$o" ]
	PLUGIN_OBJS="$PLUGIN_OBJS $o"
done
"$CC" -bundle -o "$B/HakiosMetal" $PLUGIN_OBJS \
	../out/libhakios-metal.a ${HMB_LIBS:-} -lc++ -lobjc $U -framework Foundation -framework IOKit -framework IOSurface \
	-framework Metal -framework CoreFoundation 2>&1 | grep -v "was built for newer 'iOS' version" || true
[ -f "$B/HakiosMetal" ]
strip -x "$B/HakiosMetal" 2>/dev/null || true
cp Info.plist "$B/Info.plist"
fix_ios27_macho "$B/HakiosMetal" 1
sign_adhoc "$B/HakiosMetal" || codesign -f -s - "$B" 2>/dev/null || true
nm -u "$B/HakiosMetal" 2>/dev/null | grep -c . | sed 's/^/HakiosMetal: undefined symbols: /' || true
# 4. (H3) the SweetMetal2 stand-in for the window-server test (bench/m2shim.m): -> /System/Library/Extensions/SweetMetal2.bundle
#    for the test only, the real bundle kept at /var/local/SweetMetal2.bundle.pre-hmca
#    (hmapp) the dispatcher's choice on the build host first (bench/m2shim_test.c includes m2shim.m without Objective-C)
${HOSTCC:-cc} -Wall -Wextra -Werror -Wno-format-truncation -Iplugin -o "$O/obj/hm_env_test" hm_env_test.c && "$O/obj/hm_env_test"
${HOSTCC:-cc} -Wno-format-truncation -o "$O/obj/m2shim_test" m2shim_test.c && "$O/obj/m2shim_test"
S=$O/SweetMetal2-shim.bundle
rm -rf "$S" && mkdir -p "$S"
"$CC" -x objective-c -fno-objc-arc -O2 -g -Wall -Wno-deprecated-declarations -bundle -o "$S/SweetMetal2" m2shim.m \
	-lobjc -framework Foundation -framework CoreFoundation -framework Metal 2>&1 | grep -v "was built for newer 'iOS' version" || true
[ -f "$S/SweetMetal2" ]
strip -x "$S/SweetMetal2" 2>/dev/null || true
cp m2shim.plist "$S/Info.plist"
cp hm-env.default "$O/hm-env.default"	# (hm-int2) the env file template -> /var/local/hmetal/env
cp hm-install.sh "$O/hm-install.sh"	# (hm-int2b) installs by copy + rename (never in place)
fix_ios27_macho "$S/SweetMetal2" 1
sign_adhoc "$S/SweetMetal2" || codesign -f -s - "$S" 2>/dev/null || true
rm -rf "$O/obj"
(cd "$O" && { sha256sum hmbench hmbench.metallib HakiosMetal.bundle/HakiosMetal SweetMetal2-shim.bundle/SweetMetal2 hm-env.default hm-install.sh 2>/dev/null ||
	shasum -a 256 hmbench hmbench.metallib HakiosMetal.bundle/HakiosMetal SweetMetal2-shim.bundle/SweetMetal2 hm-env.default hm-install.sh; }) > "$O/SHA256SUMS"
ls -la "$O" "$B" "$S"
