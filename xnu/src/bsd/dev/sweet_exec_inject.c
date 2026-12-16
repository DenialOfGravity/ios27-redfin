/*
 * sweet_exec_inject.c — Kernel DYLD_INSERT_LIBRARIES injection & nosys diagnostics for iOS 27.3.
 *
 * Adapted from HakiOS `kernel/patches/0006-bsd-process.patch` (`kern.exec_inject`, OOSEX GANG,
 * https://github.com/oosexgang/hakios-xnu-kernel), licensed under APSL-2.0.
 *
 * Why this exists:
 *   iOS 27 launchd strips DYLD_* variables from job EnvironmentVariables in launchd.plist.
 *   Setting kern.sweet_exec_inject to "LIBRARY NAME [NAME...] [; LIBRARY NAME...]" appends
 *   DYLD_INSERT_LIBRARIES=... during exec_extract_strings() for matching binary basenames.
 *   Set boot-arg `sweet_no_inject=1` (or write an empty string to kern.sweet_exec_inject)
 *   to disable injection completely.
 */
#if defined(ARM64_BOARD_CONFIG_SWEET)

#include <kern/thread.h>
#include <libkern/libkern.h>
#include <pexpert/pexpert.h>
#include <sys/proc_internal.h>
#include <sys/sysctl.h>
#include <sys/systm.h>
#include <sys/user.h>

static TUNABLE(uint32_t, sweet_no_inject, "sweet_no_inject", 0);

static char sweet_exec_inject_conf[4096] =
    "/var/local/lib/ios27-shims/sweet_backlight_shim.dylib SpringBoard; "
    "/var/local/lib/ios27-shims/sweet_cb_barrier.dylib SpringBoard; "
    "/var/local/lib/ios27-shims/sweet_poster_shim.dylib PosterBoard; "
    "/var/local/lib/ios27-shims/sweet_mad_shim.dylib mobileactivationd; "
    "/var/local/lib/SweetHaptics.dylib SpringBoard Preferences";

SYSCTL_STRING(_kern, OID_AUTO, sweet_exec_inject, CTLFLAG_RW | CTLFLAG_LOCKED,
    sweet_exec_inject_conf, sizeof(sweet_exec_inject_conf),
    "LIBRARY NAME... [; LIBRARY NAME...]: programs started with DYLD_INSERT_LIBRARIES");

bool
sweet_exec_inject_env(const char *name, size_t namelen, char *env, size_t size)
{
	const char *p = sweet_exec_inject_conf;
	size_t used;
	bool any = false;

	if (sweet_no_inject || name == NULL || namelen == 0 || *p == '\0' || size < 32) {
		return false;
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
			const char *word = ++p;

			while (*p != '\0' && *p != ' ' && *p != ';') {
				p++;
			}
			if (!matched && (size_t)(p - word) == namelen && liblen != 0 &&
			    strncmp(word, name, namelen) == 0) {
				matched = true;
			}
		}
		if (matched && liblen != 0 && used + 1 + liblen < size) {
			if (any) {
				env[used++] = ':';
			}
			memcpy(env + used, library, liblen);
			used += liblen;
			env[used] = '\0';
			any = true;
		}
	}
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
