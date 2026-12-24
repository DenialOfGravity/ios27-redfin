#!/bin/bash
# Build the iOS 27.3 (24C69, iPhone12,3 / D421AP) root image for Pixel 5 (`sda20` / `ios27`,
# 45.11 GiB) natively in WSL/Linux as native APFS (`FS=apfs`, default, for `sweet_apfs`) or
# Case-Sensitive Journaled HFS+ (`FS=hfs`). Nothing here touches the phone.
#
# Usage:
#   bash tools/mkios27root-wsl.sh [SIZE_GB]          # FS=apfs (default): rootless!
#   sudo FS=hfs bash tools/mkios27root-wsl.sh [SIZE_GB]
#
# Defaults:
#   FS              apfs (apfs | hfs)
#   SIZE_GB         36 for apfs / 30 for hfs (<= 44 GiB max so >= 1 GiB tail headroom stays free on sda20)
#   IPSW_DIR        ~/redfin-work/ipsw-27.3/24C69__iPhone12,3
#   OUT_IMG         ~/redfin27-work/ios27-root.apfs.img (apfs) or ~/redfin27-work/ios27-root.img (hfs)
#   OVERLAY_DIR     optional directory overlaid onto rootfs before packing (e.g. HakiosMetal, /var/local)
#   OVERLAY_TAR     optional .tar/.tar.gz overlay archive (preserves tar uid/gid/mode rootlessly)
#   PACSTRIP        ~/redfin27-build/tools/pacstrip
#   PRESTRIPPED_DSC ~/redfin27-work/pac01-test/dsc-out (optional: skips 47s DSC re-strip if present)
#   USERLAND_DIR    ~/redfin-work/userland (dash, dropbearmulti, toybox, oslog, psx, pstack)
#   HMETAL_SEED_TGZ ~/ios27-redfin-data/hmetal-cache-seed.tgz (optional format-8 A620 stage/mask seed tarball)
#   SSH_PUBKEY      ~/.ssh/redfin-claude.pub
set -euo pipefail

TOOLS="$(cd "$(dirname "$0")" && pwd)"
REPO="$(cd "$TOOLS/.." && pwd)"
IS_ROOT=0
[ "$(id -u)" -eq 0 ] && IS_ROOT=1
ORIG_USER="${SUDO_USER:-$(id -un)}"
ORIG_HOME="$(eval echo "~$ORIG_USER")"

FS="${FS:-apfs}"
case "$FS" in
	apfs)
		SIZE_GB="${1:-36}"
		DEFAULT_IMG="ios27-root.apfs.img"
		;;
	hfs)
		[ "$IS_ROOT" -eq 1 ] || { echo "FS=hfs requires root (sudo FS=hfs bash $0 ...)" >&2; exit 1; }
		SIZE_GB="${1:-30}"
		DEFAULT_IMG="ios27-root.img"
		;;
	*)
		echo "Unsupported FS=$FS (expected apfs or hfs)" >&2
		exit 1
		;;
esac

IPSW_DIR="${IPSW_DIR:-$ORIG_HOME/redfin-work/ipsw-27.3/24C69__iPhone12,3}"
OUT_DIR="${OUT_DIR:-$ORIG_HOME/redfin27-work}"
OUT_IMG="${OUT_IMG:-$OUT_DIR/$DEFAULT_IMG}"
OVERLAY_DIR="${OVERLAY_DIR:-}"
OVERLAY_TAR="${OVERLAY_TAR:-}"
PACSTRIP="${PACSTRIP:-$ORIG_HOME/redfin27-build/tools/pacstrip}"
PRESTRIPPED_DSC="${PRESTRIPPED_DSC:-$ORIG_HOME/redfin27-work/pac01-test/dsc-out}"
USERLAND_DIR="${USERLAND_DIR:-$ORIG_HOME/redfin-work/userland}"
HMETAL_SEED_TGZ="${HMETAL_SEED_TGZ:-$ORIG_HOME/ios27-redfin-data/hmetal-cache-seed.tgz}"
SSH_PUBKEY="${SSH_PUBKEY:-$ORIG_HOME/.ssh/redfin-claude.pub}"

OS_DMG="$IPSW_DIR/141-81209-101.dmg"
SYSOS_DMG="$IPSW_DIR/141-81129-109.dmg"
APPOS_DMG="$IPSW_DIR/141-82350-110.dmg"

for f in "$OS_DMG" "$SYSOS_DMG" "$APPOS_DMG" "$PACSTRIP"; do
	[ -e "$f" ] || { echo "Missing required input: $f" >&2; exit 1; }
done
for cmd in apfs-fuse rsync python3; do
	command -v "$cmd" >/dev/null || { echo "Missing required tool: $cmd" >&2; exit 1; }
done
if [ "$FS" = "hfs" ]; then
	for cmd in mkfs.hfsplus fsck.hfsplus; do
		command -v "$cmd" >/dev/null || { echo "Missing required tool: $cmd" >&2; exit 1; }
	done
	grep -qw hfsplus /proc/filesystems || { echo "hfsplus kernel module not loaded (insmod hfsplus-6.18.58.1-nover.ko first)" >&2; exit 1; }
else
	[ -f "$TOOLS/mkapfs.py" ] || { echo "Missing required tool: $TOOLS/mkapfs.py" >&2; exit 1; }
fi

MNT_BASE="$(mktemp -d /tmp/ios27-mkroot.XXXXXX)"
MNT_OS="$MNT_BASE/os"
MNT_SYS="$MNT_BASE/sysos"
MNT_APP="$MNT_BASE/appos"
mkdir -p "$MNT_OS" "$MNT_SYS" "$MNT_APP" "$OUT_DIR"
if [ "$FS" = "apfs" ]; then
	STAGE_DIR="${STAGE_DIR:-$OUT_DIR/.apfs-stage.$$}"
	R="$STAGE_DIR"
	mkdir -p "$R"
	MANIFEST=""
	if [ "$IS_ROOT" -eq 0 ]; then
		MANIFEST="$MNT_BASE/root.manifest"
		: > "$MANIFEST"
	fi
else
	STAGE_DIR=""
	MANIFEST=""
	R="$MNT_BASE/root"
	mkdir -p "$R"
fi

inst_dir() {
	local uid="$1" gid="$2" mode="$3"; shift 3
	for d in "$@"; do
		if [ "$IS_ROOT" -eq 1 ]; then
			install -d -o "$uid" -g "$gid" -m "$mode" "$d"
		else
			mkdir -p "$d"
			chmod u+rwx "$d"
			printf '%o\t%s\t%s\t%s\n' $((040000 | 8#$mode)) "$uid" "$gid" "${d#"$R"/}" >> "$MANIFEST"
		fi
	done
}

inst_file() {
	local uid="$1" gid="$2" mode="$3" src="$4" dst="$5"
	if [ "$IS_ROOT" -eq 1 ]; then
		install -o "$uid" -g "$gid" -m "$mode" "$src" "$dst"
	else
		cp -f "$src" "$dst"
		chmod u+rw "$dst"
		printf '%o\t%s\t%s\t%s\n' $((0100000 | 8#$mode)) "$uid" "$gid" "${dst#"$R"/}" >> "$MANIFEST"
	fi
}

fix_meta() {
	local uid="$1" gid="$2" mode="$3" dst="$4"
	if [ "$IS_ROOT" -eq 1 ]; then
		chown "$uid:$gid" "$dst"
		chmod "$mode" "$dst"
	else
		printf '%o\t%s\t%s\t%s\n' $((0100000 | 8#$mode)) "$uid" "$gid" "${dst#"$R"/}" >> "$MANIFEST"
	fi
}

record_tree_manifest() {
	local src_dir="$1" prefix="$2"
	[ -n "$MANIFEST" ] || return 0
	python3 - "$src_dir" "$prefix" "$MANIFEST" <<'PYEOF'
import os, sys
src, prefix, mf = sys.argv[1], sys.argv[2].strip('/'), sys.argv[3]
with open(mf, 'a', encoding='utf-8', errors='surrogateescape') as out:
    if not prefix:
        st = os.lstat(src)
        out.write(f'{st.st_mode:o}\t{st.st_uid}\t{st.st_gid}\t.\n')
    for dp, dns, fns in os.walk(src):
        for nm in dns + fns:
            p = os.path.join(dp, nm)
            rel = os.path.relpath(p, src)
            if rel == '.fseventsd' or rel.startswith('.fseventsd/'):
                continue
            full_rel = f'{prefix}/{rel}' if prefix else rel
            try:
                st = os.lstat(p)
            except OSError:
                continue
            out.write(f'{st.st_mode:o}\t{st.st_uid}\t{st.st_gid}\t{full_rel}\n')
PYEOF
}

cleanup() {
	set +e
	sync
	if [ "$FS" = "hfs" ]; then
		mountpoint -q "$R" && umount "$R"
	elif [ -n "${STAGE_DIR:-}" ] && [ "${KEEP_STAGE:-0}" != "1" ] && [ -d "$STAGE_DIR" ]; then
		rm -rf "$STAGE_DIR"
	fi
	for m in "$MNT_APP" "$MNT_SYS" "$MNT_OS"; do
		mountpoint -q "$m" && (fusermount3 -u "$m" 2>/dev/null || fusermount -u "$m" 2>/dev/null || umount "$m" 2>/dev/null)
	done
	rm -f "$MNT_BASE/root.manifest" "$MNT_BASE/os.dmg" "$MNT_BASE/sysos.dmg" "$MNT_BASE/appos.dmg" 2>/dev/null
	rmdir "$MNT_OS" "$MNT_SYS" "$MNT_APP" "$MNT_BASE/root" "$MNT_BASE" 2>/dev/null
}
trap cleanup EXIT

say() { echo "[$(date +%T)] $*"; }

if [ "$FS" = "hfs" ]; then
	say "1. Creating ${SIZE_GB} GiB Case-Sensitive Journaled HFS+ image -> $OUT_IMG"
	rm -f "$OUT_IMG"
	truncate -s "${SIZE_GB}G" "$OUT_IMG"
	mkfs.hfsplus -s -J -v iOSRoot27 "$OUT_IMG" >/dev/null
	mount -t hfsplus -o loop,force,rw "$OUT_IMG" "$R"
else
	say "1. Staging iOS 27.3 rootfs for ${SIZE_GB} GiB native APFS image ($R -> $OUT_IMG)"
fi

say "2. Mounting decrypted 24C69 DMGs read-only via apfs-fuse"
# Symlink into $MNT_BASE so commas in parent directory names (e.g. iPhone12,3) don't trip FUSE's -o parser.
ln -sf "$OS_DMG" "$MNT_BASE/os.dmg"
ln -sf "$SYSOS_DMG" "$MNT_BASE/sysos.dmg"
ln -sf "$APPOS_DMG" "$MNT_BASE/appos.dmg"
apfs-fuse "$MNT_BASE/os.dmg" "$MNT_OS"
apfs-fuse "$MNT_BASE/sysos.dmg" "$MNT_SYS"
apfs-fuse "$MNT_BASE/appos.dmg" "$MNT_APP"

# apfs-fuse exposes the APFS volume under <mnt>/root/
OS_SRC="$MNT_OS/root"; [ -d "$OS_SRC" ] || OS_SRC="$MNT_OS"
SYS_SRC="$MNT_SYS/root"; [ -d "$SYS_SRC" ] || SYS_SRC="$MNT_SYS"
APP_SRC="$MNT_APP/root"; [ -d "$APP_SRC" ] || APP_SRC="$MNT_APP"

say "3. Copying OS rootfs -> /"
record_tree_manifest "$OS_SRC" ""
if [ "$IS_ROOT" -eq 1 ]; then
	rsync -aHAX --numeric-ids --exclude '/.fseventsd' "$OS_SRC/" "$R/" 2>/dev/null || \
		rsync -aH --numeric-ids --exclude '/.fseventsd' "$OS_SRC/" "$R/"
else
	rsync -aH --no-owner --no-group --chmod=u+rwX --exclude '/.fseventsd' "$OS_SRC/" "$R/"
fi

say "4. Copying SystemOS Cryptex -> /private/preboot/Cryptexes/OS"
mkdir -p "$R/private/preboot/Cryptexes/OS"
record_tree_manifest "$SYS_SRC" "private/preboot/Cryptexes/OS"
if [ -d "$PRESTRIPPED_DSC" ] && [ -f "$PRESTRIPPED_DSC/dyld_shared_cache_arm64e" ]; then
	say "   (excluding raw DSC; will copy pre-stripped 81-subcache DSC from $PRESTRIPPED_DSC)"
	if [ "$IS_ROOT" -eq 1 ]; then
		rsync -aH --numeric-ids --exclude '/System/Library/Caches/com.apple.dyld/dyld_shared_cache_arm64e*' \
			"$SYS_SRC/" "$R/private/preboot/Cryptexes/OS/"
	else
		rsync -aH --no-owner --no-group --chmod=u+rwX --exclude '/System/Library/Caches/com.apple.dyld/dyld_shared_cache_arm64e*' \
			"$SYS_SRC/" "$R/private/preboot/Cryptexes/OS/"
	fi
	mkdir -p "$R/private/preboot/Cryptexes/OS/System/Library/Caches/com.apple.dyld"
	cp -a "$PRESTRIPPED_DSC"/dyld_shared_cache_arm64e* \
		"$R/private/preboot/Cryptexes/OS/System/Library/Caches/com.apple.dyld/"
	if [ "$IS_ROOT" -eq 1 ]; then
		chown -R 0:0 "$R/private/preboot/Cryptexes/OS/System/Library/Caches/com.apple.dyld"
	fi
else
	if [ "$IS_ROOT" -eq 1 ]; then
		rsync -aH --numeric-ids "$SYS_SRC/" "$R/private/preboot/Cryptexes/OS/"
	else
		rsync -aH --no-owner --no-group --chmod=u+rwX "$SYS_SRC/" "$R/private/preboot/Cryptexes/OS/"
	fi
	DSC_TMP="$MNT_BASE/dsc-stripped"
	mkdir -p "$DSC_TMP"
	say "   Running pacstrip cache on 81-subcache DSC..."
	"$PACSTRIP" cache "$DSC_TMP" "$R/private/preboot/Cryptexes/OS/System/Library/Caches/com.apple.dyld"/dyld_shared_cache_arm64e*
	cp -af "$DSC_TMP"/dyld_shared_cache_arm64e* \
		"$R/private/preboot/Cryptexes/OS/System/Library/Caches/com.apple.dyld/"
	rm -rf "$DSC_TMP"
fi

say "5. Copying AppOS Cryptex -> /private/preboot/Cryptexes/App"
mkdir -p "$R/private/preboot/Cryptexes/App"
record_tree_manifest "$APP_SRC" "private/preboot/Cryptexes/App"
if [ "$IS_ROOT" -eq 1 ]; then
	rsync -aH --numeric-ids "$APP_SRC/" "$R/private/preboot/Cryptexes/App/"
else
	rsync -aH --no-owner --no-group --chmod=u+rwX "$APP_SRC/" "$R/private/preboot/Cryptexes/App/"
fi

say "6. Stripping all standalone arm64e Mach-O binaries in rootfs + Cryptexes (parallel)"
python3 - "$R" "$PACSTRIP" <<'PYEOF'
import concurrent.futures, os, struct, subprocess, sys

root, pacstrip = sys.argv[1], sys.argv[2]
targets = []
seen_inodes = set()

for dirpath, dirnames, filenames in os.walk(root):
    for fn in filenames:
        if fn.startswith('dyld_shared_cache_arm64e'):
            continue
        p = os.path.join(dirpath, fn)
        try:
            st = os.lstat(p)
        except OSError:
            continue
        if not os.path.isfile(p) or os.path.islink(p) or st.st_size < 4096:
            continue
        ino = (st.st_dev, st.st_ino)
        if ino in seen_inodes:
            continue
        try:
            with open(p, 'rb') as f:
                hdr = f.read(16)
        except OSError:
            continue
        if len(hdr) < 12:
            continue
        magic, cputype, cpusub = struct.unpack_from('<III', hdr, 0)
        if magic == 0xfeedfacf and cputype == 0x0100000c and (cpusub & 0xff) == 2:
            seen_inodes.add(ino)
            targets.append((p, st))

def strip_one(item):
    p, st = item
    tmp = p + '.pacstrip'
    r = subprocess.run([pacstrip, 'macho', p, tmp], capture_output=True, text=True)
    if r.returncode != 0:
        if os.path.exists(tmp):
            os.unlink(tmp)
        return (False, p, r.stderr.strip())
    # Copy stripped bytes into p in-place to preserve hard links, owner, and mode
    with open(tmp, 'rb') as src, open(p, 'r+b') as dst:
        data = src.read()
        dst.write(data)
        dst.truncate(len(data))
    os.unlink(tmp)
    if os.geteuid() == 0:
        os.chown(p, st.st_uid, st.st_gid)
    os.chmod(p, st.st_mode & 0o7777)
    return (True, p, '')

ok = 0
fail = []
with concurrent.futures.ThreadPoolExecutor(max_workers=os.cpu_count() or 8) as ex:
    for res in ex.map(strip_one, targets):
        if res[0]:
            ok += 1
        else:
            fail.append(res[1:])

print(f'pacstrip macho: {ok}/{len(targets)} arm64e binaries stripped, {len(fail)} failed')
for p, err in fail[:10]:
    print(f'  FAIL {p}: {err}', file=sys.stderr)
if fail:
    sys.exit(1)
PYEOF

say "7. Hard-linking DSC and Cryptex-only files to root paths"
dsc_rel="private/preboot/Cryptexes/OS/System/Library/Caches/com.apple.dyld"
mkdir -p "$R/System/Library/Caches/com.apple.dyld"
for f in "$R/$dsc_rel"/*; do
	ln -f "$f" "$R/System/Library/Caches/com.apple.dyld/${f##*/}"
done
for c in OS App; do
	(cd "$R/private/preboot/Cryptexes/$c" && find . ! -type d ! -path './System/Library/Caches/com.apple.dyld/*') |
	while IFS= read -r f; do
		f=${f#./}
		if [ ! -e "$R/$f" ] && [ ! -L "$R/$f" ]; then
			mkdir -p "$R/$(dirname "$f")"
			src="$R/private/preboot/Cryptexes/$c/$f"
			if [ -L "$src" ]; then cp -P "$src" "$R/$f"; else ln "$src" "$R/$f"; fi
		fi
	done
done

say "8. Moving /private/var/staged_system_apps/*.app -> /Applications/"
st="$R/private/var/staged_system_apps"
if [ -d "$st" ]; then
	n=0
	for a in $(cd "$st" && find . -maxdepth 1 -name '*.app' | sed 's#^\./##'); do
		if [ ! -e "$R/Applications/$a" ]; then
			mv "$st/$a" "$R/Applications/$a"
			n=$((n + 1))
		fi
	done
	if [ -n "$MANIFEST" ] && [ "$n" -gt 0 ]; then
		python3 - "$MANIFEST" <<'PYEOF'
import sys
mf = sys.argv[1]
extra = []
with open(mf, 'r', encoding='utf-8', errors='surrogateescape') as f:
    for line in f:
        parts = line.rstrip('\n').split('\t')
        if len(parts) >= 4 and parts[3].startswith('private/var/staged_system_apps/'):
            rel = parts[3][len('private/var/staged_system_apps/'):]
            parts[3] = 'Applications/' + rel
            extra.append('\t'.join(parts) + '\n')
with open(mf, 'a', encoding='utf-8', errors='surrogateescape') as f:
    f.writelines(extra)
PYEOF
	fi
	say "   moved $n staged system apps"
fi

say "9. Patching /sbin/launchd (Boot.fips -N, --no-reboot-task sysstatuscheck)"
python3 "$TOOLS/launchd-fips-noverify.py" "$R/sbin/launchd" "$MNT_BASE/launchd.new" --no-reboot-task sysstatuscheck
cat "$MNT_BASE/launchd.new" > "$R/sbin/launchd"
rm -f "$MNT_BASE/launchd.new"

say "10. Installing bring-up userland tools (dash, dropbear SSH, toybox, oslog, psx, pstack)"
inst_dir 0 0 0755 "$R/private/var/local" "$R/private/var/local/bin" "$R/private/var/local/etc/dropbear"
for b in dash dropbearmulti toybox oslog psx pstack lsreg prefs; do
	if [ -f "$USERLAND_DIR/$b" ]; then
		inst_file 0 0 0755 "$USERLAND_DIR/$b" "$R/private/var/local/bin/$b"
	fi
done
if [ -f "$R/private/var/local/bin/dropbearmulti" ] && [ ! -e "$R/private/var/local/bin/dropbear" ] && [ ! -L "$R/private/var/local/bin/dropbear" ]; then
	ln -sf dropbearmulti "$R/private/var/local/bin/dropbear"
	ln -sf dropbearmulti "$R/private/var/local/bin/dropbearkey"
	ln -sf dropbearmulti "$R/private/var/local/bin/scp"
fi
if [ -f "$SSH_PUBKEY" ]; then
	for h in root:0:0 mobile:501:501; do
		IFS=: read -r who uid gid <<<"$h"
		inst_dir "$uid" "$gid" 0755 "$R/private/var/$who"
		inst_dir "$uid" "$gid" 0700 "$R/private/var/$who/.ssh"
		inst_file "$uid" "$gid" 0600 "$SSH_PUBKEY" "$R/private/var/$who/.ssh/authorized_keys"
	done
	say "   installed SSH authorized_keys from $SSH_PUBKEY"
fi

say "11. Patching /System/Library/xpc/launchd.plist"
python3 - "$R/System/Library/xpc/launchd.plist" <<'PYEOF'
import plistlib, sys

p = sys.argv[1]
with open(p, 'rb') as f:
    d = plistlib.load(f)
jobs = d['LaunchDaemons']
sections = [d[s] for s in ('LaunchDaemons', 'LaunchAgents', 'LaunchAngels') if isinstance(d.get(s), dict)]

renamed = 0
stripped_conclave = 0
stripped_dt = 0
for sec in sections:
    for j in sec.values():
        if not isinstance(j, dict):
            continue
        if '_PanicOnCrash' in j:
            j['_PanicOnCrasX'] = j.pop('_PanicOnCrash')
            renamed += 1
        if '_Conclave' in j:
            del j['_Conclave']
            stripped_conclave += 1
        if '_LimitLoadToDeviceTree' in j:
            del j['_LimitLoadToDeviceTree']
            stripped_dt += 1

# Note: do NOT drop com.apple.bluetoothd — without it audiomxd polls com.apple.bluetooth.xpc in a tight loop.
drop_labels = {
    'com.apple.fairplayd.H2',
    'com.apple.cameracaptured',
    'com.apple.PerfPowerServices',
    'com.apple.ScreenTimeAgent',
    'com.apple.syncdefaultsd',
}
drop_prefixes = (
    'com.apple.osanalytics',
)
gone_total = 0
for sec in sections:
    gone = [
        k for k, j in sec.items()
        if isinstance(j, dict) and (
            (j.get('Label') in drop_labels) or
            any((j.get('Label') or '').startswith(pfx) for pfx in drop_prefixes)
        )
    ]
    for k in gone:
        del sec[k]
    gone_total += len(gone)

edr_removed = 0
for sec in sections:
    for j in sec.values():
        if not isinstance(j, dict):
            continue
        label = j.get('Label')
        if label == 'com.apple.backboardd':
            j.setdefault('EnvironmentVariables', {}).update(
                MallocDeferredReclaim='1',
                MallocLargeCache='1',
                CA_DISABLE_SECURE_INDICATOR='1',
            )
            # Eliminates 40 s CoreAnimation display-lock stalls waiting on an unanswered libEDR server port.
            ms = j.get('MachServices')
            if isinstance(ms, dict) and 'com.apple.libEDR.Notification' in ms:
                del ms['com.apple.libEDR.Notification']
                edr_removed += 1
            if 'com.apple.libEDR.Notification' in j:
                del j['com.apple.libEDR.Notification']
                edr_removed += 1
        elif label == 'com.apple.SpringBoard':
            j.setdefault('EnvironmentVariables', {}).update(
                CA_DISABLE_SECURE_INDICATOR='1',
            )

jobs['/System/Library/LaunchDaemons/com.sweet.dropbear.plist'] = {
    'Label': 'com.sweet.dropbear',
    'ProgramArguments': ['/var/local/bin/dropbear', '-R', '-F', '-p', '22',
                         '-r', '/var/local/etc/dropbear/dropbear_ed25519_host_key'],
    'RunAtLoad': True,
    'KeepAlive': True,
    'POSIXSpawnType': 'Interactive',
    'StandardOutPath': '/var/local/dropbear.out',
    'StandardErrorPath': '/var/local/dropbear.out',
}

data = plistlib.dumps(d, fmt=plistlib.FMT_BINARY)
with open(p, 'r+b') as f:
    f.write(data)
    f.truncate()
print(
    f'launchd.plist: {renamed} _PanicOnCrash renamed, {stripped_conclave} _Conclave stripped, '
    f'{stripped_dt} _LimitLoadToDeviceTree stripped, {edr_removed} libEDR removed, '
    f'removed {gone_total} jobs, added com.sweet.dropbear'
)
PYEOF

inst_dir 0 0 0755 "$R/private/etc/dropbear"

say "12. Seeding containers, logd stores, keybags (systembag.kb + persona.kb), /var skeleton, and 24C69 prefs"
for spec in "Bundle:33" "Data/System:0" "Shared/SystemGroup:0" "Temp:0"; do
	IFS=: read -r sub uid <<<"$spec"
	inst_dir "$uid" "$uid" 0755 "$R/private/var/containers/$sub"
done

db="$R/private/var/db"
inst_dir 272 272 0751 "$db/diagnostics"
inst_dir 272 272 0755 "$db/uuidtext" "$db/diagnostics/timesync"
for d in diagnostics uuidtext diagnostics/timesync; do
	inst_file 272 272 0644 /dev/null "$db/$d/.migrated"
done

# Missing /private/var skeleton directories & timezone symlinks (USR-02)
inst_dir 501 501 0755 \
	"$R/private/var/mobile/Library/CoreDuet" \
	"$R/private/var/mobile/Library/CoreDuet/Knowledge" \
	"$R/private/var/mobile/Library/Preferences/ByHost"
inst_dir 0 0 0755 \
	"$R/private/var/root/Library/Preferences/ByHost" \
	"$R/private/var/preferences/FeatureFlags/Domain" \
	"$db/timezone"
inst_dir 501 501 0700 "$R/private/var/mobile/tmp"
inst_dir 0 0 1777 "$db/hakios-metal-cache"
# HakiosMetal persistent cache (01777 so mobile/uid 501 backboardd can write), read-only seed, and env (GPU-08)
inst_dir 0 0 0755 "$R/private/var/local/hmetal" "$R/private/var/local/hmetal/cache-seed"
inst_dir 0 0 1777 "$R/private/var/local/hmetal/cache"
if [ -f "$REPO/phone/hmetal/bench/hm-env.default" ]; then
	inst_file 0 0 0644 "$REPO/phone/hmetal/bench/hm-env.default" "$R/private/var/local/hmetal/env"
fi
if [ -n "$HMETAL_SEED_TGZ" ] && [ -f "$HMETAL_SEED_TGZ" ]; then
	say "12a. Unpacking HakiosMetal cache-seed from $HMETAL_SEED_TGZ"
	python3 - "$HMETAL_SEED_TGZ" "$R" "$MANIFEST" <<'PYEOF'
import os, stat, sys, tarfile

archive, root, mf = sys.argv[1], sys.argv[2], sys.argv[3]
is_root = (os.geteuid() == 0)
prefix = 'private/var/local/hmetal/cache-seed'
m_lines = []
with tarfile.open(archive, 'r:*') as tf:
    for m in tf.getmembers():
        rel = m.name.lstrip('./')
        if not rel or '..' in rel.split('/'):
            continue
        full_rel = f'{prefix}/{rel}'
        dst = os.path.join(root, full_rel)
        parent = os.path.dirname(dst)
        if parent:
            os.makedirs(parent, exist_ok=True)
        if m.isdir():
            os.makedirs(dst, exist_ok=True)
            os.chmod(dst, 0o755)
            if is_root:
                os.chown(dst, 0, 0)
            m_lines.append(f'{stat.S_IFDIR | 0o755:o}\t0\t0\t{full_rel}\n')
        elif m.isfile():
            src_f = tf.extractfile(m)
            if src_f is not None:
                with open(dst, 'wb') as out:
                    out.write(src_f.read())
                os.chmod(dst, 0o644)
                if is_root:
                    os.chown(dst, 0, 0)
                m_lines.append(f'{stat.S_IFREG | 0o644:o}\t0\t0\t{full_rel}\n')
if mf:
    with open(mf, 'a', encoding='utf-8', errors='surrogateescape') as f:
        f.writelines(m_lines)
print(f'hmetal cache-seed installed: {len(m_lines)} entries')
PYEOF
	if [ -f "${HMETAL_SEED_TGZ%.tgz}.key" ]; then
		inst_file 0 0 0644 "${HMETAL_SEED_TGZ%.tgz}.key" "$R/private/var/local/hmetal/cache-seed.key"
	fi
fi
ln -sfn /usr/share/zoneinfo.default "$db/timezone/zoneinfo"
ln -sfn zoneinfo/UTC "$db/timezone/localtime"

inst_dir 0 0 0700 "$R/private/var/keybags"
printf '%s\n' '<?xml version="1.0" encoding="UTF-8"?>' \
	'<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">' \
	'<plist version="1.0"><dict><key>KeyBagKeys</key><data>U1dFRVQ=</data></dict></plist>' \
	> "$R/private/var/keybags/systembag.kb"
fix_meta 0 0 0600 "$R/private/var/keybags/systembag.kb"

python3 - "$R/private/var/keybags/persona.kb" <<'PYEOF'
import plistlib, sys
manifest = {'UsePersonaManifestVersion': 1, 'UsePersonaGenerationID': 1, 'UserPersonaDictionary': {}}
with open(sys.argv[1], 'wb') as f:
    plistlib.dump(manifest, f, fmt=plistlib.FMT_BINARY)
PYEOF
fix_meta 0 0 0600 "$R/private/var/keybags/persona.kb"

F="$TOOLS/ios27root"
pref="$R/private/var/mobile/Library/Preferences"
inst_dir 501 501 0755 "$pref"
for f in com.apple.purplebuddy.plist com.apple.purplebuddy.notbackedup.plist com.apple.backboardd.plist .GlobalPreferences.plist; do
	[ -f "$F/$f" ] && inst_file 501 501 0600 "$F/$f" "$pref/$f"
done

python3 - "$R" "$MANIFEST" <<'PYEOF'
import datetime, os, plistlib, sys

root = sys.argv[1]
mf = sys.argv[2]
sv_path = os.path.join(root, 'System/Library/CoreServices/SystemVersion.plist')
build = '24C69'
if os.path.isfile(sv_path):
    with open(sv_path, 'rb') as f:
        build = plistlib.load(f).get('ProductBuildVersion', build)

pref = os.path.join(root, 'private/var/mobile/Library/Preferences')
byhost = os.path.join(pref, 'ByHost')
ff_domain = os.path.join(root, 'private/var/preferences/FeatureFlags/Domain')
os.makedirs(byhost, exist_ok=True)
os.makedirs(ff_domain, exist_ok=True)

def write_plist(path, obj, uid, gid, mode, fmt=plistlib.FMT_BINARY):
    with open(path, 'wb') as f:
        plistlib.dump(obj, f, fmt=fmt)
    if os.geteuid() == 0:
        os.chown(path, uid, gid)
        os.chmod(path, mode)
    elif mf:
        rel = os.path.relpath(path, root)
        with open(mf, 'a', encoding='utf-8') as m:
            m.write(f'{0o100000 | mode:o}\t{uid}\t{gid}\t{rel}\n')

def merge_plist(path, updates, uid, gid, mode):
    data = {}
    if os.path.isfile(path):
        with open(path, 'rb') as f:
            data = plistlib.load(f)
    data.update(updates)
    write_plist(path, data, uid, gid, mode)

# DataMigrator build stamp (prevents DataMigrator progress screen on boot)
write_plist(
    os.path.join(pref, 'com.apple.migration.plist'),
    {'LastSystemVersion': build, 'DMLastMigrationResults': {'success': True, 'buildVersion': build}},
    501, 501, 0o600,
)

# IMDPersistence build stamp (prevents Messages migration suppression)
for rel in ('com.apple.imdsmsrecordstore.plist', 'ByHost/com.apple.imdsmsrecordstore..plist'):
    write_plist(
        os.path.join(pref, rel),
        {'kIMDPersistenceLastBuild': build},
        501, 501, 0o600,
    )

# Darwin 27 MobileTimer Core Data feature flag (required on iOS 27; error 4 without it)
write_plist(
    os.path.join(ff_domain, 'MobileTimerFlags.plist'),
    {'core_data': {'Enabled': True}},
    0, 0, 0o644,
    fmt=plistlib.FMT_XML,
)

# PurpleBuddy iOS 27 SetupState / SetupLastExit keys
merge_plist(
    os.path.join(pref, 'com.apple.purplebuddy.plist'),
    {
        'SetupState': 'SetupUsingAssistant',
        'SetupLastExit': datetime.datetime(2026, 10, 1),
    },
    501, 501, 0o600,
)

# Bring-up watchdog relaxation prefs (FrontBoard & BackBoard)
merge_plist(
    os.path.join(pref, 'com.apple.frontboard.plist'),
    {'FBDisableWatchdog': True, 'BKNoWatchdogs': True},
    501, 501, 0o644,
)
merge_plist(
    os.path.join(pref, 'com.apple.backboardd.plist'),
    {'BKNoWatchdogs': True, 'FBDisableWatchdog': True},
    501, 501, 0o644,
)

print(f'24C69 prefs seeded for build {build}')
PYEOF

sc="$R/private/var/preferences/SystemConfiguration"
inst_dir 0 0 0755 "$sc"
[ -f "$F/preferences.plist" ] && inst_file 0 0 0644 "$F/preferences.plist" "$sc/preferences.plist"

if [ -n "$OVERLAY_DIR" ] && [ -d "$OVERLAY_DIR" ]; then
	say "12b. Applying overlay from $OVERLAY_DIR"
	record_tree_manifest "$OVERLAY_DIR" ""
	if [ "$IS_ROOT" -eq 1 ]; then
		rsync -aHAX --numeric-ids "$OVERLAY_DIR/" "$R/" 2>/dev/null || \
			rsync -aH --numeric-ids "$OVERLAY_DIR/" "$R/"
	else
		rsync -aH --no-owner --no-group --chmod=u+rwX "$OVERLAY_DIR/" "$R/"
	fi
fi

if [ -n "$OVERLAY_TAR" ] && [ -f "$OVERLAY_TAR" ]; then
	say "12c. Applying overlay archive $OVERLAY_TAR"
	python3 - "$OVERLAY_TAR" "$R" "$MANIFEST" <<'PYEOF'
import os, stat, sys, tarfile

archive, root, mf = sys.argv[1], sys.argv[2], sys.argv[3]
is_root = (os.geteuid() == 0)
m_lines = []
with tarfile.open(archive, 'r:*') as tf:
    for m in tf.getmembers():
        rel = m.name.lstrip('./')
        if not rel or '..' in rel.split('/'):
            continue
        dst = os.path.join(root, rel)
        parent = os.path.dirname(dst)
        if parent:
            os.makedirs(parent, exist_ok=True)
        mode_bits = m.mode & 0o7777
        if m.isdir():
            os.makedirs(dst, exist_ok=True)
            os.chmod(dst, mode_bits if is_root else (mode_bits | 0o700))
            if is_root:
                os.chown(dst, m.uid, m.gid)
            m_lines.append(f'{stat.S_IFDIR | mode_bits:o}\t{m.uid}\t{m.gid}\t{rel}\n')
        elif m.issym():
            if os.path.lexists(dst):
                os.unlink(dst)
            os.symlink(m.linkname, dst)
            if is_root:
                os.lchown(dst, m.uid, m.gid)
            m_lines.append(f'{stat.S_IFLNK | (mode_bits or 0o777):o}\t{m.uid}\t{m.gid}\t{rel}\t{m.linkname}\n')
        elif m.isfile():
            if os.path.lexists(dst):
                os.unlink(dst)
            src_f = tf.extractfile(m)
            if src_f is not None:
                with open(dst, 'wb') as out:
                    while True:
                        buf = src_f.read(1 << 20)
                        if not buf:
                            break
                        out.write(buf)
                os.chmod(dst, mode_bits if is_root else (mode_bits | 0o600))
                if is_root:
                    os.chown(dst, m.uid, m.gid)
                m_lines.append(f'{stat.S_IFREG | mode_bits:o}\t{m.uid}\t{m.gid}\t{rel}\n')
if mf:
    with open(mf, 'a', encoding='utf-8', errors='surrogateescape') as f:
        f.writelines(m_lines)
print(f'overlay archive applied: {len(m_lines)} entries')
PYEOF
fi

if [ -f "$R/private/var/local/bin/dash" ] && [ ! -e "$R/bin/sh" ] && [ ! -L "$R/bin/sh" ]; then
	mkdir -p "$R/bin"
	ln -s /var/local/bin/dash "$R/bin/sh"
	[ -n "$MANIFEST" ] && printf '120777\t0\t0\tbin/sh\t/var/local/bin/dash\n' >> "$MANIFEST"
fi

if [ "$FS" = "hfs" ]; then
	df -h "$R"
	say "13. Unmounting and running fsck.hfsplus -fy"
	sync
	umount "$R"
	fsck.hfsplus -fy "$OUT_IMG"
else
	du -sh "$R"
	say "13. Packing ${SIZE_GB} GiB native APFS image via tools/mkapfs.py -> $OUT_IMG"
	if [ "$IS_ROOT" -eq 1 ]; then
		python3 "$TOOLS/mkapfs.py" --preserve-ids --xattrs --hardlinks --cprotect-default \
			--size-gb "$SIZE_GB" -o "$OUT_IMG" "iOSRoot27=$R"
	else
		python3 "$TOOLS/mkapfs.py" --xattrs --hardlinks --cprotect-default \
			--size-gb "$SIZE_GB" -o "$OUT_IMG" "iOSRoot27=$R,manifest=$MANIFEST"
	fi
fi
[ "$IS_ROOT" -eq 1 ] && chown "$ORIG_USER:$ORIG_USER" "$OUT_IMG"

say "14. Computing per-GiB SHA-256 table -> ${OUT_IMG}.gib.sha256"
python3 - "$OUT_IMG" "${OUT_IMG}.gib.sha256" <<'PYEOF'
import hashlib, os, sys

img, out = sys.argv[1], sys.argv[2]
sz = os.path.getsize(img)
gib = 1024 * 1024 * 1024
chunks = (sz + gib - 1) // gib
with open(img, 'rb') as f, open(out, 'w') as o:
    for i in range(chunks):
        h = hashlib.sha256()
        rem = min(gib, sz - i * gib)
        while rem > 0:
            buf = f.read(min(4 * 1024 * 1024, rem))
            if not buf:
                break
            h.update(buf)
            rem -= len(buf)
        o.write(f'{i} {h.hexdigest()}\n')
print(f'wrote {chunks} GiB checksums to {out}')
PYEOF
[ "$IS_ROOT" -eq 1 ] && chown "$ORIG_USER:$ORIG_USER" "${OUT_IMG}.gib.sha256"
say "DONE: $OUT_IMG ($(stat -c %s "$OUT_IMG") bytes)"
