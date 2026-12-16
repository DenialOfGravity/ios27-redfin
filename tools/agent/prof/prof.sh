#!/bin/bash
pa() { "$(dirname "$(readlink -f "${BASH_SOURCE[0]}")")/../pa" "$@"; }	# pa27 of this checkout, never ~/bin/pa (iOS 16)
# GPU-01 per-pass profile: HM_TRACE=2 + draw timestamps, a ring dump before/after each scene, pulled to OUT
[ -n "${PA_ACTOR:-}" ] || echo "$(basename "$0"): PA_ACTOR is not set: phone actions will be journalled as 'local'" >&2
cd ~/ios27-redfin || exit 1
. "$(dirname "$(readlink -f "$0")")/../pf-env.sh"
OUT=${OUT:-$P/logs/hmt/${PROF_TAG:-gpu01}-prof-$(date +%m%d-%H%M)}
mkdir -p "$OUT"
ENV=/var/local/hmetal/env
EXTRA=${EXTRA:-}
c() { pa "$@" >/dev/null 2>&1; }
dump() { pa sh "touch /var/tmp/hm-trace-go" >/dev/null 2>&1; sleep 2; echo "dump $1 $(date +%s)" >> "$OUT/marks.txt"; }
pa state set $ENV:HM_TRACE 2 --temp | tail -1
pa state set $ENV:HM_TRACE_DRAW_TS 1 --temp | tail -1
pa state set $ENV:HM_TRACE_RING_KB 32768 --temp | tail -1
# iOS 27: no /var/local/hmetal/ca, and backboardd (mobile) cannot mkdir in root-owned /var/local/hmetal
pa state set $ENV:HM_TRACE_DIR /var/tmp --temp | tail -1
pa state set $ENV:HM_TRACE_TRIGGER /var/tmp/hm-trace-go --temp | tail -1
for kv in $EXTRA; do pa state set "$ENV:${kv%%=*}" "${kv#*=}" --temp | tail -1; done
pa sh 'sweetctl render' >/dev/null 2>&1
sleep 60; c wake; sleep 2; c key 3; sleep 15
# warm-up: Settings once (so the later launch is warm), home
c swipe 900 1200 180 1200 250; sleep 1.5; c tap 914 290; sleep 3; c swipe 540 2335 540 1500 120; sleep 2
c key 3; sleep 2
dump pre-pages
for i in 1 2 3; do c swipe 900 1200 180 1200 250; sleep 0.8; c swipe 180 1200 900 1200 250; sleep 0.8; done
sleep 1; dump pages
c swipe 900 1200 180 1200 250; sleep 1.5
dump pre-open2
c tap 914 290; sleep 2.5
dump open2
c swipe 540 2335 540 1500 120; sleep 1.5
dump close
c key 3; sleep 1.5
dump pre-cc
for i in 1 2 3; do c swipe 1000 5 1000 1100 250; sleep 1.5; c swipe 540 2335 540 1200 150; sleep 1.5; done
dump cc
pa sh 'ls /var/tmp/' 2>&1 | grep hmt | tail -12
for f in $(pa sh 'ls /var/tmp/' 2>/dev/null | grep -E '^backboardd-[0-9]+-[0-9]+\.hmt$'); do
	pa get "/var/tmp/$f" "$OUT/$f" >/dev/null 2>&1
done
ls -la "$OUT"
for k in HM_TRACE HM_TRACE_DRAW_TS HM_TRACE_RING_KB HM_TRACE_DIR HM_TRACE_TRIGGER $(for kv in $EXTRA; do echo "${kv%%=*}"; done); do pa revert "$ENV:$k" 2>&1 | tail -1; done
pa sh 'sweetctl render' >/dev/null 2>&1; sleep 60; c wake; sleep 2; c key 3
echo "OUT=$OUT"
