/*
 * sweet_iotrace: log what one process asks IOKit for (USR-13).
 *
 * kern.sweet_iotrace = process name (p_comm, "" = off, the default). While set, that process's service lookups, user
 * client opens and external method calls go to the kernel log with their results:
 *   SWEET IOTRACE: adid match {...} -> 0 first=0
 *   SWEET IOTRACE: adid open SomeService type 0 -> 0xe00002c7
 *   SWEET IOTRACE: adid call SomeUserClient sel 3 in 1/16 out 0/64 -> 0x0
 * Only sizes of call data are logged, never contents. At most SIT_MAX lines per setting of the sysctl.
 * The hooks are in iokit/Kernel/IOUserClient.cpp.
 */
#include <pexpert/arm64/board_config.h>

#if defined(SWEET)
#include <sys/param.h>
#include <sys/systm.h>
#include <sys/proc.h>
#include <sys/sysctl.h>
#include "nami_sysctl.h"
#include <libkern/OSAtomic.h>

#define SIT_MAX 600

static char sit_name[MAXCOMLEN + 1];
static SInt32 sit_lines;

int sweet_iotrace_on(void);

/* 1 when the current process is the traced one and lines are left. */
int
sweet_iotrace_on(void)
{
	char comm[MAXCOMLEN + 1];

	if (__probable(sit_name[0] == 0)) {
		return 0;
	}
	proc_selfname(comm, sizeof(comm));
	return strncmp(comm, sit_name, sizeof(comm)) == 0 && OSIncrementAtomic(&sit_lines) < SIT_MAX;
}

static int
sysctl_iotrace SYSCTL_HANDLER_ARGS
{
#pragma unused(arg1, arg2, oidp)
	char name[MAXCOMLEN + 1];
	int changed = 0, error;

	strlcpy(name, sit_name, sizeof(name));
	error = sysctl_io_string(req, name, sizeof(name), 0, &changed);
	if (error == 0 && changed) {
		sit_name[0] = 0;
		strlcpy(sit_name, name, sizeof(sit_name));
		sit_lines = 0;
		printf("SWEET IOTRACE: tracing '%s'\n", sit_name);
	}
	return error;
}
SYSCTL_PROC(_nami_debug, OID_AUTO, iotrace, CTLTYPE_STRING | CTLFLAG_RW | CTLFLAG_LOCKED, NULL, 0, sysctl_iotrace, "A",
    "process whose IOKit lookups, opens and calls are logged (empty = off)");

/*
 * sweet_fstrace: log what one process looks up / opens in the filesystem (USR-13).
 *
 * kern.sweet_fstrace = process name (p_comm, "" = off, the default). While set, that process's
 * namei() lookups and failed opens go to the kernel log with their results:
 *   SWEET FSTRACE: fairplayd.H2 namei '/var/containers/...' -> -2
 *   SWEET FSTRACE: fairplayd.H2 open '/private/var/...' -> -13
 * At most SFT_MAX lines per setting of the sysctl.  The hooks are in
 * bsd/vfs/vfs_lookup.c (namei) and bsd/vfs/vfs_vnops.c (vn_open_auth).
 */

#define SFT_MAX 400

static char sft_name[MAXCOMLEN + 1];
static SInt32 sft_lines;

void
sweet_fstrace_log(const char *op, const char *path, int err)
{
	char comm[MAXCOMLEN + 1];

	if (__probable(sft_name[0] == 0)) {
		return;
	}
	proc_selfname(comm, sizeof(comm));
	if (strncmp(comm, sft_name, sizeof(comm)) != 0) {
		return;
	}
	if (OSIncrementAtomic(&sft_lines) >= SFT_MAX) {
		return;
	}
	printf("SWEET FSTRACE: %s %s '%s' -> %d\n", comm, op, path ? path : "(null)", err);
}

void sweet_sctrace_log(int code, int err, int rval0, uint64_t a0, uint64_t a1);
void
sweet_sctrace_log(int code, int err, int rval0, uint64_t a0, uint64_t a1)
{
	char comm[MAXCOMLEN + 1];

	if (__probable(sft_name[0] == 0)) {
		return;
	}
	/* Skip noisy libdispatch workq/kevent syscalls so real syscalls fit SFT_MAX. */
	if (code == 368 || code == 374 || code == 375 || code == 478) {
		return;
	}
	proc_selfname(comm, sizeof(comm));
	if (strncmp(comm, sft_name, sizeof(comm)) != 0) {
		return;
	}
	if (OSIncrementAtomic(&sft_lines) >= SFT_MAX) {
		return;
	}
	/* Decode pathname / sysctl MIB for key syscalls so we see exact targets. */
	if (code == 5 || code == 33 || code == 136 || code == 216 ||
	    code == 338 || code == 340 || code == 398 || code == 274) {
		char pbuf[192];
		size_t got = 0;
		if (a0 != 0 && copyinstr((user_addr_t)a0, pbuf, sizeof(pbuf), &got) == 0) {
			printf("SWEET SCTRACE: %s sc=%d err=%d r0=%#x '%s' a1=%#llx\n",
			    comm, code, err, rval0, pbuf, (unsigned long long)a1);
			return;
		}
	} else if (code == 463 || code == 464 || code == 466 || code == 469) {
		char pbuf[192];
		size_t got = 0;
		if (a1 != 0 && copyinstr((user_addr_t)a1, pbuf, sizeof(pbuf), &got) == 0) {
			printf("SWEET SCTRACE: %s sc=%d err=%d r0=%#x fd=%lld '%s'\n",
			    comm, code, err, rval0, (long long)a0, pbuf);
			return;
		}
	} else if (code == 202 && a0 != 0 && a1 >= 1 && a1 <= 6) {
		int mib[6] = { 0 };
		if (copyin((user_addr_t)a0, mib, (size_t)a1 * sizeof(int)) == 0) {
			printf("SWEET SCTRACE: %s sc=202(sysctl) err=%d mib=[%d,%d,%d,%d] n=%llu\n",
			    comm, err, mib[0], mib[1], mib[2], mib[3], (unsigned long long)a1);
			return;
		}
	}
	printf("SWEET SCTRACE: %s sc=%d err=%d r0=%#x a0=%#llx a1=%#llx\n",
	    comm, code, err, rval0, (unsigned long long)a0, (unsigned long long)a1);
}

static int
sysctl_fstrace SYSCTL_HANDLER_ARGS
{
#pragma unused(arg1, arg2, oidp)
	char name[MAXCOMLEN + 1];
	int changed = 0, error;

	strlcpy(name, sft_name, sizeof(name));
	error = sysctl_io_string(req, name, sizeof(name), 0, &changed);
	if (error == 0 && changed) {
		sft_name[0] = 0;
		strlcpy(sft_name, name, sizeof(sft_name));
		sft_lines = 0;
		printf("SWEET FSTRACE: tracing '%s'\n", sft_name);
	}
	return error;
}
SYSCTL_PROC(_nami_debug, OID_AUTO, fstrace, CTLTYPE_STRING | CTLFLAG_RW | CTLFLAG_LOCKED, NULL, 0, sysctl_fstrace, "A",
    "process whose filesystem lookups and failed opens are logged (empty = off)");
#endif /* SWEET */
