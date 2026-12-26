#!/bin/sh
# (redfin hm-cache) mkseed.sh: a cache-seed directory for /var/local/hmetal/cache-seed, on the PC (WSL).
#
#   mkseed.sh compile CACHE SEED   every stage the phone's manifests name (CACHE = a pulled /var/local/hmetal/cache with
#                                  its src/ and bc/), compiled again by hm-seed under this build's key into SEED: the way
#                                  to seed a phone after HAKIOS_METAL_CACHE_FORMAT or the Mesa changed
#   mkseed.sh harvest CACHE SEED   the phone's own compiled stages (CACHE/*.stage) copied into SEED as they are: exact
#                                  (the phone's compiler made them), good for the key they were made under only
# Then SEED.tgz beside SEED for `files put` / `mkios27root-wsl.sh`; on the phone it is unpacked to
# /var/local/hmetal/cache-seed (read-only for every process: HMPluginEnv / m2shim's HAKIOS_METAL_CACHE_SEED).
# The bitcode in CACHE/bc is the phone's (Apple's QuartzCore functions among it): keep CACHE and SEED in the PC's project
# folder, never in git.
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
MODE=${1:?compile or harvest}; CACHE=${2:?CACHE}; SEED=${3:?SEED}
mkdir -p "$SEED"
copy_masks() {
	m=0
	if [ -d "$CACHE/mask" ]; then
		mkdir -p "$SEED/mask"
		for f in "$CACHE"/mask/*.mask; do [ -f "$f" ] || continue; cp "$f" "$SEED/mask/"; m=$((m + 1)); done
		[ "$m" -gt 0 ] || rmdir "$SEED/mask" 2>/dev/null || true
	fi
	echo "$m"
}
case $MODE in
compile)
	# (hm-int5) the key the stages were made under, beside SEED.tgz as SEED.key (hm-install.sh says it)
	# (GPU-08) host hm-seed is built without HAKIOS_METAL_NATIVE_ADRENO, so pass HM_SCRATCH_FOLD=1 to match phone codegenFlags
	HM_SCRATCH_FOLD="${HM_SCRATCH_FOLD:-1}" "$HERE/hm-seed" build "$CACHE" "$SEED" --chip 0x06020000 > "$SEED.log" 2>&1 || { cat "$SEED.log"; exit 1; }
	cat "$SEED.log"
	sed -n 's/.*key "\([^"]*\)".*/\1/p' "$SEED.log" | head -1 > "$(dirname "$SEED")/$(basename "$SEED").key"
	;;	# (GPU-43) hm-seed files the masks itself: one copied from CACHE/mask is named by the phone's old key, never found
harvest)
	n=0
	for f in "$CACHE"/*.stage "$CACHE"/[0-9a-f][0-9a-f]/*.stage; do [ -f "$f" ] || continue; cp "$f" "$SEED/"; n=$((n + 1)); done
	m=$(copy_masks)
	if [ -f "$HERE/MESA_ID.txt" ]; then
		printf 'hm-stage-format %s mesa %s\n' "${HM_STAGE_FORMAT:-9}" "$(cat "$HERE/MESA_ID.txt")" > "$(dirname "$SEED")/$(basename "$SEED").key"
	fi
	echo "mkseed: $n stages, $m read-masks harvested into $SEED" ;;
*) echo "mkseed.sh compile|harvest CACHE SEED"; exit 2 ;;
esac
if [ -x "$HERE/hm-seed" ]; then
	if [ -d "$CACHE/fn" ]; then
		"$HERE/hm-seed" pack "$SEED" "$SEED/cache-seed.pack" --fn-dir "$CACHE/fn"
	else
		"$HERE/hm-seed" pack "$SEED"
	fi
fi
(cd "$SEED" && tar czf "../$(basename "$SEED").tgz" .)
nm=0; [ -d "$SEED/mask" ] && nm=$(ls "$SEED/mask" | grep -c '\.mask$' || true)
echo "mkseed: $(ls "$SEED" | grep -c '\.stage$') stages, $nm masks, $(du -sh "$SEED" | cut -f1); $(dirname "$SEED")/$(basename "$SEED").tgz"
