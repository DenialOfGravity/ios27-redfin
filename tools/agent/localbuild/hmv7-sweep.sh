#!/bin/bash
# hmv7-sweep.sh: compile a metallib for Adreno 620 on the host with ir3's disasm listing,
# using the local ios27-redfin checkout and ~/redfin27-build/work/hmesa/mesa.
# Prefer tools/agent/prof/ir3sweep.sh for general iOS 27.3 metallib sweeps.
set -uo pipefail
. "$(dirname "$(readlink -f "$0")")/../pf-env.sh"
REPO=${REPO:-$(cd "$(dirname "$(readlink -f "$0")")/../../.." && pwd)}
BR=${BR:-$HOME/redfin27-build}
O=$P/logs/hmetal/hmv7
mkdir -p "$O"
exec > "$O/sweep.log" 2>&1
set -x
set -a; . "$BR/work/hmesa/mesa/hmesa.env"; set +a
METALLIB=${1:-$HOME/redfin27-work/mnt-sys/root/System/Library/Frameworks/QuartzCore.framework/default.metallib}
cd "$REPO/phone/hmetal/upstream"
make -s MESA=1 MESA_SRC="$MESA_SRC" MESA_BUILD="$MESA_BUILD" CXX=g++ out/host-mesa/sweep || { echo "result FAILED make"; exit 1; }
IR3_SHADER_DEBUG=disasm timeout 600 out/host-mesa/sweep -v --chip 0x06020000 "$METALLIB" > "$O/a620.txt" 2>&1
echo "sweep rc $?"
echo "result ok"
