#!/bin/bash
# boot-count.sh IMAGE N [UNTIL_S]: KRN-15. RAM-boots IMAGE N times through pa27 and classifies each boot:
#   good  the modem's and the audio DSP's TrustZone calls returned, no stuck core up to klog time UNTIL_S (default 75)
#   A     cores stuck or a TrustZone call that never came back, the phone stays up
#   B     the phone fell into fastboot (or answers nothing) on its own
# One line per boot in $PF27/logs/boot-count.tsv. Stops at the first A or B with KEEP=1. After a B the next boot's
# kern.sweet_prevlog_text (what the lost boot last wrote) is saved to logs/. About 75 s a boot. LEASE=TASK keeps that
# task's exclusive lease alive over the run (a lease ends after 10 min).
set -uo pipefail
. "$(dirname "$(readlink -f "$0")")/../pf-env.sh"
img=${1:?image}; n=${2:?count}; until_s=${3:-75}
out=$P/logs/boot-count.tsv; good=0 a=0 b=0 lost=0
q() { PA_FULL=1 pa27 sh "$1" 2>/dev/null | tr -d '\r'; }
usb() { ping -c 1 -W 1 192.168.7.2 >/dev/null 2>&1; }
in_fb() { pa27 status 2>/dev/null | tr -d '\r' | sed -n '/^fastboot devices/,/^adb devices/p' | grep -qw 'fastboot$'; }	# fb-info waits 70 s when there is none
for ((i = 1; i <= n; i++)); do
	t0=$(date +%s); cls="" why="" tz="" uuid=""
	[ -n "${LEASE:-}" ] && { pa27 lease renew "$LEASE" --ttl 600 >/dev/null 2>&1 || pa27 lease acquire "$LEASE" --class exclusive --ttl 600 || exit 1; }
	# Only ever over USB: with USB down pa27 to-fastboot reboots over Wi-Fi, which can stall in the unmount (tooling L6)
	for ((try = 0; try < 3; try++)); do
		in_fb && break
		usb || { q '/var/local/bin/sctl kern.sweet_usb_reattach 1' >/dev/null; for ((k = 0; k < 30; k++)); do usb && break; sleep 2; done; }
		usb && pa27 to-fastboot >/dev/null 2>&1
		for ((k = 0; k < 20; k++)); do in_fb && break; sleep 2; done
	done
	in_fb || { echo "boot $i: the phone does not reach fastboot"; exit 1; }
	bo=$(pa27 boot "$img" 2>&1) || { echo "boot $i: not sent: $(tail -2 <<<"$bo")"; exit 1; }
	tb=$(date +%s); up=0
	while [ $(($(date +%s) - tb)) -lt 200 ]; do
		sleep 2
		[ -n "$(q 'echo up')" ] && { up=1; break; }
		[ $(($(date +%s) - tb)) -gt 35 ] && in_fb && break
	done
	if [ $up = 0 ]; then cls=B why="no iOS after $(($(date +%s) - tb)) s"
	else
		k=$P/logs/boot-count-klog.txt
		while :; do
			PA_FULL=1 pa27 klog --tail 100000 >"$k" 2>/dev/null
			now=$(grep -oE '^\[ *[0-9]+' "$k" | tr -d '[ ' | sort -n | tail -1); now=${now:-0}
			grep -q 'stuck cpu mask' "$k" && { cls=A why=$(grep -m1 -oE 'stuck cpu mask [0-9a-fx]+' "$k"); break; }
			[ "$now" -ge "$until_s" ] && break
			[ $(($(date +%s) - tb)) -gt 240 ] && { cls=B why="stopped answering at klog $now s"; break; }
			sleep 4
		done
		if [ -z "$cls" ]; then
			if ! grep -q 'pas 4: auth and reset -> 0/0' "$k"; then cls=A why="modem's auth call did not return 0"
			elif ! grep -q 'LET THE AUDIO DSP OUT OF RESET' "$k"; then cls=A why="audio DSP not started"
			else cls=good; fi
		fi
		tz=$(q '/var/local/bin/sctl kern.sweet_tz'); uuid=$(q '/var/local/bin/sctl kern.uuid')
		if [ $lost = 1 ]; then
			f=$P/logs/prevlog-$img-$(date +%Y%m%d-%H%M%S).txt
			q '/var/local/bin/sctl kern.sweet_prevlog; /var/local/bin/sctl kern.sweet_prevlog_text' >"$f"; why="$why prevlog $f"; lost=0
		fi
	fi
	case $cls in good) good=$((good + 1));; A) a=$((a + 1));; B) b=$((b + 1)); lost=1;; esac
	printf '%s\t%s\t%s\t%s\t%ss\t%s\t%s\n' "$(date +%FT%T)" "$img" "$cls" "$why" $(($(date +%s) - t0)) "$uuid" "$tz" | tee -a "$out"
	[ "$cls" != good ] && [ "${KEEP:-0}" = 1 ] && break
done
echo "$img: good $good, A $a, B $b"
