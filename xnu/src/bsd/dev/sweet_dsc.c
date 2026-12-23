/*
 * SYS-05: boot with another dyld shared cache, without touching the deployed one.
 *
 * The D421AP cache has only libBKDM2 (Face ID). libBKDM1 (Touch ID) is in the iPhone14,6 cache of the same build
 * (24C69), also plain arm64e. The boot-arg sweetdsc is a bit mask:
 *   1  read-only opens of the cache directory (what dyld maps the shared region from) go to SWEET_DSC_ALT "dyld"
 *   2  launchd.plist, as read by pid 1 and by launchd_cache_loader, is SWEET_DSC_ALT "launchd.plist" (it has the
 *      com.apple.biometrickitd.mesa job). Both readers must get the same file: with only pid 1 redirected launchd
 *      drops the cache the loader sent and aborts with "No service cache".
 * Without the boot-arg nothing changes, so every other image, the flashed fallback included, keeps the stock cache
 * and plist. If the alternative cannot be opened the caller (openat_internal, bsd/vfs/vfs_syscalls.c) opens the
 * original path.
 *
 * kern.sweet_dsc: "enabled redirected-opens failed-redirects".
 */
#include <sys/param.h>
#include <sys/systm.h>
#include <sys/fcntl.h>
#include <sys/proc.h>
#include <sys/sysctl.h>
#include <kern/startup.h>
#include <libkern/libkern.h>
#include <os/atomic_private.h>

#define SWEET_DSC_ALT   "/private/var/local/dsc-alt/"

bool sweet_dsc_redirect(user_addr_t path, int flags, char *out, size_t outlen);
void sweet_dsc_result(const char *path, int error);

TUNABLE(int, sweet_dsc_on, "sweetdsc", 0);
static uint32_t sweet_dsc_hits, sweet_dsc_fails, sweet_dsc_other;

/* below "/", /System/Cryptexes/OS, /private/preboot/Cryptexes/OS or a directory fd; dyld may join with "//" */
#define SWEET_DSC_DIR   "System/Library/Caches/com.apple.dyld"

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
SYSCTL_PROC(_kern, OID_AUTO, sweet_dsc, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED, NULL, 0,
    sysctl_sweet_dsc, "A", "SYS-05: alternative dyld shared cache (boot-arg sweetdsc): on, redirected opens, failures");
