/*
 * SweetFPS.dylib (DSP-02, ported from ios-redfin phone/fps/SweetFPS.m):
 * Rewrites UIKit / app 60 fps CADisplayLink requests onto Pixel 5's 90 Hz display heartbeat on iOS 27.3.
 *
 * Why this exists:
 *   On iPhone12,3 (D421AP) iOS 27.3 userland, CADeviceSupportsAPT is false (non-ProMotion), so VRR is disabled.
 *   When SweetFramebuffer runs the Samsung S6E3HC2 OLED panel at 90 Hz (~89.9 Hz physical TE), explicit 60 fps
 *   CADisplayLink requests (UIKit's com.apple.UIKit.inProcessAnimationManager scroll/spring settle animations
 *   and app display links) quantize via CAFrameRateToFrameInterval onto 90 / n (45 Hz or 30 Hz).
 *
 *   Injected into SpringBoard and foreground @ui apps by kern.sweet_exec_inject (/var/local/lib/SweetFPS.dylib).
 *   Configuration precedence:
 *     1. Environment `SWEET_FPS` (and `SWEET_FPS_TARGET`, `SWEET_FPS_MIN`)
 *     2. `/var/local/sweetfps` ("MODE [TARGET]", when readable outside app sandboxes)
 *     3. Sysctls `kern.sweet_fps` (default 2) and `kern.sweet_fb_hz` (readable inside all app sandboxes)
 *
 *   Modes (`SWEET_FPS` / `kern.sweet_fps` bitmask):
 *     0         disabled (no methods hooked)
 *     bit 0 (1) log CADisplayLink rate requests via NSLog ("SweetFPS: ...")
 *     bit 1 (2) rewrite preferredFramesPerSecond / preferredFrameRateRange in [min, target) -> target
 *               (and adaptive preferredFrameRateRange with max >= 60 and preferred in [20, target) -> target)
 *     bit 2 (4) also append log lines to /var/tmp/sweetfps.log (when writable)
 *     bit 3 (8) rewrite to 0 / CAFrameRateRangeDefault instead of target
 *     bit 4 (16) disable the SpringBoard 1 Hz Clock icon hook (SBHClockApplicationIconImageView)
 */
#import <Foundation/Foundation.h>
#import <QuartzCore/QuartzCore.h>
#import <objc/message.h>
#import <objc/runtime.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/sysctl.h>
#include <unistd.h>

static unsigned sf_mode;
static bool sf_mode_fixed;
static float sf_target = 90.0f;
static float sf_min = 46.0f;
static bool sf_target_fixed;
static FILE *sf_file;
static pthread_mutex_t sf_log_lock = PTHREAD_MUTEX_INITIALIZER;

static int
sf_sysctl_int(const char *name, int fallback)
{
	int v = fallback;
	size_t len = sizeof(v);

	if (sysctlbyname(name, &v, &len, NULL, 0) != 0) {
		return fallback;
	}
	return v;
}

static unsigned
sf_active_mode(void)
{
	if (sf_mode_fixed) {
		return sf_mode;
	}
	int m = sf_sysctl_int("nami.display.fps", -1);
	if (m < 0) {
		m = sf_sysctl_int("kern.sweet_fps", (int)sf_mode);
	}
	return m > 0 ? (unsigned)m : 0;
}

static float
sf_active_target(void)
{
	if (sf_target_fixed) {
		return sf_target;
	}
	int hz = sf_sysctl_int("nami.display.fb_hz", -1);
	if (hz <= 0) {
		hz = sf_sysctl_int("kern.sweet_fb_hz", (int)sf_target);
	}
	return hz > 0 ? (float)hz : sf_target;
}

static void
sf_log(NSString *what)
{
	char th[64] = "";
	pthread_getname_np(pthread_self(), th, sizeof(th));
	const char *q = dispatch_queue_get_label(DISPATCH_CURRENT_QUEUE_LABEL);
	NSString *line = [NSString stringWithFormat:@"SweetFPS: %s[%d] thread '%s' queue '%s'%s: %@",
	    getprogname(), getpid(), th, q ? q : "", pthread_main_np() ? " (main)" : "", what];
	NSLog(@"%@", line);
	if (sf_file != NULL) {
		pthread_mutex_lock(&sf_log_lock);
		fprintf(sf_file, "%s\n", line.UTF8String);
		fflush(sf_file);
		pthread_mutex_unlock(&sf_log_lock);
	}
}

static NSString *
sf_caller(void)
{
	NSArray<NSNumber *> *a = [NSThread callStackReturnAddresses];
	NSMutableString *s = [NSMutableString string];
	for (NSUInteger i = 2; i < a.count && i < 6; i++) {
		[s appendFormat:@" %#llx", a[i].unsignedLongLongValue];
	}
	return s;
}

static NSString *
sf_state(id link)
{
	double hb = 0, mr = 0;
	long mfd = 0, fi = 0, afps = 0;
	SEL s;

	if ([link respondsToSelector:(s = sel_registerName("heartbeatRate"))]) {
		hb = ((double (*)(id, SEL))objc_msgSend)(link, s);
	}
	if ([link respondsToSelector:(s = sel_registerName("maximumRefreshRate"))]) {
		mr = ((double (*)(id, SEL))objc_msgSend)(link, s);
	}
	if ([link respondsToSelector:(s = sel_registerName("minimumFrameDuration"))]) {
		mfd = ((long (*)(id, SEL))objc_msgSend)(link, s);
	}
	if ([link respondsToSelector:(s = sel_registerName("frameInterval"))]) {
		fi = ((long (*)(id, SEL))objc_msgSend)(link, s);
	}
	if ([link respondsToSelector:(s = sel_registerName("actualFramesPerSecond"))]) {
		afps = ((long (*)(id, SEL))objc_msgSend)(link, s);
	}
	return [NSString stringWithFormat:@"[heartbeat %g (%.2f/s) maxRefresh %g (%.2f/s) minFrameDuration %ld frameInterval %ld actualFPS %ld]",
	    hb, hb > 0 ? 1.0 / hb : 0.0, mr, mr > 0 ? 1.0 / mr : 0.0, mfd, fi, afps];
}

static bool
sf_rewrites(unsigned mode, float rate, float target)
{
	if (!(mode & 2)) {
		return false;
	}
	if (!sf_target_fixed && target <= 60.0f) {
		return false;
	}
	return rate >= sf_min && rate < target;
}

static bool
sf_types_match(Method m, const char *expected, bool range_arg)
{
	const char *t = m ? method_getTypeEncoding(m) : NULL;
	char norm[64];
	size_t n = 0;

	if (t == NULL) {
		return false;
	}
	for (; *t != '\0' && n + 1 < sizeof(norm); t++) {
		if ((*t < '0' || *t > '9') && strchr("rnNoORV", *t) == NULL) {
			norm[n++] = *t;
		}
	}
	norm[n] = '\0';
	if (range_arg) {
		/* Allow struct tag variations such as {CAFrameRateRange=fff} or {?=fff}. */
		size_t suf = strlen("=fff}");
		return strncmp(norm, "v@:{", 4) == 0 && n > 4 + suf &&
		    strcmp(norm + n - suf, "=fff}") == 0;
	}
	return strcmp(norm, expected) == 0;
}

static void
sf_hook(void)
{
	Class c = objc_getClass("CADisplayLink");
	if (c == Nil) {
		return;
	}

	SEL s1 = sel_registerName("setPreferredFramesPerSecond:");
	Method m1 = class_getInstanceMethod(c, s1);
	if (m1 != NULL && sf_types_match(m1, "v@:q", false)) {
		void (*orig)(id, SEL, NSInteger) = (void (*)(id, SEL, NSInteger))method_getImplementation(m1);
		IMP n = imp_implementationWithBlock(^(id self, NSInteger fps) {
			unsigned mode = sf_active_mode();
			float target = sf_active_target();
			NSInteger v = fps;
			if (sf_rewrites(mode, (float)fps, target)) {
				v = (mode & 8) ? 0 : (NSInteger)target;
			}
			if (mode & 1) {
				sf_log([NSString stringWithFormat:@"%p setPreferredFramesPerSecond:%ld%@ from%@",
				    self, (long)fps, v != fps ? [NSString stringWithFormat:@" -> %ld", (long)v] : @"", sf_caller()]);
			}
			orig(self, s1, v);
			if (mode & 1) {
				sf_log([NSString stringWithFormat:@"%p after: %@", self, sf_state(self)]);
			}
		});
		(void)method_setImplementation(m1, n);
	} else if (m1 != NULL) {
		NSLog(@"SweetFPS: skipping setPreferredFramesPerSecond: unexpected encoding '%s'", method_getTypeEncoding(m1));
	}

	SEL s2 = sel_registerName("setPreferredFrameRateRange:");
	Method m2 = class_getInstanceMethod(c, s2);
	if (m2 != NULL && sf_types_match(m2, NULL, true)) {
		void (*orig)(id, SEL, CAFrameRateRange) = (void (*)(id, SEL, CAFrameRateRange))method_getImplementation(m2);
		IMP n = imp_implementationWithBlock(^(id self, CAFrameRateRange r) {
			unsigned mode = sf_active_mode();
			float target = sf_active_target();
			CAFrameRateRange v = r;
			float top = r.maximum > 0 ? r.maximum : r.preferred;
			if (sf_rewrites(mode, top, target)) {
				v = (mode & 8) ? CAFrameRateRangeDefault : CAFrameRateRangeMake(r.minimum, target, target);
			} else if ((mode & 2) && (sf_target_fixed || target > 60.0f) &&
			    r.maximum >= 60.0f && r.preferred >= 15.0f && r.preferred < target) {
				/*
				 * GPU-18 / GPU-22: UIKit.inProcessAnimationManager sets {min=20, max=120, preferred=30}
				 * for scroll/spring deceleration, and SBUIPreciseClockTimer sets {15, 120, 15} on Lock/NC.
				 * On non-ProMotion D421AP at 90 Hz, QuartzCore honors preferred=30 (3v, 33.4 ms) or
				 * preferred=15 (6v, 66.8 ms). Intentional low-rate idle timers like
				 * SBHClockApplicationIconImageView ({10, 120, 10}) stay below 15 Hz and remain untouched.
				 */
				v = (mode & 8) ? CAFrameRateRangeDefault : CAFrameRateRangeMake(r.minimum, target, target);
			}
			if (mode & 1) {
				sf_log([NSString stringWithFormat:@"%p setPreferredFrameRateRange:{%g %g %g}%@ from%@",
				    self, r.minimum, r.maximum, r.preferred,
				    CAFrameRateRangeIsEqualToRange(v, r) ? @"" :
				    [NSString stringWithFormat:@" -> {%g %g %g}", v.minimum, v.maximum, v.preferred], sf_caller()]);
			}
			orig(self, s2, v);
			if (mode & 1) {
				sf_log([NSString stringWithFormat:@"%p after: %@", self, sf_state(self)]);
			}
		});
		(void)method_setImplementation(m2, n);
	} else if (m2 != NULL) {
		NSLog(@"SweetFPS: skipping setPreferredFrameRateRange: unexpected encoding '%s'", method_getTypeEncoding(m2));
	}

	SEL s3 = sel_registerName("setFrameInterval:");
	Method m3 = class_getInstanceMethod(c, s3);
	if (m3 != NULL && sf_types_match(m3, "v@:q", false)) {
		void (*orig)(id, SEL, NSInteger) = (void (*)(id, SEL, NSInteger))method_getImplementation(m3);
		IMP n = imp_implementationWithBlock(^(id self, NSInteger k) {
			if (sf_active_mode() & 1) {
				sf_log([NSString stringWithFormat:@"%p setFrameInterval:%ld from%@", self, (long)k, sf_caller()]);
			}
			orig(self, s3, k);
		});
		(void)method_setImplementation(m3, n);
	} else if (m3 != NULL) {
		NSLog(@"SweetFPS: skipping setFrameInterval: unexpected encoding '%s'", method_getTypeEncoding(m3));
	}

	SEL s4 = sel_registerName("addToRunLoop:forMode:");
	Method m4 = class_getInstanceMethod(c, s4);
	if (m4 != NULL && sf_types_match(m4, "v@:@@", false)) {
		void (*orig)(id, SEL, NSRunLoop *, NSRunLoopMode) =
		    (void (*)(id, SEL, NSRunLoop *, NSRunLoopMode))method_getImplementation(m4);
		IMP n = imp_implementationWithBlock(^(CADisplayLink *self, NSRunLoop *rl, NSRunLoopMode mode) {
			unsigned active = sf_active_mode();
			if (active & 1) {
				CAFrameRateRange r = self.preferredFrameRateRange;
				sf_log([NSString stringWithFormat:@"%p addToRunLoop mode %@ fps %ld range {%g %g %g} from%@",
				    self, mode, (long)self.preferredFramesPerSecond, r.minimum, r.maximum, r.preferred, sf_caller()]);
			}
			orig(self, s4, rl, mode);
			if (active & 1) {
				sf_log([NSString stringWithFormat:@"%p added: %@", self, sf_state(self)]);
				__weak CADisplayLink *weak = self;
				dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 2 * NSEC_PER_SEC),
				    dispatch_get_global_queue(QOS_CLASS_DEFAULT, 0), ^{
					CADisplayLink *l = weak;
					if (l != nil && (sf_active_mode() & 1)) {
						sf_log([NSString stringWithFormat:@"%p 2 s later: paused %d %@", l, l.paused, sf_state(l)]);
					}
				});
			}
		});
		(void)method_setImplementation(m4, n);
	} else if (m4 != NULL) {
		NSLog(@"SweetFPS: skipping addToRunLoop:forMode: unexpected encoding '%s'", method_getTypeEncoding(m4));
	}
}

static void
sf_hook_clock_1hz(void)
{
	const char *prog = getprogname();
	if (prog == NULL || strcmp(prog, "SpringBoard") != 0) {
		return;
	}
	const char *ce = getenv("SWEET_FPS_CLOCK");
	if (ce != NULL && atoi(ce) == 0) {
		return;
	}
	Class c = objc_getClass("SBHClockApplicationIconImageView");
	if (c == Nil) {
		return;
	}
	SEL sRdl = sel_registerName("_resetDisplayLink");
	SEL sRtt = sel_registerName("_resetTickTimer");
	SEL sDl = sel_registerName("displayLink");
	SEL sSetDl = sel_registerName("setDisplayLink:");
	Method m = class_getInstanceMethod(c, sRdl);
	Method mtt = class_getInstanceMethod(c, sRtt);
	if (m == NULL || mtt == NULL || !sf_types_match(m, "v@:", false) || !sf_types_match(mtt, "v@:", false)) {
		NSLog(@"SweetFPS: skipping SBHClockApplicationIconImageView._resetDisplayLink (missing or unexpected encoding)");
		return;
	}
	void (*orig)(id, SEL) = (void (*)(id, SEL))method_getImplementation(m);
	IMP n = imp_implementationWithBlock(^(id self) {
		if (sf_active_mode() & 16) {
			orig(self, sRdl);
			return;
		}
		if ([self respondsToSelector:sDl] && [self respondsToSelector:sSetDl]) {
			CADisplayLink *dl = ((id (*)(id, SEL))objc_msgSend)(self, sDl);
			if (dl != nil) {
				[dl invalidate];
				((void (*)(id, SEL, id))objc_msgSend)(self, sSetDl, nil);
			}
		}
		((void (*)(id, SEL))objc_msgSend)(self, sRtt);
	});
	(void)method_setImplementation(m, n);
	int fd = open("/dev/console", O_WRONLY | O_NOCTTY);
	if (fd >= 0) {
		dprintf(fd, "sweet: fps SpringBoard[%d]: Clock icon 1 Hz hook active (SBHClockApplicationIconImageView._resetDisplayLink)\n", getpid());
		close(fd);
	}
}

__attribute__((constructor)) static void
sf_init(void)
{
	const char *e = getenv("SWEET_FPS");
	char buf[64] = "";

	/* Children spawned by SpringBoard or UI apps must not inherit DYLD_INSERT_LIBRARIES. */
	unsetenv("DYLD_INSERT_LIBRARIES");

	if (e == NULL) {
		FILE *f = fopen("/var/local/sweetfps", "r");
		if (f != NULL) {
			if (fgets(buf, sizeof(buf), f) != NULL) {
				e = buf;
			}
			fclose(f);
		}
	}
	if (e != NULL) {
		char *end = NULL;
		sf_mode = (unsigned)strtoul(e, &end, 0);
		sf_mode_fixed = true;
		if (end != NULL && *end == ' ') {
			float t = (float)strtod(end + 1, NULL);
			if (t > 0.0f) {
				sf_target = t;
				sf_target_fixed = true;
			}
		}
	} else {
		int m = sf_sysctl_int("kern.sweet_fps", 0);
		sf_mode = m > 0 ? (unsigned)m : 0;
	}

	if ((e = getenv("SWEET_FPS_TARGET")) != NULL) {
		float t = (float)atof(e);
		if (t > 0.0f) {
			sf_target = t;
			sf_target_fixed = true;
		}
	} else if (!sf_target_fixed) {
		int hz = sf_sysctl_int("kern.sweet_fb_hz", 90);
		if (hz > 0) {
			sf_target = (float)hz;
		}
	}
	if ((e = getenv("SWEET_FPS_MIN")) != NULL) {
		float mn = (float)atof(e);
		if (mn > 0.0f) {
			sf_min = mn;
		}
	}

	if (sf_mode == 0) {
		return;
	}
	if (sf_mode & 4) {
		sf_file = fopen("/var/tmp/sweetfps.log", "a");
	}
	sf_hook();
	sf_hook_clock_1hz();

	const char *prog = getprogname();
	if (prog != NULL && strcmp(prog, "SpringBoard") == 0) {
		int fd = open("/dev/console", O_WRONLY | O_NOCTTY);
		if (fd >= 0) {
			dprintf(fd, "sweet: fps %s[%d]: CADisplayLink hooked (mode %#x, target %.0f Hz, min %.0f)\n",
			    prog, getpid(), sf_mode, sf_active_target(), sf_min);
			close(fd);
		}
	}
	if (sf_mode & 1) {
		sf_log([NSString stringWithFormat:@"on, mode %#x target %g min %g", sf_mode, sf_active_target(), sf_min]);
	}
}
