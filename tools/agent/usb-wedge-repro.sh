#!/usr/bin/env bash
# USB-01 reproducer for the USB-Ethernet bulk-IN wedge: N pulls of a SIZE MB random file over USB (pa27 get, ssh
# cat). Watches the .part file grow; no growth for STALL_S s = a stall: reads the gadget state over Wi-Fi, then waits
# for the pull to resume (auto-reattach) or the link to come back. Ends with one summary line per pull and totals.
#   tools/agent/usb-wedge-repro.sh [N=10] [SIZE_MB=30]
#   env: PMEM=1 also runs `pa27 klog` (pmem-dump) every 5 s next to the pulls; GIVEUP_S=90 no-growth limit per pull;
#        MANUAL=1 soft-reattaches over Wi-Fi when a stall does not recover by itself (to keep the run going).
# Output: $P/logs/usb01/RUN/ (pull files are deleted after their size check; repro.log, state-*.txt, hosterr.txt =
# the host interface's rx error counters each time one moves).
set -u
pa() { "$(dirname "$(readlink -f "${BASH_SOURCE[0]}")")/pa" "$@"; }	# pa27 of this checkout, never ~/bin/pa (iOS 16)
N=${1:-10}; MB=${2:-30}; STALL_S=${STALL_S:-5}; GIVEUP_S=${GIVEUP_S:-90}
: "${PA_ACTOR:?export PA_ACTOR=<TASK>/<agent> first}"
source "$(dirname "$(readlink -f "${BASH_SOURCE[0]}")")/pf-env.sh"	# P = the project (data) folder, as pa27 uses
RUN=usb01-$(date +%m%d-%H%M%S); REL=logs/usb01/$RUN; OUT=$P/$REL; mkdir -p "$OUT"
LOG=$OUT/repro.log; SRC=/var/tmp/usb01-$MB.bin
log() { echo "[$(date +%T)] $*" | tee -a "$LOG"; }
usb_ok() { ping -c1 -W1 192.168.7.2 >/dev/null 2>&1; }
host_if() { ip -o link 2>/dev/null | awk -F': ' '/enx02005e77ee01|usb0/ {print $2; exit}'; }
host_stats() {
	local i; i=$(host_if); [ -n "$i" ] || { echo "no-if"; return; }
	echo "$i rx_err $(cat /sys/class/net/$i/statistics/rx_errors) rx_over $(cat /sys/class/net/$i/statistics/rx_over_errors) rx_drop $(cat /sys/class/net/$i/statistics/rx_dropped) rx_pk $(cat /sys/class/net/$i/statistics/rx_packets)"
}
phone_state() {	# $1 = link, $2 = file
	PA_LINK=$1 timeout 25 pa sh 'sctl kern.sweet_usb_state; sctl -a 2>/dev/null | grep -E "sweet_usb_(tx_|stuck|rearms|resets|autore|reattach|wdtx|txbatch|poll_us)"; sctl kern.sweet_netlog_stats' >"$2" 2>&1
}

log "run $RUN: $N x $MB MB from $SRC, stall after ${STALL_S}s without growth, give up after ${GIVEUP_S}s; PMEM=${PMEM:-0}"
usb_ok || { log "USB link down at start: not running"; exit 1; }
PA_LINK=usb pa sh "test -s $SRC || dd if=/dev/urandom of=$SRC bs=1048576 count=$MB 2>/dev/null; toybox stat -c %s $SRC" | tail -1 | tee -a "$LOG"
phone_state usb "$OUT/state-start.txt"; log "host: $(host_stats)"
# host error counters every 0.25 s, a line when one moves: the interface is gone ~1 s after the phone reattaches
( prev=; while :; do
	i=$(host_if)
	if [ -n "$i" ]; then
		cur="$i"; for c in rx_errors rx_length_errors rx_over_errors rx_crc_errors rx_frame_errors rx_fifo_errors rx_missed_errors rx_dropped; do
			cur="$cur $c=$(cat /sys/class/net/$i/statistics/$c 2>/dev/null)"; done
		[ "$cur" != "$prev" ] && echo "$(date +%T.%N | cut -c1-12) $cur" >>"$OUT/hosterr.txt"; prev=$cur
	fi
	sleep 0.25
done ) & spid=$!
kpid=
if [ "${PMEM:-0}" = 1 ]; then
	( while :; do PA_LINK=usb timeout 60 pa klog >/dev/null 2>&1; sleep 5; done ) & kpid=$!
	log "pmem-dump loop pid $kpid"
fi
trap 'kill $spid 2>/dev/null; [ -n "$kpid" ] && kill $kpid 2>/dev/null; [ -n "${pid:-}" ] && kill -- -$pid 2>/dev/null; pkill -P $$ 2>/dev/null' EXIT

tot_b=0; tot_s=0; stalls=0; auto=0; fails=0
for i in $(seq 1 "$N"); do
	f=$OUT/pull-$i.bin; rm -f "$f" "$f.part"
	t0=$(date +%s.%N)
	# own process group: giving up must also end palock's child ssh, or its shared lock blocks `pa27 to-fastboot`
	PA_LINK=usb setsid "$(dirname "$(readlink -f "${BASH_SOURCE[0]}")")/pa" get "$SRC" "$REL/pull-$i.bin" >"$OUT/pull-$i.out" 2>&1 & pid=$!
	last=0; still=0; stall_at=; stalled=0; res=""
	while kill -0 $pid 2>/dev/null; do
		sleep 1
		sz=$(stat -c %s "$f.part" 2>/dev/null || stat -c %s "$f" 2>/dev/null || echo 0)
		if [ "$sz" -gt "$last" ]; then
			if [ "$stalled" = 1 ]; then
				r=$(awk -v a="$stall_at" -v b="$(date +%s.%N)" 'BEGIN{printf "%.1f", b-a}')
				log "pull $i: resumed after ${r}s at $sz B (usb ping $(usb_ok && echo ok || echo down))"
				res="$res stall@$last+${r}s"; stalled=0; auto=$((auto + 1))
			fi
			last=$sz; still=0
		else
			still=$((still + 1))
			if [ "$last" = 0 ]; then	# ssh not started yet (stat + cat connect): not a USB stall
				[ "$still" = 20 ] && log "pull $i: no data after 20 s (ssh slow to start?); usb ping $(usb_ok && echo ok || echo down)"
			elif [ "$still" = "$STALL_S" ] && [ "$stalled" = 0 ]; then
				stalled=1; stall_at=$(date +%s.%N); stalls=$((stalls + 1))
				log "pull $i: STALL at $last B; host $(host_stats); reading gadget state over Wi-Fi"
				phone_state wifi "$OUT/state-$i-$stalls.txt" &
			fi
			if [ "$still" -ge "$GIVEUP_S" ]; then
				log "pull $i: no growth for ${GIVEUP_S}s: giving up on this pull"; kill -- -$pid 2>/dev/null; kill $pid 2>/dev/null
				res="$res stall@$last-FAILED"; fails=$((fails + 1)); break
			fi
		fi
	done
	wait $pid 2>/dev/null; rc=$?
	t1=$(date +%s.%N); got=$(stat -c %s "$f" 2>/dev/null || echo 0)
	s=$(awk -v a="$t0" -v b="$t1" 'BEGIN{printf "%.1f", b-a}')
	log "pull $i: rc $rc, $got B in ${s}s ($(awk -v b="$got" -v s="$s" 'BEGIN{printf "%.2f", b/1e6/(s>0?s:1)}') MB/s)$res; $(tail -1 "$OUT/pull-$i.out")"
	tot_b=$((tot_b + got)); tot_s=$(awk -v a="$tot_s" -v b="$s" 'BEGIN{print a+b}')
	rm -f "$f" "$f.part"
	if ! usb_ok; then
		log "USB down after pull $i: waiting up to 60 s for it to come back"
		for w in $(seq 1 60); do usb_ok && break; sleep 1; done
		if usb_ok; then log "USB back after ${w}s"
		elif [ "${MANUAL:-0}" = 1 ]; then
			log "still down: soft reattach over Wi-Fi"; PA_LINK=wifi timeout 40 pa sh 'sctl kern.sweet_usb_reattach 1' >>"$LOG" 2>&1
			for w in $(seq 1 40); do usb_ok && break; sleep 1; done; usb_ok && log "USB back after manual reattach" || { log "USB still down: stopping"; break; }
		else log "USB still down: stopping (MANUAL=1 to reattach over Wi-Fi and go on)"; break; fi
	fi
done
phone_state usb "$OUT/state-end.txt" || phone_state wifi "$OUT/state-end.txt"
log "TOTAL: $(awk -v b="$tot_b" 'BEGIN{printf "%.0f", b/1e6}') MB in ${tot_s}s; stalls $stalls, resumed by themselves $auto, failed pulls $fails; host $(host_stats); state files in $OUT"
