/*
 * SYS-05: boot with another dyld shared cache, without touching the deployed one.
 *
 * The D421AP cache has only libBKDM2 (Face ID). libBKDM1 (Touch ID) is in the iPhone14,6 cache of the same build
 * (24C69), also plain arm64e. The boot-arg sweetdsc is a bit mask:
 *   1  read-only opens of the cache directory (what dyld maps the shared region from) go to SWEET_DSC_ALT "dyld"
 *   2  launchd.plist, as read by pid 1 and by launchd_cache_loader, is SWEET_DSC_ALT "launchd.plist" (it has the
 *      com.apple.biometrickitd.mesa job). Both readers must get the same file: with only pid 1 redirected launchd
 *      drops the cache the loader sent and aborts with "No service cache".
 *   4  instead of 1: the stock cache stays, and /usr/lib/libBKDM1.dylib, which no file or cache of the D421AP has, is
 *      SWEET_DSC_ALT "libBKDM1.dylib" for stat and read-only open. That file is the one library Touch ID needs from the
 *      other cache, made loadable on its own by tools/dsc-relink.py (FS-07): 1.4 MB in place of a 5.9 GiB cache.
 * Without the boot-arg nothing changes, so every other image, the flashed fallback included, keeps the stock cache
 * and plist. If the alternative cannot be opened the caller (openat_internal, bsd/vfs/vfs_syscalls.c) opens the
 * original path.
 *
 * kern.sweet_dsc: "enabled redirected-opens failed-redirects".
 *
 * /chosen sweet-mg-epoch (u32 UNIXTIME, mkimage.py): MobileGestalt answers that come from the device tree (button positions, Touch ID ...)
 * are kept in com.apple.MobileGestalt.plist, which libMobileGestalt only drops when the OS build changes. A cache last
 * written before UNIXTIME (when this image's device tree changed) is reported as absent, so iOS computes the answers
 * again and writes a new cache itself; from then on the file is newer and is served as usual.
 */
#include <sys/param.h>
#include <sys/systm.h>
#include <sys/fcntl.h>
#include <sys/proc.h>
#include <sys/sysctl.h>
#include "nami_sysctl.h"
#include <sys/vnode.h>
#include <kern/startup.h>
#include <libkern/libkern.h>
#include <os/atomic_private.h>
#include <pexpert/device_tree.h>

#define SWEET_DSC_ALT   "/private/var/local/dsc-alt/"

#define SWEET_BKDM_PATH "/usr/lib/libBKDM1.dylib"

bool sweet_dsc_redirect(user_addr_t path, int flags, char *out, size_t outlen);
bool sweet_dsc_redirect_stat(user_addr_t path, char *out, size_t outlen);
void sweet_dsc_result(const char *path, int error);

TUNABLE(int, sweet_dsc_on, "sweetdsc", 0);
static uint32_t sweet_mg_epoch;

static void
sweet_mg_epoch_init(void)
{
	DTEntry chosen;
	void const *data;
	unsigned int size;

	if (SecureDTLookupEntry(NULL, "/chosen", &chosen) == kSuccess &&
	    SecureDTGetProperty(chosen, "sweet-mg-epoch", &data, &size) == kSuccess && size == sizeof(sweet_mg_epoch)) {
		memcpy(&sweet_mg_epoch, data, sizeof(sweet_mg_epoch));
	}
}
STARTUP(TUNABLES, STARTUP_RANK_MIDDLE, sweet_mg_epoch_init);
static uint32_t sweet_dsc_hits, sweet_dsc_fails, sweet_dsc_other;

/* below "/", /System/Cryptexes/OS, /private/preboot/Cryptexes/OS or a directory fd; dyld may join with "//" */
#define SWEET_DSC_DIR   "System/Library/Caches/com.apple.dyld"

#define SWEET_MG_CACHE  "/private/var/containers/Shared/SystemGroup/systemgroup.com.apple.mobilegestaltcache/" \
	"Library/Caches/com.apple.MobileGestalt.plist"

bool sweet_mg_stale(user_addr_t path, int flags);

/* true: this open is of a MobileGestalt cache older than the image's device tree: answer ENOENT */
bool
sweet_mg_stale(user_addr_t path, int flags)
{
	static bool fresh;
	static uint32_t hidden;
	char in[sizeof(SWEET_MG_CACHE)];
	size_t got = 0;
	vnode_t vp = NULLVP;
	struct vnode_attr va;

	if (__probable(sweet_mg_epoch == 0 || os_atomic_load(&fresh, relaxed)) ||
	    (flags & (O_ACCMODE | O_CREAT | O_TRUNC)) != O_RDONLY ||
	    copyinstr(path, in, sizeof(in), &got) != 0) {
		return false;
	}
	/* "/var/..." and "/private/var/..." */
	const char *want = SWEET_MG_CACHE;
	if (strcmp(in, want) != 0 && strcmp(in, want + sizeof("/private") - 1) != 0) {
		return false;
	}
	if (vnode_lookup(SWEET_MG_CACHE, 0, &vp, vfs_context_kernel()) != 0) {
		return false;
	}
	VATTR_INIT(&va);
	VATTR_WANTED(&va, va_modify_time);
	int e = vnode_getattr(vp, &va, vfs_context_kernel());
	vnode_put(vp);
	if (e != 0 || !VATTR_IS_SUPPORTED(&va, va_modify_time)) {
		return false;
	}
	if (va.va_modify_time.tv_sec >= (time_t)sweet_mg_epoch) {
		os_atomic_store(&fresh, true, relaxed);
		printf("SWEET DSC: MobileGestalt cache is newer than the device tree: served (%u opens refused before)\n",
		    os_atomic_load(&hidden, relaxed));
		return false;
	}
	if (os_atomic_inc(&hidden, relaxed) <= 4) {
		printf("SWEET DSC: pid %d: MobileGestalt cache of %ld is older than the device tree (%u): ENOENT\n",
		    proc_selfpid(), (long)va.va_modify_time.tv_sec, sweet_mg_epoch);
	}
	return true;
}

/* true: out holds the path to open instead of the user's path */
bool
sweet_dsc_redirect(user_addr_t path, int flags, char *out, size_t outlen)
{
	char in[128];
	size_t got = 0;

	if (__probable(sweet_dsc_on == 0) || (flags & (O_ACCMODE | O_CREAT | O_TRUNC)) != O_RDONLY) {
		return false;
	}
	if (copyinstr(path, in, sizeof(in), &got) != 0) {
		return false;   /* longer than any path of ours, or a fault the real open reports */
	}
	if ((sweet_dsc_on & 2) && strcmp(in, "/System/Library/xpc/launchd.plist") == 0) {
		char name[32];
		proc_selfname(name, (int)sizeof(name));
		if (proc_selfpid() == 1 || strcmp(name, "launchd_cache_loader") == 0) {
			return strlcpy(out, SWEET_DSC_ALT "launchd.plist", outlen) < outlen;
		}
		return false;
	}
	if ((sweet_dsc_on & 5) == 4 && strcmp(in, SWEET_BKDM_PATH) == 0) {
		return strlcpy(out, SWEET_DSC_ALT "libBKDM1.dylib", outlen) < outlen;
	}
	if (!(sweet_dsc_on & 1)) {
		return false;
	}
	size_t o = 0;
	for (size_t i = 0; in[i] != '\0'; i++) {       /* "//" -> "/" */
		if (in[i] != '/' || o == 0 || in[o - 1] != '/') {
			in[o++] = in[i];
		}
	}
	in[o] = '\0';
	const char *d = strnstr(in, SWEET_DSC_DIR, sizeof(in));
	if (d != NULL && (d == in || d[-1] == '/')) {
		const char *rest = d + sizeof(SWEET_DSC_DIR) - 1;
		if (*rest == '/' || *rest == '\0') {
			return snprintf(out, outlen, SWEET_DSC_ALT "dyld%s", rest) < (int)outlen;
		}
	}
	if (proc_selfpid() == 1 && strnstr(in, "dyld", sizeof(in)) != NULL &&
	    os_atomic_inc(&sweet_dsc_other, relaxed) <= 12) {
		printf("SWEET DSC: pid 1 opens %s: not redirected\n", in);
	}
	return false;
}

/* dyld asks stat() before it opens a library */
bool
sweet_dsc_redirect_stat(user_addr_t path, char *out, size_t outlen)
{
	char in[sizeof(SWEET_BKDM_PATH)];
	size_t got = 0;

	return __improbable((sweet_dsc_on & 5) == 4) &&
	       copyinstr(path, in, sizeof(in), &got) == 0 && strcmp(in, SWEET_BKDM_PATH) == 0 &&
	       strlcpy(out, SWEET_DSC_ALT "libBKDM1.dylib", outlen) < outlen;
}

void
sweet_dsc_result(const char *path, int error)
{
	uint32_t n = os_atomic_inc(error ? &sweet_dsc_fails : &sweet_dsc_hits, relaxed);
	if (n <= 8) {
		printf("SWEET DSC: pid %d: %s -> %d%s\n", proc_selfpid(), path, error,
		    error ? " (stock path instead)" : "");
	}
}

static int
sysctl_sweet_dsc SYSCTL_HANDLER_ARGS
{
#pragma unused(oidp, arg1, arg2)
	char buf[64];
	snprintf(buf, sizeof(buf), "%d %u %u", sweet_dsc_on, os_atomic_load(&sweet_dsc_hits, relaxed),
	    os_atomic_load(&sweet_dsc_fails, relaxed));
	return SYSCTL_OUT(req, buf, strlen(buf) + 1);
}
SYSCTL_PROC(_nami_sec, OID_AUTO, dsc, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED, NULL, 0,
    sysctl_sweet_dsc, "A", "SYS-05: alternative dyld shared cache (boot-arg sweetdsc): on, redirected opens, failures");
