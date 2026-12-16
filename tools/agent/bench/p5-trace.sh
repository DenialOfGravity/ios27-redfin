#!/bin/bash
# p5-trace.sh NAME: open Settings, start kdebug trace NAME 8s, scroll 6 down + 6 up, mon wait 60, print results
. "$(dirname "$(readlink -f "$0")")/lib.sh"
u=$(date +%s%N | tail -c 7)
ask p5-to$u "phone /var/local/bin/openapp com.apple.Preferences; sleep 2; echo opened" 30 >/dev/null
K=$(klog); T0=$(tail -1 $K | grep -o '^\[[0-9.]*' | tr -d '[')
ask p5-tt$u "mon trace $1 kdebug 8 app=Preferences" 20 | tail -3
for x in a b c d e f; do ask p5-td$u$x "poke swipe 540 1900 540 600 120" 15 >/dev/null; sleep 0.5; done
for x in a b c d e f; do ask p5-tu$u$x "poke swipe 540 600 540 1900 120" 15 >/dev/null; sleep 0.3; done
sleep 6
ask p5-tw$u "mon wait 60" 75 | tail -25
awk -F'[][]' -v t=$T0 '$2+0>t' $K | grep -a 'SCANOUT: 5s frames\|SWEET UI: bigcore\|vsync lock\|SCANOUT: 5s:' | cut -c1-330
