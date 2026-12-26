#!/bin/sh
# Build the standalone Adreno Metal driver (metal/) for iOS arm64 on our kernel's GPU (NativeAdreno ABI) into metal/out:
#   libhakios-metal.a      the core (metal/core) + the NativeAdreno transport (metal/transport)
#   hakios-metal-probe     on-phone probe (metal/tools/probe.cpp) on that transport, signed ad hoc
#   hmetal-host-tests.txt  the host tests' summary (a620), run first: a red host suite stops the build
#   bench/                 hmbench, blurbench, hmbench.metallib, HakiosMetal.bundle (metal/bench/build.sh)
#
#   metal/build.sh              (WSL local build: tools/agent/localbuild sets up ios-cc; or on a Mac)
#   HMETAL_HOST_TESTS=0 metal/build.sh   skip the host tests
#
# Inputs: work/userland/bin/ios-cc (clang -target arm64-apple-ios16.0 -isysroot <iPhoneOS SDK>).
# MESA: without MESA=1 the library is built WITHOUT the in-process compiler (compileAir refuses by name; the probe's
# fixtures are precompiled ir3, so its compute and draw stages still run). MESA=1 builds it WITH the compiler (AIR ->
# NIR -> ir3, -DHAKIOS_METAL_MESA) against the two Mesa builds of compiler/build-mesa.sh (Mesa 25.0.7 + AIR front
# end), named by MESA_SRC MESA_BUILD (host: host tests, compiler_test against tests/fixtures/a620/ for A620)
# and IOS_MESA_SRC IOS_MESA_BUILD (iOS: linked into the library and the probe);
# WORK/hmesa.env of build-mesa.sh holds all four (localbuild: `build hmesa`, then `build hmetal-mesa`).
# Nothing here touches the phone.
set -e
cd "$(dirname "$0")"
ROOT=$(cd .. && pwd)
CC="${IOS_CC:-$ROOT/work/userland/bin/ios-cc}"
[ -x "$CC" ] || CC="$HOME/redfin-build/toolchain/lb-bin/ios-cc"
[ -x "$CC" ] || CC="$HOME/redfin27-build/toolchain/lb-bin/ios-cc"
LDID="${LDID:-$(command -v ldid || echo "$HOME/redfin-build/toolchain/bin/ldid")}"
sign_adhoc() {
	if command -v codesign >/dev/null 2>&1; then codesign -f -s - "$1" 2>/dev/null && return 0; fi
	if [ -x "$LDID" ]; then "$LDID" -Cadhoc -S "$1" && return 0; fi
	return 1
}
OUT=out
mkdir -p "$OUT/obj"
# compiles run HM_JOBS at a time (default 6, two groups side by side); make holds each target's output back so the test logs stay whole
export HM_JOBS=${HM_JOBS:-6}
MJ="-j$HM_JOBS"
make --version 2>/dev/null | grep -q '^GNU Make [4-9]' && MJ="$MJ -Otarget"

# 1. host tests (g++/clang++ of the build host): the core as a620, the transport, the core through the transport
if [ "${HMETAL_HOST_TESTS:-1}" != 0 ]; then
	HOSTCXX=${HOSTCXX:-$(command -v g++ || command -v clang++)}
	command -v ccache >/dev/null 2>&1 && HOSTCXX="ccache $HOSTCXX"	# (tests are always run; only unchanged files are not compiled again)
	HOSTCXX="bash $PWD/pcxx.sh $HOSTCXX"
	if [ -n "${MESA:-}" ]; then
		: "${MESA_SRC:?MESA=1 wants MESA_SRC/MESA_BUILD (compiler/build-mesa.sh)}" "${MESA_BUILD:?}"
		export MESA MESA_SRC MESA_BUILD
		# the fixture tools and the kernels' bitcode first, then the fixtures made newer than them: `make test MESA=1`
		# would otherwise rewrite every fixture with this host's Mesa and llvm-as and compare the compiler with itself
		bcs=$(for f in tools/kernels/*.ll; do echo "out/host/kernels/$(basename "$f" .ll).bc"; done)
		make -s $MJ CXX="$HOSTCXX" out/host/ir3-kernel out/host/ir3_compiler $bcs > "$OUT/hmetal-host-tests.txt" 2>&1 ||
			{ cat "$OUT/hmetal-host-tests.txt"; exit 1; }
		touch tests/fixtures/*.hpp; [ ! -d "tests/fixtures/a620" ] || touch tests/fixtures/a620/*.hpp
	fi
	# (the core's suite and the transport's share no output: side by side, their logs joined in the old order)
	make -s $MJ -C transport/tests all CXX="$HOSTCXX" CHIP=a620 > "$OUT/hmetal-e2e.txt" 2>&1 & e2e=$!
	core=0; make -s $MJ test CXX="$HOSTCXX" CHIP=a620 >> "$OUT/hmetal-host-tests.txt" 2>&1 || core=1
	wait $e2e || core=1
	cat "$OUT/hmetal-e2e.txt" >> "$OUT/hmetal-host-tests.txt"; rm -f "$OUT/hmetal-e2e.txt"
	[ $core = 0 ] || { cat "$OUT/hmetal-host-tests.txt"; exit 1; }
	grep -E "^==|^chip:|tests, " "$OUT/hmetal-host-tests.txt"
	# (redfin hm-cache) the stage cache's host tool, with the phone's key (HAKIOS_METAL_MESA_ID as below): out/bench/seed/
	if [ -n "${MESA:-}" ]; then
		HMID=$(cat "$MESA_SRC/VERSION" 2>/dev/null || echo "${MESA_VERSION:-unknown}")+$(cd compiler && cat *.patch air/*.c air/*.h air/meson.build 2>/dev/null | sha256sum | cut -c1-12)
		make -s $MJ MESA=1 CXX="$HOSTCXX" out/host-mesa/hm-seed CXXFLAGS="-O2 -g -DHAKIOS_METAL_MESA_ID=\\\"$HMID\\\"" ||
			{ echo "hm-seed: build failed"; exit 1; }
		mkdir -p "$OUT/bench/seed"
		cp "out/host-mesa/hm-seed" bench/mkseed.sh "$OUT/bench/seed/"
		echo "$HMID" > "$OUT/bench/seed/MESA_ID.txt"
	fi
fi

# 2. the library: core/ + transport/native_adreno_transport.cpp
[ -x "$CC" ] || { echo "no $CC (the iOS cross compiler: tools/agent/localbuild ios_env)"; exit 1; }
# (process-wide objects are not destroyed at exit: RenderBox's threads still compile while the process exits, and used the
#  destroyed compile memo -- SIGSEGV in memoFind/memoKeep, "mutex lock failed". thread_local ones still are.)
CXXFLAGS="-x c++ -std=c++17 -O2 -g -Wall -Wextra -Werror -fc++-static-destructors=thread-local -DHAKIOS_METAL_NATIVE_ADRENO -Iinclude -Itransport"
LIBS=
if [ -n "${MESA:-}" ]; then
	: "${IOS_MESA_SRC:?MESA=1 wants IOS_MESA_SRC/IOS_MESA_BUILD (compiler/build-mesa.sh)}" "${IOS_MESA_BUILD:?}"
	S=$IOS_MESA_SRC B=$IOS_MESA_BUILD
	# Mesa's own -D set for its iOS objects (off ir3.c.o's ninja line, as tools/compiler.mk reads it)
	DEFS=$(grep -m1 -A4 '^build src/freedreno/ir3/libfreedreno_ir3.a.p/ir3.c.o:' "$B/build.ninja" | grep -m1 ' ARGS = ' |
		tr ' ' '\n' | grep '^-D' | grep -v "[\"'\\\\]" | tr '\n' ' ')	# (not the quoted PACKAGE_* strings: no shell here to unquote them)
	[ -n "$DEFS" ] || { echo "no -D set for ir3.c.o in $B/build.ninja"; exit 1; }
	INC=""
	for d in "$S/src" "$S/include" "$S/src/freedreno" "$S/src/freedreno/common" "$S/src/compiler" "$S/src/compiler/nir" \
		"$S/src/compiler/air" "$S/src/gallium/include" "$B/src" "$B/src/compiler" "$B/src/compiler/nir" "$B/src/freedreno" \
		"$B/src/freedreno/common" "$B/src/freedreno/isa"; do INC="$INC -isystem $d"; done
	for a in src/compiler/air/libair.a src/freedreno/ir3/libfreedreno_ir3.a src/freedreno/isa/libir3encode.a \
		src/freedreno/isa/libir3decode.a src/compiler/isaspec/libisaspec.a src/compiler/nir/libnir.a src/compiler/libcompiler.a \
		src/freedreno/fdl/libfreedreno_layout.a src/freedreno/common/libfreedreno_common.a src/util/libmesa_util.a \
		src/util/libmesa_util_sse41.a src/util/blake3/libblake3.a src/c11/impl/libmesa_util_c11.a; do
		[ -f "$B/$a" ] && LIBS="$LIBS $B/$a"
	done
	LIBS="$LIBS -lz -lm"
	# the compiled-stage cache's key (core/compiler.cpp): by default the stage format's version, bumped by
	# hand in compiler_cache.cpp (HAKIOS_METAL_CACHE_FORMAT), and the Mesa it is linked against -- its version and a hash of
	# our Mesa patches and AIR front end (compiler/), not of the built archives, which differ between two builds of the same
	# source; HM_CACHE_KEY=build opts into the archive-hash key
	CB=$(cat core/compiler*.cpp core/compiler_internal.hpp include/hakios-metal/*.hpp $LIBS 2>/dev/null | sha256sum | cut -c1-24)
	MV=$(cat "$S/VERSION" 2>/dev/null || echo "${MESA_VERSION:-unknown}")
	MP=$(cd compiler && cat *.patch air/*.c air/*.h air/meson.build 2>/dev/null | sha256sum | cut -c1-12)
	MID="$MV+$MP"
	echo "$MID" > "$OUT/MESA_ID.txt"
	CXXFLAGS="$CXXFLAGS -DHAKIOS_METAL_MESA -DHAKIOS_METAL_CACHE_BUILD=\"$CB\" -DHAKIOS_METAL_MESA_ID=\"$MID\" $DEFS $INC"
fi
CORE="pm4 gpu command compute texture texture_codecs render_encode render reuse link compiler_cache compiler metallib framecap c_api_resources c_api fake_gpu"
rm -f "$OUT"/obj/*.o
n=0 pids=
for f in $CORE transport/native_adreno_transport; do
	case $f in transport/*) src=$f.cpp;; *) src=core/$f.cpp;; esac
	"$CC" $CXXFLAGS -c "$src" -o "$OUT/obj/$(basename "$f").o" &
	pids="$pids $!" n=$((n + 1))
	[ $((n % HM_JOBS)) != 0 ] || { for p in $pids; do wait "$p" || exit 1; done; pids=; }
done
for p in $pids; do wait "$p" || exit 1; done
rm -f "$OUT/libhakios-metal.a"
# (Apple's ld wants the Darwin archive format)
AR=${AR:-$(command -v llvm-ar || echo ar)}
"$AR" --format=darwin rcs "$OUT/libhakios-metal.a" "$OUT"/obj/*.o 2>/dev/null || "$AR" rcs "$OUT/libhakios-metal.a" "$OUT"/obj/*.o

# 3. the probe (tools/probe.cpp: its fixtures are this tree's own kernels, nothing of Apple's)
# (-Wno-missing-field-initializers: probe.cpp leaves Bindings::samplers to its default; clang 21 -Werror refuses)
"$CC" $CXXFLAGS -Wno-missing-field-initializers -o "$OUT/hakios-metal-probe" "tools/probe.cpp" -x none "$OUT/libhakios-metal.a" $LIBS -lc++ \
	-framework IOKit -framework CoreFoundation -framework IOSurface 2>&1 | grep -v "was built for newer 'iOS' version" || true
[ -f "$OUT/hakios-metal-probe" ] || exit 1
strip -x "$OUT/hakios-metal-probe" 2>/dev/null || true
sign_adhoc "$OUT/hakios-metal-probe" || true
# 4. the bundle & benchmarks (bench/build.sh: hmbench, blurbench, hmbench.metallib, HakiosMetal.bundle); HMETAL_BENCH=0 skips
[ "${HMETAL_BENCH:-1}" = 0 ] || IOS_CC="$CC" HMB_LIBS="$LIBS" sh bench/build.sh
(cd "$OUT" && shasum -a 256 libhakios-metal.a hakios-metal-probe 2>/dev/null || sha256sum libhakios-metal.a hakios-metal-probe) > "$OUT/SHA256SUMS"
echo "MESA=${MESA:-} ${MESA:+(the in-process compiler: $IOS_MESA_BUILD)}" > "$OUT/MESA.txt"
ls -la "$OUT"
