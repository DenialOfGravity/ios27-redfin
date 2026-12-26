/*
 * SweetHaptics.dylib: UIKit haptic feedback and the system vibrate sound on redfin's
 * DRV2624 motor. The kernel (xnu 0912) inserts it into SpringBoard and apps when booted
 * with sweetui=1 and the file is at /var/local/lib/SweetHaptics.dylib; each pulse is one
 * sysctl write (kern.sweet_haptic = ms | strength << 16) that only queues it for the
 * driver's thread, so callers never wait on the motor.
 *
 * Covered: UIImpactFeedbackGenerator (impactOccurred, ...WithIntensity:),
 * UISelectionFeedbackGenerator (selectionChanged), UINotificationFeedbackGenerator
 * (notificationOccurred:), and AudioServicesPlaySystemSound/AlertSound (and the
 * WithCompletion forms) for kSystemSoundID_Vibrate (4095) and the peek/pop/nope haptics
 * (1519-1521). The original UIKit/AudioToolbox code still runs afterwards.
 *
 * SWEET_HAPTICS=0 in a process's environment turns it off there; SWEET_HAPTICS_LOG=1 logs
 * each pulse to the console (oslog).
 *
 * The flashlight (SYS-03, SpringBoard only): Control Centre's and the Lock Screen's torch go through
 * AVFlashlight (AVFCapture), whose server is the iOS capture stack's FigFlashlight -- not ported
 * (no camera device on iOS 27 yet). AVFlashlight is answered here instead: +hasFlashlight,
 * available, not overheated, and the level written to the PM8150L flash LED driver
 * (kern.sweet_torch, 0..1000; CTLFLAG_ANYBODY), with KVO for flashlightLevel so the UI follows.
 * While lit the level is written again every ST_REARM_S, below the kernel's on-time limit
 * (sweettorch_secs, 120 s); a light the kernel put out (heat, a fault) is reported as off.
 */
#import <Foundation/Foundation.h>
#import <UIKit/UIKit.h>
#import <AudioToolbox/AudioToolbox.h>
#import <objc/runtime.h>
#import <objc/message.h>
#include <sys/sysctl.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <dlfcn.h>

static int sh_ok;               /* 1: the sysctl exists */
static int sh_log;

static void
sh_pulse(unsigned ms, unsigned strength)
{
	if (!sh_ok) {
		return;
	}
	int v = (int)((ms & 0xffffu) | ((strength & 0xffu) << 16));
	if (sysctlbyname("nami.audio.haptic", NULL, NULL, &v, sizeof(v)) != 0)
		(void)sysctlbyname("kern.sweet_haptic", NULL, NULL, &v, sizeof(v));
	if (sh_log) {
		NSLog(@"SweetHaptics: %u ms strength %u", ms, strength);
	}
}

/* Replace cls's instance method sel with block(self, args...) that runs pre() then the original. */
#define SH_HOOK0(cls, selname, ms, st) do {                                                     \
	SEL s_ = sel_registerName(selname);                                                     \
	Method m_ = class_getInstanceMethod(cls, s_);                                           \
	if (m_) {                                                                               \
		void (*orig_)(id, SEL) = (void (*)(id, SEL))method_getImplementation(m_);       \
		IMP n_ = imp_implementationWithBlock(^(id self_) {                              \
			sh_pulse(ms, st);                                                       \
			orig_(self_, s_);                                                       \
		});                                                                             \
		(void)method_setImplementation(m_, n_);                                         \
	}                                                                                       \
} while (0)

static void
sh_hook_uikit(void)
{
	Class impact = objc_getClass("UIImpactFeedbackGenerator");
	Class selection = objc_getClass("UISelectionFeedbackGenerator");
	Class notification = objc_getClass("UINotificationFeedbackGenerator");
	if (impact) {
		/* style: 0 light, 1 medium, 2 heavy, 3 soft, 4 rigid */
		SEL s = @selector(impactOccurred);
		Method m = class_getInstanceMethod(impact, s);
		if (m) {
			void (*orig)(id, SEL) = (void (*)(id, SEL))method_getImplementation(m);
			IMP n = imp_implementationWithBlock(^(id self) {
				NSInteger style = 1;
				@try {
					id v = [self valueForKey:@"_style"];
					if ([v respondsToSelector:@selector(integerValue)]) {
						style = [v integerValue];
					}
				} @catch (__unused id e) {
				}
				static const unsigned ms[5] = {12, 18, 26, 16, 10}, st[5] = {80, 110, 127, 70, 127};
				unsigned i = style >= 0 && style < 5 ? (unsigned)style : 1;
				sh_pulse(ms[i], st[i]);
				orig(self, s);
			});
			(void)method_setImplementation(m, n);
		}
		SEL si = @selector(impactOccurredWithIntensity:);
		Method mi = class_getInstanceMethod(impact, si);
		if (mi) {
			void (*origi)(id, SEL, CGFloat) = (void (*)(id, SEL, CGFloat))method_getImplementation(mi);
			IMP n = imp_implementationWithBlock(^(id self, CGFloat intensity) {
				CGFloat k = intensity < 0 ? 0 : intensity > 1 ? 1 : intensity;
				sh_pulse(10 + (unsigned)(14 * k), 50 + (unsigned)(77 * k));
				origi(self, si, intensity);
			});
			(void)method_setImplementation(mi, n);
		}
	}
	if (selection) {
		SH_HOOK0(selection, "selectionChanged", 8, 70);
	}
	if (notification) {
		SEL s = @selector(notificationOccurred:);
		Method m = class_getInstanceMethod(notification, s);
		if (m) {
			void (*orig)(id, SEL, NSInteger) = (void (*)(id, SEL, NSInteger))method_getImplementation(m);
			IMP n = imp_implementationWithBlock(^(id self, NSInteger type) {
				/* 0 success, 1 warning, 2 error */
				sh_pulse(type == 2 ? 60 : type == 1 ? 45 : 30, 127);
				orig(self, s, type);
			});
			(void)method_setImplementation(m, n);
		}
	}
}

/* ---- AudioToolbox, by dyld interposing ---- */
static bool
sh_sound(SystemSoundID id)
{
	switch (id) {
	case kSystemSoundID_Vibrate:
		sh_pulse(400, 127);
		return true;
	case 1519:              /* peek */
		sh_pulse(12, 90);
		return true;
	case 1520:              /* pop */
		sh_pulse(22, 127);
		return true;
	case 1521:              /* nope */
		sh_pulse(40, 110);
		return true;
	}
	return false;
}

static void
sh_PlaySystemSound(SystemSoundID id)
{
	(void)sh_sound(id);
	AudioServicesPlaySystemSound(id);
}

static void
sh_PlayAlertSound(SystemSoundID id)
{
	(void)sh_sound(id);
	AudioServicesPlayAlertSound(id);
}

static void
sh_PlaySystemSoundWithCompletion(SystemSoundID id, void (^done)(void))
{
	(void)sh_sound(id);
	AudioServicesPlaySystemSoundWithCompletion(id, done);
}

static void
sh_PlayAlertSoundWithCompletion(SystemSoundID id, void (^done)(void))
{
	(void)sh_sound(id);
	AudioServicesPlayAlertSoundWithCompletion(id, done);
}

__attribute__((used)) static const struct {
	const void *replacement;
	const void *replacee;
} sh_interpose[] __attribute__((section("__DATA,__interpose"))) = {
	{ (const void *)sh_PlaySystemSound, (const void *)AudioServicesPlaySystemSound },
	{ (const void *)sh_PlayAlertSound, (const void *)AudioServicesPlayAlertSound },
	{ (const void *)sh_PlaySystemSoundWithCompletion, (const void *)AudioServicesPlaySystemSoundWithCompletion },
	{ (const void *)sh_PlayAlertSoundWithCompletion, (const void *)AudioServicesPlayAlertSoundWithCompletion },
};


/* ---- flashlight (SpringBoard) ---- */
#define ST_REARM_S 100
static _Atomic float st_level;          /* latest committed level, 0..1 (readable on any thread) */
static float st_kvo_level;              /* main queue only: last KVO-notified level */
static _Atomic uint64_t st_gen;         /* drops stale async state updates */
static dispatch_source_t st_timer;      /* main queue only */
static __weak id st_last;               /* main queue only: AVFlashlight for KVO on a kernel-off */

static int
st_read(void)
{
	int v = 0;
	size_t len = sizeof(v);
	return (sysctlbyname("nami.cam.torch", &v, &len, NULL, 0) == 0 ||
	        sysctlbyname("kern.sweet_torch", &v, &len, NULL, 0) == 0) ? v : -1;
}

static int
st_write(float level)
{
	int v = (int)(level * 1000.0f + 0.5f);
	if (v < 0) {
		v = 0;
	} else if (v > 1000) {
		v = 1000;
	}
	int rc = sysctlbyname("nami.cam.torch", NULL, NULL, &v, sizeof(v));
	if (rc != 0) rc = sysctlbyname("kern.sweet_torch", NULL, NULL, &v, sizeof(v));
	return rc;
}

static void
st_set_level(id fl, float level)
{
	if (level == st_kvo_level) {
		atomic_store(&st_level, level);
		return;
	}
	[fl willChangeValueForKey:@"flashlightLevel"];
	atomic_store(&st_level, level);
	st_kvo_level = level;
	[fl didChangeValueForKey:@"flashlightLevel"];
}

static void
st_arm(bool lit)
{
	if (!lit) {
		if (st_timer) {
			dispatch_source_cancel(st_timer);
			st_timer = nil;
		}
		return;
	}
	if (st_timer) {
		return;
	}
	st_timer = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0, dispatch_get_main_queue());
	dispatch_source_set_timer(st_timer, dispatch_time(DISPATCH_TIME_NOW, ST_REARM_S * NSEC_PER_SEC),
	    ST_REARM_S * NSEC_PER_SEC, NSEC_PER_SEC);
	dispatch_source_set_event_handler(st_timer, ^{
		float cur = atomic_load(&st_level);
		if (cur <= 0.0f) {
			st_arm(false);
			return;
		}
		if (st_read() <= 0) {   /* the kernel put it out (heat, fault): say so */
			NSLog(@"SweetTorch: the kernel turned the light off; reporting off");
			id fl = st_last;
			if (fl) {
				st_set_level(fl, 0.0f);
			} else {
				atomic_store(&st_level, 0.0f);
				st_kvo_level = 0.0f;
			}
			st_arm(false);
			return;
		}
		(void)st_write(cur);
	});
	dispatch_resume(st_timer);
}

static BOOL
st_apply(id fl, float level, NSError **err)
{
	if (level < 0.0f || level > 1.0f || level != level) {
		if (err) {
			*err = [NSError errorWithDomain:NSOSStatusErrorDomain code:-50 userInfo:nil];
		}
		return NO;
	}
	if (st_write(level) != 0) {
		NSLog(@"SweetTorch: kern.sweet_torch write %.3f failed: %s", level, strerror(errno));
		if (err) {
			*err = [NSError errorWithDomain:NSPOSIXErrorDomain code:errno userInfo:nil];
		}
		return NO;
	}
	uint64_t gen = atomic_fetch_add(&st_gen, 1) + 1;
	if (pthread_main_np()) {
		st_last = fl;
		st_set_level(fl, level);
		st_arm(level > 0.0f);
	} else {
		/* Publish immediately so off-main readers of flashlightLevel never see a stale value. */
		atomic_store(&st_level, level);
		dispatch_async(dispatch_get_main_queue(), ^{
			if (atomic_load(&st_gen) != gen) {
				return;
			}
			st_last = fl;
			st_set_level(fl, level);
			st_arm(level > 0.0f);
		});
	}
	NSLog(@"SweetTorch: level %.3f", level);
	return YES;
}

static void
st_replace(Class cls, const char *selname, id block)
{
	Method m = class_getInstanceMethod(cls, sel_registerName(selname));
	if (m) {
		method_setImplementation(m, imp_implementationWithBlock(block));
	} else {
		NSLog(@"SweetTorch: no -[%s %s]", class_getName(cls), selname);
	}
}

/*
 * -[AVFlashlight init] releases itself and returns nil without a FigFlashlight server (AVFlashlight.m:115,
 * "_internal->flashlight"), which leaves SBUIFlashlightController (Control Centre, the Lock Screen) without
 * one. Then a stand-in is made: a zeroed AVFlashlight with an empty AVFlashlightInternal, marked so that
 * its dealloc skips AVFlashlight's (FigFlashlight teardown) and goes straight to NSObject's.
 */
static char st_standin_key;
static Class st_fl_class, st_internal_class;
static Ivar st_internal_ivar;
static void *(*st_orig_init)(void *, SEL);     /* void *: -init consumes self and returns +1, outside ARC */

static void *
st_init_imp(void *self_, SEL cmd)
{
	void *r = st_orig_init(self_, cmd);
	if (r) {
		return r;
	}
	id o = class_createInstance(st_fl_class, 0);
	object_setIvarWithStrongDefault(o, st_internal_ivar, [[st_internal_class alloc] init]);
	objc_setAssociatedObject(o, &st_standin_key, @YES, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
	NSLog(@"SweetTorch: AVFlashlight init failed (no FigFlashlight server): stand-in %p", (__bridge void *)o);
	return (__bridge_retained void *)o;
}

static void
st_hook_init(Class fl)
{
	Class internal = objc_getClass("AVFlashlightInternal");
	Ivar iv = class_getInstanceVariable(fl, "_internal");
	Method mi = class_getInstanceMethod(fl, sel_registerName("init"));
	Method md = class_getInstanceMethod(fl, sel_registerName("dealloc"));
	if (!internal || !iv || !mi || !md) {
		NSLog(@"SweetTorch: no AVFlashlightInternal/_internal/init/dealloc: init not hooked");
		return;
	}
	st_fl_class = fl;
	st_internal_class = internal;
	st_internal_ivar = iv;
	SEL sd = sel_registerName("dealloc");
	void (*orig_dealloc)(__unsafe_unretained id, SEL) =
	    (void (*)(__unsafe_unretained id, SEL))method_getImplementation(md);
	st_orig_init = (void *(*)(void *, SEL))method_getImplementation(mi);
	(void)method_setImplementation(mi, (IMP)st_init_imp);
	(void)method_setImplementation(md,
	    imp_implementationWithBlock(^(__unsafe_unretained id self_) {
		if (!objc_getAssociatedObject(self_, &st_standin_key)) {
			orig_dealloc(self_, sd);
			return;
		}
		object_setIvarWithStrongDefault(self_, iv, nil);
		struct objc_super sup = { self_, objc_getClass("NSObject") };
		((void (*)(struct objc_super *, SEL))objc_msgSendSuper)(&sup, sd);
	}));
}

static void
st_hook(void)
{
	Class fl = objc_getClass("AVFlashlight");
	if (!fl) {
		return;
	}
	Method m = class_getInstanceMethod(fl, sel_registerName("setFlashlightLevel:withError:"));
	const char *enc = m ? method_getTypeEncoding(m) : NULL;
	if (!enc || !strchr(enc, 'f')) {        /* the float level this code assumes */
		NSLog(@"SweetTorch: unexpected -[AVFlashlight setFlashlightLevel:withError:] %s: not hooked", enc ? enc : "(none)");
		return;
	}
	Method cm = class_getClassMethod(fl, sel_registerName("hasFlashlight"));
	if (cm) {
		method_setImplementation(cm, imp_implementationWithBlock(^BOOL(id self_) { return YES; }));
	}
	st_replace(fl, "isAvailable", ^BOOL(id self_) { return YES; });
	st_replace(fl, "isOverheated", ^BOOL(id self_) { return NO; });
	st_replace(fl, "flashlightLevel", ^float(id self_) { return atomic_load(&st_level); });
	st_replace(fl, "turnPowerOnWithError:", ^BOOL(id self_, NSError **err) { return YES; });
	st_replace(fl, "turnPowerOff", ^(id self_) { (void)st_apply(self_, 0.0f, NULL); });
	st_replace(fl, "setFlashlightLevel:withError:", ^BOOL(id self_, float level, NSError **err) {
		return st_apply(self_, level, err);
	});
	/* the server connection: nothing to reconnect to */
	st_replace(fl, "_reconnectToServer", ^(id self_) {});
	st_hook_init(fl);
	int cur = st_read();
	if (cur > 0) {    /* SpringBoard restarted with the light on: keep showing it */
		float init_lvl = cur / 1000.0f;
		atomic_store(&st_level, init_lvl);
		st_kvo_level = init_lvl;
		dispatch_async(dispatch_get_main_queue(), ^{
			if (atomic_load(&st_level) > 0.0f) {
				st_arm(true);
			}
		});
	}
	NSLog(@"SweetTorch: AVFlashlight answered by kern.sweet_torch");
}

__attribute__((constructor)) static void
sh_init(void)
{
	/* Children (and anything spawned later) must not inherit the insertion, even when SWEET_HAPTICS=0. */
	unsetenv("DYLD_INSERT_LIBRARIES");

	const char *e = getenv("SWEET_HAPTICS_LOG");
	sh_log = e && strcmp(e, "1") == 0;

	if (strcmp(getprogname(), "SpringBoard") == 0 && st_read() >= 0) {
		/* AVFCapture is in SpringBoard's link closure; loaded by now or not at all */
		if (!objc_getClass("AVFlashlight")) {
			(void)dlopen("/System/Library/PrivateFrameworks/AVFCapture.framework/AVFCapture", RTLD_LAZY);
		}
		st_hook();
	}

	e = getenv("SWEET_HAPTICS");
	if (e && strcmp(e, "0") == 0) {
		return;
	}
	int v = 0;
	size_t len = sizeof(v);
	sh_ok = sysctlbyname("kern.sweet_haptic", &v, &len, NULL, 0) == 0;
	if (!sh_ok) {
		return;
	}
	sh_hook_uikit();
	if (sh_log) {
		NSLog(@"SweetHaptics: on in %s", getprogname());
	}
}
