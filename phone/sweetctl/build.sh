#!/bin/sh
# ws-n-ctl: SweetControl.app (settings menu) and its setuid helper sweetctl, into phone/sweetctl/out.
# Called by phone/tools/build.sh (ios27-userland target), which copies out/sweetctl into the tools output.
# output like phone/video does. Install (phone agent `files put`, then on the phone):
#   (every file: put to NAME.new, then mv over: in-place overwrites keep a stale kernel code signature)
#   out/sweetctl            -> /var/local/bin/sweetctl, then: toybox chown root:wheel /var/local/bin/sweetctl && chmod 4755 /var/local/bin/sweetctl
#   out/SweetControl.app/*  -> /Applications/SweetControl.app/ (root:wheel, binary 755), then: lsreg /Applications/SweetControl.app; respring
#   (optional) app/Knobs.json -> /var/local/sweetctl/knobs.json to edit the menu on the phone without a rebuild
# The FPS overlay is in SweetFPS.dylib (phone/fps/SweetHUD.m).
set -e
cd "$(dirname "$0")"
CC=../../work/userland/bin/ios-cc
[ -x "$CC" ] || CC="$HOME/redfin-build/toolchain/lb-bin/ios-cc"
[ -x "$CC" ] || CC="$HOME/redfin27-build/toolchain/lb-bin/ios-cc"
rm -rf out; mkdir -p out/SweetControl.app
$CC -O2 -Wall -Wextra -Werror -Wno-unused-parameter -o out/sweetctl sweetctl.c \
	-framework IOKit -framework CoreFoundation
codesign -f -s - out/sweetctl
$CC -O2 -Wall -Wextra -Werror -Wno-unused-parameter -fobjc-arc -o out/SweetControl.app/SweetControl app/main.m \
	-framework Foundation -framework UIKit -framework QuartzCore -framework IOKit
cp app/Info.plist app/Knobs.json app/AppIcon60x60@2x.png app/AppIcon60x60@3x.png out/SweetControl.app/
# compile Info.plist to binary when a converter is there (both forms work)
if command -v plutil >/dev/null 2>&1; then
	plutil -convert binary1 out/SweetControl.app/Info.plist || echo "WARN: plutil -convert binary1 failed; keeping XML Info.plist" >&2
fi
python3 -I -c 'import json,sys; json.load(open(sys.argv[1]))' app/Knobs.json
codesign -f -s - --entitlements app/SweetControl-ents.plist out/SweetControl.app
ls -la out out/SweetControl.app
