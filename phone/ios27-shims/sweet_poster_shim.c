/*
 * sweet_poster_shim.c — PosterBoard CollectionsPoster fallback shim when Metal is inactive.
 *
 * Adapted from HakiOS `components/wallpaper/inject_poster.c` (OOSEX GANG,
 * https://github.com/oosexgang/hakios-xnu-kernel), licensed under APSL-2.0.
 *
 * Why this exists:
 *   On first boot iOS 27 selects `com.apple.MercuryPoster` as the hero wallpaper, which requires
 *   Metal to render its 3D scene and stays black while running CoreAnimation without a Metal GPU
 *   driver (e.g. during `DSP-01` before `GPU-01`). During initial poster setup, this shim redirects
 *   MercuryPoster requests to `com.apple.WallpaperKit.CollectionsPoster` using the device's default
 *   wallpaper identifier.
 *
 *   Auto-disables when Metal is active:
 *     - boot-arg `metal=1` is present, OR
 *     - a Metal plugin bundle (`HakiosMetal.bundle` or `ArcturusEngine.bundle`) is installed AND
 *       `IOAcceleratorES` is registered in the IORegistry.
 *   Boot-arg `poster_collections=1` forces the fallback even when Metal is active.
 *
 * Build-independent: uses pure ObjC runtime lookup + type-encoding checks; zero hardcoded offsets.
 */

#include <CoreFoundation/CoreFoundation.h>
#include <dispatch/dispatch.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <objc/message.h>
#include <objc/runtime.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/sysctl.h>
#include <unistd.h>

#define MERCURY_EXT     CFSTR("com.apple.MercuryPoster")
#define COLLECTIONS_EXT CFSTR("com.apple.WallpaperKit.CollectionsPoster")

typedef id (*passthrough_fn)(id, SEL, id, id);
typedef id (*incoming_fn)(id, SEL, id, id, id);
typedef id (*coordinator_fn)(id, SEL, id, id *);
typedef id (*descriptor_fn)(id, SEL, id);
typedef id (*create_descriptor_fn)(id, SEL, id, id, id *);

static passthrough_fn original_initial;
static incoming_fn original_incoming;
static coordinator_fn original_coordinator;
static descriptor_fn original_static_descriptor;
static descriptor_fn original_dynamic_descriptor;
static create_descriptor_fn original_create_descriptor;

static pthread_mutex_t poster_lock = PTHREAD_MUTEX_INITIALIZER;
static unsigned setting_up_depth;
static pthread_t setting_up_thread;
static bool replacing;
static id mercury_descriptor;
static id default_wallpaper;

static bool
is_setting_up_on_this_thread(void)
{
	bool active;

	pthread_mutex_lock(&poster_lock);
	active = setting_up_depth > 0 && pthread_equal(setting_up_thread, pthread_self());
	pthread_mutex_unlock(&poster_lock);
	return active;
}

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

/* Detect active Sweet/HakiOS Metal stack without forcing early Metal framework init. */
static bool
metal_is_active(void)
{
	if (boot_arg_given("metal=1")) {
		return true;
	}
	if (access("/System/Library/Extensions/HakiosMetal.bundle/HakiosMetal", F_OK) != 0 &&
	    access("/System/Library/Extensions/ArcturusEngine.bundle/ArcturusEngine", F_OK) != 0) {
		return false;
	}
	void *iokit = dlopen("/System/Library/Frameworks/IOKit.framework/IOKit", RTLD_LAZY | RTLD_LOCAL);
	if (iokit == NULL) {
		return false;
	}
	typedef CFMutableDictionaryRef (*matching_fn)(const char *);
	typedef uint32_t (*get_svc_fn)(uint32_t, CFDictionaryRef);
	typedef int (*release_fn)(uint32_t);

	matching_fn io_matching = (matching_fn)dlsym(iokit, "IOServiceMatching");
	get_svc_fn io_get = (get_svc_fn)dlsym(iokit, "IOServiceGetMatchingService");
	release_fn io_release = (release_fn)dlsym(iokit, "IOObjectRelease");
	if (io_matching == NULL || io_get == NULL || io_release == NULL) {
		return false;
	}
	CFMutableDictionaryRef match = io_matching("IOAcceleratorES");
	if (match == NULL) {
		return false;
	}
	uint32_t svc = io_get(0 /* kIOMainPortDefault */, match);
	if (svc != 0) {
		io_release(svc);
		return true;
	}
	return false;
}

static bool
same_cf(id object, CFTypeRef value)
{
	return object != nil && value != NULL && CFEqual((CFTypeRef)object, value);
}

static id
safe_send0(id receiver, const char *selector)
{
	SEL sel = sel_registerName(selector);

	if (receiver == nil || !class_respondsToSelector(object_getClass(receiver), sel)) {
		return nil;
	}
	return ((id (*)(id, SEL))objc_msgSend)(receiver, sel);
}

static id
hooked_initial_posters(id self, SEL selector, id provider, id role)
{
	id result;
	bool entered = false;

	pthread_mutex_lock(&poster_lock);
	if (setting_up_depth == 0) {
		setting_up_thread = pthread_self();
		setting_up_depth = 1;
		replacing = false;
		entered = true;
	} else if (pthread_equal(setting_up_thread, pthread_self())) {
		setting_up_depth++;
		entered = true;
	}
	pthread_mutex_unlock(&poster_lock);

	result = original_initial(self, selector, provider, role);

	if (entered) {
		pthread_mutex_lock(&poster_lock);
		if (setting_up_depth > 0 && --setting_up_depth == 0) {
			replacing = false;
		}
		pthread_mutex_unlock(&poster_lock);
	}
	return result;
}

static id
hooked_coordinator_for(id self, SEL selector, id extension, id *error)
{
	if (is_setting_up_on_this_thread() && same_cf(extension, MERCURY_EXT)) {
		id bridge = safe_send0((id)objc_getClass("PBFWallpaperKitBridge"), "defaultBridge");
		id wallpaper = bridge ? safe_send0(bridge, "defaultWallpaperIdentifier") : nil;

		if (wallpaper != nil) {
			pthread_mutex_lock(&poster_lock);
			if (default_wallpaper == nil) {
				default_wallpaper = (id)CFRetain((CFTypeRef)wallpaper);
			}
			replacing = true;
			pthread_mutex_unlock(&poster_lock);
			extension = (id)COLLECTIONS_EXT;
			say("sweet: poster: substituting CollectionsPoster default wallpaper for MercuryPoster\n");
		} else {
			say("sweet: poster: no defaultWallpaperIdentifier; leaving MercuryPoster unchanged\n");
		}
	}
	return original_coordinator(self, selector, extension, error);
}

static id
replaced_descriptor(id descriptor)
{
	id out = descriptor;

	if (descriptor == nil) {
		return nil;
	}
	pthread_mutex_lock(&poster_lock);
	if (replacing && setting_up_depth > 0 && pthread_equal(setting_up_thread, pthread_self()) &&
	    default_wallpaper != nil && !same_cf(descriptor, (CFTypeRef)default_wallpaper)) {
		if (mercury_descriptor == nil) {
			mercury_descriptor = (id)CFRetain((CFTypeRef)descriptor);
		}
		if (same_cf(descriptor, (CFTypeRef)mercury_descriptor)) {
			out = default_wallpaper;
		}
	}
	pthread_mutex_unlock(&poster_lock);
	return out;
}

static id
hooked_static_descriptor(id self, SEL selector, id descriptor)
{
	return original_static_descriptor(self, selector, replaced_descriptor(descriptor));
}

static id
hooked_dynamic_descriptor(id self, SEL selector, id descriptor)
{
	return original_dynamic_descriptor(self, selector, replaced_descriptor(descriptor));
}

static id
hooked_create_descriptor(id self, SEL selector, id descriptor, id role, id *error)
{
	return original_create_descriptor(self, selector, replaced_descriptor(descriptor), role, error);
}

static id
hooked_incoming_poster(id self, SEL selector, id role, id template_path, id user_info)
{
	static dispatch_once_t key_once;
	static CFStringRef *key;
	id merc;
	id def;

	dispatch_once(&key_once, ^{
		key = (CFStringRef *)dlsym(RTLD_DEFAULT,
		    "PBFWallpaperKitBridgeWallpaperRepresentingIdentifierUserInfoKey");
	});

	pthread_mutex_lock(&poster_lock);
	merc = mercury_descriptor;
	def = default_wallpaper;
	pthread_mutex_unlock(&poster_lock);

	if (merc != nil && def != nil && key != NULL && *key != NULL && user_info != nil &&
	    CFGetTypeID((CFTypeRef)user_info) == CFDictionaryGetTypeID() &&
	    same_cf((id)CFDictionaryGetValue((CFDictionaryRef)user_info, *key), (CFTypeRef)merc)) {
		CFMutableDictionaryRef info = CFDictionaryCreateMutableCopy(NULL, 0, (CFDictionaryRef)user_info);

		if (info != NULL) {
			id result;

			CFDictionarySetValue(info, *key, (CFTypeRef)def);
			result = original_incoming(self, selector, role, template_path, (id)info);
			CFRelease(info);
			return result;
		}
		say("sweet: poster: CFDictionaryCreateMutableCopy failed; passing userInfo unchanged\n");
	}
	return original_incoming(self, selector, role, template_path, user_info);
}

/* Strip numeric offsets and ObjC type qualifiers ("@32@0:8@16o^@24" -> "@@:@^@"). */
static bool
types_of(Method m, char *out, size_t size)
{
	const char *t = m ? method_getTypeEncoding(m) : NULL;
	size_t n = 0;

	if (t == NULL) {
		return false;
	}
	for (; *t != '\0' && n + 1 < size; t++) {
		if ((*t < '0' || *t > '9') && strchr("rnNoORV", *t) == NULL) {
			out[n++] = *t;
		}
	}
	out[n] = '\0';
	return true;
}

static Method
checked_method(const char *class_name, bool class_method, const char *selector, const char *expected)
{
	Class cls = objc_getClass(class_name);
	SEL sel = sel_registerName(selector);
	Method m = cls == Nil ? NULL :
	    (class_method ? class_getClassMethod(cls, sel) : class_getInstanceMethod(cls, sel));
	char found[48] = "?";
	char line[300];

	if (!types_of(m, found, sizeof(found)) || strcmp(found, expected) != 0) {
		snprintf(line, sizeof(line),
		    "sweet: poster: %c[%s %s] encoding is %s (expected %s)\n",
		    class_method ? '+' : '-', class_name, selector, found, expected);
		say(line);
		return NULL;
	}
	return m;
}

__attribute__((constructor))
static void
sweet_poster_init(void)
{
	if (!boot_arg_given("poster_collections=1") && metal_is_active()) {
		say("sweet: poster: Metal is active; auto-disabled (use poster_collections=1 to force)\n");
		return;
	}

	Method initial = checked_method("PBFInitialPosterHelper", true,
	    "initialPosterConfigurationsWithModelCoordinatorProvider:role:", "@@:@@");
	Method incoming = checked_method("PBFInitialPosterHelper", true,
	    "incomingPosterConfigurationForRole:templatePath:userInfo:", "@@:@@@");
	Method coordinator = checked_method("PBFPosterExtensionDataStore", false,
	    "pbf_posterExtensionStoreCoordinatorForProviderIdentifier:error:", "@@:@^@");
	Method static_d = checked_method("PBFPosterExtensionStoreCoordinator", false,
	    "staticDescriptorStoreCoordinatorForIdentifier:", "@@:@");
	Method dynamic_d = checked_method("PBFPosterExtensionStoreCoordinator", false,
	    "dynamicDescriptorStoreCoordinatorForIdentifier:", "@@:@");
	Method create_d = checked_method("PBFPosterExtensionStoreCoordinator", false,
	    "createDynamicDescriptorStoreCoordinatorForIdentifier:role:error:", "@@:@@^@");

	if (!initial || !incoming || !coordinator || !static_d || !dynamic_d || !create_d) {
		say("sweet: poster: required PosterBoardFoundation selectors not matched; left unchanged\n");
		return;
	}

	original_initial = (passthrough_fn)method_getImplementation(initial);
	original_incoming = (incoming_fn)method_getImplementation(incoming);
	original_coordinator = (coordinator_fn)method_getImplementation(coordinator);
	original_static_descriptor = (descriptor_fn)method_getImplementation(static_d);
	original_dynamic_descriptor = (descriptor_fn)method_getImplementation(dynamic_d);
	original_create_descriptor = (create_descriptor_fn)method_getImplementation(create_d);
	(void)method_setImplementation(initial, (IMP)hooked_initial_posters);
	(void)method_setImplementation(incoming, (IMP)hooked_incoming_poster);
	(void)method_setImplementation(coordinator, (IMP)hooked_coordinator_for);
	(void)method_setImplementation(static_d, (IMP)hooked_static_descriptor);
	(void)method_setImplementation(dynamic_d, (IMP)hooked_dynamic_descriptor);
	(void)method_setImplementation(create_d, (IMP)hooked_create_descriptor);
	say("sweet: poster: MercuryPoster -> CollectionsPoster fallback armed (no Metal active)\n");
}
