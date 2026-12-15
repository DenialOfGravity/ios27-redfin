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

for name in "${SHIMS[@]}"; do
	src="$DIR/${name}.c"
	dst="$OUT/${name}.dylib"
	say "Building ${name}.dylib"
	"$IOS_CC" "${COMMON_CFLAGS[@]}" \
		-install_name "${INSTALL_PREFIX}/${name}.dylib" \
		-o "$dst" "$src"
	"$LDID" -Cadhoc -S "$dst"
done

say "Built ${#SHIMS[@]} arm64 iOS shims in $OUT:"
ls -lh "$OUT"/*.dylib
