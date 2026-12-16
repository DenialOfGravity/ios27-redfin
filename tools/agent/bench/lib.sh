#!/bin/bash
# lib.sh: sourced by the bench scripts. Finds the checkout and the iOS 27 workspace; never hard-codes a path.
#   B   this folder (tools/agent/bench)      T   tools/agent      PA  pa in this checkout (= pa27)
#   PF  the workspace (pf-env.sh: PF27 / ~/.config/ios27-redfin/env / ~/ios27-redfin-data; never iOS 16's iOS_Pixel5)
# The scripts run in $PF/agent (inbox/outbox of phone-agent.sh) and write to $PF/agent/tmp and $PF/logs/bench.
B=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
T=$(dirname "$B")
. "$T/pf-env.sh"
PA="$T/pa"
export PF P T
mkdir -p "$PF/agent/tmp" "$PF/logs/bench"
cd "$PF/agent" || { echo "bench: no $PF/agent" >&2; exit 2; }
[ -n "${PA_ACTOR:-}" ] || echo "bench: PA_ACTOR is not set: phone actions will be journalled as 'local' (export PA_ACTOR=TASK/agent)" >&2
# ask NAME REQUEST [WAIT]: one phone-agent.sh request through the inbox; prints the answer
ask() { echo "$2" > "inbox/$1.req"; for _ in $(seq "${3:-60}"); do [ -f "outbox/$1.out" ] && break; sleep 1; done
	cat "outbox/$1.out" 2>/dev/null || echo "no-answer $1"; }
# klog: the sweetmon collector's kernel log of the running boot
klog() { ls -t "$PF"/logs/mon/klog-*.txt 2>/dev/null | head -1; }
