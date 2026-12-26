/*
 * sweet_cb_barrier.c — Bounds -[CBXpcConnection _sendBarrier] to 100 ms when bluetoothd is silent.
 *
 * Adapted from HakiOS `darwin/userland/cb_barrier.c` (OOSEX GANG,
 * https://github.com/oosexgang/hakios-xnu-kernel), licensed under APSL-2.0.
 *
 * Why this exists:
 *   UIKit invokes -[CBXpcConnection _sendBarrier] on an app's main thread when backgrounding.
 *   When bluetoothd is running without an active Bluetooth controller, _sendBarrier waits
 *   indefinitely on a semaphore, leaving apps (e.g. Settings) frozen on resume. Running the
 *   original barrier asynchronously with a 100 ms cap prevents UI hangs while remaining transparent
 *   once bluetoothd answers normally.
 *
 *   Boot-arg `cb_barrier=1` disables this shim and restores stock blocking behavior.
 *
 * Build-independent: uses pure ObjC runtime lookup + type-encoding checks; zero hardcoded offsets.
 */

#include <CoreFoundation/CoreFoundation.h>
#include <dispatch/dispatch.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <mach-o/dyld.h>
#include <objc/runtime.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/sysctl.h>
#include <unistd.h>

#define CB_BARRIER_MS 100
#define CB_MAX_INFLIGHT 8

static void (*cb_original)(id, SEL);
static atomic_bool cb_hooked;
static atomic_uint cb_hung;      /* barriers that timed out and are still wedged in cb_original */
static atomic_uint cb_inflight;  /* bounded concurrent barriers currently dispatched */
static atomic_uint cb_cut;
static _Thread_local bool cb_in_thread;

struct cb_wait_ctx {
	dispatch_semaphore_t done;
	atomic_int state; /* 0 = running, 1 = caller timed out, 2 = worker finished */
};

static void
cb_say(const char *what)
{
	int fd = open("/dev/console", O_WRONLY | O_NOCTTY);

	if (fd >= 0) {
		dprintf(fd, "sweet: cb_barrier %s[%d]: %s\n", getprogname(), getpid(), what);
		close(fd);
	}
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

static void
cb_barrier_bounded(id self, SEL sel)
{
	struct cb_wait_ctx *ctx;
	dispatch_semaphore_t done;

	/* Prevent same-thread recursion; short-circuit only while a prior barrier is actually hung. */
	if (cb_in_thread || atomic_load(&cb_hung) > 0) {
		return;
	}
	if (atomic_fetch_add(&cb_inflight, 1) >= CB_MAX_INFLIGHT) {
		atomic_fetch_sub(&cb_inflight, 1);
		return;
	}
	done = dispatch_semaphore_create(0);
	ctx = done != NULL ? (struct cb_wait_ctx *)malloc(sizeof(*ctx)) : NULL;
	if (done == NULL || ctx == NULL) {
		if (done != NULL) {
			dispatch_release(done);
		}
		free(ctx);
		atomic_fetch_sub(&cb_inflight, 1);
		return;
	}
	ctx->done = done;
	atomic_init(&ctx->state, 0);

	cb_in_thread = true;
	CFRetain((CFTypeRef)self);
	dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
		cb_original(self, sel);
		CFRelease((CFTypeRef)self);
		atomic_fetch_sub(&cb_inflight, 1);
		if (atomic_exchange(&ctx->state, 2) == 0) {
			/* Caller is still waiting and owns ctx + done. */
			dispatch_semaphore_signal(ctx->done);
		} else {
			/* Caller already timed out and handed ownership to us. */
			atomic_fetch_sub(&cb_hung, 1);
			dispatch_release(ctx->done);
			free(ctx);
		}
	});
	long timed_out = dispatch_semaphore_wait(done,
	    dispatch_time(DISPATCH_TIME_NOW, (int64_t)CB_BARRIER_MS * NSEC_PER_MSEC));
	cb_in_thread = false;

	if (timed_out == 0) {
		dispatch_release(done);
		free(ctx);
		return;
	}
	/* Timed out: claim hung-handoff atomically unless the worker just finished. */
	atomic_fetch_add(&cb_hung, 1);
	if (atomic_exchange(&ctx->state, 1) == 0) {
		if (atomic_fetch_add(&cb_cut, 1) == 0) {
			cb_say("barrier timed out at 100 ms; continuing without bluetoothd");
		}
		return;
	}
	/* Worker beat us to state=2 and signaled done; undo cb_hung and drain signal before release. */
	atomic_fetch_sub(&cb_hung, 1);
	(void)dispatch_semaphore_wait(done, DISPATCH_TIME_FOREVER);
	dispatch_release(done);
	free(ctx);
}

static void
cb_try_hook(void)
{
	Class cls;
	Method method;
	char types[32] = "";

	if (atomic_load(&cb_hooked)) {
		return;
	}
	cls = objc_getClass("CBXpcConnection");
	if (cls == Nil) {
		return;
	}
	method = class_getInstanceMethod(cls, sel_registerName("_sendBarrier"));
	if (method == NULL || !types_of(method, types, sizeof(types)) || strcmp(types, "v@:") != 0) {
		return;
	}
	if (atomic_exchange(&cb_hooked, true)) {
		return;
	}
	cb_original = (void (*)(id, SEL))method_getImplementation(method);
	(void)method_setImplementation(method, (IMP)cb_barrier_bounded);
	cb_say("-[CBXpcConnection _sendBarrier] hooked (100 ms cap)");
}

static void
cb_objc_image_added(const struct mach_header *header)
{
	(void)header;
	cb_try_hook();
}

static void
cb_dyld_image_added(const struct mach_header *header, intptr_t slide)
{
	(void)header;
	(void)slide;
	cb_try_hook();
}

__attribute__((constructor))
static void
sweet_cb_barrier_init(void)
{
	typedef void (*add_load_image_fn)(void (*)(const struct mach_header *));
	add_load_image_fn add_objc_cb;

	if (boot_arg_given("cb_barrier=1")) {
		return;
	}
	cb_try_hook();
	if (!atomic_load(&cb_hooked)) {
		add_objc_cb = (add_load_image_fn)dlsym(RTLD_DEFAULT, "objc_addLoadImageFunc");
		if (add_objc_cb != NULL) {
			add_objc_cb(cb_objc_image_added);
		} else {
			_dyld_register_func_for_add_image(cb_dyld_image_added);
		}
	}
}
