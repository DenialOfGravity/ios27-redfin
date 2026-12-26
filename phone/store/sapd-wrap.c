/*
 * sapd-wrap.c — Lightweight root wrapper for /var/local/sapd/sapd-ios.real (iOS 27.3 USR-13).
 *
 * Adapted from ios-redfin phone/store/sapd/sapd-wrap.c:
 *   1. Raises active/inactive jetsam memory limit to 256 MB (iOS launchd defaults
 *      unlabeled daemons to 6 MB InactiveHard, which kills Unicorn CoreFP emulation
 *      during startup).
 *   2. Ensures SAPD_HOME and 6-byte SAP_HARDWARE_ID_HEX (matching sweet_mescal_shim's
 *      DEFAULT_GUID "021122334455" for MZAuth auth/v1/native) are set before execv.
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

extern int memorystatus_control(uint32_t command, int32_t pid, uint32_t flags, void *buffer, size_t buffersize);
#define MEMORYSTATUS_CMD_SET_MEMLIMIT_PROPERTIES 7
#define MEMORYSTATUS_MEMLIMIT_ATTR_FATAL         0x1

typedef struct {
	int32_t  memlimit_active;
	uint32_t memlimit_active_attr;
	int32_t  memlimit_inactive;
	uint32_t memlimit_inactive_attr;
} sweet_memlimit_props_t;

#define SAPD_MEMLIMIT_MB     256
#define SAPD_REAL_BIN        "/var/local/sapd/sapd-ios.real"
#define SAPD_DEFAULT_HOME    "/var/local/sapd/sapd-home"
#define SAPD_DEFAULT_HWID    "021122334455"

int
main(int argc, char **argv)
{
	(void)argc;
	sweet_memlimit_props_t p = {
		SAPD_MEMLIMIT_MB, MEMORYSTATUS_MEMLIMIT_ATTR_FATAL,
		SAPD_MEMLIMIT_MB, MEMORYSTATUS_MEMLIMIT_ATTR_FATAL,
	};
	(void)memorystatus_control(MEMORYSTATUS_CMD_SET_MEMLIMIT_PROPERTIES, getpid(), 0, &p, sizeof(p));

	if (getenv("SAPD_HOME") == NULL) {
		setenv("SAPD_HOME", SAPD_DEFAULT_HOME, 1);
	}
	if (getenv("SAP_HARDWARE_ID_HEX") == NULL) {
		setenv("SAP_HARDWARE_ID_HEX", SAPD_DEFAULT_HWID, 1);
	}
	if (access(SAPD_REAL_BIN, X_OK) != 0) {
		_exit(0);
	}
	execv(SAPD_REAL_BIN, argv);
	_exit(127);
}
