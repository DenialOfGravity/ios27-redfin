/*
 * sweet_exec_inject.c — Kernel DYLD_INSERT_LIBRARIES injection & nosys diagnostics for iOS 27.3.
 *
 * Adapted from HakiOS `kernel/patches/0006-bsd-process.patch` (`kern.exec_inject`, OOSEX GANG,
 * https://github.com/oosexgang/hakios-xnu-kernel), licensed under APSL-2.0.
 *
 * Why this exists:
 *   iOS 27 launchd strips DYLD_* variables from job EnvironmentVariables in launchd.plist.
 *   Setting kern.sweet_exec_inject to "LIBRARY TARGET [TARGET...] [; LIBRARY TARGET...]" appends
 *   DYLD_INSERT_LIBRARIES=... during exec_extract_strings() for matching binary basenames or `@ui`
 *   foreground UI apps (SpringBoard, /Applications/*.app/*, /private/var/containers/Bundle/Application/*,
 *   excluding .appex/.xpc extensions), verified on disk via vnode_lookup so a missing dylib never aborts boot.
 *   Set boot-arg `sweet_no_inject=1` (or write an empty string to kern.sweet_exec_inject)
 *   to disable injection completely.
 */
#if defined(ARM64_BOARD_CONFIG_SWEET)

#include <kern/kalloc.h>
#include <kern/locks.h>
#include <kern/thread.h>
#include <libkern/libkern.h>
#include <os/atomic_private.h>
#include <pexpert/pexpert.h>
#include <sys/imgact.h>
#include <sys/namei.h>
#include <sys/proc_internal.h>
#include <sys/sysctl.h>
#include "nami_sysctl.h"
#include <sys/systm.h>
#include <sys/user.h>
#include <sys/vnode.h>

#define SWEET_EXEC_KEY "executable_path="

static TUNABLE(uint32_t, sweet_no_inject, "sweet_no_inject", 0);

static LCK_GRP_DECLARE(sweet_exec_lck_grp, "sweet_exec_inject");
static LCK_RW_DECLARE(sweet_exec_rw, &sweet_exec_lck_grp);

static char sweet_exec_inject_conf[4096] =
    "/var/local/lib/ios27-shims/sweet_backlight_shim.dylib SpringBoard; "
    "/var/local/lib/ios27-shims/sweet_cb_barrier.dylib SpringBoard; "
    "/var/local/lib/ios27-shims/sweet_poster_shim.dylib PosterBoard; "
    "/var/local/lib/ios27-shims/sweet_mad_shim.dylib mobileactivationd; "
    "/var/local/lib/NamiHaptics.dylib|/var/local/lib/SweetHaptics.dylib SpringBoard Preferences; "
    "/var/local/lib/NamiFPS.dylib|/var/local/lib/SweetFPS.dylib @ui; "
    "/var/local/lib/ios27-shims/sweet_mescal_shim.dylib AppStore appstored itunesstored accountsd amsaccountsd";

static int
sysctl_sweet_exec_inject SYSCTL_HANDLER_ARGS
{
#pragma unused(oidp, arg1, arg2)
	char *tmp = kalloc_data(sizeof(sweet_exec_inject_conf), Z_WAITOK | Z_ZERO);
	if (tmp == NULL) {
		return ENOMEM;
	}
	lck_rw_lock_shared(&sweet_exec_rw);
	strlcpy(tmp, sweet_exec_inject_conf, sizeof(sweet_exec_inject_conf));
	lck_rw_unlock_shared(&sweet_exec_rw);

	int err = sysctl_handle_string(oidp, tmp, sizeof(sweet_exec_inject_conf), req);
	if (err == 0 && req->newptr != USER_ADDR_NULL) {
		lck_rw_lock_exclusive(&sweet_exec_rw);
		strlcpy(sweet_exec_inject_conf, tmp, sizeof(sweet_exec_inject_conf));
		lck_rw_unlock_exclusive(&sweet_exec_rw);
	}
	kfree_data(tmp, sizeof(sweet_exec_inject_conf));
	return err;
}

SYSCTL_PROC(_nami_sec, OID_AUTO, exec_inject, CTLTYPE_STRING | CTLFLAG_RW | CTLFLAG_LOCKED,
    0, 0, sysctl_sweet_exec_inject, "A",
    "LIBRARY NAME|@ui... [; LIBRARY NAME|@ui...]: programs started with DYLD_INSERT_LIBRARIES");

static bool
sweet_exec_has_dyld_insert(const struct image_params *imgp)
{
	const char *cur = imgp->ip_endargv;
	const char *end = imgp->ip_strendp;

	if (cur == NULL || end == NULL || cur >= end) {
		return false;
	}
	for (int i = 0; i < imgp->ip_envc && cur < end; i++) {
		if (strncmp(cur, "DYLD_INSERT_LIBRARIES=", 22) == 0) {
			return true;
		}
		cur += strlen(cur) + 1;
	}
	return false;
}

static bool
sweet_exec_is_ui_app(const char *exec_path)
{
	if (exec_path == NULL || *exec_path != '/') {
		return false;
	}
	if (strncmp(exec_path, "/System/Library/CoreServices/SpringBoard.app/", 45) != 0 &&
	    strncmp(exec_path, "/Applications/", 14) != 0 &&
	    strncmp(exec_path, "/private/var/containers/Bundle/Application/", 43) != 0 &&
	    strncmp(exec_path, "/var/containers/Bundle/Application/", 35) != 0) {
		return false;
	}
	size_t len = strlen(exec_path);
	if (strnstr(exec_path, ".app/", len) == NULL ||
	    strnstr(exec_path, ".appex/", len) != NULL ||
	    strnstr(exec_path, ".xpc/", len) != NULL) {
		return false;
	}
	return true;
}

static bool
sweet_exec_dylib_exists(const char *library, size_t liblen)
{
	char path[256];
	vnode_t vp = NULLVP;

	if (liblen == 0 || liblen >= sizeof(path) || library[0] != '/') {
		return false;
	}
	memcpy(path, library, liblen);
	path[liblen] = '\0';
	if (vnode_lookup(path, 0, &vp, vfs_context_kernel()) != 0) {
		return false;
	}
	vnode_put(vp);
	return true;
}

bool
sweet_exec_inject_env(struct image_params *imgp, char *env, size_t size)
{
	char *conf = NULL;
	const char *p;
	const char *name;
	size_t namelen;
	const char *exec_path = NULL;
	bool is_ui = false, ui_checked = false;
	size_t used;
	bool any = false;

	if (sweet_no_inject || imgp == NULL || imgp->ip_ndp == NULL || size < 32) {
		return false;
	}
	name = imgp->ip_ndp->ni_cnd.cn_nameptr;
	namelen = imgp->ip_ndp->ni_cnd.cn_namelen;
	if (name == NULL || namelen == 0 || sweet_exec_has_dyld_insert(imgp)) {
		return false;
	}
	conf = kalloc_data(sizeof(sweet_exec_inject_conf), Z_WAITOK);
	if (conf == NULL) {
		return false;
	}
	lck_rw_lock_shared(&sweet_exec_rw);
	strlcpy(conf, sweet_exec_inject_conf, sizeof(sweet_exec_inject_conf));
	lck_rw_unlock_shared(&sweet_exec_rw);
	p = conf;
	if (*p == '\0') {
		kfree_data(conf, sizeof(sweet_exec_inject_conf));
		return false;
	}
	if (imgp->ip_strings != NULL &&
	    strncmp(imgp->ip_strings, SWEET_EXEC_KEY, sizeof(SWEET_EXEC_KEY) - 1) == 0) {
		exec_path = imgp->ip_strings + (sizeof(SWEET_EXEC_KEY) - 1);
	}
	used = strlcpy(env, "DYLD_INSERT_LIBRARIES=", size);
	while (*p != '\0') {
		const char *library;
		size_t liblen;
		bool matched = false;

		while (*p == ' ' || *p == ';') {
			p++;
		}
		library = p;
		while (*p != '\0' && *p != ' ' && *p != ';') {
			p++;
		}
		liblen = (size_t)(p - library);
		while (*p == ' ') {
			const char *word;
			size_t wlen;

			while (*p == ' ') {
				p++;
			}
			if (*p == '\0' || *p == ';') {
				break;
			}
			word = p;
			while (*p != '\0' && *p != ' ' && *p != ';') {
				p++;
			}
			wlen = (size_t)(p - word);
			if (!matched && liblen != 0) {
				if (wlen == 3 && strncmp(word, "@ui", 3) == 0) {
					if (!ui_checked) {
						is_ui = sweet_exec_is_ui_app(exec_path);
						ui_checked = true;
					}
					matched = is_ui;
				} else if (wlen == namelen && strncmp(word, name, namelen) == 0) {
					matched = true;
				}
			}
		}
		if (matched && liblen != 0) {
			/* Support "primary|fallback" so Nami*.dylib takes precedence without double-injecting legacy Sweet*.dylib. */
			const char *cand = library;
			const char *libend = library + liblen;
			while (cand < libend) {
				const char *bar = cand;
				while (bar < libend && *bar != '|') {
					bar++;
				}
				size_t clen = (size_t)(bar - cand);
				if (clen != 0 && sweet_exec_dylib_exists(cand, clen)) {
					if (used + 1 + clen >= size) {
						static uint32_t _Atomic trunc_logged;
						if (!os_atomic_cmpxchg(&trunc_logged, 0u, 1u, relaxed)) {
							printf("SWEET EXEC: DYLD_INSERT_LIBRARIES truncated for %.*s (buffer %zu bytes)\n",
							    (int)namelen, name, size);
						}
					} else {
						if (any) {
							env[used++] = ':';
						}
						memcpy(env + used, cand, clen);
						used += clen;
						env[used] = '\0';
						any = true;
					}
					break;
				}
				cand = (bar < libend) ? (bar + 1) : libend;
			}
		}
	}
	kfree_data(conf, sizeof(sweet_exec_inject_conf));
	return any;
}

void
sweet_nosys_log(struct proc *p)
{
	static uint32_t count = 0;
	if (count++ < 64) {
		uthread_t ut = get_bsdthread_info(current_thread());
		int code = ut ? (int)ut->syscall_code : -1;
		printf("SWEET NOSYS: %s[%d] called unimplemented BSD syscall #%d\n",
		    p ? proc_best_name(p) : "?", p ? proc_pid(p) : -1, code);
	}
}

void
sweet_mach_bad_syscall_log(int call_number)
{
	static uint32_t count = 0;
	if (count++ < 64) {
		struct proc *p = current_proc();
		printf("SWEET MACH BAD SYSCALL: %s[%d] called invalid Mach trap #%d\n",
		    p ? proc_best_name(p) : "?", p ? proc_pid(p) : -1, call_number);
	}
}

#endif /* ARM64_BOARD_CONFIG_SWEET */
