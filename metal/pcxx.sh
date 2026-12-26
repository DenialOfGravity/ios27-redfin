#!/bin/bash
# pcxx.sh CXX ARGS...: a compile-and-link of many sources in one compiler call, as CXX itself does it, but the sources
# HM_JOBS at a time (build.sh; upstream's Makefile gives each test binary's 30 sources to one g++, one after another).
# Anything else (one source, -c, no -o) goes to CXX unchanged. Same flags, same objects, link order kept.
CXX=($1); shift; while [ "${CXX[-1]##*/}" = ccache ]; do CXX+=("$1"); shift; done
src=() flags=() link=() out= c=0 prev=
for a in "$@"; do
	if [ "$prev" = o ]; then out=$a prev=; continue; fi
	if [ "$prev" = arg ]; then flags+=("$a"); prev=; continue; fi
	case $a in
		-o) prev=o;;
		-I|-isystem|-include|-D) flags+=("$a"); prev=arg;;
		-c|-E|-S|-M|-MM) c=1;;
		*.cpp|*.cc|*.c) src+=("$a"); link+=("@${#src[@]}");;
		-l*|-L*|-Wl,*|*.a|*.o|*.so) link+=("$a");;
		*) flags+=("$a");;
	esac
done
[ $c = 0 ] && [ -n "$out" ] && [ ${#src[@]} -gt 1 ] || exec "${CXX[@]}" "$@"
T=$(mktemp -d) || exit 1; trap 'rm -rf "$T"' EXIT
cc() { "${CXX[@]}" "${flags[@]}" -c "$1" -o "$2"; }
i=0 rc=0
for s in "${src[@]}"; do
	i=$((i + 1))
	while [ "$(jobs -rp | wc -l)" -ge "${HM_JOBS:-8}" ]; do wait -n || rc=1; done
	cc "$s" "$T/$i.o" &
done
for p in $(jobs -p); do wait "$p" || rc=1; done
i=0; for s in "${src[@]}"; do i=$((i + 1)); [ -s "$T/$i.o" ] || { echo "pcxx: $s did not compile" >&2; rc=1; }; done
[ $rc = 0 ] || exit 1
objs=(); for l in "${link[@]}"; do case $l in @*) objs+=("$T/${l#@}.o");; *) objs+=("$l");; esac; done
"${CXX[@]}" "${flags[@]}" -o "$out" "${objs[@]}"
