#!/bin/bash
# SYS-03: the iOS 16 (ios-redfin phone/tools, 2026-12-16) on-phone debugging tools, rebuilt for iOS 27.3 with the
# localbuild toolchain (ios-cc, iPhoneOS27 SDK), signed ad hoc (with NAME-ents.plist when there is one), into out/.
# Called by `tools/agent/localbuild/build.sh ios27-userland`, which installs out/* into /var/local/bin.
# Plain arm64 executables load fine on iOS 27.3 (the arm64e/stroff fix-up is only for dylibs loaded into arm64e
# processes: learnings macho L1). Usage is at the top of each source:
#   psx      processes without /proc; psx -k NAME kills     pstack   PID: thread backtraces
#   pimg     PID [-a]: loaded images (non-shared-cache by default) with load addresses
#   tprobe   clocks, timed waits, per-process thread scheduling/QoS (-t NAME|PID)
#   tsample  PID|NAME [SAMPLES] [INTERVAL_US] [THREAD]: Mach stack-sampling profiler
#   pvm      PID [TOP]: footprint, compressed, regions by VM tag and the largest regions
#   openapp  BUNDLE_ID [URL]: launch an app                   lsreg    LaunchServices registration (no uicache)
#   netsvc   SystemConfiguration network service for an IF    nettest  DNS, TCP, then HTTPS
#   oslog    stream the unified log                           prefs    CFPreferences read/write (no defaults)
#   oslogshow FROM_EPOCH TO_EPOCH [-l] [PROC...]: the persisted unified log (log show)
#   sctl     NAME [INT|0xHEX|STRING]: read/write a sysctl     mgask    KEY...: MobileGestalt answers
#   autolock get|never|SECONDS: Settings > Auto-Lock          membw/memwarn  memory bandwidth / pressure probes
#   memlat   cache/memory latency ladder, syscall (-s), instruction (-a) costs (GPU-32)
#   pmem/pmemsnap  physical memory reads (/dev/pmem)          surfinuse  IOSurface use counts
#   imgdump  shared-cache code / dlsym lookups                a2s      shared-cache address -> image+symbol (pstack)
#   uiprobe  onscreen AX targets (pa ui)                      xtrafetch  GNSS XTRA download
#   sweettrace  kdebug trace for tools/agent/sweet-trace.py (pa trace / pa session)
#   sweetstate  state-dump helper (kern.sweet_* sysctls, process start times, mapped bundles)
#   sweetmon    monitor daemon: samples, klog tail, kdebug traces over TCP 5150 (pa mon-*, pa snap, pa crashdump)
#   sweetctl + SweetControl.app (phone/sweetctl): setuid root helper (pa fallback, pa perf --restart, to-fastboot)
#   toybox-full  toybox 0.8.11 macos_defconfig + the applets the pinned bootstrap toybox lacks (xargs, killall, ...)
#   mic_test (ios-redfin phone/audio)  record the default input, peak/RMS per second (SYS-03 mic check)
#   scap OUT.bgra              what the screen shows, with UBWC scanout on and nothing restarted (1125x2436 BGRA)
#   scapburst SECONDS [OUTDIR]  screenshots one after another: reports areas that flash for one picture (GPU-42)
#   visiontest [ROUNDS]        Vision requests on a drawn picture, results as hashes: do networks compute the same under two HM_* settings (USR-12)
#   icostress ROUNDS [OUTDIR]  app icons drawn in-process over and over and compared: finds drawing damage (SYS-05)
#   hm3dtest [NAME,...]        the Metal features 3D engines use, and a SceneKit scene, checked by pixels on one driver bundle (GPU-44)
#   mpstest [NAME-PART]        MetalPerformanceShaders' network kernels against the same arithmetic on the CPU (GPU-43)
#   esptest NET [all|NAMES]    one Espresso network on the CPU and the GPU engine, compared layer by layer (GPU-43)
#   scaletest                  a picture scaled by each route the image frameworks use, and what arrived (GPU-43)
#   dylibtest PATH [SYMBOL]    load a library in its own process and check its classes and methods (FS-07; for an arm64e
#                              library the tool needs cpusubtype 0x80000002 too, see learnings macho L1)
#   avplay / vtdecode (ios-redfin phone/video)  AVPlayer / VideoToolbox decode probes (SYS-03 video check)
# Left out of the iOS 16 list: expt/exq/runmigrator/imgtest (one-off probes), pdptest (xnu-1075 pdp_ip) and simpin
# (talks to the iOS 16 wland daemon; cellular is SYS-02) kept as source, the venus/qsee/fpc component builds (camera/video/Touch ID wire-ups have their own steps).
set -euo pipefail
cd "$(dirname "$0")"
ROOT=$(cd ../.. && pwd)
CC="${IOS_CC:-$ROOT/work/userland/bin/ios-cc}"
[ -x "$CC" ] || CC="$HOME/redfin-build/toolchain/lb-bin/ios-cc"
[ -x "$CC" ] || CC="$HOME/redfin27-build/toolchain/lb-bin/ios-cc"
rm -rf out; mkdir -p out
quiet() { grep -v -e "was built for newer 'iOS' version" -e "does not support linking for platform iOS" || true; }
sign() {	# NAME
	if [ -f "$1-ents.plist" ]; then codesign -f -s - --entitlements "$1-ents.plist" "out/$1"
	else codesign -f -s - "out/$1"; fi
}
build() {	# NAME SOURCE [FLAGS...]
	local name=$1 src=$2
	shift 2
	"$CC" -O2 -Wall "$@" -o "out/$name" "$src" 2>&1 | quiet
	[ -f "out/$name" ] || { echo "FAILED: $name"; return 1; }
	sign "$name"
}
build mgask mgask.c -framework CoreFoundation
for c in membw memlat memwarn pimg pmem pmemsnap pstack pvm psx sctl sweetstate sweettrace tprobe tsample a2s; do build $c $c.c; done
for m in autolock nettest openapp oslog oslogshow prefs xtrafetch; do build $m $m.m -fobjc-arc -framework Foundation; done
build lsreg lsreg.m -fobjc-arc -framework Foundation -framework MobileCoreServices
build netsvc netsvc.m -fobjc-arc -framework Foundation -framework SystemConfiguration
build uiprobe uiprobe.m -fobjc-arc -framework Foundation -framework CoreGraphics
build surfinuse surfinuse.c -framework IOSurface -framework CoreFoundation
build icostress icostress.m -fobjc-arc -framework Foundation -framework CoreGraphics
build hm3dtest hm3dtest.m -fobjc-arc -Wno-unguarded-availability-new -Wno-deprecated-declarations -framework Foundation -framework CoreGraphics -framework IOKit -framework IOSurface -framework Metal -framework SceneKit
build visiontest visiontest.m -fobjc-arc -Wno-unguarded-availability-new -framework Foundation -framework CoreGraphics -framework CoreVideo -framework ImageIO -framework Metal -framework Vision
build mpstest mpstest.m -fobjc-arc -Wno-unguarded-availability-new -Wno-deprecated-declarations -framework Foundation -framework IOKit -framework Metal -framework MetalPerformanceShaders
build esptest esptest.m -fobjc-arc -Wno-unguarded-availability-new -framework Foundation -framework Metal
build scaletest scaletest.m -fobjc-arc -Wno-unguarded-availability-new -framework Foundation -framework CoreGraphics -framework CoreImage -framework CoreVideo -framework Metal -framework VideoToolbox
build scap scap.m -framework Foundation -framework IOSurface -framework QuartzCore
build scapburst scapburst.m -fobjc-arc -framework Foundation -framework IOSurface -framework QuartzCore
build imgdump imgdump.c -lobjc
build dylibtest dylibtest.m -framework Foundation -lobjc
build mic_test mic_test.m -fobjc-arc -framework Foundation -framework AVFoundation -framework AudioToolbox -framework CoreFoundation
build avplay avplay.m -fobjc-arc -framework Foundation -framework AVFoundation -framework CoreMedia -framework CoreVideo -framework QuartzCore
build vtdecode vtdecode.m venus_h264.c -fobjc-arc -framework Foundation -framework AVFoundation -framework VideoToolbox -framework CoreMedia -framework CoreVideo
build sweetmon sweetmon.c lz4/lz4.c -DSWEETMON_VERSION="\"$(git rev-parse --short HEAD 2>/dev/null || date +%F)\""
# SweetControl.app + setuid sweetctl
bash ../sweetctl/build.sh
cp ../sweetctl/out/sweetctl out/sweetctl
# toybox-full: the source tarball is cached by the userland target (TOYBOX_TGZ overrides)
TGZ=${TOYBOX_TGZ:-$(ls "$HOME"/redfin27-build/src/dl/toybox-0.8.11.tar.gz "$HOME"/redfin-build/src/dl/toybox-0.8.11.tar.gz 2>/dev/null | head -1 || true)}
if [ -n "$TGZ" ]; then
	TB=$PWD/out/.toybox; rm -rf "$TB"; mkdir -p "$TB"
	( cd "$TB" && tar xzf "$TGZ" && cd toybox-0.8.11 &&
	  mkdir -p ios-inc/sys &&
	  printf '#include <sys/ioctl.h>\n#include <stdint.h>\n#define DKIOCGETBLOCKSIZE _IOR(%s, 24, uint32_t)\n#define DKIOCGETBLOCKCOUNT _IOR(%s, 25, uint64_t)\n' "'d'" "'d'" > ios-inc/sys/disk.h &&
	  make -s macos_defconfig HOSTCC=cc >/dev/null &&
	  for c in GREP EGREP FGREP TR SORT SORT_FLOAT KILLALL SEQ TEST EXPR WHICH TIMEOUT XARGS STRINGS HEXDUMP DD; do
		sed -i "s/^# CONFIG_$c is not set/CONFIG_$c=y/" .config; grep -q "^CONFIG_$c=" .config || echo "CONFIG_$c=y" >> .config
	  done &&
	  { yes '' | make -s oldconfig HOSTCC=cc >/dev/null 2>&1 || true; } &&
	  CC="$CC" HOSTCC=cc CFLAGS="-I$PWD/ios-inc -Wno-deprecated-declarations" LDOPTIMIZE=-Wl,-dead_strip STRIP=strip \
		make -s -j"$(nproc)" toybox 2>&1 | quiet &&
	  cp toybox ../../toybox-full ) && codesign -f -s - out/toybox-full || echo "WARN toybox-full failed"
	rm -rf "$TB"
else
	echo "WARN toybox-full: no toybox-0.8.11.tar.gz in */src/dl"
fi
ls -l out
