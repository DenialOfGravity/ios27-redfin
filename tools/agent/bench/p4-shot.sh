#!/bin/bash
# p4-shot.sh NAME: full-res screenshot of what the display engine scans out -> $PF/logs/bench/p4-NAME.png
# Uses pa shot (DMA0/VIG0 detection, pmem-dump over SSH on iOS 27: learnings display L1-L2).
. "$(dirname "$(readlink -f "$0")")/lib.sh"
"$PA" shot "p4-$1" >/dev/null || { echo "p4-shot: pa shot failed"; exit 1; }
src=$(ls -t "$PF"/logs/shots/p4-"$1"-*.png 2>/dev/null | head -1)
[ -n "$src" ] || { echo "p4-shot: no logs/shots/p4-$1-*.png"; exit 1; }
cp "$src" "$PF/logs/bench/p4-$1.png" && ls -la "$PF/logs/bench/p4-$1.png"
