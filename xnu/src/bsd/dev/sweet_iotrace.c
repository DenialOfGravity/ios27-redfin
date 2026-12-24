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
SYSCTL_PROC(_kern, OID_AUTO, sweet_iotrace, CTLTYPE_STRING | CTLFLAG_RW | CTLFLAG_LOCKED, NULL, 0, sysctl_iotrace, "A",
    "process whose IOKit lookups, opens and calls are logged (empty = off)");
#endif /* SWEET */
