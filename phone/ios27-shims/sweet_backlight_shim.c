/*
 * sweet_backlight_shim.c — SpringBoard display-mode completion & idle-timer bring-up shim for iOS 27.3.
 *
 * Adapted from HakiOS `components/brightness/inject_backlight.c` (OOSEX GANG,
 * https://github.com/oosexgang/hakios-xnu-kernel), licensed under APSL-2.0.
 *
 * Why this exists:
 *   BacklightServicesHost calls -[BLSHOSDisplayInterface
 *   transitionToDisplayMode:withDuration:didChangeAlwaysOnBrightnessCurve:] and waits for
 *   -[BLSHOSDisplayInterface didCompleteTransitionToDisplayMode:withError:] from CoreBrightness /
 *   a panel driver. Without a CoreBrightness panel driver answering back, Darwin 27's
 *   "BLS CB_DM watchdog" aborts SpringBoard repeatedly and the display stays black.
 *
 *   This shim completes each display-mode transition on SpringBoard's main queue once its ramp
 *   duration elapses (completing superseded transitions in request order), extends
 *   -[SBBacklightIdleTimer _effectiveTimeoutForBaseTimeout:] by 24h during bring-up (opt-out via
 *   boot-arg `sb_idle_normal=1`), and optionally forwards power states to `hw.backlight.power`
 *   when present.
 *
 * Build-independent: uses pure ObjC runtime lookup + type-encoding checks; zero hardcoded offsets.
 */

#include <CoreFoundation/CoreFoundation.h>
#include <dispatch/dispatch.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <objc/message.h>
#include <objc/runtime.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/sysctl.h>
#include <unistd.h>

typedef void (*transition_fn)(id, SEL, long long, double, id);
typedef void (*complete_fn)(id, SEL, long long, id);
typedef double (*timeout_fn)(id, SEL, double);
typedef CFStringRef (*mode_name_fn)(long long);

static transition_fn original_transition;
static mode_name_fn mode_name;
static timeout_fn original_timeout;
static SEL complete_sel;
static bool trace;
static bool mode_is_32;

static volatile long transitions;
static struct {
	id interface;
	long long mode;
	long number;
} pending;
static long begun;

static void
say(const char *text)
{
	int fd = open("/dev/console", O_WRONLY | O_NOCTTY);

	if (fd >= 0) {
		(void)write(fd, text, strlen(text));
		close(fd);
		return;
	}
	(void)write(2, text, strlen(text));
}

static bool
boot_arg_given(const char *word)
{
	char args[1024] = "";
	size_t size = sizeof(args) - 1;
	size_t n = strlen(word);

	if (sysctlbyname("kern.bootargs", args, &size, NULL, 0) != 0) {
		return false;
	}
	args[size] = '\0';
	for (const char *p = args; (p = strstr(p, word)) != NULL; p += n) {
		if ((p == args || p[-1] == ' ') && (p[n] == ' ' || p[n] == '\0')) {
			return true;
		}
	}
	return false;
}

/* Strip numeric frame/arg offsets from an ObjC type encoding ("v40@0:8q16d24@?32" -> "v@:qd@?"). */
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

static bool
is_integer_type(char c)
{
	return c == 'q' || c == 'Q' || c == 'i' || c == 'I';
}

/* Optional kernel backlight sysctl: 0 dark, 1 lit, 2 dimmed (harmless ENOENT if absent). */
static void
set_power(int power)
{
	(void)sysctlbyname("hw.backlight.power", NULL, NULL, &power, sizeof(power));
}

static int
power_for(long long mode)
{
	char name[64] = "";
	CFStringRef text = mode_name ? mode_name(mode) : NULL;
	int power = -1;

	if (text != NULL && CFGetTypeID(text) == CFStringGetTypeID()) {
		if (CFStringGetCString(text, name, sizeof(name), kCFStringEncodingUTF8)) {
			power = strstr(name, "Off") != NULL ? 0 :
			        strstr(name, "Dim") != NULL ? 2 : 1;
		}
	}
	if (trace) {
		char line[160];
		snprintf(line, sizeof(line),
		    "sweet: backlight: mode %lld (%s) -> panel %s\n",
		    mode, name[0] ? name : "?",
		    power == 0 ? "dark" : power == 2 ? "dimmed" : power == 1 ? "lit" : "unchanged");
		say(line);
	}
	return power;
}

static void
complete_one(id interface, long long mode)
{
	((complete_fn)objc_msgSend)(interface, complete_sel, mode, nil);
	CFRelease((CFTypeRef)interface);
}

static void
complete_pending(void)
{
	id interface = pending.interface;
	long long mode = pending.mode;

	if (pending.number == 0) {
		return;
	}
	pending.number = 0;
	pending.interface = nil;
	complete_one(interface, mode);
}

static void
hooked_transition(id self, SEL selector, long long mode, double duration, id curve_changed)
{
	int power;
	long mine;
	double clamped_dur = duration < 0.0 ? 0.0 : duration;

	if (mode_is_32) {
		mode = (int)mode;
	}
	power = power_for(mode);
	mine = __atomic_add_fetch(&transitions, 1, __ATOMIC_SEQ_CST);
	if (power > 0) {
		set_power(power);
	}
	original_transition(self, selector, mode, duration, curve_changed);
	CFRetain((CFTypeRef)self);

	dispatch_async(dispatch_get_main_queue(), ^{
		if (mine < begun) {
			complete_one(self, mode);
			return;
		}
		begun = mine;
		complete_pending();
		pending.interface = self;
		pending.mode = mode;
		pending.number = mine;
	});

	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(clamped_dur * 1e9)),
	    dispatch_get_main_queue(), ^{
		if (pending.number != mine) {
			return;
		}
		if (power == 0 && __atomic_load_n(&transitions, __ATOMIC_SEQ_CST) == mine) {
			set_power(0);
		}
		complete_pending();
	});
}

static void
mode_name_init(void)
{
	static const char *const names[] = {
		"NSStringFromBLSBacklightDisplayMode",
		"NSStringFromBLSDisplayMode",
		"NSStringFromBLSHDisplayMode",
		"BLSBacklightDisplayModeDescription",
	};
	char line[160];

	trace = boot_arg_given("bl_trace=1");
	for (unsigned i = 0; i < sizeof(names) / sizeof(names[0]) && mode_name == NULL; i++) {
		mode_name = (mode_name_fn)dlsym(RTLD_DEFAULT, names[i]);
		if (mode_name != NULL) {
			snprintf(line, sizeof(line),
			    "sweet: backlight: mode names resolved via %s\n", names[i]);
			say(line);
		}
	}
}

static double
hooked_timeout(id self, SEL selector, double base)
{
	double t = original_timeout(self, selector, base);
	return t > 0.0 ? t + 24.0 * 60.0 * 60.0 : t;
}

static void
idle_timer_init(void)
{
	Class timer;
	Method m;
	char types[32] = "?";
	char line[160];

	if (boot_arg_given("sb_idle_normal=1")) {
		say("sweet: backlight: sb_idle_normal=1 set; idle timer left unchanged\n");
		return;
	}
	timer = objc_getClass("SBBacklightIdleTimer");
	m = timer ? class_getInstanceMethod(timer, sel_registerName("_effectiveTimeoutForBaseTimeout:")) : NULL;
	if (m == NULL || !types_of(m, types, sizeof(types)) || strcmp(types, "d@:d") != 0) {
		snprintf(line, sizeof(line),
		    "sweet: backlight: -[SBBacklightIdleTimer _effectiveTimeoutForBaseTimeout:] unavailable (%s)\n",
		    types);
		say(line);
		return;
	}
	original_timeout = (timeout_fn)method_getImplementation(m);
	method_setImplementation(m, (IMP)hooked_timeout);
	say("sweet: backlight: SBBacklightIdleTimer extended by +24h for bring-up\n");
}

__attribute__((constructor))
static void
sweet_backlight_init(void)
{
	Class iface = objc_getClass("BLSHOSDisplayInterface");
	SEL transition_sel = sel_registerName("transitionToDisplayMode:withDuration:didChangeAlwaysOnBrightnessCurve:");
	Method m = iface ? class_getInstanceMethod(iface, transition_sel) : NULL;
	Method done;
	char types[32] = "?";
	char done_types[32] = "?";
	char line[256];

	idle_timer_init();
	mode_name_init();

	complete_sel = sel_registerName("didCompleteTransitionToDisplayMode:withError:");
	done = iface ? class_getInstanceMethod(iface, complete_sel) : NULL;
	if (m == NULL || done == NULL) {
		say("sweet: backlight: BLSHOSDisplayInterface methods not present; left unchanged\n");
		return;
	}
	if (!types_of(m, types, sizeof(types)) || !types_of(done, done_types, sizeof(done_types)) ||
	    strncmp(types, "v@:", 3) != 0 || !is_integer_type(types[3]) || strcmp(types + 4, "d@?") != 0 ||
	    strlen(done_types) != 5 || strncmp(done_types, "v@:", 3) != 0 ||
	    !is_integer_type(done_types[3]) || done_types[4] != '@') {
		snprintf(line, sizeof(line),
		    "sweet: backlight: unexpected signatures (%s / %s); left unchanged\n",
		    types, done_types);
		say(line);
		return;
	}
	mode_is_32 = (types[3] == 'i' || types[3] == 'I');
	original_transition = (transition_fn)method_getImplementation(m);
	method_setImplementation(m, (IMP)hooked_transition);
	snprintf(line, sizeof(line),
	    "sweet: backlight: BLSHOSDisplayInterface transitions hooked (%s)\n", types);
	say(line);
}
