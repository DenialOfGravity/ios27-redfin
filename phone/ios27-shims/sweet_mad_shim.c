/*
 * sweet_mad_shim.c — mobileactivationd `-[DeviceType should_hactivate]` bring-up shim for iOS 27.3.
 *
 * Adapted from HakiOS `components/apple-id/src/inject_mad.c` (OOSEX GANG,
 * https://github.com/oosexgang/hakios-xnu-kernel), licensed under APSL-2.0.
 *
 * Why this exists:
 *   iOS 27's mobileactivationd queries obfuscated MobileGestalt keys for Secure Enclave fusing
 *   status. Hooking -[DeviceType should_hactivate] -> YES causes mobileactivationd's native
 *   `dealwith_activation` path to short-circuit cleanly to "Activated" without needing SEP fuses.
 *
 *   IMPORTANT: This shim hooks -[DeviceType should_hactivate] ONLY. It intentionally does NOT hook
 *   -[MobileActivationDaemon getActivationStateWithCompletionBlock:] (`new_get_state`), because
 *   iOS 27 returns an NSDictionary state object there and forcing an NSString breaks callers /
 *   crashes mobileactivationd.
 *
 * Build-independent: uses pure ObjC runtime lookup + type-encoding checks; zero hardcoded offsets.
 */

#include <fcntl.h>
#include <objc/runtime.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void
say(const char *fmt, ...)
{
	char line[256];
	va_list ap;
	int n;
	int fd;

	va_start(ap, fmt);
	n = vsnprintf(line, sizeof(line), fmt, ap);
	va_end(ap);
	if (n <= 0) {
		return;
	}
	if (n >= (int)sizeof(line)) {
		n = (int)sizeof(line) - 1;
	}
	fd = open("/dev/console", O_WRONLY | O_NOCTTY);
	if (fd >= 0) {
		(void)write(fd, line, (size_t)n);
		close(fd);
		return;
	}
	(void)write(2, line, (size_t)n);
}

static bool
types_of(Method m, char *out, size_t size)
{
	const char *t = m ? method_getTypeEncoding(m) : NULL;
	size_t n = 0;

	if (t == NULL) {
		return false;
	}
	for (; *t != '\0' && n + 1 < size; t++) {
		if (*t < '0' || *t > '9') {
			out[n++] = *t;
		}
	}
	out[n] = '\0';
	return true;
}

static signed char
hooked_should_hactivate(id self, SEL _cmd)
{
	(void)self;
	(void)_cmd;
	return 1;
}

__attribute__((constructor))
static void
sweet_mad_init(void)
{
	const char *name = getprogname();
	Class device_type;
	Method m;
	char types[32] = "?";

	if (name == NULL || strcmp(name, "mobileactivationd") != 0) {
		return;
	}

	device_type = objc_getClass("DeviceType");
	m = device_type != Nil ? class_getInstanceMethod(device_type, sel_registerName("should_hactivate")) : NULL;
	if (m == NULL) {
		say("sweet: mad: -[DeviceType should_hactivate] not found (class %s)\n",
		    device_type != Nil ? "present" : "missing");
		return;
	}
	if (!types_of(m, types, sizeof(types)) ||
	    (strcmp(types, "B@:") != 0 && strcmp(types, "c@:") != 0)) {
		say("sweet: mad: -[DeviceType should_hactivate] unexpected encoding %s; left unchanged\n", types);
		return;
	}

	(void)method_setImplementation(m, (IMP)hooked_should_hactivate);
	say("sweet: mad: -[DeviceType should_hactivate] hooked -> YES (%s)\n", types);
}
